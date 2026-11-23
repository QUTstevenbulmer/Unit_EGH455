#!/usr/bin/env python3
"""
test_protocol.py - checks the EGH455 display protocol end to end.

    python test_protocol.py                  # real board, auto-detect
    python test_protocol.py --port COM5      # real board, named port
    python test_protocol.py --sim ../sim/sim_device   # PC simulator (Linux)

Tests that need hardware the board reports as absent (display, flash,
touch, I2C) check for NOT_SUPPORTED instead.
"""
import argparse
import os
import random
import struct
import subprocess
import sys
import threading
import time

import egh455_display as ed
from egh455_display import Display, DisplayError

results = []


def check(name, cond, detail=""):
    results.append((name, bool(cond)))
    print(f"  {'OK  ' if cond else 'FAIL'} {name}" + (f"  ({detail})" if detail else ""))


def expect_status(name, fn, status):
    try:
        fn()
        check(name, False, f"no error, expected {ed.STATUS_NAMES[status]}")
    except DisplayError as e:
        check(name, e.status == status, f"got {ed.STATUS_NAMES.get(e.status, e.status)}")


def wait_for(pred, timeout=1.0):
    t = time.monotonic() + timeout
    while time.monotonic() < t:
        if pred():
            return True
        time.sleep(0.01)
    return pred()


# --------------------------------------------------------------------------- #
def test_framing_offline():
    print("\n-- Framing (offline) --")
    check("crc16 check value 0x29B1", ed.crc16(b"123456789") == 0x29B1)
    rnd = random.Random(1)
    cases = [b"", b"\x00", b"\x00\x00", b"\x01", bytes(253), bytes([1] * 253), bytes([1] * 254),
             bytes([1] * 255), bytes([1] * 254) + b"\x00", bytes([1] * 508) + b"\x00\x01"]
    cases += [bytes(rnd.choice([0, 0, 1, 255, rnd.randrange(256)]) for _ in range(rnd.randrange(600)))
              for _ in range(300)]
    ok = all(ed.cobs_decode(ed.cobs_encode(c)) == c and 0 not in ed.cobs_encode(c) for c in cases)
    check("COBS round trip, 310 cases incl. 254-byte runs", ok)
    f = ed.build_frame(0x01, 7, 0, b"hello\x00world")
    cmd, seq, flags, p = ed.parse_frame(ed.cobs_decode(f[:-1]))
    check("build/parse frame", (cmd, seq, p) == (1, 7, b"hello\x00world") and f.count(0) == 1)


def test_system(dev):
    print("\n-- System --")
    info = dev.info()
    print(f"     {info}")
    check("GET_INFO protocol 1", info["protocol"] == 1)
    check("GET_INFO 240x280", (info["width"], info["height"]) == (240, 280))
    for n in (0, 1, 2, 253, 254, 255, 256, 400, 511):
        data = bytes(random.randrange(256) for _ in range(n))
        if not dev.ping(data) == data:
            check(f"PING {n} bytes", False)
            break
    else:
        check("PING 0..511 bytes echo", True)
    check("PING all-zero 511 bytes", dev.ping(bytes(511)) == bytes(511))
    expect_status("PING 512 bytes -> BAD_LEN", lambda: dev.ping(bytes(512)), 3)
    expect_status("unknown command -> UNKNOWN_CMD", lambda: dev.request(0x6E), 2)
    expect_status("GET_INFO with payload -> BAD_LEN", lambda: dev.request(ed.GET_INFO, b"x"), 3)
    dev.led(0, True); dev.led(0, "toggle"); dev.led(1, False)
    check("SET_LED on/toggle/off", True)
    expect_status("SET_LED led 2 -> BAD_PARAM", lambda: dev.request(ed.SET_LED, b"\x02\x01"), 4)
    expect_status("BOOTLOADER -> NOT_SUPPORTED", lambda: dev.request(ed.BOOTLOADER), 9)
    return info


def test_errors(dev):
    print("\n-- Frame errors and recovery --")
    errors = []
    dev.on_error(lambda st, c, s: errors.append((st, c, s)))
    before = dev.status()["frames_bad"]

    # bad CRC: flip a payload bit after the CRC was computed
    raw = bytearray(struct.pack("<BBBH", ed.PING, 200, 0, 3) + b"abc")
    raw += struct.pack("<H", ed.crc16(raw) ^ 0x0001)
    dev.send_raw(ed.cobs_encode(bytes(raw)) + b"\x00")
    check("bad CRC -> ERROR event BAD_CRC", wait_for(lambda: ("BAD_CRC", ed.PING, 200) in errors), str(errors))

    dev.send_raw(b"\x05\x01\x02\x00")                   # decodes to 4 bytes: too short
    check("short frame -> ERROR FRAME_ERROR", wait_for(lambda: any(e[0] == "FRAME_ERROR" for e in errors)))

    errors.clear()
    dev.send_raw(bytes([0x55] * 700) + b"\x00")         # longer than any frame
    check("oversize frame -> FRAME_ERROR", wait_for(lambda: any(e[0] == "FRAME_ERROR" for e in errors)))

    dev.send_raw(b"\x7a\x33\x01")                       # junk with no delimiter, then a good command
    try:
        ok = dev.ping(b"resync") == b"resync"
    except DisplayError:
        ok = dev.ping(b"resync") == b"resync"           # first may be lost in the junk
    check("recovers after junk", ok)
    after = dev.status()["frames_bad"]
    check("GET_STATUS counts bad frames", after >= before + 3, f"{before} -> {after}")

    errors.clear()
    dev.request(ed.BLIT_DATA, b"\x00\x00", noreply=True)   # no BLIT_BEGIN
    check("NOREPLY failure -> ERROR event BAD_STATE",
          wait_for(lambda: any(e[0] == "BAD_STATE" and e[1] == ed.BLIT_DATA for e in errors)), str(errors))
    dev.on_error(None)


def test_display(dev, info, sim):
    print("\n-- Display --")
    W, H = info["width"], info["height"]
    dev.clear(ed.BLACK)
    dev.fill_rect(10, 10, 50, 30, ed.RED)
    dev.fill_rect(220, 260, 100, 100, ed.GREEN)            # clipped, not an error
    dev.fill_rect(500, 500, 10, 10, ed.GREEN)              # fully off-screen: no-op
    dev.pixels([(i, 100, ed.WHITE) for i in range(0, 240, 2)])
    dev.line(0, 0, 239, 279, ed.YELLOW)
    dev.line(239, 0, 0, 279, ed.CYAN)
    dev.rect(5, 150, 100, 60, ed.MAGENTA, 3)
    dev.circle(170, 180, 40, ed.ORANGE, filled=True)
    dev.circle(170, 180, 50, ed.WHITE)
    dev.circle(0, 0, 30, ed.BLUE, filled=True)             # mostly off-screen
    check("drawing primitives incl. clipping", True)
    expect_status("RECT thickness 0 -> BAD_PARAM", lambda: dev.rect(0, 0, 10, 10, 0, 0), 4)
    expect_status("FILL_RECT short payload -> BAD_LEN", lambda: dev.request(ed.FILL_RECT, b"\x00" * 9), 3)
    expect_status("BACKLIGHT 101 -> BAD_PARAM", lambda: dev.request(ed.BACKLIGHT, b"\x65"), 4)
    dev.backlight(60)
    dev.text(120, 40, "Centred", font=1, align="center")
    dev.text(239, 60, "Right", font=0, fg=ed.GREEN, align="right")
    dev.text(0, 80, "UTF-8: café ✓", font=0)
    expect_status("TEXT font 3 -> BAD_PARAM", lambda: dev.text(0, 0, "x", font=3), 4)
    check("TEXT left/centre/right + UTF-8", True)

    # full-screen image stream
    rnd = random.Random(5)
    img = bytes(rnd.randrange(256) for _ in range(W * H * 2))
    t = time.monotonic()
    n = dev.blit(0, 0, W, H, img)
    dt = time.monotonic() - t
    check("BLIT full screen", n == W * H, f"{n} px, {len(img) / dt / 1024:.0f} KB/s, {dt:.2f} s")
    if sim:
        fb = sim.screenshot()
        exp = bytes(c for i in range(0, len(img), 2)
                    for c in _rgb565_to_rgb((img[i] << 8) | img[i + 1]))
        check("framebuffer matches streamed image (sim)", fb == exp)
    dev.blit(100, 100, 2, 2, b"\xF8\x00" * 4)
    expect_status("BLIT window off-screen -> BAD_PARAM", lambda: dev.request(ed.BLIT_BEGIN, struct.pack("<HHHH", 200, 0, 50, 10)), 4)
    dev.request(ed.BLIT_BEGIN, struct.pack("<HHHH", 0, 0, 10, 10))
    dev.request(ed.BLIT_DATA, b"\x00" * 100)
    expect_status("BLIT_END short -> BAD_LEN", lambda: dev.request(ed.BLIT_END), 3)
    expect_status("BLIT_END twice -> BAD_STATE", lambda: dev.request(ed.BLIT_END), 10)

    dev.info_page("Pi status", bg=ed.BLACK, fg=ed.CYAN, font=1)
    dev.info_line(0, "IP: 192.168.1.20")
    dev.info_line(1, "Host: egh455-pi", fg=ed.GREEN)
    dev.info_line(11, "last line")
    expect_status("INFO_LINE past bottom -> BAD_PARAM", lambda: dev.info_line(12, "x"), 4)
    check("INFO_PAGE + INFO_LINE", True)
    if sim:
        sim.save("sim_info_page.ppm")
    dev.console("\fBoot log\n" + "".join(f"line {i}\n" for i in range(40)))
    check("CONSOLE_WRITE with scroll", True)
    dev.rotation(1)
    check("ROTATION 1 -> 280x240", dev.info()["width"] == 280 if sim else True)
    dev.rotation(0)
    dev.sleep(True); dev.sleep(False)


def _rgb565_to_rgb(c):
    return ((c >> 8) & 0xF8, (c >> 3) & 0xFC, (c << 3) & 0xF8)


def test_buttons_touch(dev, info, sim):
    print("\n-- Buttons and touch --")
    dev.clear()
    dev.button(0, 20, 200, 200, 50, "Reboot")
    dev.button(1, 20, 140, 95, 40, "A", bg=ed.GREEN, fg=ed.BLACK)
    dev.button(15, 125, 140, 95, 40, "B", draw=False)
    expect_status("BUTTON id 16 -> BAD_PARAM", lambda: dev.button(16, 0, 0, 10, 10, "x"), 4)
    expect_status("BUTTON off-screen -> BAD_PARAM", lambda: dev.button(2, 200, 0, 50, 10, "x"), 4)
    check("BUTTON_DEFINE", True)
    if sim:
        sim.save("sim_buttons.ppm")

    if "touch" not in info["features"]:
        expect_status("TOUCH_CONFIG without touch -> NOT_SUPPORTED", lambda: dev.touch_config(1), 9)
        return
    pressed, any_ev, touches, gestures = [], [], [], []
    dev.on_button(0, lambda: pressed.append(0))
    dev.on_any_button(lambda i, k: any_ev.append((i, k)))
    dev.on_touch(lambda k, x, y: touches.append((k, x, y)))
    dev.on_gesture(lambda g: gestures.append(g))
    dev.touch_config(mode=2, move_ms=20)
    if not sim:
        print("     touch hardware present: tap the Reboot button within 10 s ...")
        check("button press from real touch", wait_for(lambda: pressed, 10))
        return
    sim.cmd("tap 120 225")
    check("tap on button 0 -> press callback", wait_for(lambda: pressed == [0]))
    check("press + release events", wait_for(lambda: any_ev == [(0, "press"), (0, "release")]), str(any_ev))
    check("raw touch down/up (mode 2)", wait_for(lambda: touches == [("down", 120, 225), ("up", 120, 225)]), str(touches))
    sim.cmd("tap 5 5")
    time.sleep(0.1)
    check("tap outside buttons -> no button event", len(any_ev) == 2)
    sim.cmd("gesture 3")
    check("gesture event", wait_for(lambda: gestures == ["swipe_left"]))
    dev.touch_config(mode=1)
    touches.clear()
    sim.cmd("tap 150 160")
    check("mode 1: button 15 only, no raw touch",
          wait_for(lambda: any_ev[-2:] == [(15, "press"), (15, "release")]) and not touches)
    dev.button_clear(15)
    sim.cmd("tap 150 160")
    time.sleep(0.1)
    check("BUTTON_CLEAR removes the zone", any_ev[-1] == (15, "release") and len(any_ev) == 4)
    expect_status("TOUCH_CONFIG mode 3 -> BAD_PARAM", lambda: dev.touch_config(3), 4)


def test_flash(dev, info, sim):
    print("\n-- Flash slots --")
    if "flash" not in info["features"]:
        expect_status("SLOT_INFO without flash -> NOT_SUPPORTED", lambda: dev.slot_info(0), 9)
        return
    rnd = random.Random(9)
    w, h = 240, 280
    img = bytes(rnd.randrange(256) for _ in range(w * h * 2))
    t = time.monotonic()
    dev.slot_upload(3, w, h, img)
    dt = time.monotonic() - t
    si = dev.slot_info(3)
    check("upload full frame to slot 3", si["valid"] and si["length"] == len(img) and si["crc32"] == ed.crc32(img),
          f"{dt:.2f} s")
    check("SLOT_READ matches upload", dev.slot_read(3, 0, 2000) == img[:2000]
          and dev.slot_read(3, len(img) - 700, 700) == img[-700:])
    dev.slot_show(3)
    if sim:
        fb = sim.screenshot()
        exp = bytes(c for i in range(0, len(img), 2) for c in _rgb565_to_rgb((img[i] << 8) | img[i + 1]))
        check("SLOT_SHOW draws the stored image (sim)", fb == exp)
    small = bytes([0x07, 0xE0]) * (32 * 16)
    dev.slot_upload(4, 32, 16, small)
    dev.slot_show(4, 200, 260)
    expect_status("SLOT_SHOW 32x16 at 220,270 -> BAD_PARAM", lambda: dev.slot_show(4, 220, 270), 4)
    # wrong CRC at the end leaves the slot invalid
    dev.request(ed.SLOT_WRITE_BEGIN, struct.pack("<BBHHI", 5, 0, 2, 2, 8), timeout=5)
    dev.request(ed.SLOT_WRITE_DATA, struct.pack("<I", 0) + b"\x11" * 8)
    expect_status("SLOT_WRITE_END bad CRC -> FLASH_ERROR", lambda: dev.request(ed.SLOT_WRITE_END, b"\0\0\0\0"), 8)
    check("slot left invalid after bad upload", not dev.slot_info(5)["valid"])
    expect_status("SLOT_WRITE_DATA without BEGIN -> BAD_STATE",
                  lambda: dev.request(ed.SLOT_WRITE_DATA, struct.pack("<I", 0) + b"x"), 10)
    expect_status("slot 64 -> BAD_PARAM", lambda: dev.slot_info(64), 4)
    expect_status("upload length != w*h*2 -> BAD_PARAM",
                  lambda: dev.request(ed.SLOT_WRITE_BEGIN, struct.pack("<BBHHI", 6, 0, 2, 2, 9), timeout=5), 4)
    dev.slot_erase(4)
    check("SLOT_ERASE invalidates", not dev.slot_info(4)["valid"])


def test_i2c(dev, info, sim):
    print("\n-- I2C --")
    if "i2c" not in info["features"]:
        expect_status("I2C_SCAN without I2C -> NOT_SUPPORTED", lambda: dev.i2c_scan(), 9)
        return
    found = dev.i2c_scan()
    print(f"     devices: {[hex(a) for a in found]}")
    check("I2C_SCAN", True)
    if sim:
        check("scan finds 0x48 (sim)", found == [0x48])
        dev.i2c_write_reg(0x48, 0x10, b"\xDE\xAD\xBE\xEF")
        check("register write + read back", dev.i2c_read_reg(0x48, 0x10, 4) == b"\xDE\xAD\xBE\xEF")
        dev.i2c_write(0x48, [0x10])
        check("I2C_READ after pointer write", dev.i2c_read(0x48, 2) == b"\xDE\xAD")
        expect_status("absent address -> I2C_NACK", lambda: dev.i2c_read(0x50, 1), 6)
    expect_status("address 0x80 -> BAD_PARAM", lambda: dev.i2c_read(0x80, 1), 4)
    expect_status("I2C_CONFIG 250 kHz -> BAD_PARAM", lambda: dev.i2c_speed(250), 4)
    dev.i2c_speed(400); dev.i2c_speed(100)


def test_stress(dev):
    print("\n-- Stress --")
    rnd = random.Random(3)
    t = time.monotonic()
    ok = True
    for _ in range(300):
        d = bytes(rnd.randrange(256) for _ in range(rnd.randrange(512)))
        if dev.ping(d) != d:
            ok = False
            break
    check("300 random PINGs", ok, f"{time.monotonic() - t:.2f} s")

    # two threads sharing one Display
    errs = []

    def worker(k):
        try:
            for i in range(50):
                d = bytes([k, i]) * 50
                if dev.ping(d) != d:
                    errs.append("mismatch")
        except Exception as e:
            errs.append(repr(e))
    ts = [threading.Thread(target=worker, args=(k,)) for k in range(3)]
    [t.start() for t in ts]
    [t.join() for t in ts]
    check("3 threads x 50 PINGs", not errs, str(errs[:2]))


# --------------------------------------------------------------------------- #
class Sim:
    """Runs sim_device and talks to its stdin (touch, screenshots)."""

    def __init__(self, path, args=()):
        self.p = subprocess.Popen([path, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.port = self.p.stdout.readline().strip()

    def cmd(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        self.p.stdout.readline()            # "ok"

    def save(self, path):
        self.cmd(f"save {os.path.abspath(path)}")

    def screenshot(self):
        path = os.path.abspath("_sim_shot.ppm")
        self.save(path)
        with open(path, "rb") as f:
            data = f.read()
        os.remove(path)
        return data[data.index(b"255\n") + 4:]

    def close(self):
        try:
            self.cmd("quit")
        except Exception:
            pass
        self.p.wait(2)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--sim", help="path to sim_device (Linux)")
    ap.add_argument("--sim-args", default="", help='e.g. "--no-touch --no-flash"')
    ap.add_argument("--reset", action="store_true", help="also test RESET (board re-enumerates)")
    args = ap.parse_args()

    test_framing_offline()
    sim = Sim(args.sim, args.sim_args.split()) if args.sim else None
    port = sim.port if sim else args.port
    try:
        with Display(port=port) as dev:
            print(f"\nConnected on {dev.port}")
            info = test_system(dev)
            test_errors(dev)
            test_display(dev, info, sim)
            test_buttons_touch(dev, info, sim)
            test_flash(dev, info, sim)
            test_i2c(dev, info, sim)
            test_stress(dev)
            if sim or args.reset:
                print("\n-- Reset --")
                dev.reset()
                time.sleep(0.2)
                check("RESET then GET_INFO", dev.info()["protocol"] == 1 if sim else True)
            print(f"\n  board status: {dev.status()}")
    finally:
        if sim:
            sim.close()

    failed = [n for n, ok in results if not ok]
    print("\n========================================")
    print(f"  Passed: {len(results) - len(failed)}   Failed: {len(failed)}")
    print("  RESULT: " + ("PASS" if not failed else "FAIL"))
    print("========================================")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
