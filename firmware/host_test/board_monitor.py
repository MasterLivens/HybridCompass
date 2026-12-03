#!/usr/bin/env python3
"""Capture the USB-Serial/JTAG console of the compass PCBA.

This is the bring-up/log tool for the board: it opens the COM port created by the
ESP32-S3 internal USB-Serial/JTAG (COM6 on the bring-up machine), optionally asks
esptool to hard-reset the target, and prints the log for a fixed number of seconds.

    python host_test/board_monitor.py COM6 25 reset
    python host_test/board_monitor.py COM6 60            # just watch

pyserial comes from the ESP-IDF virtualenv, so the IDF Python is the easiest
interpreter to run this with:

    %IDF_TOOLS_PATH%\\python\\v6.1\\venv\\Scripts\\python.exe host_test/board_monitor.py COM6 25 reset
"""
import re
import sys
import time

import serial
import esptool


def hard_reset(port):
    """Force the target into download mode and back, so the whole boot log is seen."""
    for _ in range(4):
        try:
            dev = esptool.ESPLoader.detect_chip(port, connect_mode="default", try_detect=True)
            dev.hard_reset()
            dev._port.close()
            return
        except Exception:
            time.sleep(0.4)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    port, secs = sys.argv[1], int(sys.argv[2])
    if len(sys.argv) > 3 and sys.argv[3] == "reset":
        hard_reset(port)
    time.sleep(0.2)
    s = serial.Serial(port, 115200, timeout=0.5)
    t0 = time.time()
    while time.time() - t0 < secs:
        d = s.read(4096)
        if d:
            sys.stdout.write(re.sub(r"\x1b\[[0-9;]*m", "", d.decode("utf-8", "replace")))
            sys.stdout.flush()
    s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
