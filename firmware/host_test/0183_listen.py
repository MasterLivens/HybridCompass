#!/usr/bin/env python3
"""Listen on the NMEA0183 port (and optionally send a command line to it).

The 0183 UART is the RS-422 port: GPIO40 TX -> adapter RXD, GPIO39 RX <- adapter
TXD, common GND. The firmware emits HDT/HDM/ROT only when a legal heading exists,
GGA whenever the receiver has a position fix, and - with CONFIG_HC_CMD_ENABLE_0183
- answers the same command grammar as UDP/Web/USB on lines that start with a verb.

  python host_test/0183_listen.py COM5 8 "STAT"
  python host_test/0183_listen.py --baud=38400 COM5 8 "SET HOF=12"

The device side rate comes from `SET BAUD0183=` (4800 = marine default); 4800 is
barely enough for HDT/HDM/ROT at the HDT rate plus GGA, so a STAT reply takes a
second or two to drain there.
"""
import sys
import time

import serial

baud = 4800
args = []
for a in sys.argv[1:]:
    if a.startswith("--baud="):
        baud = int(a.split("=", 1)[1])
    else:
        args.append(a)

port = args[0] if args else "COM5"
secs = float(args[1]) if len(args) > 2 else 8.0
cmds = args[2:]

s = serial.Serial(port, baud, timeout=0.3)
print(f"{port} @ {baud} 8N1, listening {secs:.0f} s"
      + (f", sending {len(cmds)} line(s)" if cmds else ""))
t0 = time.time()
buf = b""
sent = False
while time.time() - t0 < secs:
    if cmds and not sent:
        time.sleep(1.0)                     # let a few sentences arrive first
        for c in cmds:
            s.write((c.strip() + "\r\n").encode())
        s.flush()
        sent = True
    d = s.read(512)
    if d:
        print(f"  {time.time() - t0:5.1f}s  [{len(d)} bytes]")
        buf += d
        while b"\n" in buf:
            line, buf = buf.split(b"\n", 1)
            line = line.strip()
            if line:
                print(f"  {time.time() - t0:5.1f}s  {line.decode('ascii', 'replace')}")
    else:
        print("  (no bytes this read)")
s.close()
print(f"total {len(buf)} bytes buffered, partial tail: {buf[:60]!r}")
