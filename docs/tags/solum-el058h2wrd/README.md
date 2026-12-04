# SOLUM Newton M3 5.85-inch tag

Hardware investigation photos and notes for the SOLUM Newton M3 5.85-inch BWR tag, model `EL058H2WRD`.

## Identification

The enclosure/display marking identifies this unit as model `EL058H2WRD` (FCC ID `2AFWN-EL058H2WRD`). The display bezel is marked `M3 5.85" NEWTON BWR Normal`.

## PCB observations

The newly added PCB photograph ([PXL_20261204_102817378.jpg](./PXL_20261204_102817378.jpg)) shows the component side of the tag's controller board.

- **Main IC:** A square, fine-pitch QFN-style IC is fitted near the centre-right of the board. Its top marking is not legible enough in this photograph to identify the manufacturer or exact part number. An earlier visual reading suggested something resembling `n528`, but this remains unconfirmed.
- **Clock component:** A nearby component is marked `32.000`, consistent with a 32 MHz crystal/oscillator. Its exact type and connection to the main IC have not been verified.
- **Display interface:** The display connects through a fine-pitch FPC connector. The flex has several labelled test points (`TEST1` through `TEST4`).
- **Additional test pads:** Multiple exposed pads are present on the PCB, including groups near the board edges and around the main IC. Their signals and purpose are unknown.
- **Board identification:** A small silkscreen marking is visible near the lower-right edge of the PCB, but its orientation/meaning is not clear enough to treat as a confirmed board revision.

The photograph does **not** establish that the controller is an nRF52811, ESP32-H2, or any other specific MCU. It also does not identify a confirmed SWD, UART, USB, or other programming pinout. Do not connect a programmer based only on the visible test pads.

## OpenEPaperLink compatibility and flashing

Firmware compatibility is **not established**. Before selecting a firmware target or attempting to flash:

1. Obtain a sharp, well-lit macro photograph of the main IC marking, ideally with the IC surface cleaned and the camera perpendicular to it.
2. Identify the MCU from its complete top marking and verify the exact package/part number against the manufacturer's documentation.
3. Trace and verify the programming/debug pads (including signal names, ground, and target voltage) with continuity measurements and appropriate test equipment.
4. Identify the display controller/driver and panel pinout, then determine whether the existing OpenEPaperLink firmware supports that controller and panel.

Do not assume that a similar-looking nRF52 or ESP32 board is a compatible firmware target. Incorrect voltage or pin assignments can damage the tag.

## Investigation status

- [x] Enclosure and product label photographed
- [x] Controller PCB and display FPC connection photographed
- [x] Main IC package and nearby clock component located
- [ ] Confirm exact MCU part number
- [ ] Identify PCB revision
- [ ] Identify display controller/driver and panel connection
- [ ] Identify and verify programming/debug pads and voltage levels
- [ ] Establish OpenEPaperLink tag firmware compatibility
- [ ] Document a verified flashing procedure

These photos and observations are reference material only; no firmware compatibility or safe flashing procedure has been established yet.
