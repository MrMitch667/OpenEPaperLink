# SOLUM Newton M3 5.85-inch tag

Hardware investigation photos and notes for the SOLUM Newton M3 5.85-inch BWR tag, model `EL058H2WRD`.

## Identification

The enclosure/display marking identifies this unit as model `EL058H2WRD` (FCC ID `2AFWN-EL058H2WRD`). The display bezel is marked `M3 5.85" NEWTON BWR Normal`.

## PCB observations

The PCB photographs ([component-side overview](./PXL_20261204_102817378.jpg) and [close-up of the main IC](./PXL_20261204_104728660.RAW-01.MP.COVER.jpg)) identify the main controller as a **Nordic Semiconductor nRF52811**.

- **Main MCU: Nordic nRF52811.** This is a 64 MHz Arm Cortex-M4 SoC with 192 KB flash and 24 KB RAM. It provides Bluetooth Low Energy and peripherals including SPI, UART, and I²C-compatible TWI. See the [Nordic nRF52811 product page](https://www.nordicsemi.com/Products/nRF52811) and [product specification](https://docs.nordicsemi.com/r/bundle/ps_nrf52811/page/keyfeatures_html5.html?contentId=iv_WV~QaA5Krh77RpPmYEw).
- **Clock component:** A nearby component is marked `32.000`, consistent with a 32 MHz crystal/oscillator. Its exact type and connection to the main IC have not been verified.
- **Display interface:** The display connects through a fine-pitch FPC connector. The flex has several labelled test points (`TEST1` through `TEST4`).
- **Additional test pads:** Multiple exposed pads are present on the PCB, including groups near the board edges and around the main IC. Their signals and purpose are unknown.
- **Board identification:** A small silkscreen marking is visible near the lower-right edge of the PCB, but its orientation/meaning is not clear enough to treat as a confirmed board revision.

The nRF52811 is a Nordic nRF52-series MCU, **not an ESP32-H2**. The nRF52811 supports Serial Wire Debug (SWD), but the photographs do not establish which PCB pads carry SWDIO, SWDCLK, reset, ground, or target voltage. The nRF52811 does not provide native USB; do not assume that a USB connection or USB bootloader is available on this tag.

## OpenEPaperLink compatibility and flashing

Identifying the MCU is an important step, but **OpenEPaperLink firmware compatibility is not yet established**. The MCU family alone does not establish that this particular tag is supported: the firmware must have a compatible nRF52811 target/board configuration and support the display driver and panel wiring used by this tag.

The nRF52811 can be programmed/debugged over SWD. A suitable SWD probe (for example, a J-Link or a compatible Nordic development-kit debugger) is the likely programming route once the board connections have been verified. Do not connect a probe to the visible test pads based on appearance alone.

Before attempting to flash:

1. Verify the exact MCU marking and package against the Nordic documentation.
2. Trace the board pads to identify SWDIO, SWDCLK, reset (if exposed), ground, and target voltage. Confirm the target voltage with a meter before connecting the probe.
3. Identify the display controller/driver and panel pinout, including the relevant power and reset signals.
4. Check whether OpenEPaperLink has an nRF52811 build target and whether its tag implementation supports this display/controller. If not, porting the board support and display driver will be required.
5. Establish a safe recovery/programming procedure before erasing or writing the existing firmware.

Do not apply 5 V to the MCU or assume that USB, UART, or any particular test pad is a programming interface. Incorrect voltage or pin assignments can damage the tag.

## Investigation status

- [x] Enclosure and product label photographed
- [x] Controller PCB and display FPC connection photographed
- [x] Main MCU identified as Nordic nRF52811
- [x] MCU architecture and memory documented from Nordic specifications
- [ ] Identify PCB revision
- [ ] Identify display controller/driver and panel connection
- [ ] Identify and verify SWD/debug pads and target voltage levels
- [ ] Confirm an OpenEPaperLink nRF52811 target/board implementation
- [ ] Establish and test a verified flashing/recovery procedure

These photos and observations are reference material only; safe programming connections and OpenEPaperLink compatibility have not yet been established.
