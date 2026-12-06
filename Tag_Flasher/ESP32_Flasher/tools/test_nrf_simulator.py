#!/usr/bin/env python3
"""USB protocol smoke test for the C3 FLASHER_SIMULATOR build."""
import sys
import time

import serial

CMD_GET_VERSION = 1
CMD_SELECT_NRF82511 = 61
CMD_READ_INFOPAGE = 80
CMD_READ_FLASH = 81
CMD_WRITE_FLASH = 83
CMD_SIM_DIAGNOSTICS = 99


def packet(command, payload=b""):
    length = len(payload).to_bytes(4, "big")
    body = bytes([command]) + length + payload
    crc = (0xAB34 + sum(body)) & 0xFFFF
    return b"AT" + body + crc.to_bytes(2, "big")


def read_exact(port, count):
    data = bytearray()
    deadline = time.monotonic() + 4
    while len(data) < count and time.monotonic() < deadline:
        chunk = port.read(count - len(data))
        if chunk:
            data.extend(chunk)
    if len(data) != count:
        raise TimeoutError(f"Expected {count} bytes, received {len(data)}")
    return bytes(data)


def response(port, expected_command):
    if read_exact(port, 2) != b"AT":
        raise RuntimeError("Invalid response header")
    command = read_exact(port, 1)[0]
    length_bytes = read_exact(port, 4)
    length = int.from_bytes(length_bytes, "big")
    payload = read_exact(port, length) if length else b""
    received_crc = int.from_bytes(read_exact(port, 2), "big")
    expected_crc = (0xAB34 + command + sum(length_bytes) + sum(payload)) & 0xFFFF
    if received_crc != expected_crc:
        raise RuntimeError(f"CRC mismatch: received {received_crc:04X}, expected {expected_crc:04X}")
    if command != expected_command:
        raise RuntimeError(f"Unexpected response command {command}, expected {expected_command}")
    return payload


def send(port, command, payload=b"", expected=None, chunk_size=32):
    frame = packet(command, payload)

    if chunk_size is None:
        # Single host write: deliberately exercises the unpaced USB receive path.
        port.write(frame)
        port.flush()
    else:
        for offset in range(0, len(frame), chunk_size):
            port.write(frame[offset:offset + chunk_size])
            port.flush()
            time.sleep(0.005)

    return response(port, command if expected is None else expected)


def decode_diagnostics(payload):
    if len(payload) != 96:
        raise RuntimeError(f"Invalid diagnostics payload length: {len(payload)}")
    names = (
        "rx_bytes", "rx_read_calls", "max_available", "max_read",
        "frames_started", "crc_errors", "parser_timeouts",
        "queue_accepted", "queue_full", "commands_processed",
        "parser_state", "parser_expected_len", "parser_data_index",
        "parser_command", "parser_last_byte", "parser_last_gap_ms",
        "timeout_state", "timeout_expected_len", "timeout_data_index",
        "last_read_size", "max_read_gap_ms", "parser_bytes_processed",
        "empty_reads", "single_byte_reads",
    )
    return {
        name: int.from_bytes(payload[index * 4:index * 4 + 4], "little")
        for index, name in enumerate(names)
    }


def main():
    if len(sys.argv) != 2:
        raise SystemExit("Usage: python tools/test_nrf_simulator.py COM7")
    with serial.Serial(sys.argv[1], 115200, timeout=0.15) as port:
        time.sleep(2)
        port.reset_input_buffer()

        version = send(port, CMD_GET_VERSION)
        if len(version) != 4:
            raise RuntimeError("GET_VERSION returned an invalid payload")
        print("Flasher version:", version.hex())

        selected = send(port, CMD_SELECT_NRF82511)
        if selected != b"\x01":
            raise RuntimeError(f"Simulator did not report connected/unlocked: {selected.hex()}")
        initial = send(port, CMD_READ_FLASH)
        if initial[:8] != b"SIMNRF52":
            raise RuntimeError(f"Unexpected simulated flash signature: {initial[:8]!r}")
        send(port, CMD_SELECT_NRF82511)
        info = send(port, CMD_READ_INFOPAGE)
        if info[:7] != b"SIMINFO":
            raise RuntimeError(f"Unexpected simulated info signature: {info[:7]!r}")
        print("PASS: simulated nRF52 selected; flash and info signatures verified")

        # Two adjacent blocks catch accidental re-erasure of the same flash page.
        send(port, CMD_SELECT_NRF82511)
        first = bytes((i * 37 + 11) & 0xFF for i in range(256))
        second = bytes((i * 19 + 7) & 0xFF for i in range(256))
        send(port, CMD_WRITE_FLASH, first)
        send(port, CMD_WRITE_FLASH, second)

        send(port, CMD_SELECT_NRF82511)
        actual = send(port, CMD_READ_FLASH) + send(port, CMD_READ_FLASH)
        if actual != first + second:
            raise RuntimeError("Flash write/read-back verification failed")
        print("PASS: adjacent flash blocks survived page handling and read-back")

        # Exercise addresses beyond the old 64 KiB simulator limit. The nRF52811
        # has 192 KiB of code flash; write through 64 KiB + 512 bytes, then read
        # the complete written range back. Each write is one unpaced 265-byte
        # OEPL frame, matching the official host flasher's write behaviour.
        send(port, CMD_SELECT_NRF82511)
        boundary_blocks = 256 + 2
        expected_boundary_data = bytearray()
        for block_index in range(boundary_blocks):
            block = bytes(
                ((block_index * 256 + byte_index) * 13 + 5) & 0xFF
                for byte_index in range(256)
            )
            expected_boundary_data.extend(block)
            send(port, CMD_WRITE_FLASH, block, chunk_size=None)

        send(port, CMD_SELECT_NRF82511)
        actual_boundary_data = bytearray()
        for _ in range(boundary_blocks):
            actual_boundary_data.extend(send(port, CMD_READ_FLASH))

        if actual_boundary_data != expected_boundary_data:
            mismatch = next(
                index for index, (actual_byte, expected_byte)
                in enumerate(zip(actual_boundary_data, expected_boundary_data))
                if actual_byte != expected_byte
            )
            raise RuntimeError(
                f"Flash verification failed at offset 0x{mismatch:X}: "
                f"got 0x{actual_boundary_data[mismatch]:02X}, "
                f"expected 0x{expected_boundary_data[mismatch]:02X}"
            )
        print("PASS: 64 KiB boundary crossed; 66,048 bytes written and read back")


        # Compare an unpaced 265-byte host write with the chunked path above.
        send(port, CMD_SELECT_NRF82511)
        before = decode_diagnostics(send(port, CMD_SIM_DIAGNOSTICS))
        probe = bytes((i * 13 + 5) & 0xFF for i in range(256))
        single_write_ok = True
        try:
            send(port, CMD_WRITE_FLASH, probe, chunk_size=None)
        except TimeoutError:
            single_write_ok = False
            # Let the firmware's incomplete-frame timeout expire before querying it.
            time.sleep(0.30)

        after = decode_diagnostics(send(port, CMD_SIM_DIAGNOSTICS))
        print("Single-write probe:", "PASS" if single_write_ok else "NO RESPONSE")
        print("USB/parser diagnostic deltas:")
        for name in before:
            print(f"  {name}: {after[name] - before[name]}")


if __name__ == "__main__":
    main()
