# Finding devices

## How devices are found

The driver asks `GET /shelly` on

* every **host** in **devices** that has not been found yet (again every
  **retry-interval** until it answers), and
* every address of the **scan** networks, at start and every
  **scan-interval**. Addresses of devices that are already online are left
  out.

`GET /shelly` needs no password on any generation, so devices with
authentication turned on are found too. An answer with a MAC address and
either a `gen` field (Gen2 and later) or a `type` field (Gen1) is a Shelly
device; everything else is ignored.

Configured hosts are asked first. The scan runs **scan-parallel** requests
at a time, each given **scan-timeout**: a /24 network takes about 10 s with
the defaults. It runs beside the status reads and commands, so devices
already found are not held up by a scan. A device that misses a scan (a busy
Wi-Fi device can take more than **scan-timeout** to answer) is found by the
next one; put devices you need at start in **devices**.

A device is known by its MAC address. When it is found at a new address
(after a DHCP change) the driver moves to that address, and the device keeps
its nickname, GUID, zone and subzone.

```
[info] Found 'garage plug' at 192.168.1.53: Gen2 SNPL-00112EU PlusPlugS firmware 1.7.6 - index=10 zone=1 subzone=5 guid=FF:FF:FF:FF:FF:FF:FF:FE:A1:B2:C3:D4:E5:F6:00:00
[info] Found 'SHPLG-S-0A1B2C3D4E5F' at 192.168.1.57: Gen1 SHPLG-S firmware 20230913-113421/v1.14.0-gcb84623 - index=0 zone=1 subzone=0 guid=FF:FF:FF:FF:FF:FF:FF:FE:0A:1B:2C:3D:4E:5F:00:00
[info] Scan of 6 address(es) done - 3 Shelly device(s) answered
[info] 'garage plug' at 192.168.1.53 is online
```

## Online and offline

A found device is read every **poll-interval**. When it answers, it is
online: the driver sends

1. [CLASS1.PROTOCOL, New node online](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.protocol?id=type2)
   with the nickname in byte 0,
2. *On* or *Off* for every output, and
3. every meter reading,

so a VSCP application gets the full state of the device. After
**offline-after** failed reads in a row it is offline: it sends no more
heartbeats and no longer answers *Who is there?*, and it is tried again
every **retry-interval**. When it answers again it sends *New node online*
and its full state again.

## Who is there?

A [CLASS1.PROTOCOL, Who is there?](https://grodansparadis.github.io/vscp-doc-spec/#/./class1.protocol?id=type31)
with byte 0 = 255 (or no data) is answered by every online device, and with
byte 0 = a nickname by that device. The answer is a
[CLASS2.PROTOCOL, Level II who is there response](https://grodansparadis.github.io/vscp-doc-spec/#/./class2.protocol?id=type32):
the device GUID in bytes 0-15 and the **mdf-url** in bytes 16-47.

## Nicknames, zones and subzones

| | Default | Set with |
| - | ------- | -------- |
| Nickname | the next free number, 0-255, in the order devices are found (numbers given to other devices with **index** are skipped) | **index** |
| Zone | the global **zone** | **zone** |
| Subzone | the nickname | **subzone** |
| GUID | `FF:FF:FF:FF:FF:FF:FF:FE:<MAC>:00:00` | **guid** |

Without **index** and **subzone** the numbers depend on which device
answers first, and can change between starts when devices are added or
missing. Set them for every device that other nodes or decision matrices
use.

[filename](./bottom-copyright.md ':include')
