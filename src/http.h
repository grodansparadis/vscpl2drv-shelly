// http.h
//
// Parallel HTTP GET requests with libcurl (curl multi). Used for scanning
// networks, polling the devices and sending commands.
//
// This file is part of the VSCP (https://www.vscp.org)
//
// The MIT License (MIT)
//
// Copyright (C) 2000-2026 Ake Hedman and contributors,
// the VSCP project <info@vscp.org>

#ifndef VSCPL2DRV_SHELLY_HTTP_H
#define VSCPL2DRV_SHELLY_HTTP_H

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace http {

enum class Auth {
  None,    // no credentials
  Basic,   // Gen1
  Digest   // Gen2+ (SHA-256, RFC 7616)
};

struct Request {
  std::string url;
  Auth auth = Auth::None;
  std::string username;
  std::string password;
};

struct Result {
  bool ok = false;        // transfer done and HTTP status 2xx
  long status = 0;        // HTTP status code (0 if no response)
  std::string body;
  std::string error;      // why it failed
};

// Call once before the first request (thread safe, may be called again)
void globalInit();

// Run all requests, at most maxParallel at the same time, each with the
// given total timeout. Results are in the order of the requests. If run is
// given, the requests are stopped (with error "cancelled") as soon as it
// becomes false.
std::vector<Result> getMany(const std::vector<Request> &requests,
                            long timeoutMs,
                            int maxParallel,
                            const std::atomic<bool> *run = nullptr);

// Parse "a.b.c.d/n" into the host addresses of the network (network and
// broadcast addresses left out for prefixes up to /30). Networks larger
// than maxHosts addresses are refused. A plain address is one host.
bool expandCidr(const std::string &cidr,
                std::vector<std::string> &hosts,
                std::string &err,
                size_t maxHosts = 4096);

} // namespace http

#endif // VSCPL2DRV_SHELLY_HTTP_H
