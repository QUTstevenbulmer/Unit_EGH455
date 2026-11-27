#!/usr/bin/env python3
"""probe.py - send one PING frame and show exactly what comes back (raw hex)."""
import sys
import time
import serial
import egh455_display as ed

port = sys.argv[1] if len(sys.argv) > 1 else ed.find_port()
s = serial.Serial(port, 115200, timeout=0.1)
s.dtr = True
time.sleep(0.2)
s.reset_input_buffer()

frame = ed.build_frame(ed.PING, 0x42, 0, b"hi")
print("sent:", frame.hex(" "))
s.write(frame)
time.sleep(0.5)
rx = s.read(4096)
print("recv:", rx.hex(" ") if rx else "(nothing)")

if rx == frame:
    print("-> exact echo: the board is still running the LOOPBACK firmware")
elif not rx:
    print("-> no reply: new firmware not answering (see notes)")
else:
    for raw in rx.split(b"\x00"):
        if raw:
            try:
                cmd, seq, flags, p = ed.parse_frame(ed.cobs_decode(raw))
                print(f"-> frame cmd=0x{cmd:02X} seq={seq} flags={flags} payload={p.hex(' ')}")
            except ValueError as e:
                print(f"-> undecodable chunk ({e}): {raw.hex(' ')}")
s.close()
