# Changes in vscpl2drv-shelly

Every change that goes into a release is listed here, newest release first.
Add each change under **Unreleased** when it is made. When a release is
tagged, rename **Unreleased** to the version and date, and start a new
**Unreleased** section above it.

## Unreleased

- Docs: link to the documentation at the top of the README
- vscp library b77097bc: VSCP event dates read from JSON and XML were one month late, and the legacy JSON key `vscpObId` is read
- Docs: install with apt from the VSCP apt repository, https://apt.vscp.org
- First version: Shelly Gen1, Gen2, Gen3 and Gen4 devices as VSCP nodes
- Finds devices from a host list and by scanning networks; New node online, Who is there? response, heartbeats
- On/Off events for relays, switches and lights; power, current, voltage, energy and power factor measurements
- CLASS1.CONTROL TurnOn, TurnOff and Toggle state, and output register writes, switch the outputs
- HTTP Basic (Gen1) and SHA-256 digest (Gen2+) authentication
- Registers and MDF (mdf/vscpl2drv-shelly.xml), test app, Shelly simulator, unit and integration tests
- Docsify documentation
