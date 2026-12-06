# ESP32 Tag Flasher

## ESP32-C3 safe simulator

The `C3_Tag_Flasher` PlatformIO environment enables `FLASHER_SIMULATOR` by default. In this mode the USB command protocol is exercised against an in-memory nRF52 model instead of a physical tag.

**No tag should be connected during simulator testing.** The simulator does not instantiate `nrfswd`, configure SWD GPIOs, or issue SWD transactions. nRF52 select reports a connected, unlocked target. It models the nRF52811's 192 KiB of code flash and 4 KiB of info memory, supports reads, writes, page erases, and erase commands, and starts with recognizable `SIMNRF52` / `SIMINFO` signatures.

Build and upload from this directory:

```sh
pio run -e C3_Tag_Flasher
pio run -e C3_Tag_Flasher -t upload
```

Connect the C3 to the PC over USB. Find its COM port, then run the protocol smoke test (requires Python and `pyserial`):

```sh
python -m pip install pyserial
python tools/test_nrf_simulator.py COM7
```

The test selects the simulated nRF52, checks its initial signature, writes test blocks, and verifies the written data. It writes and reads back 66,048 bytes, crossing the 64 KiB address boundary that previously limited the simulator. The test also sends normal 265-byte OEPL flash-write frames in single host writes to exercise the same framing used by the PC flasher.

### USB receive and command execution

On the C3, USB reception and flasher-command execution run independently. The high-priority USB task drains the interrupt-fed HWCDC receive queue using non-blocking bulk reads. The C3 RX queue is increased from the Arduino default of 256 bytes to 1024 bytes before USB startup. A lower-priority command task performs SWD operations and sends acknowledgements. This prevents a slow erase/write operation from stopping USB reception. The existing OEPL frame format, command IDs, checksums, and response format are unchanged.

The intended PC-side tool is the existing `OEPL-Flasher.py`; it should not need a C3-specific protocol or modification. The simulator smoke test is a transport regression test, not a substitute for running the official host flasher end-to-end.

### Building for a physical nRF52 tag

The simulator is deliberately enabled by default on C3 to make the first test safe. Only after the USB protocol tests pass, remove `-D FLASHER_SIMULATOR` from the `C3_Tag_Flasher` environment in `platformio.ini`, rebuild, and upload. That produces the hardware SWD backend. The physical build requires the target to be wired to the configured SWDIO/SWDCLK pins and powered appropriately.

Do not use the simulator test result as evidence that SWD electrical wiring or real-device flash operations work. Perform initial hardware tests on a sacrificial/recoverable tag, and keep a known-good backup.
