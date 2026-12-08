# FAQ

## A device is not found

* Check that it answers from the host the driver runs on:
  `curl http://<address>/shelly`. It should return JSON with a `mac` field.
* A **scan** only covers the networks listed. Devices on another subnet or
  VLAN must be in the list, or in **devices** with their address.
* Battery powered devices (H&T, door/window sensors) sleep most of the time
  and are not handled.
* Raise **scan-timeout** on a slow Wi-Fi network.

## "Unable to read the status ... HTTP status 401"

The device has authentication turned on. Set its **password** in
**devices** (or the global **password**). Gen2 and later always use the user
name `admin`; Gen1 uses **username** (default `admin`). The log says
*authentication needed, no password configured* or *wrong user name or
password*.

## The nicknames changed after a restart

Without **index** the nicknames follow the order the devices answer. Set
**index** (and **subzone**) for each device, matched on **mac** if the
addresses come from DHCP. See [Finding devices](./enumeration.md#nicknames-zones-and-subzones).

## Too many measurement events

Raise the **deadband** values or **measurement-interval**. With
`"measurement-interval": 0` readings are only sent when they change by the
deadband.

## On/off changes show up late

Changes are seen when the device is read, every **poll-interval** seconds
(5 by default). Changes made by the driver itself are read back at once.

## Can it dim lights or set colours?

Not yet: lights are switched on and off with the brightness and colour they
have.

## Is the Shelly cloud or MQTT needed?

No. The driver only uses the local HTTP API of the devices and leaves their
cloud and MQTT settings alone.

[filename](./bottom-copyright.md ':include')
