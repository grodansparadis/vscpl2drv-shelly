% VSCPL2DRV-SHELLY(1) VSCP Level II driver
% Åke Hedman, Grodans Paradis AB
% December 2026

# NAME

vscpl2drv-shelly - connect Shelly devices (Gen1, Gen2, Gen3, Gen4) to VSCP

# SYNOPSIS

**libvscpl2drv-shelly.so** (Linux), **vscpl2drv-shelly.dll** (Windows), **libvscpl2drv-shelly.dylib** (macOS)

**vscpl2drv-shelly-test** *config.json* [*seconds*]

A VSCP Level II driver. It is loaded by the VSCP daemon (**vscpd**(8)), VSCP Works or any other program that uses the VSCP Level II driver API, and is configured with the JSON configuration file described below. The path of the configuration file is given to the driver when it is opened (**path-config** in the daemon's driver configuration).

# DESCRIPTION

The driver talks to Shelly devices on the local network through their local HTTP API: the REST API of Gen1 devices and the RPC API of Gen2, Gen3 and Gen4 devices. The generation of each device is detected automatically.

Devices are found from a list of hosts and by scanning networks. Each device is a VSCP node with its own GUID (built from its MAC address), nickname, zone and subzone. The driver sends

* CLASS1.PROTOCOL New node online when a device is found or comes back,
* CLASS1.INFORMATION On/Off when an output changes,
* CLASS1.MEASUREMENT power (W), current (A), voltage (V), energy (Wh) and power factor, when they change and at an interval,
* CLASS1.INFORMATION Node heartbeat for every online device.

It switches outputs on CLASS1.CONTROL TurnOn, TurnOff and Toggle state, and answers register reads and writes and Who is there? for its nodes.

# CONFIGURATION

```json
{
    "username": "admin",
    "password": "",
    "scan": [ "192.168.1.0/24" ],
    "scan-interval": 600,
    "poll-interval": 5,
    "heartbeat-interval": 60,
    "measurement-interval": 60,
    "zone": 0,
    "devices": [
        { "host": "192.168.1.53", "name": "Garage plug", "zone": 1, "subzone": 2 }
    ]
}
```

All settings are described in the documentation, https://grodansparadis.github.io/vscpl2drv-shelly/#/configure

# TEST TOOL

**vscpl2drv-shelly-test** opens the driver with *config.json*, prints every event the driver sends and reads commands from standard input: **on**|**off**|**toggle** *channel* [*zone*] [*subzone*], **read** *nickname* *register*, **write** *nickname* *register* *value*, **who** [*nickname*] and **quit**. With *seconds* it runs that long without reading commands.

# FILES

*/var/lib/vscp/drivers/level2/libvscpl2drv-shelly.so*
:   The driver.

*/usr/share/vscpl2drv-shelly/example-config.json*
:   Example configuration.

# SEE ALSO

**vscpd**(8)

Documentation: https://grodansparadis.github.io/vscpl2drv-shelly

Source: https://github.com/grodansparadis/vscpl2drv-shelly
