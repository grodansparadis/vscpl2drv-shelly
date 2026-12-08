# Supported devices

The driver works with the device *components* the Shelly API reports, not
with a list of models. Any device built from the components below works,
also models that come out after the driver.

## Generations

| Generation | Devices (examples) | API the driver uses | Authentication |
| ---------- | ------------------ | ------------------- | -------------- |
| Gen1 | Shelly 1, 1PM, 2.5, Plug, Plug S, EM, 3EM, Dimmer, RGBW2, Bulb | REST: `GET /shelly`, `GET /status`, `GET /relay/<id>?turn=on` | HTTP Basic |
| Gen2 | Plus and Pro series (Plus 1PM, Plus Plug S, Pro 4PM, Pro 3EM, ...) | RPC: `GET /shelly`, `GET /rpc/Shelly.GetStatus`, `GET /rpc/Switch.Set?id=0&on=true` | HTTP Digest, SHA-256 |
| Gen3 | Shelly 1PM Gen3, Mini Gen3, PM Mini Gen3, ... | as Gen2 | as Gen2 |
| Gen4 | Shelly 1 Gen4, Dimmer Gen4, ... | as Gen2 | as Gen2 |

The generation is read from `GET /shelly`: Gen2 and later report it in the
`gen` field, Gen1 devices have no such field. `GET /shelly` never needs a
password.

## What is read and switched

### Gen1

| `/status` field | Reported as | Switched with |
| --------------- | ----------- | ------------- |
| `relays[n].ison` | output *n* | `/relay/<n>?turn=on\|off\|toggle` |
| `lights[n].ison` | output *n* | `/light/<n>` (Dimmer, Bulb), `/white/<n>` (RGBW2 in white mode), `/color/<n>` (RGBW2 in color mode) |
| `meters[n].power`, `.total` | power and energy of meter *n* (`total` is in watt-minutes and is converted to Wh) | |
| `emeters[n].power`, `.current`, `.voltage`, `.pf`, `.total` | power, current, voltage, power factor and energy (Wh) of meter *n* (EM, 3EM) | |
| `total_power` (3EM) | power of meter 3 (sum of the three phases) | |
| `voltage` (top level, if the device reports it) | voltage of meter 0 | |

Meters that report `"is_valid": false` are skipped.

### Gen2, Gen3, Gen4

| `Shelly.GetStatus` component | Reported as | Switched with |
| ---------------------------- | ----------- | ------------- |
| `switch:<n>` | output; `apower`, `voltage`, `current`, `pf`, `aenergy.total` as meter *n* | `Switch.Set`, `Switch.Toggle` |
| `light:<n>`, `rgb:<n>`, `rgbw:<n>`, `cct:<n>`, `rgbcct:<n>` | output; power readings as meter *n* if the device has them | `Light.Set`, `RGB.Set`, `RGBW.Set`, `CCT.Set`, `RGBCCT.Set` and their `.Toggle` |
| `pm1:<n>` (PM Mini) | `apower`, `voltage`, `current`, `pf`, `aenergy.total` as meter *n* | |
| `em1:<n>`, `em1data:<n>` (Pro EM) | `act_power`, `voltage`, `current`, `pf`; `total_act_energy` as meter *n* | |
| `em:<n>`, `emdata:<n>` (Pro 3EM) | phases A, B, C as meters 0, 1, 2 and the totals (`total_act_power`, `total_current`, `total_act`) as meter 3. A second EM continues at meter 4. | |

Covers (`cover:<n>`), inputs, sensors and battery powered devices that sleep
are not handled.

## Tested with

| Device | Generation | Firmware |
| ------ | ---------- | -------- |
| Shelly Plug S (SHPLG-S) | Gen1 | 1.14.0, 1.14.1 |
| Shelly Plus Plug S (SNPL-00112EU) | Gen2 | 1.7.6 |

The other components are tested against the simulator in
[tools/shelly-sim.py](https://github.com/grodansparadis/vscpl2drv-shelly/blob/main/tools/shelly-sim.py),
which follows the Shelly API documentation. Reports from other devices are
welcome as
[issues](https://github.com/grodansparadis/vscpl2drv-shelly/issues).

[filename](./bottom-copyright.md ':include')
