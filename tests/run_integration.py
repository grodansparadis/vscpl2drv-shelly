#!/usr/bin/env python3
#
# run_integration.py
#
# Integration test: runs the driver (through the test app) against simulated
# Shelly devices of all generations and checks the events it sends, that it
# switches outputs, answers register reads/writes and Who is there?, finds a
# device by scanning, and notices a device going offline and coming back.
#
#   run_integration.py <testapp> <shelly-sim.py>
#
# This file is part of the VSCP (https://www.vscp.org)
#
# The MIT License (MIT)
#
# Copyright (C) 2000-2026 Ake Hedman and contributors,
# the VSCP project <info@vscp.org>

import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request

TESTAPP, SIM = sys.argv[1], sys.argv[2]

# Print each result at once: if ctest stops the test on its timeout, what
# was printed so far is still in the test output
sys.stdout.reconfigure(line_buffering=True)
PY = sys.executable

# name: (profile, mac, password, configured)
DEVICES = {
    "relay25": ("relay25", "A1B2C3000001", "pw1", True),
    "plug2":   ("plug2",   "A1B2C3000002", "pw2", True),
    "pro3em":  ("pro3em",  "A1B2C3000003", "",    True),
    "em3":     ("em3",     "A1B2C3000004", "",    True),
    "pm1":     ("pm1",     "A1B2C3000005", "",    True),
    "dimmer4": ("dimmer4", "A1B2C3000006", "",    False),  # found by the scan
    "badpw":   ("plug2",   "A1B2C3000007", "right", True),
}


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def guid_tail(mac):
    # testapp prints GUID bytes 8-15: ..:<mac>:00:00
    return "..:" + ":".join(mac[i:i + 2] for i in range(0, 12, 2)) + ":00:00"


def start_sim(name, port):
    profile, mac, pw, _ = DEVICES[name]
    args = [PY, SIM, "--port", str(port), "--profile", profile, "--mac", mac]
    if pw:
        args += ["--password", pw]
    p = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    p.stdout.readline()  # "Simulating ..." when listening
    return p


def sim_state(port):
    with urllib.request.urlopen("http://127.0.0.1:%d/sim/requests" % port, timeout=3) as r:
        return json.load(r)


ports = {n: free_port() for n in DEVICES}
started = time.time()
sims = {n: start_sim(n, ports[n]) for n in DEVICES}
print("%d simulators started in %.1f s" % (len(sims), time.time() - started))

cfg = {
    "scan": ["127.0.0.1/32"],
    "scan-port": ports["dimmer4"],
    "scan-interval": 2,
    "poll-interval": 1,
    "retry-interval": 1,
    "offline-after": 2,
    "heartbeat-interval": 2,
    "measurement-interval": 0,
    "request-timeout": 1000,
    "zone": 2,
    "mdf-url": "example.org/shelly.xml",
    # The driver log goes to a file: on the console it would be mixed into the
    # event lines the test app prints
    "logging": {"console-enable": False, "file-enable": True, "file-path": "",
                "file-level": os.environ.get("SHELLY_TEST_LOG", "info")},
    "devices": [],
}
for n, (profile, mac, pw, configured) in DEVICES.items():
    if not configured:
        continue
    d = {"host": "127.0.0.1:%d" % ports[n], "name": n}
    if n == "relay25":
        d.update(index=20, subzone=1, password=pw)
    elif n == "plug2":
        d.update(subzone=7, password=pw)
    elif n == "badpw":
        d.update(password="wrong")
    cfg["devices"].append(d)

logdir = tempfile.mkdtemp()
LOGFILE = os.path.join(logdir, "driver.log")
cfg["logging"]["file-path"] = LOGFILE

tmp = tempfile.NamedTemporaryFile("w", suffix=".json", delete=False)
json.dump(cfg, tmp)
tmp.close()

app = subprocess.Popen([TESTAPP, tmp.name], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                       stderr=subprocess.STDOUT, text=True, bufsize=1)
lines = []
lock = threading.Lock()


def reader():
    for line in app.stdout:
        with lock:
            lines.append(line.rstrip("\n"))


threading.Thread(target=reader, daemon=True).start()


def send(cmd):
    app.stdin.write(cmd + "\n")
    app.stdin.flush()


def log_lines():
    try:
        with open(LOGFILE) as f:
            return f.read().splitlines()
    except OSError:
        return []


def wait_for(pred, what, timeout=10.0, log=False):
    end = time.time() + timeout
    while time.time() < end:
        if log:
            src = log_lines()
        else:
            with lock:
                src = list(lines)
        for i, l in enumerate(src):
            if pred(l):
                return i
        time.sleep(0.05)
    return fail("timed out waiting for " + what)


def has(name, text):
    tail = guid_tail(DEVICES[name][1])
    return lambda l: l.startswith(tail) and text in l


failures = []


class StopTest(Exception):
    """The checks that are left cannot pass"""


def fail(msg):
    failures.append(msg)
    print("FAIL: " + msg)
    return -1


def ok(msg):
    print("ok   " + msg)


try:
    # Discovery and initial state
    for n in ("relay25", "plug2", "pro3em", "em3", "pm1", "dimmer4"):
        if wait_for(has(n, "NEW NODE ONLINE"), n + " online") >= 0:
            ok("%s found and online" % n)
    if failures:
        # Nothing below can pass; stop here and show the logs
        raise StopTest()
    wait_for(has("relay25", "NEW NODE ONLINE nickname 20"), "relay25 pinned index 20") >= 0 and ok("pinned index")
    wait_for(has("relay25", "ON channel 0 zone 2 subzone 1"), "relay25 output 0 on") >= 0 and ok("Gen1 output state")
    wait_for(has("relay25", "OFF channel 1 zone 2 subzone 1"), "relay25 output 1 off") >= 0 and ok("Gen1 second output")
    wait_for(has("relay25", "voltage meter 0 = 231.4 V"), "relay25 voltage") >= 0 and ok("Gen1 voltage")
    wait_for(has("relay25", "energy meter 1"), "relay25 energy") >= 0 and ok("Gen1 energy")
    wait_for(has("plug2", "ON channel 0 zone 2 subzone 7"), "plug2 output (digest auth)") >= 0 and ok("Gen2 with digest auth")
    wait_for(has("plug2", "current meter 0"), "plug2 current") >= 0 and ok("Gen2 current")
    wait_for(has("pro3em", "power meter 3"), "pro3em total power") >= 0 and ok("Pro 3EM total power")
    wait_for(has("pro3em", "energy meter 2"), "pro3em phase C energy") >= 0 and ok("Pro 3EM phase energy")
    wait_for(has("em3", "power factor meter 1"), "3EM power factor") >= 0 and ok("Gen1 3EM")
    wait_for(has("pm1", "power meter 0"), "Gen3 PM1") >= 0 and ok("Gen3 PM1 meter")
    wait_for(has("dimmer4", "OFF channel 0"), "Gen4 light output") >= 0 and ok("Gen4 light found by scan")
    wait_for(lambda l: "badpw" in l and "wrong user name or password" in l, "bad password reported", log=True) >= 0 \
        and ok("wrong password reported")
    with lock:
        bad = [l for l in lines if l.startswith(guid_tail(DEVICES["badpw"][1]))]
    if bad:
        fail("device with the wrong password sent events: %s" % bad[0])
    wait_for(has("plug2", "HEARTBEAT channel 0 zone 2 subzone 7"), "heartbeat") >= 0 and ok("heartbeat")

    # Control: TurnOn output 1 of relay25 by zone/subzone (Gen1, basic auth)
    send("on 1 2 1")
    if wait_for(has("relay25", "ON channel 1"), "relay25 output 1 turned on") >= 0:
        ok("TurnOn Gen1 by zone/subzone")
    if not sim_state(ports["relay25"])["on"][1]:
        fail("simulator relay 1 not on")

    # TurnOff the Gen2 plug (digest auth)
    send("off 0 2 7")
    wait_for(has("plug2", "OFF channel 0"), "plug2 turned off") >= 0 and ok("TurnOff Gen2 (digest)")

    # Toggle all outputs on the Gen4 dimmer (zone 255 = all, subzone of nothing else)
    send("toggle 255 255 255")
    wait_for(has("dimmer4", "ON channel 0"), "dimmer toggled on") >= 0 and ok("Toggle Gen4 (all)")
    reqs = sim_state(ports["dimmer4"])["requests"]
    if not any("/rpc/Light.Toggle?id=0" in r for r in reqs):
        fail("dimmer did not get Light.Toggle: %s" % reqs[-5:])

    # Register write switches an output (relay25 nickname 20, register 0 = output 0)
    send("write 20 0 0")
    wait_for(has("relay25", "OFF channel 0"), "relay25 output 0 off by register") >= 0 and ok("register write switches")
    send("read 20 16")
    wait_for(has("relay25", "REGISTER 0x10 = 1"), "generation register") >= 0 and ok("register read (generation)")
    send("read 20 145")
    wait_for(has("relay25", "REGISTER 0x91 = 20"), "nickname register") >= 0 and ok("register read (nickname)")

    # Who is there
    send("who")
    for n in ("relay25", "plug2", "pro3em", "em3", "pm1", "dimmer4"):
        wait_for(has(n, "WHO IS THERE RESPONSE mdf='example.org/shelly.xml'"), "who is there " + n)
    ok("who is there answered by all")

    # Offline and back
    sims["pm1"].terminate()
    sims["pm1"].wait()
    wait_for(lambda l: "'pm1'" in l and "is offline" in l, "pm1 offline", log=True) >= 0 and ok("offline detected")
    with lock:
        mark = len(lines)
    sims["pm1"] = start_sim("pm1", ports["pm1"])
    end = time.time() + 10
    back = False
    while time.time() < end and not back:
        with lock:
            back = any(has("pm1", "NEW NODE ONLINE")(l) for l in lines[mark:])
        time.sleep(0.1)
    if back:
        ok("back online with a new node online event")
    else:
        fail("pm1 did not come back")

except StopTest:
    pass
finally:
    try:
        send("quit")
        app.wait(timeout=10)
        if app.returncode != 0:
            fail("testapp exited with code %d" % app.returncode)
    except Exception:
        app.kill()
        fail("testapp did not exit")
    for p in sims.values():
        p.terminate()
    os.unlink(tmp.name)
    if failures:
        print("\n--- driver log ---")
        print("\n".join(log_lines()))
    import shutil
    shutil.rmtree(logdir, ignore_errors=True)

if failures:
    print("\n--- testapp output ---")
    print("\n".join(lines))
    print("\n%d failure(s)" % len(failures))
    sys.exit(1)
print("All integration checks passed")
