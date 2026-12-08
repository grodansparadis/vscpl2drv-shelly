// shelly.cpp
//
// VSCP level II driver for Shelly devices (Gen1, Gen2, Gen3, Gen4 and later)
// on the local network.
//
// One worker thread does all network I/O: it finds devices (configured
// hosts and network scans), polls their status, sends the commands queued
// by writeEvent and sends heartbeats. The requests of each step run in
// parallel (curl multi), so one slow device does not hold up the others.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors,
// the VSCP project <info@vscp.org>

#include "shelly.h"

#include <canal.h>
#include <vscp-class.h>
#include <vscp-type.h>

#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

using json = nlohmann::json;
using steady = std::chrono::steady_clock;

// Max number of events held waiting for the daemon to read them
static constexpr size_t MAX_QUEUE_SIZE = 2048;

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

static void
deleteEvent(vscpEvent *pEvent)
{
  if (nullptr != pEvent) {
    delete[] pEvent->pdata;
    delete pEvent;
  }
}

// Parse a GUID on string form "FF:FF:...:00" into 16 bytes
static bool
parseGuid(const char *str, uint8_t *guid)
{
  memset(guid, 0, 16);
  if ((nullptr == str) || (0 == *str)) {
    return false;
  }

  int pos = 0;
  const char *p = str;
  while ((pos < 16) && *p) {
    char *end = nullptr;
    long val = strtol(p, &end, 16);
    if ((end == p) || (val < 0) || (val > 255)) {
      return false;
    }
    guid[pos++] = static_cast<uint8_t>(val);
    p = (*end == ':') ? end + 1 : end;
  }

  return (16 == pos) && (0 == *p);
}

static std::string
guidToString(const uint8_t *guid)
{
  char buf[64];
  char *p = buf;
  for (int i = 0; i < 16; i++) {
    p += snprintf(p, sizeof(buf) - static_cast<size_t>(p - buf), i ? ":%02X" : "%02X",
                  guid[i]);
  }
  return buf;
}

// Append an IEEE-754 single precision float MSB first
static void
appendFloat(std::vector<uint8_t> &data, double value)
{
  float f = static_cast<float>(value);
  uint32_t bits;
  memcpy(&bits, &f, sizeof(bits));
  data.push_back(static_cast<uint8_t>((bits >> 24) & 0xff));
  data.push_back(static_cast<uint8_t>((bits >> 16) & 0xff));
  data.push_back(static_cast<uint8_t>((bits >> 8) & 0xff));
  data.push_back(static_cast<uint8_t>(bits & 0xff));
}

static std::string
readingKey(shelly::Quantity q, int index)
{
  return std::string(shelly::quantityName(q)) + ":" + std::to_string(index);
}

// Host part of "host[:port]"
static std::string
hostOnly(const std::string &host)
{
  const size_t colon = host.find(':');
  return (colon == std::string::npos) ? host : host.substr(0, colon);
}

// ----------------------------------------------------------------------------
// Construction, configuration
// ----------------------------------------------------------------------------

CShelly::CShelly()
{
  m_deadband[shelly::Quantity::Power] = 1.0;        // W
  m_deadband[shelly::Quantity::Current] = 0.05;     // A
  m_deadband[shelly::Quantity::Voltage] = 2.0;      // V
  m_deadband[shelly::Quantity::Energy] = 1.0;       // Wh
  m_deadband[shelly::Quantity::PowerFactor] = 0.05;
}

CShelly::~CShelly()
{
  close();
}

void
CShelly::setupLogging(const json &cfg)
{
  std::vector<spdlog::sink_ptr> sinks;

  bool consoleEnable = true;
  std::string consoleLevel = "info";
  bool fileEnable = false;
  std::string fileLevel = "info";
  std::string filePath = "/var/log/vscp/vscpl2drv-shelly.log";
  size_t fileMaxSize = 5 * 1024 * 1024;
  size_t fileMaxFiles = 7;

  if (cfg.contains("logging") && cfg["logging"].is_object()) {
    const json &lcfg = cfg["logging"];
    consoleEnable = lcfg.value("console-enable", consoleEnable);
    consoleLevel = lcfg.value("console-level", consoleLevel);
    fileEnable = lcfg.value("file-enable", fileEnable);
    fileLevel = lcfg.value("file-level", fileLevel);
    filePath = lcfg.value("file-path", filePath);
    fileMaxSize = lcfg.value("file-max-size", fileMaxSize);
    fileMaxFiles = lcfg.value("file-max-files", fileMaxFiles);
  }

  if (consoleEnable) {
    auto sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    sink->set_level(spdlog::level::from_str(consoleLevel));
    sinks.push_back(sink);
  }

  if (fileEnable) {
    try {
      auto sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(filePath,
                                                                         fileMaxSize,
                                                                         fileMaxFiles);
      sink->set_level(spdlog::level::from_str(fileLevel));
      sinks.push_back(sink);
    }
    catch (const std::exception &e) {
      fprintf(stderr,
              "vscpl2drv-shelly: failed to open log file %s: %s\n",
              filePath.c_str(),
              e.what());
    }
  }

  m_log = std::make_shared<spdlog::logger>("shelly", sinks.begin(), sinks.end());
  m_log->set_level(spdlog::level::trace); // the sinks do the filtering
  m_log->flush_on(spdlog::level::warn); // warnings show in the log file at once
}

bool
CShelly::loadConfig(const std::string &path)
{
  json cfg;

  try {
    std::ifstream in(path);
    if (!in.is_open()) {
      fprintf(stderr,
              "vscpl2drv-shelly: unable to open configuration file %s\n",
              path.c_str());
      return false;
    }
    in >> cfg;
  }
  catch (const std::exception &e) {
    fprintf(stderr,
            "vscpl2drv-shelly: failed to parse configuration file %s: %s\n",
            path.c_str(),
            e.what());
    return false;
  }

  if (!cfg.is_object()) {
    fprintf(stderr, "vscpl2drv-shelly: configuration %s is not a JSON object\n",
            path.c_str());
    return false;
  }

  setupLogging(cfg);

  try {
    m_username = cfg.value("username", m_username);
    m_password = cfg.value("password", m_password);
    m_scanInterval = cfg.value("scan-interval", m_scanInterval);
    m_scanPort = cfg.value("scan-port", m_scanPort);
    m_scanTimeout = cfg.value("scan-timeout", m_scanTimeout);
    m_parallel = cfg.value("parallel-requests", m_parallel);
    m_scanParallel = cfg.value("scan-parallel", m_scanParallel);
    m_requestTimeout = cfg.value("request-timeout", m_requestTimeout);
    m_pollInterval = cfg.value("poll-interval", m_pollInterval);
    m_heartbeatInterval = cfg.value("heartbeat-interval", m_heartbeatInterval);
    m_measurementInterval = cfg.value("measurement-interval", m_measurementInterval);
    m_retryInterval = cfg.value("retry-interval", m_retryInterval);
    m_offlineAfter = cfg.value("offline-after", m_offlineAfter);
    m_zone = static_cast<uint8_t>(cfg.value("zone", 0));
    m_mdfUrl = cfg.value("mdf-url", "");

    if (cfg.contains("scan")) {
      if (cfg["scan"].is_string()) {
        m_scan.push_back(cfg["scan"].get<std::string>());
      }
      else if (cfg["scan"].is_array()) {
        for (const auto &s : cfg["scan"]) {
          if (s.is_string()) {
            m_scan.push_back(s.get<std::string>());
          }
        }
      }
    }

    if (cfg.contains("deadband") && cfg["deadband"].is_object()) {
      const json &d = cfg["deadband"];
      static const std::pair<const char *, shelly::Quantity> names[] = {
        { "power", shelly::Quantity::Power },
        { "current", shelly::Quantity::Current },
        { "voltage", shelly::Quantity::Voltage },
        { "energy", shelly::Quantity::Energy },
        { "power-factor", shelly::Quantity::PowerFactor },
      };
      for (const auto &n : names) {
        if (d.contains(n.first) && d[n.first].is_number()) {
          m_deadband[n.second] = d[n.first].get<double>();
        }
      }
    }
  }
  catch (const std::exception &e) {
    m_log->error("Invalid value in configuration file {}: {}", path, e.what());
    return false;
  }

  if (m_pollInterval < 1) {
    m_pollInterval = 1;
  }
  if (m_retryInterval < 1) {
    m_retryInterval = 1;
  }
  if (m_offlineAfter < 1) {
    m_offlineAfter = 1;
  }
  if (m_parallel < 1) {
    m_parallel = 1;
  }
  if (m_scanParallel < 1) {
    m_scanParallel = 1;
  }
  if (m_requestTimeout < 100) {
    m_requestTimeout = 100;
  }
  if (m_scanTimeout < 100) {
    m_scanTimeout = 100;
  }
  if (m_mdfUrl.size() > 32) {
    m_log->warn("'mdf-url' is longer than 32 characters and is cut to 32 "
                "(VSCP MDF URLs are given without 'http://')");
    m_mdfUrl.resize(32);
  }

  // Check the networks now, so an error shows at start
  for (const auto &net : m_scan) {
    std::vector<std::string> hosts;
    std::string err;
    if (!http::expandCidr(net, hosts, err)) {
      m_log->error("Invalid 'scan' network: {}", err);
      return false;
    }
  }

  if (cfg.contains("devices") && cfg["devices"].is_array()) {
    for (const auto &jdev : cfg["devices"]) {
      if (!jdev.is_object()) {
        continue;
      }

      DeviceConfig dc;
      dc.host = jdev.value("host", "");
      dc.name = jdev.value("name", "");
      dc.index = jdev.value("index", -1);
      dc.zone = jdev.value("zone", -1);
      dc.subzone = jdev.value("subzone", -1);
      if (jdev.contains("username") && jdev["username"].is_string()) {
        dc.hasUsername = true;
        dc.username = jdev["username"].get<std::string>();
      }
      if (jdev.contains("password") && jdev["password"].is_string()) {
        dc.hasPassword = true;
        dc.password = jdev["password"].get<std::string>();
      }

      const std::string label = !dc.name.empty() ? dc.name : dc.host;

      if (jdev.contains("mac") && jdev["mac"].is_string()) {
        dc.mac = shelly::normaliseMac(jdev["mac"].get<std::string>());
        if (dc.mac.empty()) {
          m_log->warn("Invalid 'mac' in device entry '{}' ignored", label);
        }
      }

      if (dc.host.empty() && dc.mac.empty()) {
        m_log->warn("Device entry without 'host' or 'mac' ignored");
        continue;
      }

      if ((dc.zone > 255) || (dc.subzone > 255)) {
        m_log->warn("Zone/subzone out of range (0-255) for device '{}' - "
                    "defaults used",
                    label);
        dc.zone = (dc.zone > 255) ? -1 : dc.zone;
        dc.subzone = (dc.subzone > 255) ? -1 : dc.subzone;
      }

      if (dc.index > 255) {
        m_log->warn("Index {} for device '{}' out of range (0-255) - ignored",
                    dc.index,
                    label);
        dc.index = -1;
      }
      if (dc.index >= 0) {
        if (m_indexReserved[dc.index]) {
          m_log->warn("Index {} for device '{}' is already given to another "
                      "device - ignored",
                      dc.index,
                      label);
          dc.index = -1;
        }
        else {
          m_indexReserved[dc.index] = true;
        }
      }

      if (jdev.contains("guid") && jdev["guid"].is_string()) {
        dc.hasGuid = parseGuid(jdev["guid"].get<std::string>().c_str(), dc.guid);
        if (!dc.hasGuid) {
          m_log->warn("Invalid GUID '{}' for device '{}' ignored",
                      jdev["guid"].get<std::string>(),
                      label);
        }
      }

      m_configs.push_back(dc);
    }
  }

  if (m_configs.empty() && m_scan.empty()) {
    m_log->warn("No 'devices' and no 'scan' networks in the configuration - "
                "the driver will find no devices");
  }

  return true;
}

// ----------------------------------------------------------------------------
// Open/close
// ----------------------------------------------------------------------------

bool
CShelly::open(const std::string &pathConfig, const char *pGuid)
{
  if (!loadConfig(pathConfig)) {
    return false;
  }

  if (!parseGuid(pGuid, m_guid)) {
    m_log->info("No interface GUID given - device GUIDs are built from the "
                "device MAC addresses");
  }

  http::globalInit();

  m_log->info("Shelly driver started: {} configured device(s), {} network(s) "
              "to scan, poll every {} s",
              m_configs.size(),
              m_scan.size(),
              m_pollInterval);

  m_run = true;
  m_worker = std::thread(&CShelly::workerLoop, this);
  m_scanner = std::thread(&CShelly::scanLoop, this);
  return true;
}

void
CShelly::close()
{
  {
    std::lock_guard<std::mutex> lock(m_wakeMutex);
    m_run = false;
  }
  m_wakeCond.notify_all();

  if (m_worker.joinable()) {
    m_worker.join();
  }
  if (m_scanner.joinable()) {
    m_scanner.join();
  }

  {
    std::lock_guard<std::mutex> lock(m_queueMutex);
    for (vscpEvent *pEvent : m_queue) {
      deleteEvent(pEvent);
    }
    m_queue.clear();
  }

  if (m_log) {
    m_log->info("Driver closed");
    m_log->flush();
  }
}

// ----------------------------------------------------------------------------
// Worker
// ----------------------------------------------------------------------------

void
CShelly::workerLoop()
{
  using namespace std::chrono;

  auto nextHeartbeat = steady::now() + seconds(m_heartbeatInterval);

  while (m_run) {
    runCommands();
    pollDevices(m_pollNow.exchange(false));

    if ((m_heartbeatInterval > 0) && (steady::now() >= nextHeartbeat)) {
      sendHeartbeats();
      nextHeartbeat = steady::now() + seconds(m_heartbeatInterval);
    }

    std::unique_lock<std::mutex> lock(m_wakeMutex);
    m_wakeCond.wait_for(lock, milliseconds(100), [this]() {
      if (!m_run) {
        return true;
      }
      std::lock_guard<std::mutex> cl(m_cmdMutex);
      return !m_commands.empty();
    });
  }
}

// Finding devices runs in its own thread, so polls and commands for known
// devices never wait for a scan
void
CShelly::scanLoop()
{
  using namespace std::chrono;

  while (m_run) {
    discover();

    // Configured devices that were not found are looked for again after the
    // retry interval, the networks after the scan interval
    const unsigned wait =
      (m_scanInterval > 0) ? std::min(m_scanInterval, m_retryInterval) : m_retryInterval;
    std::unique_lock<std::mutex> lock(m_wakeMutex);
    m_wakeCond.wait_for(lock, seconds(wait), [this]() { return !m_run; });
  }
}

// Look for devices: configured hosts that have not been found yet, and the
// scan networks when the scan interval has passed
void
CShelly::discover()
{
  using namespace std::chrono;
  const auto now = steady::now();

  struct Target {
    std::string host;
    bool scanned; // from a scan network (not a configured host)
  };
  std::vector<Target> targets;
  std::set<std::string> known;   // hosts of online devices
  std::set<std::string> queued;  // hosts already in targets

  {
    std::lock_guard<std::mutex> lock(m_deviceMutex);
    for (const auto &d : m_devices) {
      if (d.second.online) {
        known.insert(d.second.host);
      }
    }
    for (const auto &c : m_configs) {
      if (c.host.empty()) {
        continue;
      }
      bool found = false;
      for (const auto &d : m_devices) {
        if (d.second.host == c.host) {
          found = true;
        }
      }
      if (!found && queued.insert(c.host).second) {
        targets.push_back({ c.host, false });
      }
    }
  }

  const bool scanDue =
    !m_scan.empty() &&
    (!m_scanned || ((m_scanInterval > 0) && (now - m_lastScan >= seconds(m_scanInterval))));

  size_t scanned = 0;
  if (scanDue) {
    m_scanned = true;
    m_lastScan = now;
    for (const auto &net : m_scan) {
      std::vector<std::string> hosts;
      std::string err;
      if (!http::expandCidr(net, hosts, err)) {
        continue; // checked at start
      }
      for (const auto &h : hosts) {
        const std::string host = (80 == m_scanPort) ? h : h + ":" + std::to_string(m_scanPort);
        if (known.count(host)) {
          continue;
        }
        scanned++;
        if (queued.insert(host).second) {
          targets.push_back({ host, true });
        }
      }
    }
  }

  // Ask GET /shelly (never needs authentication) on the hosts and register
  // the Shelly devices that answer. Returns the number found.
  auto probe = [this](const std::vector<std::string> &hosts, long timeoutMs, int parallel) {
    int found = 0;
    if (hosts.empty()) {
      return found;
    }
    std::vector<http::Request> reqs;
    for (const auto &h : hosts) {
      http::Request r;
      r.url = baseUrl(h) + "/shelly";
      reqs.push_back(r);
    }
    m_log->debug("Looking for Shelly devices on {} address(es)", reqs.size());
    const auto results = http::getMany(reqs, timeoutMs, parallel, &m_run);
    if (!m_run) {
      return found; // closing: the requests were cancelled
    }
    std::lock_guard<std::mutex> lock(m_deviceMutex);
    for (size_t i = 0; i < results.size(); i++) {
      if (!results[i].ok) {
        continue;
      }
      json j = json::parse(results[i].body, nullptr, false);
      shelly::DeviceInfo info;
      std::string err;
      if (j.is_discarded() || !shelly::parseDeviceInfo(j, info, err)) {
        m_log->debug("{} answered /shelly but is not a Shelly device: {}",
                     hosts[i],
                     j.is_discarded() ? "not JSON" : err);
        continue;
      }
      found++;
      registerDevice(hosts[i], info, findConfig(hosts[i], info.mac));
    }
    return found;
  };

  // Configured hosts first, so they do not wait for a scan
  std::vector<std::string> configured, scanHosts;
  for (const auto &t : targets) {
    (t.scanned ? scanHosts : configured).push_back(t.host);
  }
  probe(configured, m_requestTimeout, m_parallel);
  const int found = probe(scanHosts, m_scanTimeout, m_scanParallel);
  if (!m_run) {
    return;
  }

  if (scanDue) {
    m_log->info("Scan of {} address(es) done - {} Shelly device(s) answered",
                scanned,
                found);
  }
}

const DeviceConfig *
CShelly::findConfig(const std::string &host, const std::string &mac)
{
  for (const auto &c : m_configs) {
    if (!c.mac.empty() && (c.mac == mac)) {
      return &c;
    }
  }
  for (const auto &c : m_configs) {
    if (!c.host.empty() && ((c.host == host) || (hostOnly(c.host) == host))) {
      return &c;
    }
  }
  return nullptr;
}

std::string
CShelly::baseUrl(const std::string &host) const
{
  return "http://" + host;
}

http::Request
CShelly::makeRequest(const ShellyDevice &dev, const std::string &path) const
{
  http::Request r;
  r.url = baseUrl(dev.host) + path;
  if (!dev.password.empty()) {
    r.auth = (1 == dev.info.gen) ? http::Auth::Basic : http::Auth::Digest;
    // Gen2 and later always use the user name "admin"
    r.username = (1 == dev.info.gen) ? dev.username : "admin";
    r.password = dev.password;
  }
  return r;
}

// m_deviceMutex must be held
ShellyDevice *
CShelly::registerDevice(const std::string &host,
                        const shelly::DeviceInfo &info,
                        const DeviceConfig *cfg)
{
  auto it = m_devices.find(info.mac);
  if (it != m_devices.end()) {
    ShellyDevice &dev = it->second;
    if (dev.host != host) {
      m_log->info("Device '{}' ({}) moved from {} to {}", dev.name, dev.mac, dev.host, host);
      dev.host = host;
      dev.nextPoll = steady::now();
    }
    dev.info = info;
    return &dev;
  }

  ShellyDevice dev;
  dev.mac = info.mac;
  dev.host = host;
  dev.info = info;

  if ((nullptr != cfg) && !cfg->name.empty()) {
    dev.name = cfg->name;
  }
  else if (!info.name.empty()) {
    dev.name = info.name;
  }
  else if (!info.id.empty()) {
    dev.name = info.id;
  }
  else {
    dev.name = info.model + "-" + info.mac;
  }

  dev.username = ((nullptr != cfg) && cfg->hasUsername) ? cfg->username : m_username;
  dev.password = ((nullptr != cfg) && cfg->hasPassword) ? cfg->password : m_password;

  // Node index (nickname): pinned by the configuration, or the next free one
  int idx = -1;
  if ((nullptr != cfg) && (cfg->index >= 0) && !m_indexUsed[cfg->index]) {
    idx = cfg->index;
  }
  if (idx < 0) {
    while ((m_nextIndex < 256) && (m_indexUsed[m_nextIndex] || m_indexReserved[m_nextIndex])) {
      m_nextIndex++;
    }
    if (m_nextIndex > 255) {
      m_log->error("No free node index for '{}' ({}) - device ignored", dev.name, dev.mac);
      return nullptr;
    }
    idx = m_nextIndex++;
  }
  m_indexUsed[idx] = true;
  dev.index = static_cast<uint8_t>(idx);

  // GUID: configured, or the VSCP Ethernet GUID built from the device MAC
  // address FF:FF:FF:FF:FF:FF:FF:FE:<mac>:00:00
  if ((nullptr != cfg) && cfg->hasGuid) {
    memcpy(dev.guid, cfg->guid, 16);
  }
  else {
    memset(dev.guid, 0xff, 7);
    dev.guid[7] = 0xfe;
    for (int i = 0; i < 6; i++) {
      dev.guid[8 + i] =
        static_cast<uint8_t>(strtol(info.mac.substr(static_cast<size_t>(i) * 2, 2).c_str(), nullptr, 16));
    }
    dev.guid[14] = 0;
    dev.guid[15] = 0;
  }

  dev.zone = ((nullptr != cfg) && (cfg->zone >= 0)) ? static_cast<uint8_t>(cfg->zone) : m_zone;
  dev.subzone = ((nullptr != cfg) && (cfg->subzone >= 0)) ? static_cast<uint8_t>(cfg->subzone)
                                                          : dev.index;
  dev.nextPoll = steady::now();
  dev.nextFullReport = steady::now();

  m_log->info("Found '{}' at {}: Gen{} {}{}{} firmware {} - index={} zone={} "
              "subzone={} guid={}",
              dev.name,
              host,
              info.gen,
              info.model,
              info.app.empty() ? "" : " ",
              info.app,
              info.firmware,
              dev.index,
              dev.zone,
              dev.subzone,
              guidToString(dev.guid));

  if (info.auth && dev.password.empty()) {
    m_log->warn("'{}' has authentication enabled but no password is "
                "configured - its status cannot be read",
                dev.name);
  }

  auto res = m_devices.emplace(dev.mac, dev);
  return &res.first->second;
}

void
CShelly::pollDevices(bool all)
{
  using namespace std::chrono;
  const auto now = steady::now();

  std::vector<std::string> macs;
  std::vector<http::Request> reqs;
  std::vector<int> gens;

  {
    std::lock_guard<std::mutex> lock(m_deviceMutex);
    for (auto &d : m_devices) {
      ShellyDevice &dev = d.second;
      if ((all && dev.online) || (now >= dev.nextPoll)) {
        macs.push_back(dev.mac);
        gens.push_back(dev.info.gen);
        reqs.push_back(makeRequest(dev, shelly::statusPath(dev.info.gen)));
      }
    }
  }

  if (reqs.empty()) {
    return;
  }

  const auto results = http::getMany(reqs, m_requestTimeout, m_parallel, &m_run);
  if (!m_run) {
    return; // closing: the requests were cancelled
  }

  std::lock_guard<std::mutex> lock(m_deviceMutex);
  for (size_t i = 0; i < results.size(); i++) {
    auto it = m_devices.find(macs[i]);
    if (it == m_devices.end()) {
      continue;
    }
    ShellyDevice &dev = it->second;
    const auto &res = results[i];

    shelly::Status status;
    std::string err = res.error;
    bool ok = res.ok;
    if (ok) {
      json j = json::parse(res.body, nullptr, false);
      if (j.is_discarded()) {
        ok = false;
        err = "status is not JSON";
      }
      else {
        ok = shelly::parseStatus(gens[i], j, status, err);
      }
    }
    if ((401 == res.status) && err.find("HTTP") == 0) {
      err += dev.password.empty() ? " (authentication needed, no password configured)"
                                  : " (wrong user name or password)";
    }

    if (!ok) {
      dev.failures++;
      if (dev.online && (dev.failures >= m_offlineAfter)) {
        setOffline(dev, err);
      }
      else if (!dev.online && (dev.failures >= m_offlineAfter) && (err != dev.lastError)) {
        // A device that has not answered yet gets offline-after tries at the
        // poll interval before this is logged (once per reason)
        m_log->warn("Unable to read the status of '{}' at {}: {}", dev.name, dev.host, err);
      }
      else {
        m_log->debug("Status of '{}' failed ({} in a row): {}", dev.name, dev.failures, err);
      }
      if (!dev.online && (dev.failures >= m_offlineAfter)) {
        dev.lastError = err; // logged above when it changed
      }
      dev.nextPoll = steady::now() + seconds((dev.online || (dev.failures < m_offlineAfter))
                                               ? m_pollInterval
                                               : m_retryInterval);
      continue;
    }

    dev.failures = 0;
    dev.lastError.clear();
    if (!dev.online) {
      dev.online = true;
      m_log->info("'{}' at {} is online", dev.name, dev.host);
      emitNewNode(dev);
      dev.outputs.clear();    // report every output
      dev.lastSent.clear();   // and every reading
    }

    applyStatus(dev, status);
    dev.nextPoll = steady::now() + seconds(m_pollInterval);
  }
}

// m_deviceMutex must be held
void
CShelly::setOffline(ShellyDevice &dev, const std::string &why)
{
  dev.online = false;
  m_log->warn("'{}' at {} is offline: {}", dev.name, dev.host, why);
}

// m_deviceMutex must be held
void
CShelly::applyStatus(ShellyDevice &dev, const shelly::Status &status)
{
  using namespace std::chrono;
  const auto now = steady::now();

  // Outputs. The VSCP channel is the position in the output list, which
  // is the device's own channel number on all devices with one kind of
  // output.
  const bool sameLayout = (dev.outputs.size() == status.outputs.size());
  for (size_t i = 0; i < status.outputs.size(); i++) {
    const auto &o = status.outputs[i];
    const bool changed = !sameLayout || (dev.outputs[i].on != o.on) ||
                         (dev.outputs[i].kind != o.kind) || (dev.outputs[i].id != o.id);
    if (changed && (i < 255)) {
      emitOnOff(dev, static_cast<int>(i), o.on);
    }
  }
  dev.outputs = status.outputs;

  // Readings: sent when they changed by the deadband, and all of them each
  // measurement interval
  const bool full = (now >= dev.nextFullReport);
  if (full) {
    dev.nextFullReport = (m_measurementInterval > 0)
                           ? now + seconds(m_measurementInterval)
                           : steady::time_point::max();
  }

  for (const auto &r : status.readings) {
    const std::string key = readingKey(r.quantity, r.index);
    dev.lastValue[key] = r.value;

    if ((r.index < 0) || (r.index > 7)) {
      continue; // does not fit the 3-bit sensor index
    }

    auto it = dev.lastSent.find(key);
    const bool send = full || (it == dev.lastSent.end()) ||
                      (std::fabs(r.value - it->second) >= m_deadband[r.quantity]);
    if (send) {
      emitMeasurement(dev, r);
      dev.lastSent[key] = r.value;
    }
  }
}

// ----------------------------------------------------------------------------
// Commands
// ----------------------------------------------------------------------------

void
CShelly::queueCommand(const Command &cmd)
{
  {
    std::lock_guard<std::mutex> lock(m_cmdMutex);
    m_commands.push_back(cmd);
  }
  m_wakeCond.notify_all();
}

void
CShelly::runCommands()
{
  std::deque<Command> cmds;
  {
    std::lock_guard<std::mutex> lock(m_cmdMutex);
    cmds.swap(m_commands);
  }
  if (cmds.empty()) {
    return;
  }

  std::vector<http::Request> reqs;
  std::vector<std::string> macs;
  std::vector<std::string> labels;

  {
    std::lock_guard<std::mutex> lock(m_deviceMutex);
    for (const auto &cmd : cmds) {
      auto it = m_devices.find(cmd.mac);
      if (it == m_devices.end()) {
        continue;
      }
      const ShellyDevice &dev = it->second;
      for (size_t i = 0; i < dev.outputs.size(); i++) {
        if ((cmd.output >= 0) && (static_cast<size_t>(cmd.output) != i)) {
          continue;
        }
        const std::string path = shelly::controlPath(dev.info.gen, dev.outputs[i], cmd.action);
        if (path.empty()) {
          m_log->warn("'{}' output {} ({}) cannot be switched", dev.name, i,
                      dev.outputs[i].kind);
          continue;
        }
        reqs.push_back(makeRequest(dev, path));
        macs.push_back(dev.mac);
        labels.push_back(dev.name + " output " + std::to_string(i) + " " + path);
      }
    }
  }

  if (reqs.empty()) {
    return;
  }

  const auto results = http::getMany(reqs, m_requestTimeout, m_parallel, &m_run);
  if (!m_run) {
    return; // closing: the requests were cancelled
  }

  std::lock_guard<std::mutex> lock(m_deviceMutex);
  for (size_t i = 0; i < results.size(); i++) {
    if (results[i].ok) {
      m_log->debug("Command done: {}", labels[i]);
    }
    else {
      m_log->error("Command failed: {}: {}", labels[i], results[i].error);
    }
    // Read the new state right away so the change is reported
    auto it = m_devices.find(macs[i]);
    if (it != m_devices.end()) {
      it->second.nextPoll = steady::now();
    }
  }
}

// ----------------------------------------------------------------------------
// Events
// ----------------------------------------------------------------------------

void
CShelly::sendHeartbeats()
{
  std::lock_guard<std::mutex> lock(m_deviceMutex);
  for (const auto &d : m_devices) {
    const ShellyDevice &dev = d.second;
    if (dev.online) {
      queueEvent(VSCP_CLASS1_INFORMATION,
                 VSCP_TYPE_INFORMATION_NODE_HEARTBEAT,
                 dev.guid,
                 { 0, dev.zone, dev.subzone });
    }
  }
}

void
CShelly::emitNewNode(const ShellyDevice &dev)
{
  queueEvent(VSCP_CLASS1_PROTOCOL, VSCP_TYPE_PROTOCOL_NEW_NODE_ONLINE, dev.guid, { dev.index });
}

void
CShelly::emitOnOff(const ShellyDevice &dev, int channel, bool on)
{
  queueEvent(VSCP_CLASS1_INFORMATION,
             on ? VSCP_TYPE_INFORMATION_ON : VSCP_TYPE_INFORMATION_OFF,
             dev.guid,
             { static_cast<uint8_t>(channel), dev.zone, dev.subzone });
}

void
CShelly::emitMeasurement(const ShellyDevice &dev, const shelly::Reading &reading)
{
  uint16_t type = 0;
  uint8_t unit = 0;

  switch (reading.quantity) {
    case shelly::Quantity::Power:
      type = VSCP_TYPE_MEASUREMENT_POWER; // unit 0 = W
      break;
    case shelly::Quantity::Current:
      type = VSCP_TYPE_MEASUREMENT_ELECTRIC_CURRENT; // unit 0 = A
      break;
    case shelly::Quantity::Voltage:
      type = VSCP_TYPE_MEASUREMENT_ELECTRICAL_POTENTIAL; // unit 0 = V
      break;
    case shelly::Quantity::Energy:
      type = VSCP_TYPE_MEASUREMENT_ENERGY;
      unit = 2; // Wh
      break;
    case shelly::Quantity::PowerFactor:
      type = VSCP_TYPE_MEASUREMENT_POWER_FACTOR; // unit 0 = cos(phi)
      break;
  }

  // Data coding: single precision float (0b101), unit in bits 4-3,
  // sensor index (the meter channel) in bits 2-0
  std::vector<uint8_t> data;
  data.push_back(static_cast<uint8_t>(0xA0 | ((unit & 0x03) << 3) | (reading.index & 0x07)));
  appendFloat(data, reading.value);

  queueEvent(VSCP_CLASS1_MEASUREMENT, type, dev.guid, data);
}

void
CShelly::queueEvent(uint16_t vscpClass,
                    uint16_t vscpType,
                    const uint8_t *guid,
                    const std::vector<uint8_t> &data,
                    uint8_t priority)
{
  auto *pEvent = new vscpEvent;
  memset(pEvent, 0, sizeof(vscpEvent));

  pEvent->head = priority;
  pEvent->vscp_class = vscpClass;
  pEvent->vscp_type = vscpType;
  memcpy(pEvent->GUID, guid, 16);

  pEvent->sizeData = static_cast<uint16_t>(data.size());
  if (!data.empty()) {
    pEvent->pdata = new uint8_t[data.size()];
    memcpy(pEvent->pdata, data.data(), data.size());
  }

  {
    std::lock_guard<std::mutex> lock(m_queueMutex);
    if (m_queue.size() >= MAX_QUEUE_SIZE) {
      if (m_log) {
        m_log->warn("Receive queue full - dropping the oldest event");
      }
      deleteEvent(m_queue.front());
      m_queue.pop_front();
    }
    m_queue.push_back(pEvent);
  }

  m_queueCond.notify_one();
}

// ----------------------------------------------------------------------------
// Daemon interface
// ----------------------------------------------------------------------------

int
CShelly::readEvent(vscpEvent *pEvent, unsigned long timeoutMs)
{
  if (nullptr == pEvent) {
    return CANAL_ERROR_PARAMETER;
  }

  std::unique_lock<std::mutex> lock(m_queueMutex);
  if (!m_queueCond.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this]() {
        return !m_queue.empty();
      })) {
    return CANAL_ERROR_TIMEOUT;
  }

  vscpEvent *pQueued = m_queue.front();
  m_queue.pop_front();
  lock.unlock();

  // Hand over the event (the caller takes ownership of pdata)
  *pEvent = *pQueued;
  delete pQueued;

  return CANAL_ERROR_SUCCESS;
}

int
CShelly::writeEvent(const vscpEvent *pEvent)
{
  if (nullptr == pEvent) {
    return CANAL_ERROR_PARAMETER;
  }

  uint16_t vscpClass = pEvent->vscp_class;
  const uint8_t *pdata = pEvent->pdata;
  uint16_t size = pEvent->sizeData;
  const uint8_t *destGuid = nullptr;

  if ((size > 0) && (nullptr == pdata)) {
    return CANAL_ERROR_PARAMETER;
  }

  // CLASS2 Level I events (512-1023) carry the destination GUID in the
  // first 16 data bytes
  if ((vscpClass >= 512) && (vscpClass < 1024)) {
    if (size < 16) {
      return CANAL_ERROR_PARAMETER;
    }
    destGuid = pdata;
    vscpClass = static_cast<uint16_t>(vscpClass - 512);
    pdata += 16;
    size = static_cast<uint16_t>(size - 16);
  }

  if (VSCP_CLASS1_PROTOCOL == vscpClass) {
    return handleProtocolEvent(pEvent->vscp_type, pdata, size);
  }

  if (VSCP_CLASS1_CONTROL == vscpClass) {
    return handleControl(pEvent->vscp_type, pdata, size, destGuid);
  }

  // Not an event this driver acts on
  return CANAL_ERROR_SUCCESS;
}

int
CShelly::handleControl(uint16_t vscpType,
                       const uint8_t *pdata,
                       uint16_t size,
                       const uint8_t *destGuid)
{
  shelly::Action action;
  switch (vscpType) {
    case VSCP_TYPE_CONTROL_TURNON:
      action = shelly::Action::On;
      break;
    case VSCP_TYPE_CONTROL_TURNOFF:
      action = shelly::Action::Off;
      break;
    case VSCP_TYPE_CONTROL_TOGGLE_STATE:
      action = shelly::Action::Toggle;
      break;
    default:
      return CANAL_ERROR_SUCCESS; // not handled by this driver
  }

  // data[0] = output channel (255 = all), data[1] = zone, data[2] = subzone
  if (size < 3) {
    m_log->debug("Control event type {} with {} data byte(s) ignored (3 needed)",
                 vscpType,
                 size);
    return CANAL_ERROR_PARAMETER;
  }

  const uint8_t channel = pdata[0];
  const uint8_t zone = pdata[1];
  const uint8_t subzone = pdata[2];

  bool guidAddressed = false;
  if (nullptr != destGuid) {
    for (int i = 0; i < 16; i++) {
      if (destGuid[i]) {
        guidAddressed = true;
      }
    }
  }

  std::vector<Command> cmds;
  {
    std::lock_guard<std::mutex> lock(m_deviceMutex);
    for (const auto &d : m_devices) {
      const ShellyDevice &dev = d.second;
      if (guidAddressed) {
        if (0 != memcmp(dev.guid, destGuid, 16)) {
          continue;
        }
      }
      else {
        if ((0xff != zone) && (zone != dev.zone)) {
          continue;
        }
        if ((0xff != subzone) && (subzone != dev.subzone)) {
          continue;
        }
      }
      if ((0xff != channel) && (channel >= dev.outputs.size())) {
        continue;
      }
      cmds.push_back({ dev.mac, (0xff == channel) ? -1 : channel, action });
    }
  }

  if (cmds.empty()) {
    m_log->debug("Control event type {} (channel={} zone={} subzone={}) matched "
                 "no device",
                 vscpType,
                 channel,
                 zone,
                 subzone);
  }
  for (const auto &c : cmds) {
    queueCommand(c);
  }

  return CANAL_ERROR_SUCCESS;
}
