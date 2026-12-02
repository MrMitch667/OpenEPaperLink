# ESP32-H2 USB host / Home Assistant AP experiment

Status: initial firmware transport implementation committed; hardware and host-protocol testing still pending.

## Goal

Run an OpenEPaperLink radio on an ESP32-H2 connected directly to a Home Assistant host over USB. Home Assistant replaces the ESP32-S3 AP host. The H2 continues to handle all time-critical 802.15.4 tag communication.

The first target is a small installation (1–10 labels), but the radio interface should remain compatible with the existing OpenEPaperLink radio protocol.

## Existing implementation to preserve

The H2 project reuses the C6 radio application sources:

- `ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP/main/CMakeLists.txt` includes the shared C6 `main` source directory.
- `main.c` initializes the serial transport, radio, and block cache; it runs the radio receive loop and polls the v2 link.
- `v2link.c` implements protocol v2 framing, CRC, sequence/retry handling, and queued radio events.
- `blockcache.c` implements the local 4 KB block cache.

The current serial abstraction is in `second_uart.c` and exposes `init_second_uart()`, `uartRead()`, `uartWrite()`, `uart_switch_speed()`, and `uartFlushInput()`. It currently uses UART1. The H2 project compiles the shared sources, so changes should be made in a way that does not alter C6 behaviour.

## Proposed firmware change

Initial implementation adds a compile-time transport selection for the H2 build:

- Existing UART1 transport remains the default for C6 and existing H2/S3 hardware.
- New USB Serial/JTAG transport is enabled only for the USB-host H2 build (`CONFIG_OEPL_USB_SERIAL_JTAG`).
- Keep the existing transport API so `main.c` and `v2link.c` remain transport-agnostic.
- USB mode uses the ESP-IDF USB Serial/JTAG driver and not TinyUSB device mode.
- In USB mode, baud-rate switching is a no-op; the existing ASCII startup negotiation and v2 COBS/CRC framing remain unchanged on the byte stream.
- Preserve the radio's event queue, retry behaviour, block cache, and real-time tag reply path.

The USB transport reads from the ESP-IDF USB driver's RX ring into a 4 KB FreeRTOS stream buffer and wakes the radio main task when data arrives. RX overflow is counted and the partial stream is discarded so protocol framing can resynchronise. USB writes use the driver's buffered write API. The C6 UART path remains selected when the H2-only option is disabled.


## Building the USB variant

The normal H2 build remains UART-based. To build the direct-USB variant, use the additional defaults file:

```powershell
cd ARM_Tag_FW/OpenEPaperLink_esp32_H2_AP
idf.py -B build-usb -D SDKCONFIG=sdkconfig.usb -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.usb" build
```

The same command is included as a separate H2 USB build in GitHub Actions. The resulting application binary is under `build-usb/`.

For an interactive local build instead, run `idf.py menuconfig` and enable **OEPL config → Use native USB Serial/JTAG for the AP host link**. Do not enable this option on an H2 that is still connected to an S3 over UART.

## Current test status

- [x] Add an H2-only Kconfig option; UART remains the default.
- [x] Add the USB Serial/JTAG transport behind the existing serial abstraction.
- [x] Add a separate USB build configuration and CI build step.
- [ ] Confirm both H2 build variants compile successfully in CI.
- [ ] Flash the USB variant and verify the ASCII handshake and binary protocol with a PC.
- [ ] Verify reconnect and sustained transfer behaviour on the actual board.

## Host-side design

Implement the host separately from the H2 firmware, preferably as a Home Assistant add-on/service. It should:

1. Open the selected serial device (for example `/dev/ttyACM0`).
2. Perform the existing ASCII discovery handshake and switch to protocol v2.
3. Implement the S3 side of `docs/design/radio-protocol-v2.md`, using the shared definitions in `oepl-radio-v2.h` as the protocol reference.
4. Maintain tag inventory, pending updates, and transfer state.
5. Preload image blocks into the H2 cache before a tag wakes, using `SET_PENDING` and `DATA_CHUNK`.
6. Respond to `CHECKIN`, `DATA_NEEDED`, `XFER_COMPLETE`, `XFER_TIMEOUT`, and `TAG_RETURN_DATA` events.
7. Render/prepare images and expose tag controls to Home Assistant.

The host must never be in the timing-critical 802.15.4 response path. The H2 must continue answering tags from its local pending table and block cache if Home Assistant is busy or temporarily disconnected.

## Home Assistant integration strategy

The existing official Home Assistant integration assumes an ordinary network AP and communicates with it over the AP's API/WebSocket. Direct USB-radio support is a distinct connection backend. Prefer implementing that backend as a separate coordinator/transport abstraction, or as a separate add-on plus integration, rather than pretending the H2 is a network AP.

The firmware-side USB transport can be proposed upstream independently of the Home Assistant host implementation.

## Milestones

1. Build and flash an H2 USB-transport firmware image.
2. Verify bidirectional USB byte-stream operation with a PC serial test.
3. Complete protocol-v2 HELLO/HEARTBEAT/STATUS exchange from a Python host.
4. Receive a real tag CHECKIN.
5. Send an image to one known-compatible tag and verify transfer completion.
6. Run the host as a Home Assistant add-on and expose tag entities/services.
7. Measure tag battery use and compare against a normal AP.

## Compatibility and safety

- Do not change the default C6/H2 UART build.
- Do not change the on-air tag protocol.
- Do not remove the existing S3 AP implementation.
- Keep USB-specific code behind a build-time option.
- Do not claim a tag model is supported until it has been identified and tested.
- Test disconnect/reconnect, host restarts, radio resets, event queue pressure, and cache recovery.
