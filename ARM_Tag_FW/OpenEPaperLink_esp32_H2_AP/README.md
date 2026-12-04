# OpenEPaperLink ESP32-H2 USB Access Point

This ESP-IDF project builds the OpenEPaperLink Access Point (AP) firmware for an ESP32-H2 connected directly to a Home Assistant host over USB. It uses the H2's native USB Serial/JTAG peripheral, so a separate ESP32-S3 USB/UART bridge is not required.

The firmware in this branch has been built and is running on ESP32-H2 hardware. It has been checked on hardware and appears to operate as intended. The companion Home Assistant USB Bridge add-on is a separate project; its current API coverage and limitations are described below.

## Architecture

```text
 OpenEPaperLink tags
        |
        | IEEE 802.15.4
        |
   +----v-------------------+
   | ESP32-H2               |
   | OpenEPaperLink AP      |
   |                        |
   | Native USB Serial/JTAG |
   +-----------+------------+
               |
               | USB
               |
   +-----------v------------+
   | Home Assistant host    |
   |                        |
   | OpenEpaperLink USB     |
   | Bridge add-on          |
   | HTTP / WebSocket :8080 |
   +-----------+------------+
               |
               | TCP/IP
               |
   +-----------v------------+
   | Existing OpenEPaperLink|
   | Home Assistant         |
   | integration            |
   +------------------------+
```

The responsibilities are split as follows:

- **ESP32-H2 firmware:** runs the AP logic, handles the integrated IEEE 802.15.4 radio, tag communication and the AP-side block cache.
- **USB Bridge add-on:** owns the USB serial connection, speaks the firmware host protocol, and exposes an AP-style HTTP/WebSocket API to the network.
- **Existing Home Assistant integration:** connects to the add-on over the network on port `8080`. It does not connect directly to the USB device.

## Firmware source layout

The H2 project intentionally reuses the existing AP implementation rather than maintaining a second copy of the AP source:

- H2 project and configuration: `ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP/`
- H2 project component registration: `ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP/main/CMakeLists.txt`
- Shared AP implementation: `ARM_Tag_FW/OpenEPaperLink_esp32_C6_AP/main/`

The H2 component's CMake file points to the shared C6 AP source directory. The H2-specific project supplies the target, hardware configuration and transport selection. Keep the shared source directory in place when building this project; it is a build-time dependency.

## Requirements

- ESP32-H2 board with its native USB Serial/JTAG connection exposed.
- USB data cable connecting the H2 directly to the computer used for flashing, or to the Home Assistant host when running the bridge.
- ESP-IDF **5.4.0** (the version used to generate the project's checked-in defaults).
- Python and the toolchain installed by the ESP-IDF installation.

The supplied default configuration targets an ESP32-H2 with 4 MB flash. Check the board's flash size and USB connector before flashing. Not every ESP32-H2 board routes native USB Serial/JTAG to every USB connector.

## Build the USB AP firmware

Run the following from the H2 project directory:

```powershell
cd ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP

# Load the base H2 configuration followed by the USB-specific overrides.
$env:SDKCONFIG_DEFAULTS = "sdkconfig.defaults;sdkconfig.defaults.usb"

idf.py set-target esp32h2
idf.py build
```

The equivalent commands in a Linux/macOS shell are:

```sh
cd ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP

export SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.usb"

idf.py set-target esp32h2
idf.py build
```

The order of the two defaults files matters: `sdkconfig.defaults.usb` applies the USB-specific overrides after the common H2 settings. In particular, it enables `CONFIG_OEPL_USB_SERIAL_JTAG`, disables optional Sub-GHz/CC1101 support for this USB-only build, and disables ESP-IDF logging on the USB serial interface so text output cannot corrupt the binary protocol.

If you are switching from a previous UART or other build configuration, remove the old `sdkconfig` before regenerating the configuration so the new defaults are applied. Keep a backup first if it contains local settings you need.

After a successful build, the application binary is:

```
build/OpenEPaperLink_esp32_H2.bin
```

The repository also includes `compile.ps1`, which loads the ESP-IDF PowerShell environment and runs a clean build. Set `SDKCONFIG_DEFAULTS` to the two-file list above before running that script when creating the USB configuration.

## Flash the firmware

Put the board into its ESP32-H2 download/bootloader mode if it does not enter that mode automatically. Connect it using the USB port that exposes native USB Serial/JTAG, then identify the serial port assigned by the operating system.

With the ESP-IDF environment active, run:

```powershell
idf.py -p COMx flash
```

Replace `COMx` with the actual Windows port. On Linux, use the device path reported by the system, for example:

```sh
idf.py -p /dev/ttyACM0 flash
```

The actual port name varies by board and operating system. Once flashed, connect the H2 to the Home Assistant host using the same native USB Serial/JTAG interface.

**Do not use the USB interface as a normal text console while the AP is running.** In the USB build it carries the binary host protocol, and console output on that interface would corrupt protocol framing. ESP-IDF logging is therefore disabled in the USB-specific defaults. Also make sure the USB Bridge add-on is the only process using the serial device during normal operation.

## Configuration notes

The project has two configuration files:

| File | Purpose |
| --- | --- |
| `sdkconfig.defaults` | Common ESP32-H2 target, flash and hardware defaults |
| `sdkconfig.defaults.usb` | Direct USB-host build overrides |

The Kconfig option `OEPL_USB_SERIAL_JTAG` selects the native USB Serial/JTAG host link. If it is disabled, the H2 project uses the normal UART-based H2-to-S3 connection instead.

The USB-specific defaults disable optional Sub-GHz support because this USB-only hardware profile does not use an external CC1101 module. The H2's integrated IEEE 802.15.4 radio remains enabled.

The project includes both `partitions.csv` for the supplied 4 MB flash configuration and `partitions_2MB.csv` for 2 MB hardware. Select the matching partition table and flash-size settings for the board before building; do not use the 4 MB defaults on a 2 MB board without changing the configuration.

Hardware profile and pin settings are available through the project's ESP-IDF Kconfig menu (`idf.py menuconfig`). The checked-in defaults select the LILYGO AP hardware profile.

## Home Assistant setup

The firmware requires the host-side USB Bridge add-on to expose its AP API to the existing Home Assistant integration.

Repository: [OpenEpaperLink-USB-Bridge](https://github.com/MrMitch667/OpenEpaperLink-USB-Bridge)

1. In Home Assistant, open **Settings → Add-ons → Add-on Store**.
2. Open the top-right menu and select **Repositories**.
3. Add `https://github.com/MrMitch667/OpenEpaperLink-USB-Bridge`.
4. Find **OpenEpaperLink USB Bridge** and install it.
5. Connect the flashed ESP32-H2 to the Home Assistant host over USB.
6. In the add-on configuration, select the ESP32-H2 serial device. Prefer a stable `/dev/serial/by-id/...` device path when available.
7. Start the add-on and check its logs. On a successful connection, the bridge should report information such as the H2 MAC address, firmware version and cache size.
8. Add or configure the existing **OpenEPaperLink** Home Assistant integration. Enter the Home Assistant host address with port `:8080` (for example, `192.168.1.20:8080`).

The integration connects to the bridge over TCP/IP. Do not enter the USB device path in the integration configuration.

### USB Bridge feature status

The firmware and the add-on have separate maturity and compatibility scopes. The H2 firmware can run the AP, but the currently documented USB Bridge add-on release (0.1.0) is an early integration build and is **not yet a complete replacement for every feature of a conventional AP**.

The add-on currently documents support for USB negotiation and protocol-v2 framing, status and tag check-in events, several AP-facing HTTP/WebSocket endpoints, H2 configuration messages, and transfer helpers for already-prepared tag data.

The add-on README lists these limitations for release 0.1.0:

- Image upload and the complete image conversion / pending-update / block-delivery flow are not implemented.
- The current check-in information does not provide the full tag database metadata (such as battery, hardware type, dimensions and tag configuration).
- Reboot, per-tag LED flash and most AP tag commands are not implemented.
- Full compatibility with every entity and service in the existing integration has not been demonstrated.

Check the [USB Bridge README](https://github.com/MrMitch667/OpenEpaperLink-USB-Bridge) for the latest add-on status before relying on features beyond those listed as implemented there.

## Troubleshooting

- **The H2 does not appear as a serial device:** check that the cable supports data, that the selected connector exposes native USB Serial/JTAG, and that the board is powered and in the expected boot/run mode.
- **Flashing cannot find the device:** check the port name, close applications that may have it open, and retry with the H2 in download mode.
- **The add-on cannot connect:** confirm that the correct USB serial device is selected in its configuration and that no other process is holding the port. Review the add-on logs for negotiation or protocol errors.
- **There is no readable console output:** this is expected for the direct-USB build. The USB interface carries binary protocol traffic and ESP-IDF logging is disabled intentionally.

## Related projects and documentation

- [OpenEPaperLink firmware repository](https://github.com/MrMitch667/OpenEPaperLink)
- [H2 USB Home Assistant branch](https://github.com/MrMitch667/OpenEPaperLink/tree/feature/h2-usb-homeassistant)
- [OpenEpaperLink USB Bridge add-on](https://github.com/MrMitch667/OpenEpaperLink-USB-Bridge)
- [Existing Home Assistant integration](https://github.com/MrMitch667/Home_Assistant_Integration)
- [Radio protocol v2 design](https://github.com/MrMitch667/OpenEPaperLink/blob/feature/h2-usb-homeassistant/docs/design/radio-protocol-v2.md)
- [ESP-IDF build system: custom sdkconfig defaults](https://docs.espressif.com/projects/esp-idf/en/v5.4/esp32/api-guides/build-system.html#custom-sdkconfig-defaults)
