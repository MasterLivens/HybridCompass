#!/usr/bin/env python3
"""
udp_tool.py — PC side of the HybridCompass debug protocol (PROTOCOL.md).

The device pushes $HC... sentences to UDP <host>:18100 and answers commands on
UDP 18101 (replies come back to the port you sent them from, so one socket does
both jobs). This tool binds the telemetry port, prints what arrives, and can send
a command while you watch the effect.

    python host_test/udp_tool.py listen                    # watch telemetry
    python host_test/udp_tool.py listen 19000              # other port
    python host_test/udp_tool.py cmd 192.168.1.55 STAT     # one command + reply
    python host_test/udp_tool.py mon 192.168.1.55          # watch + type commands
    python host_test/udp_tool.py sky 192.168.1.55          # satellite table only

No third-party packages: works with the ESP-IDF venv python or any python3.
"""
import socket

import sys

TLM_PORT = 18100
CMD_PORT = 18101


def checksum(body: str) -> int:
    cs = 0
    for c in body[1:].split("*")[0]:
        cs ^= ord(c)
    return cs


def sentences(blob: bytes):
    """Split a datagram into sentences and verify each checksum."""
    for chunk in blob.split(b"\r\n"):
        if not chunk:
            continue
        s = chunk.decode("ascii", "replace")
        if not s.startswith("$"):
            yield s, False
            continue
        if "*" not in s:
            yield s, False
            continue
        body, tail = s.split("*", 1)
        want = int(tail[:2], 16) if len(tail) >= 2 and all(c in "0123456789abcdefABCDEF"
                                                           for c in tail[:2]) else -1
        yield s, (want == checksum(s))


def f(v):
    return "  nan" if v == "nan" else "%7s" % v


def render(line: str) -> str:
    """Turn one sentence into one aligned line for a console."""
    body = line.split("*")[0]
    fld = body.split(",")
    sid = fld[0]
    if sid == "$HCLP1":
        (seq, t_ms, valid, fix, magv, dec, src, hdg, hmag, rot, roll, pitch,
         rms, dds, worst, nsat, ndd, nchan, nin, nout, maghdg, bnorm, mt,
         c_in, c_snr, c_pair, c_geo, c_elev) = fld[1:29]
        return ("nav  hdg=%s true %s mag | roll %s pitch %s rot %s | "
                "fix=%s valid=%s src=%s | rms %s dds %s worst %s | "
                "nsat %s/%s ch %s inl %s out %s | |B| %s uT %s C | "
                "funnel %s>%s>%s>%s>%s"
                % (f(hdg), f(hmag), f(roll), f(pitch), f(rot), fix, valid, src,
                   f(rms), f(dds), f(worst), nsat, ndd, nchan, nin, nout,
                   f(bnorm), f(mt), c_in, c_snr, c_pair, c_geo, c_elev))
    if sid == "$HCLPI":
        roll, pitch, g0, g1, g2, a0, a1, a2, m0, m1, m2 = fld[1:12]
        return ("imu  roll %s pitch %s | gyro %s %s %s dps | acc %s %s %s g | "
                "mag %s %s %s uT"
                % (f(roll), f(pitch), f(g0), f(g1), f(g2), f(a0), f(a1), f(a2),
                   f(m0), f(m1), f(m2)))
    if sid == "$HCLS":
        # "$HCLS,seq,group,nsv,<9 cols>;<9 cols>..." - the row split must happen
        # before the column split, so use maxsplit and keep the tail intact.
        seq, group, n, tail = body.split(",", 4)[1:5]
        rows = []
        for r in tail.split(";"):
            c = r.split(",")
            if len(c) < 9:
                continue
            rows.append("SV %-4s El %+4s Az %+5s C/N0 %3s SNR %3s lock %3s sig %s carr %s PR %s km"
                        % (c[0], c[1], c[2], c[3], c[4], c[5], c[6], f(c[7]), c[8]))
        return "sat  (%s of %s rows) " % (group, n) + ("\n     " if rows else "") + \
            ("\n     ".join(rows) if rows else "none")
    if sid == "$HCLXB":
        (b0, b1, r0, r1, ck0, ck1, dr0, dr1, n2k, n2ke, n0183, imue, mage,
         pe0, pe1, pj0, pj1, skew, vin, stack, rssi, web, ch0, cno0, snr0,
         ch1, cno1, snr1, wmode, apsta) = fld[1:31]
        return ("bus  rx %s/%s B raw %s/%s ckerr %s/%s drop %s/%s | "
                "n2k %s (err %s) 0183 %s | imuerr %s magerr %s | "
                "pps %s/%s edges jit %s/%s ns skew %s ns | vin %s | stack %s w | "
                "wifi %s dBm role %s(%s) web %s | ch %s/%s bestC/N0 %s/%s bestSNR %s/%s"
                % (b0, b1, r0, r1, ck0, ck1, dr0, dr1, n2k, n2ke, n0183, imue, mage,
                   pe0, pe1, pj0, pj1, skew, vin, stack, rssi,
                   {"0": "off", "1": "STA", "2": "AP"}.get(wmode, wmode), apsta, web,
                   ch0, ch1, cno0, cno1, snr0, snr1))
    return line


def listen(port: int, show=None):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", port))
    print("listening for $HC telemetry on udp/%d  (ctrl-C to stop)" % port)
    bad = 0
    try:
        while True:
            blob, peer = sock.recvfrom(4096)
            for line, ok in sentences(blob):
                if not ok:
                    bad += 1
                    print("BAD CHECKSUM from %s: %s" % (peer[0], line))
                    continue
                sid = line.split(",")[0]
                if show and sid not in show:
                    continue
                print("%-15s %s" % (sid, render(line)))
            sys.stdout.flush()
    except KeyboardInterrupt:
        print("\nstopped (%d bad checksums)" % bad)


def send_command(dev: str, line: str):
    # No bind: the device answers to our source address/port, and grabbing the
    # telemetry port here would stop 'listen' from running at the same time.
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(2.0)
    sock.sendto(line.encode("ascii"), (dev, CMD_PORT))
    try:
        while True:
            blob, _ = sock.recvfrom(4096)
            sys.stdout.write(blob.decode("ascii", "replace"))
            sys.stdout.flush()
    except socket.timeout:
        print("\n(no more replies - is the command port udp/%d and the IP right?)" % CMD_PORT)
    finally:
        sock.close()


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 1
    what = argv[1]
    if what == "listen":
        port = int(argv[2]) if len(argv) > 2 else TLM_PORT
        listen(port)
    elif what == "cmd":
        if len(argv) < 4:
            print("usage: udp_tool.py cmd <device-ip> <command line>")
            return 1
        send_command(argv[2], " ".join(argv[3:]))
    elif what == "sky":
        listen(TLM_PORT, show={"$HCLS", "$HCLP1"})
    elif what == "mon":
        if len(argv) < 3:
            print("usage: udp_tool.py mon <device-ip>")
            return 1
        import threading
        t = threading.Thread(target=listen, args=(TLM_PORT,), daemon=True)
        t.start()
        dev = argv[2]
        print("type a command (HELP, STAT, CFG, SV, TLM HOST=...), empty line quits")
        while True:
            try:
                line = input("> ").strip()
            except (EOFError, KeyboardInterrupt):
                break
            if not line:
                break
            send_command(dev, line)
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
