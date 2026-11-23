#!/usr/bin/env python3
"""
USB CDC loopback test - runs unchanged on Windows and Raspberry Pi (Linux).

Finds the board's virtual COM port, then checks that everything sent
comes back unchanged (firmware must echo received bytes).

Requires:  pip install pyserial

Usage examples:
    python test_usb_loopback.py                         # auto-detect
    python test_usb_loopback.py --list                  # show all serial ports
    python test_usb_loopback.py --port COM7             # Windows, explicit port
    python test_usb_loopback.py --port /dev/ttyACM0     # Pi, explicit port
    python test_usb_loopback.py --vid 04D8 --pid 000A
    python test_usb_loopback.py --match "LCD"           # match product/description text
    python test_usb_loopback.py --bulk 200000           # bigger throughput test
"""

import argparse
import os
import platform
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:
    print("pyserial is not installed. Run:  pip install pyserial")
    sys.exit(2)

# USB vendor IDs we treat as "probably our board" when auto-detecting.
DEFAULT_VIDS = {
    0x04D8: "Microchip",
    0x03EB: "Atmel/Microchip",
}

# Packet sizes chosen to hit USB full-speed boundaries (64-byte bulk packets).
# 63/64/65 and 127/128/129 catch zero-length-packet (ZLP) handling bugs,
# which are a classic cause of hangs on Linux/Pi but not Windows (or vice versa).
SIZES = [1, 2, 8, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257, 511, 512, 513, 1000]


# --------------------------------------------------------------------------- #
# Port discovery
# --------------------------------------------------------------------------- #
def describe(p):
    vid = f"{p.vid:04X}" if p.vid is not None else "----"
    pid = f"{p.pid:04X}" if p.pid is not None else "----"
    return (f"{p.device:<16} VID:PID={vid}:{pid}  "
            f"mfr='{p.manufacturer or ''}'  product='{p.product or ''}'  "
            f"desc='{p.description or ''}'  sn='{p.serial_number or ''}'")


def list_all_ports():
    ports = sorted(list_ports.comports(), key=lambda p: p.device)
    if not ports:
        print("No serial ports found.")
    for p in ports:
        print("  " + describe(p))


def find_port(args):
    ports = list(list_ports.comports())

    # Only consider USB devices (ignores Pi's onboard UARTs like ttyAMA0/ttyS0).
    usb_ports = [p for p in ports if p.vid is not None]

    if args.vid is not None or args.pid is not None:
        cands = [p for p in usb_ports
                 if (args.vid is None or p.vid == args.vid)
                 and (args.pid is None or p.pid == args.pid)]
        reason = "matching --vid/--pid"
    elif args.match:
        needle = args.match.lower()
        cands = [p for p in usb_ports
                 if needle in " ".join(filter(None, [p.product, p.description,
                                                     p.manufacturer, p.serial_number])).lower()]
        reason = f"matching text '{args.match}'"
    else:
        cands = [p for p in usb_ports if p.vid in DEFAULT_VIDS]
        reason = "with a Microchip/Atmel USB vendor ID"
        if not cands and len(usb_ports) == 1:
            cands = usb_ports
            reason = "(only USB serial device present)"

    if len(cands) == 1:
        print(f"Found board {reason}:")
        print("  " + describe(cands[0]))
        return cands[0].device

    if not cands:
        print(f"No USB serial device found {reason}.")
    else:
        print(f"More than one device found {reason}:")
        for p in cands:
            print("  " + describe(p))
        print("Pick one with --port, or narrow it with --vid/--pid/--match.")

    print("\nAll serial ports on this machine:")
    list_all_ports()
    return None


# --------------------------------------------------------------------------- #
# Loopback helpers
# --------------------------------------------------------------------------- #
def read_exact(ser, n, timeout):
    """Read exactly n bytes or give up after timeout seconds."""
    buf = bytearray()
    deadline = time.monotonic() + timeout
    while len(buf) < n and time.monotonic() < deadline:
        chunk = ser.read(n - len(buf))
        if chunk:
            buf.extend(chunk)
    return bytes(buf)


def make_pattern(size, seed):
    # Deterministic but non-repeating-looking data; includes 0x00, 0x0A, 0x0D, 0xFF.
    return bytes(((i * 7 + seed * 13) & 0xFF) for i in range(size))


def first_mismatch(sent, got):
    for i, (a, b) in enumerate(zip(sent, got)):
        if a != b:
            return i
    return min(len(sent), len(got))


def echo_once(ser, data, timeout):
    ser.write(data)
    ser.flush()
    got = read_exact(ser, len(data), timeout)
    return got


# --------------------------------------------------------------------------- #
# Tests
# --------------------------------------------------------------------------- #
def run_tests(port, args):
    print(f"\nOpening {port} ...")
    try:
        ser = serial.Serial(port, baudrate=115200, timeout=0.05, write_timeout=2)
    except serial.SerialException as e:
        print(f"FAIL: could not open port: {e}")
        if platform.system() == "Linux":
            print("Hint (Pi): add yourself to the dialout group:  "
                  "sudo usermod -aG dialout $USER   then log out/in.")
        return False

    # Many CDC stacks only start sending once the host asserts DTR.
    ser.dtr = True
    ser.rts = True
    time.sleep(0.2)
    ser.reset_input_buffer()

    passed = failed = 0

    # 1. Fixed sizes around USB packet boundaries
    print("\n-- Packet-boundary tests --")
    for i, size in enumerate(SIZES):
        data = make_pattern(size, i)
        got = echo_once(ser, data, args.timeout)
        if got == data:
            passed += 1
            print(f"  {size:>5} bytes  OK")
        else:
            failed += 1
            pos = first_mismatch(data, got)
            print(f"  {size:>5} bytes  FAIL  (got {len(got)} bytes, first difference at byte {pos})")
            ser.reset_input_buffer()

    # 2. Random data
    print("\n-- Random data tests --")
    for i in range(args.random):
        size = 1 + int.from_bytes(os.urandom(2), "little") % 1024  # 1..1024
        data = os.urandom(size)
        got = echo_once(ser, data, args.timeout)
        if got == data:
            passed += 1
        else:
            failed += 1
            print(f"  random #{i}: {size} bytes FAIL (got {len(got)})")
            ser.reset_input_buffer()
    print(f"  {args.random} random packets done")

    # 3. Bulk throughput (send in chunks, read each back before the next)
    print(f"\n-- Bulk throughput test ({args.bulk} bytes, {args.chunk}-byte chunks) --")
    total = 0
    bulk_ok = True
    t0 = time.monotonic()
    while total < args.bulk:
        n = min(args.chunk, args.bulk - total)
        data = make_pattern(n, total & 0xFF)
        got = echo_once(ser, data, args.timeout)
        if got != data:
            bulk_ok = False
            print(f"  FAIL at offset {total}: got {len(got)}/{n} bytes")
            break
        total += n
    elapsed = time.monotonic() - t0
    if bulk_ok:
        passed += 1
        rate = (total * 2) / elapsed / 1024 if elapsed > 0 else 0
        print(f"  OK  {total} bytes echoed in {elapsed:.2f} s  "
              f"(~{total / elapsed / 1024:.1f} KB/s each way, {rate:.1f} KB/s total)")
    else:
        failed += 1

    ser.close()

    print("\n========================================")
    print(f"  Passed: {passed}   Failed: {failed}")
    print("  RESULT: " + ("PASS" if failed == 0 else "FAIL"))
    print("========================================")
    return failed == 0


# --------------------------------------------------------------------------- #
def main():
    ap = argparse.ArgumentParser(description="USB CDC loopback test (Windows + Pi)")
    ap.add_argument("--port", help="serial port, e.g. COM7 or /dev/ttyACM0")
    ap.add_argument("--vid", type=lambda s: int(s, 16), help="USB vendor ID in hex, e.g. 04D8")
    ap.add_argument("--pid", type=lambda s: int(s, 16), help="USB product ID in hex")
    ap.add_argument("--match", help="text to match in product/description/manufacturer")
    ap.add_argument("--list", action="store_true", help="list all serial ports and exit")
    ap.add_argument("--timeout", type=float, default=1.0, help="per-packet echo timeout (s)")
    ap.add_argument("--random", type=int, default=50, help="number of random-size packets")
    ap.add_argument("--bulk", type=int, default=100_000, help="bytes for throughput test")
    ap.add_argument("--chunk", type=int, default=512, help="chunk size for throughput test")
    args = ap.parse_args()

    print(f"Host: {platform.system()} {platform.release()} ({platform.machine()}), "
          f"Python {platform.python_version()}, pyserial {serial.__version__}")

    if args.list:
        list_all_ports()
        return 0

    port = args.port or find_port(args)
    if not port:
        return 1

    return 0 if run_tests(port, args) else 1


if __name__ == "__main__":
    sys.exit(main())