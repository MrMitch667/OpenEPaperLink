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


def send(port, command, payload=b"", expected=None):
    frame = packet(command, payload)

    # Send in smaller chunks to test C3 USB CDC reception.
    for offset in range(0, len(frame), 32):
        port.write(frame[offset:offset + 32])
        port.flush()
        time.sleep(0.005)

    return response(port, command if expected is None else expected)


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


if __name__ == "__main__":
    main()
