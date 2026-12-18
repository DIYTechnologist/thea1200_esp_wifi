#!/usr/bin/env python3
"""
Phase 0 hardware-compatibility test: verify the ESP32 onboard USB-to-UART
bridge enumerates on Fedora and echoes bytes correctly at 115200 8N1.

This talks to the ECHO-TEST firmware build (CONFIG_THEA_ECHO_TEST=y), which
echoes every received byte back unchanged. It deliberately includes binary
payloads and the XON (0x11) / XOFF (0x13) control characters so we can see,
before any PPP work, whether the raw transport is byte-transparent.

Usage:
    python3 test_serial.py /dev/ttyUSB0
    python3 test_serial.py /dev/ttyUSB0 --baud 115200

Requires: pyserial  (pip install pyserial)
"""
import argparse
import sys
import time

try:
    import serial
except ImportError:
    sys.exit("pyserial not installed. Run: pip install pyserial")


def run_case(port, name, payload):
    port.reset_input_buffer()
    port.write(payload)
    port.flush()
    deadline = time.time() + 2.0
    got = bytearray()
    while len(got) < len(payload) and time.time() < deadline:
        chunk = port.read(len(payload) - len(got))
        if chunk:
            got.extend(chunk)
    ok = bytes(got) == payload
    status = "PASS" if ok else "FAIL"
    print(f"  [{status}] {name}: sent {len(payload)} B, got {len(got)} B")
    if not ok:
        print(f"         expected: {payload.hex()}")
        print(f"         received: {bytes(got).hex()}")
    return ok


def main():
    ap = argparse.ArgumentParser(description="ESP32 serial echo compatibility test")
    ap.add_argument("device", help="serial device, e.g. /dev/ttyUSB0")
    ap.add_argument("--baud", type=int, default=115200)
    args = ap.parse_args()

    # IMPORTANT: the ESP32 auto-reset circuit toggles on DTR/RTS. Opening the
    # port may reset the board; give the ROM bootloader + app time to come up.
    try:
        port = serial.Serial(
            args.device, args.baud, timeout=0.2,
            bytesize=8, parity="N", stopbits=1,
            rtscts=False, xonxoff=False,  # raw: we test transparency ourselves
        )
    except serial.SerialException as e:
        sys.exit(f"Could not open {args.device}: {e}")

    print(f"Opened {args.device} @ {args.baud} 8N1 (no flow control)")
    print("Waiting 2s for board to settle after reset...")
    time.sleep(2.0)
    port.reset_input_buffer()

    cases = [
        ("ascii", b"Hello THEA1200\r\n"),
        ("all-byte-values", bytes(range(256))),
        ("xon-xoff", bytes([0x11, 0x13, 0x11, 0x13, 0x00, 0xFF])),
        ("binary-block", bytes([(i * 37 + 11) & 0xFF for i in range(512)])),
    ]

    passed = sum(run_case(port, n, p) for n, p in cases)
    port.close()
    total = len(cases)
    print(f"\n{passed}/{total} cases passed")
    sys.exit(0 if passed == total else 1)


if __name__ == "__main__":
    main()
