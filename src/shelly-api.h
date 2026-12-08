// shelly-api.h
//
// The Shelly local HTTP API for all device generations, reduced to what the
// driver needs: device identity, the state of the outputs, the power meter
// readings and the URLs that switch an output.
//
//   Gen1          REST: GET /shelly, GET /status, GET /relay/<id>?turn=on
//                 HTTP Basic authentication.
//   Gen2, Gen3,   JSON-RPC 2.0 over HTTP: GET /shelly,
//   Gen4 (and     GET /rpc/Shelly.GetStatus, GET /rpc/Switch.Set?id=0&on=true
//   later)        HTTP Digest authentication (SHA-256, user "admin").
//
// The generation is read from GET /shelly: Gen2 and later report a numeric
// "gen" field, Gen1 does not (it reports "type").
//
// Everything here is free of I/O so it can be unit tested.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors,
// the VSCP project <info@vscp.org>

#ifndef VSCPL2DRV_SHELLY_API_H
#define VSCPL2DRV_SHELLY_API_H

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace shelly {

// What GET /shelly tells about a device
struct DeviceInfo {
  int gen = 0;           // 1, 2, 3, 4, ... (0 = unknown / not a Shelly)
  std::string mac;       // 12 upper case hex digits, no separators
  std::string model;     // Gen1 "type" (SHSW-25), Gen2+ "model" (SNSW-102P16EU)
  std::string app;       // Gen2+ "app" (Plus2PM), empty for Gen1
  std::string id;        // Gen2+ "id" (shellyplus2pm-a8032ab12345)
  std::string name;      // device name, if the device reports one
  std::string firmware;  // Gen1 "fw", Gen2+ "ver"
  bool auth = false;     // authentication is enabled on the device
};

// A switchable output: relay, switch or light channel
struct Output {
  // Gen1:  "relay", "light", "color" (RGBW2 in color mode),
  //        "white" (RGBW2 in white mode)
  // Gen2+: "switch", "light", "rgb", "rgbw", "cct", "rgbcct"
  std::string kind;
  int id = 0;            // channel id on the device
  bool on = false;
};

enum class Quantity { Power, Current, Voltage, Energy, PowerFactor };

// One meter value. index is the meter channel: the output/meter id, or for
// three phase energy meters the phase (0 = A, 1 = B, 2 = C, 3 = total).
struct Reading {
  Quantity quantity = Quantity::Power;
  int index = 0;
  double value = 0;      // W, A, V, Wh or power factor (-1 - 1)
};

struct Status {
  std::vector<Output> outputs;
  std::vector<Reading> readings;
};

enum class Action { On, Off, Toggle };

// Parse the response of GET /shelly. Returns false (with err set) if it is
// not a Shelly device.
bool parseDeviceInfo(const nlohmann::json &j, DeviceInfo &info, std::string &err);

// Status request path for a generation
std::string statusPath(int gen);

// Parse a status response (GET /status for Gen1, Shelly.GetStatus for Gen2+)
bool parseStatus(int gen, const nlohmann::json &j, Status &status, std::string &err);

// Path (with query) that switches an output. Empty if the kind is unknown.
std::string controlPath(int gen, const Output &output, Action action);

// Normalise a MAC address ("a8:03:2a:b1:23:45", "A8032AB12345") to 12 upper
// case hex digits. Returns an empty string if it is not a MAC address.
std::string normaliseMac(const std::string &mac);

// Name of a quantity, for logs
const char *quantityName(Quantity q);

} // namespace shelly

#endif // VSCPL2DRV_SHELLY_API_H
