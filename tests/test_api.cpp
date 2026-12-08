// test_api.cpp
//
// Unit tests for the Shelly API layer (shelly-api.cpp) and the CIDR helper.
// The fixtures in tests/fixtures are responses from real devices (Gen1 Plug
// S, Gen2 Plus Plug S) with MAC addresses and names replaced.
//
//   test_api <fixtures directory>
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors,
// the VSCP project <info@vscp.org>

#include "http.h"
#include "shelly-api.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <string>

using json = nlohmann::json;
using namespace shelly;

static int g_failed = 0;
static int g_checks = 0;

#define CHECK(cond)                                                                    \
  do {                                                                                 \
    g_checks++;                                                                        \
    if (!(cond)) {                                                                     \
      g_failed++;                                                                      \
      fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);         \
    }                                                                                  \
  } while (0)

static std::string g_dir;

static json
load(const char *name)
{
  std::ifstream in(g_dir + "/" + name);
  if (!in.is_open()) {
    fprintf(stderr, "Cannot open fixture %s\n", name);
    g_failed++;
    return json();
  }
  return json::parse(in);
}

static bool
reading(const Status &st, Quantity q, int index, double &value)
{
  for (const auto &r : st.readings) {
    if ((r.quantity == q) && (r.index == index)) {
      value = r.value;
      return true;
    }
  }
  return false;
}

static bool
near(double a, double b)
{
  return std::fabs(a - b) < 1e-6;
}

static void
testDeviceInfo()
{
  DeviceInfo info;
  std::string err;

  CHECK(parseDeviceInfo(load("gen1-plug-s-shelly.json"), info, err));
  CHECK(1 == info.gen);
  CHECK("SHPLG-S" == info.model);
  CHECK("0A1B2C3D4E5F" == info.mac);
  CHECK(!info.auth);

  CHECK(parseDeviceInfo(load("gen2-plus-plug-s-shelly.json"), info, err));
  CHECK(2 == info.gen);
  CHECK("SNPL-00112EU" == info.model);
  CHECK("PlusPlugS" == info.app);
  CHECK("A1B2C3D4E5F6" == info.mac);
  CHECK("plug" == info.name);
  CHECK("1.7.6" == info.firmware);

  // Gen3 and Gen4 use the Gen2 API
  CHECK(parseDeviceInfo(json::parse(R"({"id":"x","mac":"112233445566","model":"S4DM","gen":4,"ver":"1.0"})"),
                        info, err));
  CHECK(4 == info.gen);

  // Not a Shelly
  CHECK(!parseDeviceInfo(json::parse(R"({"hello":"world"})"), info, err));
  CHECK(!parseDeviceInfo(json::parse(R"({"type":"X","mac":"nope"})"), info, err));
  CHECK(!parseDeviceInfo(json::parse("[1,2]"), info, err));
}

static void
testGen1Status()
{
  Status st;
  std::string err;
  double v;

  CHECK(parseStatus(1, load("gen1-plug-s-status.json"), st, err));
  CHECK(1 == st.outputs.size());
  CHECK(("relay" == st.outputs[0].kind) && (0 == st.outputs[0].id) && st.outputs[0].on);
  CHECK(reading(st, Quantity::Power, 0, v) && near(v, 2.13));
  // total is in watt-minutes
  CHECK(reading(st, Quantity::Energy, 0, v) && near(v, 242.0 / 60.0));
  CHECK(!reading(st, Quantity::Voltage, 0, v));

  // 3EM
  CHECK(parseStatus(1, json::parse(R"({
      "relays":[{"ison":false}],
      "emeters":[{"power":10,"current":0.1,"voltage":230,"pf":0.9,"total":100,"is_valid":true},
                 {"power":20,"current":0.2,"voltage":231,"pf":0.8,"total":200,"is_valid":true},
                 {"power":30,"current":0.3,"voltage":232,"pf":0.7,"total":300,"is_valid":false}],
      "total_power":60})"), st, err));
  CHECK((1 == st.outputs.size()) && !st.outputs[0].on);
  CHECK(reading(st, Quantity::Current, 1, v) && near(v, 0.2));
  CHECK(reading(st, Quantity::Energy, 1, v) && near(v, 200)); // Wh, not watt-minutes
  CHECK(!reading(st, Quantity::Power, 2, v));                  // is_valid false
  CHECK(reading(st, Quantity::Power, 3, v) && near(v, 60));    // total

  // RGBW2 in white mode
  CHECK(parseStatus(1, json::parse(R"({"mode":"white","lights":[{"ison":true},{"ison":false}]})"), st, err));
  CHECK((2 == st.outputs.size()) && ("white" == st.outputs[1].kind));
}

static void
testGen2Status()
{
  Status st;
  std::string err;
  double v;

  CHECK(parseStatus(2, load("gen2-plus-plug-s-status.json"), st, err));
  CHECK(1 == st.outputs.size());
  CHECK(("switch" == st.outputs[0].kind) && st.outputs[0].on);
  CHECK(reading(st, Quantity::Power, 0, v) && near(v, 5.1));
  CHECK(reading(st, Quantity::Voltage, 0, v) && near(v, 232.7));
  CHECK(reading(st, Quantity::Current, 0, v) && near(v, 0.043));
  CHECK(reading(st, Quantity::Energy, 0, v) && near(v, 105129.833));

  // Pro 3EM
  CHECK(parseStatus(2, json::parse(R"({
      "em:0":{"a_act_power":1,"b_act_power":2,"c_act_power":3,"a_voltage":230,
              "a_current":0.1,"total_act_power":6,"total_current":0.6},
      "emdata:0":{"a_total_act_energy":10,"b_total_act_energy":20,"c_total_act_energy":30,"total_act":60}})"),
                    st, err));
  CHECK(st.outputs.empty());
  CHECK(reading(st, Quantity::Power, 2, v) && near(v, 3));
  CHECK(reading(st, Quantity::Power, 3, v) && near(v, 6));
  CHECK(reading(st, Quantity::Energy, 1, v) && near(v, 20));
  CHECK(reading(st, Quantity::Energy, 3, v) && near(v, 60));

  // PM1 (key written in upper case in some documentation), EM1, lights,
  // the JSON-RPC envelope, and an RPC error
  CHECK(parseStatus(3, json::parse(R"({"id":1,"result":{
      "PM1:0":{"apower":7,"aenergy":{"total":70}},
      "em1:1":{"act_power":8},"em1data:1":{"total_act_energy":80},
      "light:0":{"output":true,"brightness":40},"rgbw:1":{"output":false},
      "input:0":{"state":true},"sys":{}}})"),
                    st, err));
  CHECK(reading(st, Quantity::Power, 0, v) && near(v, 7));
  CHECK(reading(st, Quantity::Energy, 1, v) && near(v, 80));
  CHECK(2 == st.outputs.size());
  CHECK(!parseStatus(2, json::parse(R"({"id":1,"error":{"code":401,"message":"x"}})"), st, err));
}

static void
testControl()
{
  CHECK("/relay/1?turn=on" == controlPath(1, { "relay", 1, false }, Action::On));
  CHECK("/light/0?turn=toggle" == controlPath(1, { "light", 0, false }, Action::Toggle));
  CHECK("/white/3?turn=off" == controlPath(1, { "white", 3, false }, Action::Off));
  CHECK("/color/0?turn=on" == controlPath(1, { "color", 0, false }, Action::On));
  CHECK("/rpc/Switch.Set?id=0&on=true" == controlPath(2, { "switch", 0, false }, Action::On));
  CHECK("/rpc/Switch.Set?id=2&on=false" == controlPath(3, { "switch", 2, false }, Action::Off));
  CHECK("/rpc/Light.Toggle?id=0" == controlPath(4, { "light", 0, false }, Action::Toggle));
  CHECK("/rpc/RGBW.Set?id=1&on=true" == controlPath(2, { "rgbw", 1, false }, Action::On));
  CHECK(controlPath(2, { "cover", 0, false }, Action::On).empty());
  CHECK(controlPath(1, { "switch", 0, false }, Action::On).empty());
}

static void
testHelpers()
{
  CHECK("A8032AB12345" == normaliseMac("a8:03:2a:b1:23:45"));
  CHECK("A8032AB12345" == normaliseMac("A8032AB12345"));
  CHECK(normaliseMac("A8032AB1234").empty());
  CHECK(normaliseMac("G8032AB12345").empty());

  std::vector<std::string> hosts;
  std::string err;
  CHECK(http::expandCidr("192.168.1.0/30", hosts, err));
  CHECK((2 == hosts.size()) && ("192.168.1.1" == hosts[0]) && ("192.168.1.2" == hosts[1]));
  hosts.clear();
  CHECK(http::expandCidr("10.0.0.7", hosts, err) && (1 == hosts.size()) && ("10.0.0.7" == hosts[0]));
  hosts.clear();
  CHECK(http::expandCidr("192.168.1.56/29", hosts, err) && (6 == hosts.size()) &&
        ("192.168.1.57" == hosts[0]) && ("192.168.1.62" == hosts[5]));
  hosts.clear();
  CHECK(http::expandCidr("10.0.0.0/31", hosts, err) && (2 == hosts.size()));
  CHECK(!http::expandCidr("10.0.0.0/16", hosts, err)); // over the limit
  CHECK(!http::expandCidr("10.0.0/24", hosts, err));
  CHECK(!http::expandCidr("10.0.0.256", hosts, err));
  CHECK(!http::expandCidr("10.0.0.0/33", hosts, err));
}

int
main(int argc, char **argv)
{
  g_dir = (argc > 1) ? argv[1] : "fixtures";

  testDeviceInfo();
  testGen1Status();
  testGen2Status();
  testControl();
  testHelpers();

  printf("%d checks, %d failed\n", g_checks, g_failed);
  return g_failed ? 1 : 0;
}
