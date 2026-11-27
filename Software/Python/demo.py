#!/usr/bin/env python3
"""
demo.py - something to look at on the EGH455 display.

    python demo.py            (auto-detect)
    python demo.py --port COM5

Splash -> colour bars -> shapes and text -> a Pillow image (if installed)
-> live status page with this computer's IP and a clock (Ctrl+C to stop).
"""
import argparse
import datetime
import platform
import socket
import time

from egh455_display import (Display, rgb565, BLACK, WHITE, RED, GREEN, BLUE,
                            YELLOW, CYAN, MAGENTA, GREY, ORANGE)

QUT_NAVY = rgb565(0, 60, 113)


def local_ip():
    """IP of the interface used for outgoing traffic (no packets are sent)."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect(("10.255.255.255", 1))
        return s.getsockname()[0]
    except OSError:
        return "127.0.0.1"
    finally:
        s.close()


def colour_bars(d):
    for i, c in enumerate([WHITE, YELLOW, CYAN, GREEN, MAGENTA, RED, BLUE, BLACK]):
        d.fill_rect(i * 30, 0, 30, 280, c)
    d.text(120, 130, " colour bars ", font=1, fg=WHITE, bg=BLACK, align="center")


def shapes(d):
    d.clear(QUT_NAVY)
    d.text(120, 16, "EGH455", font=2, fg=WHITE, bg=QUT_NAVY, align="center")
    d.circle(70, 120, 40, ORANGE, filled=True)
    d.circle(70, 120, 46, WHITE)
    d.rect(130, 82, 80, 76, YELLOW, thickness=3)
    d.line(130, 82, 209, 157, CYAN)
    d.line(209, 82, 130, 157, CYAN)
    for i in range(6):
        d.fill_rect(20 + i * 35, 190, 28, 28, rgb565(40 * i, 255 - 40 * i, 128))
    d.text(120, 236, "font 0 (6x8): small print", font=0, fg=GREY, bg=QUT_NAVY, align="center")
    d.text(120, 250, "font 1: Hello host", font=1, fg=WHITE, bg=QUT_NAVY, align="center")


def pillow_image(d):
    try:
        from PIL import Image, ImageDraw
    except ImportError:
        print("  (pillow not installed - skipping image)")
        return
    img = Image.new("RGB", (240, 280))
    px = img.load()
    for y in range(280):
        for x in range(240):
            px[x, y] = (x * 255 // 239, y * 255 // 279, 255 - x * 255 // 239)
    dr = ImageDraw.Draw(img)
    dr.ellipse([40, 60, 200, 220], outline=(255, 255, 255), width=4)
    dr.text((70, 130), "drawn by Pillow", fill=(255, 255, 255))
    t = time.monotonic()
    d.image(img)
    print(f"  full-screen image in {time.monotonic() - t:.2f} s")


def status_page(d):
    d.info_page("Host status", bg=BLACK, fg=CYAN, font=1)
    d.info_line(0, f"Host: {socket.gethostname()}"[:29])
    d.info_line(1, f"IP:   {local_ip()}", fg=GREEN)
    d.info_line(2, f"OS:   {platform.system()} {platform.release()}"[:29])
    d.info_line(3, f"Py:   {platform.python_version()}")
    info = d.info()
    d.info_line(5, f"Board fw {info['firmware']}", fg=GREY)
    d.info_line(6, f"UID {info['uid'][:12]}", fg=GREY)
    print("  live clock - Ctrl+C to stop")
    try:
        while True:
            now = datetime.datetime.now()
            d.info_line(9, now.strftime("%H:%M:%S"), fg=YELLOW)
            d.info_line(10, now.strftime("%a %d %b %Y"), fg=WHITE)
            time.sleep(1 - (time.time() % 1))
    except KeyboardInterrupt:
        pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--pause", type=float, default=2.5, help="seconds per screen")
    args = ap.parse_args()

    with Display(port=args.port) as d:
        info = d.info()
        print(f"Connected: fw {info['firmware']}, features {info['features']}")
        if "display" not in info["features"]:
            print("This firmware has no display driver (needs 0.3.0 or later).")
            return
        d.backlight(100)
        for name, fn in [("colour bars", colour_bars), ("shapes and text", shapes),
                         ("image", pillow_image)]:
            print(name)
            fn(d)
            time.sleep(args.pause)
        print("status page")
        status_page(d)


if __name__ == "__main__":
    main()
