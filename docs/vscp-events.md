# VSCP events

## GUID

Every device has its own GUID. Unless one is set in the configuration it is
the VSCP Ethernet GUID built from the device MAC address:

```
FF:FF:FF:FF:FF:FF:FF:FE:<MAC, 6 bytes>:00:00
```

For a device with MAC `A8:03:2A:B1:23:45` that is
`FF:FF:FF:FF:FF:FF:FF:FE:A8:03:2A:B1:23:45:00:00`. All events from the
device use it; the output or meter is in the event data.

## Events sent by the driver

| Event | When |
| ----- | ---- |
| [CLASS1.PROTOCOL (0), Type=2, New node online](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.protocol?id=type2) | The device was found, or came back after being offline. |
| [CLASS1.INFORMATION (20), Type=3, On](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.information?id=type3) | An output turned on, and for every output that is on when the device comes online. |
| [CLASS1.INFORMATION (20), Type=4, Off](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.information?id=type4) | An output turned off, and for every output that is off when the device comes online. |
| [CLASS1.INFORMATION (20), Type=9, Node heartbeat](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.information?id=type9) | Every **heartbeat-interval** for every online device. |
| [CLASS1.MEASUREMENT (10), Type=14, Power](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement?id=type14) | Active power in W (unit 0). |
| [CLASS1.MEASUREMENT (10), Type=5, Electric current](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement?id=type5) | Current in A (unit 0). |
| [CLASS1.MEASUREMENT (10), Type=16, Electrical potential](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement?id=type16) | Voltage in V (unit 0). |
| [CLASS1.MEASUREMENT (10), Type=13, Energy](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement?id=type13) | Energy in Wh (unit 2). |
| [CLASS1.MEASUREMENT (10), Type=63, Power factor](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.measurement?id=type63) | Power factor (unit 0). |
| [CLASS1.PROTOCOL (0), Type=10, Read/Write response](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.protocol?id=type10) and Type=39, Extended page response | Answer to a register read or write, see [Registers](./registers.md). |
| [CLASS2.PROTOCOL (1024), Type=32, Level II who is there response](https://grodansparadis.github.io/vscp-doc-spec/#/./class2.protocol?id=type32) | Answer to *Who is there?*, see [Finding devices](./enumeration.md#who-is-there). |

Which outputs and readings a device has depends on the device, see
[Supported devices](./devices.md). A Plug S, for example, has one output and
reports power and energy; a Plus Plug S also reports current and voltage.

### On, Off

| Byte | Content |
| ---- | ------- |
| 0 | Output, 0-15 |
| 1 | Zone of the device |
| 2 | Subzone of the device |

The output number is the device's own channel number: relay 1 of a Shelly
2.5 is output 1, `switch:2` of a Pro 4PM is output 2. (On a device with
outputs of two kinds the outputs are numbered in the order the device
reports them.)

### Node heartbeat

| Byte | Content |
| ---- | ------- |
| 0 | 0 |
| 1 | Zone of the device |
| 2 | Subzone of the device |

### Measurements

| Byte | Content |
| ---- | ------- |
| 0 | Data coding `0b101uuiii`: 32-bit float, unit *uu*, meter (sensor index) *iii* |
| 1-4 | The value, 32-bit IEEE 754 float, MSB first |

The sensor index is the meter: the channel number for switches, relays and
power meters, and phase A, B, C = 0, 1, 2 and the total = 3 on three phase
energy meters (3EM, Pro 3EM). Meters above 7 do not fit the sensor index
and are not sent as events.

A reading is sent when it has changed by at least its deadband since it was
last sent, and all readings are sent every **measurement-interval** (see
[Configure the driver](./configure.md#measurements)).

The energy reading is the device's own counter (Gen1 `total` converted from
watt-minutes, Gen2+ `aenergy.total`). When it is reset depends on the
device; see the Shelly documentation of the device.

### Example

A Plus Plug S (Gen2) with the output on, as shown by the test app:

```
..:A1:B2:C3:D4:E5:F6:00:00  NEW NODE ONLINE nickname 10
..:A1:B2:C3:D4:E5:F6:00:00  ON channel 0 zone 1 subzone 5
..:A1:B2:C3:D4:E5:F6:00:00  MEASUREMENT power meter 0 = 5.1 W
..:A1:B2:C3:D4:E5:F6:00:00  MEASUREMENT voltage meter 0 = 232.5 V
..:A1:B2:C3:D4:E5:F6:00:00  MEASUREMENT current meter 0 = 0.043 A
..:A1:B2:C3:D4:E5:F6:00:00  MEASUREMENT energy meter 0 = 105130 Wh
..:A1:B2:C3:D4:E5:F6:00:00  HEARTBEAT channel 0 zone 1 subzone 5
```

## Events the driver acts on

* **CLASS1.CONTROL** (30) TurnOn (5), TurnOff (6) and Toggle state (29), see
  [Switching outputs](./control.md).
* **CLASS1.PROTOCOL** (0) Read register (9), Write register (11), Extended
  page read (37) and write (38), Who is there? (31).
* The same events as **CLASS2 Level I** events (class + 512), with the
  destination GUID in data bytes 0-15.

Other events are accepted and ignored.

[filename](./bottom-copyright.md ':include')
