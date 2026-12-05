# ESP32 Tag Flasher

## ESP32-C3 safe simulator

The `C3_Tag_Flasher` PlatformIO environment enables `FLASHER_SIMULATOR` by default. In this mode the USB command protocol is exercised against an in-memory nRF52 model instead of a physical tag.

**No tag should be connected during simulator testing.** The simulator does not instantiate `nrfswd`, configure SWD GPIOs, or issue SWD transactions. nRF52 select reports a connected, unlocked target. It provides 64 KiB of simulated flash and 4 KiB of simulated info memory, supports reads, writes, page erases, and erase commands, and starts with recognizable `SIMNRF52` / `SIMINFO` signatures.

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

The test selects the simulated nRF52, checks its initial signature, writes test blocks, reselects the target to reset the read/write offset, and verifies the written data. It also sends a normal 265-byte OEPL flash-write frame in one host write to exercise the same framing used by the PC flasher.

### USB receive and command execution\n\nOn the C3, USB reception and flasher-command execution run independently. The high-priority USB task continuously drains the USB Serial/JTAG receive buffer and feeds the OEPL frame parser; a lower-priority command task performs SWD operations and sends acknowledgements. This prevents a slow erase/write operation from stopping USB reception. The existing OEPL frame format, command IDs, checksums, and response format are unchanged.\n\nThe intended PC-side tool is the existing `OEPL-Flasher.py`; it should not need a C3-specific protocol or modification. The simulator smoke test is a transport regression test, not a substitute for running the official host flasher end-to-end.\n\n### Building for a physical nRF52 tag

The simulator is deliberately enabled by default on C3 to make the first test safe. Only after the USB protocol tests pass, remove `-D FLASHER_SIMULATOR` from the `C3_Tag_Flasher` environment in `platformio.ini`, rebuild, and upload. That produces the hardware SWD backend. The physical build requires the target to be wired to the configured SWDIO/SWDCLK pins and powered appropriately.

Do not use the simulator test result as evidence that SWD electrical wiring or real-device flash operations work. Perform initial hardware tests on a sacrificial/recoverable tag, and keep a known-good backup.
