# Test and use the driver

## The test app

The build produces `testapp` (installed as `vscpl2drv-shelly-test`). It
opens the driver through the same exported interface the VSCP daemon uses
(`VSCPOpen`, `VSCPRead`, `VSCPWrite`, `VSCPClose`), prints every event the
driver sends, decoded, and sends events to the driver from commands typed on
standard input.

```sh
./build/testapp/testapp config.json          # interactive
./build/testapp/testapp config.json 30       # print events for 30 s and exit
```

| Command | Sends |
| ------- | ----- |
| `on <output\|255> [zone] [subzone]` | CLASS1.CONTROL TurnOn (zone and subzone default to 255) |
| `off <output\|255> [zone] [subzone]` | CLASS1.CONTROL TurnOff |
| `toggle <output\|255> [zone] [subzone]` | CLASS1.CONTROL Toggle state |
| `read <nickname> <register>` | CLASS1.PROTOCOL Read register |
| `write <nickname> <register> <value>` | CLASS1.PROTOCOL Write register |
| `who [nickname]` | CLASS1.PROTOCOL Who is there? |
| `quit` | Close the driver and exit |

A quick check of a network is a configuration with only a scan:

```json
{ "scan": "192.168.1.0/24", "measurement-interval": 10 }
```

```
$ ./build/testapp/testapp scan.json 15
[info] Found 'SHPLG-S-0A1B2C3D4E5F' at 192.168.1.57: Gen1 SHPLG-S firmware 20230913-113421/v1.14.0-gcb84623 - index=0 zone=0 subzone=0 guid=...
[info] 'SHPLG-S-0A1B2C3D4E5F' at 192.168.1.57 is online
..:0A:1B:2C:3D:4E:5F:00:00  NEW NODE ONLINE nickname 0
..:0A:1B:2C:3D:4E:5F:00:00  ON channel 0 zone 0 subzone 0
..:0A:1B:2C:3D:4E:5F:00:00  MEASUREMENT power meter 0 = 2.09 W
..:0A:1B:2C:3D:4E:5F:00:00  MEASUREMENT energy meter 0 = 4.08333 Wh
```

## The simulator

[tools/shelly-sim.py](https://github.com/grodansparadis/vscpl2drv-shelly/blob/main/tools/shelly-sim.py)
simulates one Shelly device per process, for testing without hardware. It
needs only Python 3.

```sh
python3 tools/shelly-sim.py --port 8081 --profile relay25
python3 tools/shelly-sim.py --port 8082 --profile plug2 --password secret
```

| Profile | Simulates |
| ------- | --------- |
| `relay25` | Gen1 Shelly 2.5: two relays with power meters |
| `em3` | Gen1 Shelly 3EM: one relay, three energy meters |
| `rgbw2` | Gen1 RGBW2 in white mode: four light channels |
| `plug2` | Gen2 Plus Plug S |
| `pro3em` | Gen2 Pro 3EM |
| `pm1` | Gen3 PM Mini |
| `dimmer4` | Gen4 Dimmer |

With `--password` the simulator asks for authentication the way the real
devices do: HTTP Basic for Gen1, HTTP Digest with SHA-256 for Gen2 and
later. Point the driver at it with `"host": "127.0.0.1:8081"`, or scan it
with `"scan": "127.0.0.1"` and `"scan-port": 8081`.

## Automated tests

```sh
cd build
ctest --output-on-failure
```

* **api** checks how the Shelly responses are read, with responses recorded
  from real Gen1 and Gen2 devices (`tests/fixtures`), and the URLs sent to
  switch outputs.
* **integration** (Linux and macOS, needs Python 3) runs the driver against
  seven simulated devices of all generations: discovery by address and by
  scan, Basic and Digest authentication, a wrong password, the events,
  switching by control event and by register, *Who is there?*, and a device
  going offline and coming back.

[filename](./bottom-copyright.md ':include')
