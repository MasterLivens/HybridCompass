#!/usr/bin/env python3
"""Talk to the board over its LOG port - no network needed.

The firmware runs a command REPL on the console (CONFIG_HC_CMD_ENABLE_CONSOLE=y), i.e.
the same USB-Serial/JTAG port the logs come out of. This script is the scripted version
of typing: it sends command lines and prints everything the board answers, log noise and
all, up to the next 'HC> ' prompt.

    python host_test/serial_cmd.py COM6 IP
    python host_test/serial_cmd.py COM6 "WIFI MODE=STA" "IP" "NET"
    python host_test/serial_cmd.py COM6 --reset 20            # watch the boot log only
    python host_test/serial_cmd.py COM6 --raw "STAT"          # no prompt waiting

Why this exists: a soft-AP-role board is not on the LAN, so udp/18101 is unreachable and
USB is the only wire left. It is also the reason you never have to rebuild to change a
Wi-Fi role - and you must not try to: the role lives in NVS, and NVS beats
sdkconfig.defaults, so a new image does not change it.

pyserial/esptool come from the ESP-IDF virtualenv:

    %IDF_TOOLS_PATH%\\python\\v6.1\\venv\\Scripts\\python.exe host_test/serial_cmd.py COM6 IP
"""
import re
import sys
import time

import serial

ANSI = re.compile(r"\x1b\[[0-9;]*m")


def open_port(port):
    s = serial.Serial()
    s.port = port
    s.baudrate = 115200
    s.timeout = 0.2
    s.dtr = False            # do not pulse EN/GPIO0: opening must not reset the target
    s.rts = False
    s.open()
    return s


def hard_reset(port):
    import esptool
    for _ in range(4):
        try:
            dev = esptool.ESPLoader.detect_chip(port, connect_mode="default", try_detect=True)
            dev.hard_reset()
            dev._port.close()
            return True
        except Exception:
            time.sleep(0.4)
    return False


def drain(s, secs, upto_prompt, out):
    """Read for up to `secs`; stop early once the REPL prompt shows up."""
    end = time.time() + secs
    got = []
    while time.time() < end:
        d = s.read(4096)
        if d:
            txt = ANSI.sub("", d.decode("utf-8", "replace"))
            got.append(txt)
            out.append(txt)
            if upto_prompt and got[-1].rstrip().endswith("HC> "):
                break
    return "".join(got)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    port = sys.argv[1]
    args = sys.argv[2:]
    reset = "--reset" in args
    raw = "--raw" in args
    cmds = [a for a in args if not a.startswith("--")]

    if reset:
        if not hard_reset(port):
            print("could not reset the target")
        time.sleep(0.2)

    s = open_port(port)
    transcript = []
    drain(s, 0.3, False, transcript)          # whatever is already in flight

    for cmd in cmds:
        s.write((cmd.strip() + "\r").encode())
        s.flush()
        tail = drain(s, 3.5 if not raw else 0.8, not raw, transcript)
        if not tail.strip():
            print(f"--- {cmd}\n    (no reply: old firmware without the console REPL? "
                  f"CONFIG_HC_CMD_ENABLE_CONSOLE=y, or another program owns the port)")

    # keep the port open a moment so late replies (I2C re-probe, Wi-Fi events) arrive
    drain(s, 1.0, False, transcript)
    s.close()

    text = "".join(transcript)
    keep, drop = [], 0
    for line in text.splitlines():
        line = line.rstrip()
        # collapse the two-second status spam unless it is what was asked for
        if re.search(r"\b(NAV|SENS|PPS|GNSS|TRACK|SOLVE|SUPPLY|BUSY|ALIGN|STAT|NET):", line):
            keep.append(line)
        elif line.strip():
            keep.append(line)
    print("\n".join(keep))
    return 0


if __name__ == "__main__":
    sys.exit(main())
