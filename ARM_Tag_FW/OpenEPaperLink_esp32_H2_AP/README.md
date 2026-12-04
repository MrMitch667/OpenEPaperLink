# OpenEPaperLink ESP32-H2 USB Access Point

## Overview

This project is an experimental ESP32-H2 Access Point (AP) firmware variant for OpenEPaperLink. Its purpose is to remove the need for an ESP32-S3 as an intermediate USB/UART bridge and connect the AP directly to the Home Assistant host over USB.

The ESP32-H2 handles the OpenEPaperLink radio/AP side. A companion Home Assistant add-on running on the Home Assistant host is intended to communicate with the H2 over its native USB Serial/JTAG interface and act as the bridge to the Home Assistant environment.

This is a different deployment model from the conventional arrangement where an ESP32-S3 is used alongside the radio-capable ESP32 to provide the host connection.

## Architecture

```text
                  USB
+----------------------+       +--------------------------------+
| ESP32-H2 AP          |<----->| Home Assistant host            |
|                      |       |                                |
| - OpenEPaperLink AP  |       | +----------------------------+ |
| - IEEE 802.15.4 radio|       | | OpenEPaperLink HA add-on   | |
| - Native USB         |       | |                            | |
|   Serial/JTAG        |       | | USB transport / AP bridge  | |
+----------------------+       | +-------------+--------------+ |
                               |               |                |
                               |        Home Assistant           |
                               +--------------------------------+
```

The USB link is intended to carry the AP's binary host protocol. It is not a general-purpose console connection: log output on the same interface can corrupt protocol framing.

## Design goals

- Use an ESP32-H2 as the AP controller and OpenEPaperLink radio interface.
- Connect the H2 directly to the Home Assistant host over USB.
- Use the H2's native USB Serial/JTAG peripheral instead of a separate ESP32-S3 bridge.
- Let the Home Assistant add-on own the host-side USB connection and bridge communication into Home Assistant.
- Keep the existing ESP32-S3/UART-based arrangement available as a separate configuration where needed.

## Firmware configuration

The ESP-IDF project is in this directory.

Two configuration layers are currently present:

- `sdkconfig.defaults` — base ESP32-H2 configuration and hardware profile.
- `sdkconfig.defaults.usb` — additional settings for the direct-USB build.

The USB-specific configuration enables `CONFIG_OEPL_USB_SERIAL_JTAG`, disables optional Sub-GHz support for this USB-only hardware profile, and disables ESP-IDF logging on the USB interface. The H2's integrated IEEE 802.15.4 radio remains available.

The Kconfig option `OEPL_USB_SERIAL_JTAG` selects native USB Serial/JTAG for the host link. When it is disabled, the intended configuration is the UART-based H2-to-S3 connection.

The project configuration identifies ESP-IDF 5.4.0 as its baseline. Build and flashing commands should be treated as provisional until the complete firmware source and USB connection have been built and tested together.

## Home Assistant add-on

The companion add-on is the host-side part of this design. It is expected to:

1. Detect and open the H2 USB serial device.
2. Exchange the AP host protocol with the firmware.
3. Handle connection loss and reconnection.
4. Expose the AP connection to the Home Assistant-side OpenEPaperLink services.

The add-on is a required part of the direct-USB deployment. The H2 firmware alone does not provide the Home Assistant integration.

> Add the companion add-on repository and its installation/configuration instructions here once its repository and release layout are settled.

## Hardware and connection notes

- The target is an ESP32-H2 board with its native USB Serial/JTAG connection exposed at the USB connector.
- Connect the H2 directly to a USB port available to the Home Assistant host.
- The Home Assistant installation must make the USB serial device available to the add-on (for example, through the relevant device mapping in the add-on configuration).
- Do not assume that every ESP32-H2 development board routes native USB identically; check the board schematic and confirm which connector exposes USB Serial/JTAG.

Board-specific pin assignments, power requirements, and tested USB device identifiers should be documented here after they have been verified on the actual hardware.

## Current status

**Experimental / work in progress.**

The repository currently includes the ESP32-H2 project scaffolding, Kconfig option for native USB Serial/JTAG, and the USB-specific sdkconfig defaults. The complete firmware source, a reproducible USB build/flash procedure, and end-to-end testing with the Home Assistant add-on still need to be documented and verified.

Do not treat this directory as a ready-to-flash release.

## Related project areas

- ESP32-H2 firmware: this directory
- Existing ESP32-C6 AP firmware: `../OpenEPaperLink_esp32_C6_AP`
- Home Assistant add-on: link to be added when its repository location is finalized
