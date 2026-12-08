#!/usr/bin/env python3
#
# shelly-sim.py
#
# A small simulator of the Shelly local HTTP API, for testing the
# vscpl2drv-shelly driver without real devices. One process simulates one
# device.
#
#   shelly-sim.py --port 8081 --profile plug2
#   shelly-sim.py --port 8082 --profile relay25 --password secret
#
# Profiles:
#   relay25    Gen1 Shelly 2.5: two relays with power meters (total in Wh*60)
#   em3        Gen1 Shelly 3EM: one relay, three energy meters
#   rgbw2      Gen1 Shelly RGBW2 in white mode: four light channels
#   plug2      Gen2 Plus Plug S: switch:0 with power metering
#   pro3em     Gen2 Pro 3EM: em:0 and emdata:0
#   pm1        Gen3 PM Mini: pm1:0 (no output)
#   dimmer4    Gen4 Dimmer: light:0 with power metering
#
# With --password, Gen1 profiles require HTTP Basic authentication (user
# "admin", or --username) and Gen2+ profiles HTTP Digest authentication with
# SHA-256 (user "admin"), as the real devices. GET /shelly never needs it.
#
# Power readings wander a little on every status request and the energy
# counters grow, so the driver sees changes.
#
# This file is part of the VSCP (https://www.vscp.org)
#
# The MIT License (MIT)
#
# Copyright (C) 2000-2026 Ake Hedman and contributors,
# the VSCP project <info@vscp.org>

import argparse
import base64
import hashlib
import json
import os
import random
import socketserver
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

GEN = {"relay25": 1, "em3": 1, "rgbw2": 1, "plug2": 2, "pro3em": 2, "pm1": 3, "dimmer4": 4}


class Device:
    def __init__(self, profile, mac):
        self.profile = profile
        self.gen = GEN[profile]
        self.mac = mac
        self.lock = threading.Lock()
        self.on = {"relay25": [True, False], "em3": [True], "rgbw2": [False] * 4,
                   "plug2": [True], "pro3em": [], "pm1": [], "dimmer4": [False]}[profile]
        self.energy = 1000.0  # Wh
        self.requests = []  # paths seen, for tests

    def power(self, ch):
        return round(50.0 + 10 * ch + random.uniform(-3, 3), 1) if self.on_or_meter(ch) else 0.0

    def on_or_meter(self, ch):
        return ch >= len(self.on) or self.on[ch]

    def info(self):
        if self.gen == 1:
            model = {"relay25": "SHSW-25", "em3": "SHEM-3", "rgbw2": "SHRGBW2"}[self.profile]
            return {"type": model, "mac": self.mac, "auth": bool(ARGS.password),
                    "fw": "20230913-112003/v1.14.0-gcb84623", "num_outputs": len(self.on)}
        model, app = {"plug2": ("SNPL-00112EU", "PlusPlugS"), "pro3em": ("SPEM-003CEBEU", "Pro3EM"),
                      "pm1": ("S3PM-001PCEU16", "MiniPMG3"), "dimmer4": ("S4DM-0A101WWL", "DimmerG4")}[self.profile]
        return {"name": None, "id": "shelly%s-%s" % (app.lower(), self.mac.lower()), "mac": self.mac,
                "model": model, "gen": self.gen, "fw_id": "20261026-143006/1.7.6-g01e9e18",
                "ver": "1.7.6", "app": app, "auth_en": bool(ARGS.password), "auth_domain": None}

    def status_gen1(self):
        self.energy += 0.5
        p = self.profile
        if p == "relay25":
            return {"relays": [{"ison": v, "source": "http"} for v in self.on],
                    "meters": [{"power": self.power(i), "is_valid": True,
                                "total": int(self.energy * 60) + i} for i in range(2)],
                    "voltage": 231.4}
        if p == "em3":
            em = [{"power": self.power(i), "current": round(self.power(i) / 230, 3), "voltage": 230.0 + i,
                   "pf": 0.95, "total": round(self.energy + i, 1), "is_valid": True} for i in range(3)]
            return {"relays": [{"ison": self.on[0]}], "emeters": em,
                    "total_power": round(sum(e["power"] for e in em), 2)}
        if p == "rgbw2":
            return {"mode": "white", "lights": [{"ison": v, "brightness": 50} for v in self.on],
                    "meters": [{"power": self.power(i) if self.on[i] else 0.0, "is_valid": True}
                               for i in range(4)]}

    def status_gen2(self):
        self.energy += 0.5
        p = self.profile
        st = {"sys": {"mac": self.mac}, "wifi": {"sta_ip": "127.0.0.1"}}
        if p in ("plug2", "dimmer4"):
            kind = "switch" if p == "plug2" else "light"
            c = {"id": 0, "output": self.on[0], "apower": self.power(0), "voltage": 232.1,
                 "current": round(self.power(0) / 232.1, 3), "aenergy": {"total": round(self.energy, 3)}}
            if kind == "light":
                c["brightness"] = 40
            st["%s:0" % kind] = c
        elif p == "pro3em":
            em = {"id": 0}
            for i, ph in enumerate("abc"):
                em[ph + "_current"] = round(self.power(i) / 230, 3)
                em[ph + "_voltage"] = 230.0 + i
                em[ph + "_act_power"] = self.power(i)
                em[ph + "_pf"] = 0.9
            em["total_current"] = round(sum(em[ph + "_current"] for ph in "abc"), 3)
            em["total_act_power"] = round(sum(em[ph + "_act_power"] for ph in "abc"), 1)
            st["em:0"] = em
            st["emdata:0"] = {"id": 0, "a_total_act_energy": self.energy, "b_total_act_energy": self.energy + 1,
                              "c_total_act_energy": self.energy + 2, "total_act": self.energy * 3 + 3}
        elif p == "pm1":
            st["pm1:0"] = {"id": 0, "voltage": 229.5, "current": 0.25, "apower": self.power(0),
                           "pf": 0.8, "aenergy": {"total": round(self.energy, 3)}}
        return st


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        if ARGS.verbose:
            super().log_message(fmt, *args)

    def reply(self, code, obj, headers=None):
        body = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def authorised(self):
        if not ARGS.password:
            return True
        hdr = self.headers.get("Authorization", "")
        if DEV.gen == 1:
            if hdr.startswith("Basic "):
                user, _, pw = base64.b64decode(hdr[6:]).decode().partition(":")
                if user == ARGS.username and pw == ARGS.password:
                    return True
            self.reply(401, {}, {"WWW-Authenticate": 'Basic realm="%s"' % DEV.mac})
            return False
        realm = DEV.info()["id"]
        if hdr.startswith("Digest "):
            p = {}
            for part in hdr[7:].split(","):
                k, _, v = part.strip().partition("=")
                p[k] = v.strip('"')
            h = lambda s: hashlib.sha256(s.encode()).hexdigest()
            ha1 = h("admin:%s:%s" % (realm, ARGS.password))
            ha2 = h("GET:%s" % p.get("uri", ""))
            want = h("%s:%s:%s:%s:%s:%s" % (ha1, p.get("nonce"), p.get("nc"), p.get("cnonce"),
                                            p.get("qop"), ha2))
            if p.get("username") == "admin" and p.get("response") == want and p.get("nonce") in NONCES:
                return True
        nonce = os.urandom(8).hex()
        NONCES.add(nonce)
        self.reply(401, {}, {"WWW-Authenticate":
                             'Digest qop="auth", realm="%s", nonce="%s", algorithm=SHA-256' % (realm, nonce)})
        return False

    def do_GET(self):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        path = u.path
        with DEV.lock:
            DEV.requests.append(self.path)
        if path == "/shelly":
            return self.reply(200, DEV.info())
        if path == "/sim/requests":  # test helper, not a Shelly endpoint
            return self.reply(200, {"requests": DEV.requests, "on": DEV.on})
        if not self.authorised():
            return
        with DEV.lock:
            if DEV.gen == 1:
                if path == "/status":
                    return self.reply(200, DEV.status_gen1())
                parts = path.strip("/").split("/")
                if len(parts) == 2 and parts[0] in ("relay", "light", "white", "color"):
                    ch = int(parts[1])
                    if ch >= len(DEV.on):
                        return self.reply(404, {})
                    turn = q.get("turn")
                    if turn == "on":
                        DEV.on[ch] = True
                    elif turn == "off":
                        DEV.on[ch] = False
                    elif turn == "toggle":
                        DEV.on[ch] = not DEV.on[ch]
                    return self.reply(200, {"ison": DEV.on[ch]})
                return self.reply(404, {})
            if path == "/rpc/Shelly.GetStatus":
                return self.reply(200, DEV.status_gen2())
            if path.startswith("/rpc/") and (path.endswith(".Set") or path.endswith(".Toggle")):
                ch = int(q.get("id", "0"))
                if ch >= len(DEV.on):
                    return self.reply(404, {"code": -105, "message": "Argument 'id', value %d not found!" % ch})
                was = DEV.on[ch]
                DEV.on[ch] = (q.get("on") == "true") if path.endswith(".Set") else not was
                return self.reply(200, {"was_on": was})
            return self.reply(404, {"code": 404, "message": "No handler for %s" % path})


class Server(ThreadingHTTPServer):
    def server_bind(self):
        # HTTPServer.server_bind() looks up the host name of the address
        # (socket.getfqdn), which can take many seconds on macOS. The name is
        # not used.
        socketserver.TCPServer.server_bind(self)
        self.server_name = ARGS.bind
        self.server_port = self.server_address[1]


def main():
    global ARGS, DEV, NONCES
    ap = argparse.ArgumentParser(description="Shelly local API simulator")
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--bind", default="127.0.0.1")
    ap.add_argument("--profile", choices=sorted(GEN), default="plug2")
    ap.add_argument("--mac", default=None, help="12 hex digits (default: random)")
    ap.add_argument("--username", default="admin")
    ap.add_argument("--password", default="")
    ap.add_argument("--verbose", action="store_true")
    ARGS = ap.parse_args()
    NONCES = set()
    DEV = Device(ARGS.profile, (ARGS.mac or "AABBCC" + os.urandom(3).hex()).upper())
    srv = Server((ARGS.bind, ARGS.port), Handler)
    print("Simulating %s (Gen%d, MAC %s) on %s:%d" % (ARGS.profile, DEV.gen, DEV.mac, ARGS.bind,
                                                     srv.server_address[1]), flush=True)
    srv.serve_forever()


if __name__ == "__main__":
    main()
