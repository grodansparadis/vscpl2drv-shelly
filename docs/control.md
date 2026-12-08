# Switching outputs

## With CLASS1.CONTROL events

| Event | Action |
| ----- | ------ |
| [CLASS1.CONTROL (30), Type=5, TurnOn](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.control?id=type5) | Turn the output(s) on |
| [CLASS1.CONTROL (30), Type=6, TurnOff](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.control?id=type6) | Turn the output(s) off |
| [CLASS1.CONTROL (30), Type=29, Toggle state](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.control?id=type29) | Toggle the output(s) |

| Byte | Content |
| ---- | ------- |
| 0 | Output, 0-15, or 255 for all outputs of the device |
| 1 | Zone, 255 = all zones |
| 2 | Subzone, 255 = all subzones |

Every device whose zone and subzone match is switched. For example, with
the plug in zone 1, subzone 5:

| Data | Result |
| ---- | ------ |
| `0, 1, 5` | Output 0 of that plug |
| `255, 1, 5` | All outputs of that plug |
| `255, 1, 255` | All outputs of all devices in zone 1 |
| `0, 255, 255` | Output 0 of every device |

To address one device by GUID instead, send the event as a CLASS2 Level I
event: class 512 + 30 = 542, with the device GUID in data bytes 0-15
followed by the three bytes above (zone and subzone are then not checked).

The driver answers right away and switches the output in the background.
The device is read again just after the command, so the *On*/*Off* event
that confirms the change follows within a fraction of a second. A device
that does not answer logs an error and sends no event:

```
[error] Command failed: Garage lights output 0 /rpc/Switch.Set?id=0&on=true: Timeout was reached
```

## With the output registers

Writing page 0 register *n* (0-15) switches output *n*: 0 turns it off, 1
turns it on and any other value toggles it. See [Registers](./registers.md).

## What is sent to the device

| Generation | Output kind | Request |
| ---------- | ----------- | ------- |
| Gen1 | relay | `GET /relay/<n>?turn=on`, `off`, `toggle` |
| Gen1 | light (Dimmer, Bulb) | `GET /light/<n>?turn=...` |
| Gen1 | RGBW2, white mode | `GET /white/<n>?turn=...` |
| Gen1 | RGBW2, color mode | `GET /color/<n>?turn=...` |
| Gen2+ | `switch` | `GET /rpc/Switch.Set?id=<n>&on=true`, `false`, or `/rpc/Switch.Toggle?id=<n>` |
| Gen2+ | `light`, `rgb`, `rgbw`, `cct`, `rgbcct` | `Light.Set`/`Light.Toggle`, `RGB.Set`, `RGBW.Set`, `CCT.Set`, `RGBCCT.Set` (and `.Toggle`) |

Brightness and colour are not changed: a light comes on with the brightness
and colour it had.

[filename](./bottom-copyright.md ':include')
