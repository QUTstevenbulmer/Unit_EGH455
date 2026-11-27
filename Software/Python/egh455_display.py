#!/usr/bin/env python3
"""
egh455_display.py - host library for the EGH455 USB display board (protocol v1).

Runs unchanged on Windows and Raspberry Pi.  Requires: pip install pyserial
Optional: pip install pillow   (for image(), upload_image())

    from egh455_display import Display, RED, WHITE

    with Display() as dev:                     # finds the board automatically
        print(dev.info())
        dev.info_page("Pi status")
        dev.info_line(0, "IP: 192.168.1.20")
        dev.button(0, 20, 200, 200, 50, "Reboot")
        dev.on_button(0, lambda: print("pressed"))
"""

import binascii
import queue
import struct
import threading
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # pragma: no cover
    raise SystemExit("pyserial is not installed. Run:  pip install pyserial")

__all__ = ["Display", "DisplayError", "rgb565", "find_port",
           "BLACK", "WHITE", "RED", "GREEN", "BLUE", "YELLOW", "CYAN", "MAGENTA", "GREY", "ORANGE"]

PROTO_VERSION = 1
MAX_PAYLOAD = 512

# flags
F_RESP, F_EVENT, F_NOREPLY = 0x01, 0x02, 0x04

# commands
PING, GET_INFO, GET_STATUS, SET_LED, RESET, BOOTLOADER = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06
CLEAR, FILL_RECT, PIXELS, LINE, RECT, CIRCLE = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15
BLIT_BEGIN, BLIT_DATA, BLIT_END, BACKLIGHT, ROTATION, SLEEP = 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B
TEXT, INFO_PAGE, INFO_LINE, CONSOLE_WRITE = 0x20, 0x21, 0x22, 0x23
BUTTON_DEFINE, BUTTON_CLEAR, TOUCH_CONFIG = 0x24, 0x25, 0x26
SLOT_INFO, SLOT_ERASE, SLOT_WRITE_BEGIN, SLOT_WRITE_DATA = 0x30, 0x31, 0x32, 0x33
SLOT_WRITE_END, SLOT_READ, SLOT_SHOW = 0x34, 0x35, 0x36
I2C_SCAN, I2C_WRITE, I2C_READ, I2C_WRITE_READ, I2C_CONFIG = 0x40, 0x41, 0x42, 0x43, 0x44
EVT_TOUCH, EVT_BUTTON, EVT_GESTURE, EVT_ERROR = 0x71, 0x72, 0x73, 0x7F

STATUS_NAMES = {
    0: "OK", 1: "BAD_CRC", 2: "UNKNOWN_CMD", 3: "BAD_LEN", 4: "BAD_PARAM", 5: "BUSY",
    6: "I2C_NACK", 7: "I2C_ERROR", 8: "FLASH_ERROR", 9: "NOT_SUPPORTED", 10: "BAD_STATE",
    11: "FRAME_ERROR",
}
RETRYABLE = {1, 5, 11}          # BAD_CRC, BUSY, FRAME_ERROR

FEATURES = {0x01: "display", 0x02: "flash", 0x04: "touch", 0x08: "i2c", 0x10: "backlight_pwm"}
GESTURES = {1: "swipe_up", 2: "swipe_down", 3: "swipe_left", 4: "swipe_right",
            5: "tap", 0x0B: "double_tap", 0x0C: "long_press"}

DEFAULT_VIDS = {0x04D8, 0x03EB}  # Microchip, Atmel


def rgb565(r, g, b):
    """24-bit colour -> RGB565."""
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


BLACK, WHITE = 0x0000, 0xFFFF
RED, GREEN, BLUE = rgb565(255, 0, 0), rgb565(0, 255, 0), rgb565(0, 0, 255)
YELLOW, CYAN, MAGENTA = rgb565(255, 255, 0), rgb565(0, 255, 255), rgb565(255, 0, 255)
GREY, ORANGE = rgb565(128, 128, 128), rgb565(255, 165, 0)


# --------------------------------------------------------------------------- #
# Framing
# --------------------------------------------------------------------------- #
def crc16(data, crc=0xFFFF):
    """CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF). crc16(b'123456789') == 0x29B1
    binascii.crc_hqx is the same CRC, implemented in C."""
    return binascii.crc_hqx(bytes(data), crc)


def crc32(data):
    """zlib/IEEE CRC32 (same as zlib.crc32)."""
    import zlib
    return zlib.crc32(data) & 0xFFFFFFFF


def cobs_encode(data):
    out = bytearray()
    i, n = 0, len(data)
    while True:
        start, code = i, 1
        while i < n and data[i] != 0 and code < 0xFF:
            i += 1
            code += 1
        out.append(code)
        out += data[start:i]
        if i >= n:
            break
        if code != 0xFF:
            i += 1
    return bytes(out)


def cobs_decode(data):
    out = bytearray()
    i, n = 0, len(data)
    while i < n:
        code = data[i]
        i += 1
        if code == 0 or i + code - 1 > n:
            raise ValueError("bad COBS")
        out += data[i:i + code - 1]
        i += code - 1
        if code != 0xFF and i < n:
            out.append(0)
    return bytes(out)


def build_frame(cmd, seq, flags, payload=b""):
    if len(payload) > MAX_PAYLOAD:
        raise ValueError(f"payload {len(payload)} > {MAX_PAYLOAD}")
    f = struct.pack("<BBBH", cmd, seq, flags, len(payload)) + bytes(payload)
    f += struct.pack("<H", crc16(f))
    return cobs_encode(f) + b"\x00"


def parse_frame(decoded):
    """-> (cmd, seq, flags, payload). Raises ValueError on a bad frame."""
    if len(decoded) < 7:
        raise ValueError("short frame")
    cmd, seq, flags, n = struct.unpack_from("<BBBH", decoded)
    if len(decoded) != 7 + n:
        raise ValueError("length mismatch")
    if crc16(decoded[:5 + n]) != struct.unpack_from("<H", decoded, 5 + n)[0]:
        raise ValueError("bad CRC")
    return cmd, seq, flags, decoded[5:5 + n]


# --------------------------------------------------------------------------- #
# Port discovery
# --------------------------------------------------------------------------- #
def find_port(vid=None, pid=None, match=None):
    """Return the board's serial port name, or raise RuntimeError."""
    usb = [p for p in list_ports.comports() if p.vid is not None]
    if vid is not None or pid is not None:
        c = [p for p in usb if (vid is None or p.vid == vid) and (pid is None or p.pid == pid)]
    elif match:
        m = match.lower()
        c = [p for p in usb if m in " ".join(filter(None, [p.product, p.description,
                                                           p.manufacturer, p.serial_number])).lower()]
    else:
        c = [p for p in usb if p.vid in DEFAULT_VIDS] or (usb if len(usb) == 1 else [])
    if len(c) == 1:
        return c[0].device
    if not c:
        raise RuntimeError("EGH455 display not found. Ports: " +
                           (", ".join(p.device for p in list_ports.comports()) or "none"))
    raise RuntimeError("More than one candidate: " + ", ".join(p.device for p in c) +
                       ". Pass port=..., vid/pid=... or match=...")


# --------------------------------------------------------------------------- #
class DisplayError(Exception):
    def __init__(self, cmd, status, msg=None):
        self.cmd, self.status = cmd, status
        super().__init__(msg or f"command 0x{cmd:02X} failed: {STATUS_NAMES.get(status, status)}")


class Display:
    """One EGH455 display board. Thread-safe; events arrive on a callback thread."""

    def __init__(self, port=None, vid=None, pid=None, match=None, timeout=0.5, retries=2):
        self.port = port or find_port(vid, pid, match)
        self.timeout, self.retries = timeout, retries
        self._ser = serial.Serial(self.port, 115200, timeout=0.05, write_timeout=5)
        try:                                    # CDC stacks want DTR; ptys can't set it
            self._ser.dtr = True
            self._ser.rts = True
        except (OSError, serial.SerialException):
            pass
        time.sleep(0.05)
        self._ser.reset_input_buffer()

        self._lock = threading.Lock()           # one command in flight
        self._wlock = threading.Lock()          # serial writes
        self._seq = 0
        self._pending = {}                      # seq -> [Event, result]
        self._plock = threading.Lock()
        self._events = queue.Queue()
        self._running = True
        self.frames_bad = 0

        self._touch_cb = None
        self._gesture_cb = None
        self._button_cbs = {}
        self._any_button_cb = None
        self._error_cb = None

        self._reader = threading.Thread(target=self._read_loop, name="egh455-rx", daemon=True)
        self._reader.start()
        self._dispatcher = threading.Thread(target=self._event_loop, name="egh455-events", daemon=True)
        self._dispatcher.start()

    # ---- lifecycle ----
    def close(self):
        self._running = False
        self._events.put(None)
        try:
            self._reader.join(1)
        finally:
            self._ser.close()

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()

    # ---- low level ----
    def _next_seq(self):
        self._seq = self._seq % 255 + 1         # 1..255, 0 = unknown
        return self._seq

    def _write(self, data):
        # The board receives in multi-packet USB transfers, which only end on a
        # short packet. A write that is an exact multiple of 64 bytes would end
        # on a full packet and sit in the board until more data came, so add
        # one extra 0x00 (an empty frame, ignored by the protocol).
        if len(data) % 64 == 0:
            data = bytes(data) + b"\x00"
        with self._wlock:
            self._ser.write(data)

    def send_raw(self, data):
        """Write raw bytes to the board (for tests)."""
        self._write(data)

    def request(self, cmd, payload=b"", timeout=None, noreply=False):
        """Send one command. Returns the reply data (bytes). Raises DisplayError."""
        timeout = timeout or self.timeout
        if noreply:
            self._write(build_frame(cmd, self._next_seq(), F_NOREPLY, payload))
            return b""
        with self._lock:
            last = None
            for _attempt in range(self.retries + 1):
                seq = self._next_seq()
                slot = [threading.Event(), None]
                with self._plock:
                    self._pending[seq] = slot
                self._write(build_frame(cmd, seq, 0, payload))
                ok = slot[0].wait(timeout)
                with self._plock:
                    self._pending.pop(seq, None)
                if not ok:
                    last = DisplayError(cmd, -1, f"command 0x{cmd:02X}: no reply in {timeout}s")
                    continue
                status, data = slot[1]
                if status == 0:
                    return data
                last = DisplayError(cmd, status)
                if status not in RETRYABLE:
                    break
            raise last

    def _read_loop(self):
        buf = bytearray()
        while self._running:
            try:
                chunk = self._ser.read(self._ser.in_waiting or 1)
            except (serial.SerialException, OSError, TypeError):
                break
            if not chunk:
                continue
            buf += chunk
            while True:
                i = buf.find(0)
                if i < 0:
                    if len(buf) > 2048:         # runaway: no delimiter
                        buf.clear()
                    break
                raw, buf = bytes(buf[:i]), buf[i + 1:]
                if not raw:
                    continue
                try:
                    cmd, seq, flags, payload = parse_frame(cobs_decode(raw))
                except ValueError:
                    self.frames_bad += 1
                    continue
                self._route(cmd, seq, flags, payload)

    def _route(self, cmd, seq, flags, payload):
        if flags & F_RESP:
            with self._plock:
                slot = self._pending.get(seq)
            if slot and payload:
                slot[1] = (payload[0], bytes(payload[1:]))
                slot[0].set()
        elif flags & F_EVENT:
            if cmd == EVT_ERROR and len(payload) >= 3:
                status, ecmd, eseq = payload[0], payload[1], payload[2]
                with self._plock:
                    slot = self._pending.get(eseq) if eseq else None
                if slot:                        # fail the waiting command now
                    slot[1] = (status, b"")
                    slot[0].set()
            self._events.put((cmd, bytes(payload)))

    def _event_loop(self):
        while True:
            ev = self._events.get()
            if ev is None:
                return
            cmd, p = ev
            try:
                if cmd == EVT_TOUCH and self._touch_cb and len(p) >= 5:
                    t, x, y = struct.unpack("<BHH", p[:5])
                    self._touch_cb(("down", "move", "up")[t] if t < 3 else t, x, y)
                elif cmd == EVT_BUTTON and len(p) >= 2:
                    bid, t = p[0], p[1]
                    if t == 0 and bid in self._button_cbs:
                        self._button_cbs[bid]()
                    if self._any_button_cb:
                        self._any_button_cb(bid, "press" if t == 0 else "release")
                elif cmd == EVT_GESTURE and self._gesture_cb and p:
                    self._gesture_cb(GESTURES.get(p[0], p[0]))
                elif cmd == EVT_ERROR and self._error_cb and len(p) >= 3:
                    self._error_cb(STATUS_NAMES.get(p[0], p[0]), p[1], p[2])
            except Exception as e:              # never let a callback kill the thread
                print(f"[egh455] callback error: {e!r}")

    # ---- event registration ----
    def on_touch(self, fn):
        """fn(kind, x, y), kind = 'down' | 'move' | 'up'. Needs touch_config(mode=2)."""
        self._touch_cb = fn

    def on_gesture(self, fn):
        """fn(name), e.g. 'swipe_left', 'double_tap'. Needs touch_config(mode=2)."""
        self._gesture_cb = fn

    def on_button(self, button_id, fn):
        """fn() when button `button_id` is pressed."""
        self._button_cbs[button_id] = fn

    def on_any_button(self, fn):
        """fn(id, 'press' | 'release') for every button event."""
        self._any_button_cb = fn

    def on_error(self, fn):
        """fn(status_name, cmd, seq) for ERROR events (mostly NOREPLY failures)."""
        self._error_cb = fn

    # ---- system ----
    def ping(self, data=b""):
        return self.request(PING, data)

    def info(self):
        d = self.request(GET_INFO)
        proto, ma, mi, pa, hw, w, h, feat, maxp = struct.unpack_from("<BBBBBHHHH", d)
        fid = (d[13] << 16) | (d[14] << 8) | d[15]
        return {
            "protocol": proto, "firmware": f"{ma}.{mi}.{pa}", "hw_rev": hw,
            "width": w, "height": h, "max_payload": maxp,
            "features": [name for bit, name in FEATURES.items() if feat & bit],
            "flash_id": f"{fid:06X}", "uid": d[16:32].hex().upper(),
        }

    def status(self):
        ok, bad, last = struct.unpack("<IIB", self.request(GET_STATUS))
        return {"frames_ok": ok, "frames_bad": bad, "last_error": STATUS_NAMES.get(last, last)}

    def led(self, led, state):
        """state: True/1 on, False/0 off, 'toggle' or 2."""
        state = 2 if state == "toggle" else int(bool(state)) if state in (True, False) else state
        self.request(SET_LED, bytes([led, state]))

    def reset(self):
        self.request(RESET)

    # ---- display ----
    def clear(self, color=BLACK):
        self.request(CLEAR, struct.pack("<H", color))

    def fill_rect(self, x, y, w, h, color):
        self.request(FILL_RECT, struct.pack("<HHHHH", x, y, w, h, color))

    def pixels(self, points):
        """points: iterable of (x, y, color). Sent 85 per frame."""
        pts = list(points)
        for i in range(0, len(pts), 85):
            self.request(PIXELS, b"".join(struct.pack("<HHH", *p) for p in pts[i:i + 85]))

    def pixel(self, x, y, color):
        self.pixels([(x, y, color)])

    def line(self, x0, y0, x1, y1, color):
        self.request(LINE, struct.pack("<HHHHH", x0, y0, x1, y1, color))

    def rect(self, x, y, w, h, color, thickness=1):
        self.request(RECT, struct.pack("<HHHHHB", x, y, w, h, color, thickness))

    def circle(self, cx, cy, r, color, filled=False):
        self.request(CIRCLE, struct.pack("<HHHHB", cx, cy, r, color, int(filled)))

    def blit(self, x, y, w, h, pixels_be, chunk=MAX_PAYLOAD):
        """Draw w*h big-endian RGB565 pixels (bytes) at x,y. Streams without
        waiting per chunk; BLIT_END confirms the count."""
        if len(pixels_be) != w * h * 2:
            raise ValueError(f"need {w * h * 2} bytes, got {len(pixels_be)}")
        self.request(BLIT_BEGIN, struct.pack("<HHHH", x, y, w, h))
        mv = memoryview(pixels_be)
        for i in range(0, len(mv), chunk):
            self.request(BLIT_DATA, bytes(mv[i:i + chunk]), noreply=True)
        return struct.unpack("<I", self.request(BLIT_END, timeout=max(self.timeout, 2.0)))[0]

    def image(self, img, x=0, y=0):
        """Draw a Pillow image (any mode) at x,y."""
        w, h = img.size
        self.blit(x, y, w, h, image_to_rgb565(img))

    def backlight(self, percent):
        self.request(BACKLIGHT, bytes([max(0, min(100, int(percent)))]))

    def rotation(self, rot):
        self.request(ROTATION, bytes([rot]))

    def sleep(self, on=True):
        self.request(SLEEP, bytes([int(on)]))

    # ---- text ----
    def text(self, x, y, s, font=1, fg=WHITE, bg=BLACK, align="left", transparent=False):
        a = {"left": 0, "center": 1, "centre": 1, "right": 2}[align]
        flags = (a << 1) | int(transparent)
        self.request(TEXT, struct.pack("<HHBHHB", x, y, font, fg, bg, flags) + s.encode()[:502])

    def info_page(self, title="", bg=BLACK, fg=WHITE, font=1):
        self.request(INFO_PAGE, struct.pack("<HHB", bg, fg, font) + title.encode()[:507])

    def info_line(self, line, s, fg=WHITE):
        self.request(INFO_LINE, struct.pack("<BH", line, fg) + s.encode()[:509])

    def console(self, s):
        data = s.encode()
        for i in range(0, max(len(data), 1), MAX_PAYLOAD):
            self.request(CONSOLE_WRITE, data[i:i + MAX_PAYLOAD])

    # ---- buttons / touch ----
    def button(self, bid, x, y, w, h, label, fg=WHITE, bg=BLUE, font=1, draw=True, highlight=True):
        flags = int(draw) | (int(highlight) << 1)
        self.request(BUTTON_DEFINE, struct.pack("<BHHHHHHBB", bid, x, y, w, h, fg, bg, font, flags)
                     + label.encode()[:15])

    def button_clear(self, bid=0xFF):
        self.request(BUTTON_CLEAR, bytes([bid]))

    def touch_config(self, mode=1, move_ms=0):
        """mode 0 off, 1 buttons only, 2 buttons + raw touch + gestures."""
        self.request(TOUCH_CONFIG, bytes([mode, move_ms]))

    # ---- flash slots ----
    def slot_info(self, slot):
        valid, fmt, w, h, length, crc = struct.unpack("<BBHHII", self.request(SLOT_INFO, bytes([slot])))
        return {"valid": bool(valid), "format": fmt, "width": w, "height": h, "length": length, "crc32": crc}

    def slot_erase(self, slot):
        self.request(SLOT_ERASE, bytes([slot]), timeout=5.0)

    def slot_upload(self, slot, w, h, pixels_be, chunk=508):
        """Store w*h big-endian RGB565 pixels in a flash slot (0 = boot splash)."""
        if len(pixels_be) != w * h * 2:
            raise ValueError(f"need {w * h * 2} bytes, got {len(pixels_be)}")
        self.request(SLOT_WRITE_BEGIN, struct.pack("<BBHHI", slot, 0, w, h, len(pixels_be)), timeout=5.0)
        for off in range(0, len(pixels_be), chunk):
            self.request(SLOT_WRITE_DATA, struct.pack("<I", off) + pixels_be[off:off + chunk], noreply=True)
        self.request(SLOT_WRITE_END, struct.pack("<I", crc32(pixels_be)), timeout=5.0)

    def upload_image(self, slot, img):
        w, h = img.size
        self.slot_upload(slot, w, h, image_to_rgb565(img))

    def slot_read(self, slot, offset, n):
        out = bytearray()
        while n > 0:
            k = min(n, 511)
            out += self.request(SLOT_READ, struct.pack("<BIH", slot, offset, k))
            offset += k
            n -= k
        return bytes(out)

    def slot_show(self, slot, x=0, y=0):
        self.request(SLOT_SHOW, struct.pack("<BHH", slot, x, y), timeout=2.0)

    # ---- I2C ----
    def i2c_scan(self):
        d = self.request(I2C_SCAN, timeout=2.0)
        return list(d[1:1 + d[0]])

    def i2c_write(self, addr, data):
        self.request(I2C_WRITE, bytes([addr]) + bytes(data))

    def i2c_read(self, addr, n):
        return self.request(I2C_READ, struct.pack("<BH", addr, n))

    def i2c_write_read(self, addr, wdata, n):
        return self.request(I2C_WRITE_READ, struct.pack("<BH", addr, n) + bytes(wdata))

    def i2c_read_reg(self, addr, reg, n=1):
        """Read n bytes starting at an 8-bit register."""
        return self.i2c_write_read(addr, [reg], n)

    def i2c_write_reg(self, addr, reg, data):
        self.i2c_write(addr, bytes([reg]) + bytes(data))

    def i2c_speed(self, khz):
        self.request(I2C_CONFIG, struct.pack("<H", khz))


def image_to_rgb565(img):
    """Pillow image -> big-endian RGB565 bytes."""
    img = img.convert("RGB")
    out = bytearray(img.width * img.height * 2)
    i = 0
    for r, g, b in img.getdata():
        c = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)
        out[i] = c >> 8
        out[i + 1] = c & 0xFF
        i += 2
    return bytes(out)
