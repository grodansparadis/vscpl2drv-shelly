// shelly-api.cpp
//
// The Shelly local HTTP API for all device generations. See shelly-api.h.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors,
// the VSCP project <info@vscp.org>

#include "shelly-api.h"

#include <cctype>
#include <cstdlib>

using json = nlohmann::json;

namespace shelly {

// ----------------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------------

static bool
getNumber(const json &obj, const char *key, double &value)
{
  if (obj.is_object() && obj.contains(key) && obj[key].is_number()) {
    value = obj[key].get<double>();
    return true;
  }
  return false;
}

static void
addReading(Status &status, Quantity q, int index, const json &obj, const char *key,
           double scale = 1.0)
{
  double v;
  if (getNumber(obj, key, v)) {
    status.readings.push_back({ q, index, v * scale });
  }
}

static std::string
toLower(std::string s)
{
  for (auto &c : s) {
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

std::string
normaliseMac(const std::string &mac)
{
  std::string out;
  for (char c : mac) {
    if ((':' == c) || ('-' == c) || ('.' == c)) {
      continue;
    }
    if (!isxdigit(static_cast<unsigned char>(c))) {
      return "";
    }
    out += static_cast<char>(toupper(static_cast<unsigned char>(c)));
  }
  return (12 == out.size()) ? out : "";
}

const char *
quantityName(Quantity q)
{
  switch (q) {
    case Quantity::Power:
      return "power";
    case Quantity::Current:
      return "current";
    case Quantity::Voltage:
      return "voltage";
    case Quantity::Energy:
      return "energy";
    case Quantity::PowerFactor:
      return "power-factor";
  }
  return "?";
}

// ----------------------------------------------------------------------------
// Device info (GET /shelly)
// ----------------------------------------------------------------------------

bool
parseDeviceInfo(const json &j, DeviceInfo &info, std::string &err)
{
  info = DeviceInfo();

  if (!j.is_object()) {
    err = "response is not a JSON object";
    return false;
  }

  info.mac = normaliseMac(j.value("mac", ""));
  if (info.mac.empty()) {
    err = "no valid 'mac' field";
    return false;
  }

  if (j.contains("gen") && j["gen"].is_number_integer()) {
    // Gen2 and later
    info.gen = j["gen"].get<int>();
    if (info.gen < 2) {
      err = "unexpected 'gen' value " + std::to_string(info.gen);
      return false;
    }
    info.model = j.value("model", "");
    info.app = j.value("app", "");
    info.id = j.value("id", "");
    info.firmware = j.value("ver", "");
    info.auth = j.value("auth_en", false);
    if (j.contains("name") && j["name"].is_string()) {
      info.name = j["name"].get<std::string>();
    }
    return true;
  }

  if (j.contains("type") && j["type"].is_string()) {
    // Gen1
    info.gen = 1;
    info.model = j["type"].get<std::string>();
    info.firmware = j.value("fw", "");
    info.auth = j.value("auth", false);
    if (j.contains("name") && j["name"].is_string()) {
      info.name = j["name"].get<std::string>();
    }
    return true;
  }

  err = "neither 'gen' nor 'type' field - not a Shelly device";
  return false;
}

std::string
statusPath(int gen)
{
  return (1 == gen) ? "/status" : "/rpc/Shelly.GetStatus";
}

// ----------------------------------------------------------------------------
// Gen1 status (GET /status)
// ----------------------------------------------------------------------------

static bool
isValid(const json &obj)
{
  // Meters report "is_valid": false when the value cannot be trusted
  return !(obj.contains("is_valid") && obj["is_valid"].is_boolean() &&
           !obj["is_valid"].get<bool>());
}

static void
parseGen1(const json &j, Status &status)
{
  // Relays (Shelly 1, 1PM, 2.5, Plug, ...)
  if (j.contains("relays") && j["relays"].is_array()) {
    int id = 0;
    for (const auto &r : j["relays"]) {
      if (r.is_object() && r.contains("ison") && r["ison"].is_boolean()) {
        status.outputs.push_back({ "relay", id, r["ison"].get<bool>() });
      }
      id++;
    }
  }

  // Lights (Dimmer, Bulb, Vintage, RGBW2). The RGBW2 is switched through
  // /color/0 in color mode and /white/<id> in white mode.
  if (j.contains("lights") && j["lights"].is_array()) {
    std::string kind = "light";
    const std::string mode = j.value("mode", "");
    if ("color" == mode) {
      kind = "color";
    }
    else if ("white" == mode) {
      kind = "white";
    }
    int id = 0;
    for (const auto &l : j["lights"]) {
      if (l.is_object() && l.contains("ison") && l["ison"].is_boolean()) {
        status.outputs.push_back({ kind, id, l["ison"].get<bool>() });
      }
      id++;
    }
  }

  // Power meters. "total" is in watt-minutes.
  if (j.contains("meters") && j["meters"].is_array()) {
    int idx = 0;
    for (const auto &m : j["meters"]) {
      if (m.is_object() && isValid(m)) {
        addReading(status, Quantity::Power, idx, m, "power");
        addReading(status, Quantity::Energy, idx, m, "total", 1.0 / 60.0);
      }
      idx++;
    }
  }

  // Energy meters (EM, 3EM). "total" is in watt-hours.
  bool haveEmeters = false;
  if (j.contains("emeters") && j["emeters"].is_array()) {
    int idx = 0;
    for (const auto &m : j["emeters"]) {
      if (m.is_object() && isValid(m)) {
        haveEmeters = true;
        addReading(status, Quantity::Power, idx, m, "power");
        addReading(status, Quantity::Current, idx, m, "current");
        addReading(status, Quantity::Voltage, idx, m, "voltage");
        addReading(status, Quantity::PowerFactor, idx, m, "pf");
        addReading(status, Quantity::Energy, idx, m, "total");
      }
      idx++;
    }
  }

  // 3EM: total power of the three phases, reported as meter index 3
  if (haveEmeters) {
    addReading(status, Quantity::Power, 3, j, "total_power");
  }

  // Supply voltage at the top level, on devices that report one
  double v;
  if (getNumber(j, "voltage", v)) {
    bool have = false;
    for (const auto &r : status.readings) {
      if ((Quantity::Voltage == r.quantity) && (0 == r.index)) {
        have = true;
      }
    }
    if (!have) {
      status.readings.push_back({ Quantity::Voltage, 0, v });
    }
  }
}

// ----------------------------------------------------------------------------
// Gen2+ status (Shelly.GetStatus)
// ----------------------------------------------------------------------------

static bool
isOutputKind(const std::string &kind)
{
  return ("switch" == kind) || ("light" == kind) || ("rgb" == kind) ||
         ("rgbw" == kind) || ("cct" == kind) || ("rgbcct" == kind);
}

static void
parseGen2(const json &j, Status &status)
{
  for (auto it = j.begin(); it != j.end(); ++it) {
    const std::string key = toLower(it.key());
    const json &c = it.value();
    if (!c.is_object()) {
      continue;
    }

    const size_t colon = key.find(':');
    if (colon == std::string::npos) {
      continue; // sys, wifi, cloud, mqtt, ...
    }
    const std::string kind = key.substr(0, colon);
    char *end = nullptr;
    const long id = strtol(key.c_str() + colon + 1, &end, 10);
    if ((end == key.c_str() + colon + 1) || (id < 0) || (id > 255)) {
      continue;
    }
    const int idx = static_cast<int>(id);

    if (isOutputKind(kind)) {
      if (c.contains("output") && c["output"].is_boolean()) {
        status.outputs.push_back({ kind, idx, c["output"].get<bool>() });
      }
      addReading(status, Quantity::Power, idx, c, "apower");
      addReading(status, Quantity::Voltage, idx, c, "voltage");
      addReading(status, Quantity::Current, idx, c, "current");
      addReading(status, Quantity::PowerFactor, idx, c, "pf");
      if (c.contains("aenergy")) {
        addReading(status, Quantity::Energy, idx, c["aenergy"], "total");
      }
    }
    else if ("pm1" == kind) {
      addReading(status, Quantity::Power, idx, c, "apower");
      addReading(status, Quantity::Voltage, idx, c, "voltage");
      addReading(status, Quantity::Current, idx, c, "current");
      addReading(status, Quantity::PowerFactor, idx, c, "pf");
      if (c.contains("aenergy")) {
        addReading(status, Quantity::Energy, idx, c["aenergy"], "total");
      }
    }
    else if ("em1" == kind) {
      addReading(status, Quantity::Power, idx, c, "act_power");
      addReading(status, Quantity::Voltage, idx, c, "voltage");
      addReading(status, Quantity::Current, idx, c, "current");
      addReading(status, Quantity::PowerFactor, idx, c, "pf");
    }
    else if ("em1data" == kind) {
      addReading(status, Quantity::Energy, idx, c, "total_act_energy");
    }
    else if ("em" == kind) {
      // Three phase meter: phases A, B, C as index 0-2, totals as index 3.
      // A second EM component continues at index 4.
      const int base = idx * 4;
      static const char *phases[] = { "a", "b", "c" };
      for (int p = 0; p < 3; p++) {
        const std::string ph = phases[p];
        addReading(status, Quantity::Power, base + p, c, (ph + "_act_power").c_str());
        addReading(status, Quantity::Voltage, base + p, c, (ph + "_voltage").c_str());
        addReading(status, Quantity::Current, base + p, c, (ph + "_current").c_str());
        addReading(status, Quantity::PowerFactor, base + p, c, (ph + "_pf").c_str());
      }
      addReading(status, Quantity::Power, base + 3, c, "total_act_power");
      addReading(status, Quantity::Current, base + 3, c, "total_current");
    }
    else if ("emdata" == kind) {
      const int base = idx * 4;
      static const char *phases[] = { "a", "b", "c" };
      for (int p = 0; p < 3; p++) {
        addReading(status, Quantity::Energy, base + p, c,
                   (std::string(phases[p]) + "_total_act_energy").c_str());
      }
      addReading(status, Quantity::Energy, base + 3, c, "total_act");
    }
  }
}

bool
parseStatus(int gen, const json &j, Status &status, std::string &err)
{
  status = Status();

  if (!j.is_object()) {
    err = "status is not a JSON object";
    return false;
  }

  // A JSON-RPC error response (for instance from POST /rpc)
  if (j.contains("error") && !j.contains("result") && (gen >= 2)) {
    err = "RPC error: " + j["error"].dump();
    return false;
  }

  if (1 == gen) {
    parseGen1(j, status);
  }
  else {
    // Accept both the bare status object (GET /rpc/Shelly.GetStatus) and a
    // JSON-RPC envelope ({"id":1,"result":{...}})
    parseGen2((j.contains("result") && j["result"].is_object()) ? j["result"] : j,
              status);
  }

  return true;
}

// ----------------------------------------------------------------------------
// Control
// ----------------------------------------------------------------------------

std::string
controlPath(int gen, const Output &output, Action action)
{
  const std::string id = std::to_string(output.id);

  if (1 == gen) {
    std::string base;
    if ("relay" == output.kind) {
      base = "/relay/";
    }
    else if ("light" == output.kind) {
      base = "/light/";
    }
    else if ("color" == output.kind) {
      base = "/color/";
    }
    else if ("white" == output.kind) {
      base = "/white/";
    }
    else {
      return "";
    }
    const char *turn = (Action::On == action)    ? "on"
                       : (Action::Off == action) ? "off"
                                                 : "toggle";
    return base + id + "?turn=" + turn;
  }

  std::string method;
  if ("switch" == output.kind) {
    method = "Switch";
  }
  else if ("light" == output.kind) {
    method = "Light";
  }
  else if ("rgb" == output.kind) {
    method = "RGB";
  }
  else if ("rgbw" == output.kind) {
    method = "RGBW";
  }
  else if ("cct" == output.kind) {
    method = "CCT";
  }
  else if ("rgbcct" == output.kind) {
    method = "RGBCCT";
  }
  else {
    return "";
  }

  if (Action::Toggle == action) {
    return "/rpc/" + method + ".Toggle?id=" + id;
  }
  return "/rpc/" + method + ".Set?id=" + id +
         "&on=" + ((Action::On == action) ? "true" : "false");
}

} // namespace shelly
