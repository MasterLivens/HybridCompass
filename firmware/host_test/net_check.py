#!/usr/bin/env python3
"""End-to-end check of the HybridCompass network services, from the PC side.

    python host_test/net_check.py <device-ip> [seconds]

What it proves:
  * the UDP command server answers                      (udp/18101)
  * the telemetry push arrives, and every sentence passes its own checksum and
    its field layout                                    (udp/18100)
  * the satellite sentence groups reassemble into the full sky table
  * the Web UI serves the page and /status.json, that JSON parses, and that it
    carries the same heading as the UDP stream
  * runtime reconfiguration works (SET/GET round trip, telemetry destination)

It changes two things on the device: the telemetry destination (this PC) and,
transiently, the telemetry rate - which is put back. Everything else is
read-only, and nothing here can make the device publish heading data the
navigation path itself would refuse.
"""
import json
import os
import socket
import sys
import time
import urllib.error
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import udp_tool        # noqa: E402


def cmd(dev, line, timeout=2.5):
    """One command line to udp/18101, returns the list of reply lines."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.settimeout(timeout)
    sock.sendto((line + "\r\n").encode("ascii"), (dev, udp_tool.CMD_PORT))
    out = []
    try:
        while True:
            blob, _ = sock.recvfrom(4096)
            out.extend(l for l in blob.decode("ascii", "replace").split("\r\n") if l.strip())
    except socket.timeout:
        pass
    sock.close()
    return out


def collect(port, seconds):
    """Sniff the telemetry port for `seconds`; returns raw sentences + verdicts."""
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    sock.bind(("0.0.0.0", port))
    sock.settimeout(1.0)
    out, deadline = [], time.time() + seconds
    while time.time() < deadline:
        try:
            blob, _ = sock.recvfrom(2048)
        except socket.timeout:
            continue
        out.extend(udp_tool.sentences(blob))
    sock.close()
    return out


def fields(line):
    return line.split("*")[0].split(",")


def http_get(dev, path, timeout=5.0):
    """Status code and body. A 404 is a perfectly good answer, so HTTPError is
    not an exception here - urllib raising is what made the 404 check look like
    a dead server."""
    try:
        with urllib.request.urlopen("http://%s%s" % (dev, path), timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    dev = argv[1]
    secs = float(argv[2]) if len(argv) > 2 else 6.0
    fails = []

    def check(cond, what, extra=""):
        print("  %-46s %s %s" % (what, "PASS" if cond else "FAIL", extra))
        if not cond:
            fails.append(what)

    print("device %s, listening %ds\n" % (dev, int(secs)))

    # --- 1. command server ---------------------------------------------------
    print("[1] UDP command server (port %d)" % udp_tool.CMD_PORT)
    r = cmd(dev, "IP")
    check(bool(r) and r[0].startswith("IP role="), "IP answers", r[0] if r else "(no reply)")
    ident = cmd(dev, "ID")
    check(any("HybridCompass" in x for x in ident), "ID identifies the build",
          ident[0] if ident else "(no reply)")
    r = cmd(dev, "BOGUSCOMMAND")
    check(any(x.startswith("ERR") for x in r), "unknown verb refused", r[0] if r else "(no reply)")
    r = cmd(dev, "GET NOSUCHKEY")
    check(any(x.startswith("ERR") for x in r), "unknown key refused", r[0] if r else "(no reply)")
    wifi = cmd(dev, "WIFI STATUS")
    check(any("ip=" in x for x in wifi), "WIFI STATUS reports an address",
          wifi[0] if wifi else "(no reply)")

    # --- 2. GET / SET round trip --------------------------------------------
    print("\n[2] live configuration")
    rate = None
    for line in cmd(dev, "GET UDPR"):
        if "=" in line:
            try:
                rate = int(line.split("=")[1])
            except ValueError:
                pass
    r = cmd(dev, "SET UDPR=10")
    check(any(x.startswith("OK") for x in r), "SET UDPR=10 accepted", r[0] if r else "(no reply)")
    now = cmd(dev, "GET UDPR")
    check(any(x.endswith("=10") for x in now), "GET reads it back", now[0] if now else "(no reply)")
    r = cmd(dev, "SET UDPR=%d" % (rate if rate else 5))
    check(any(x.startswith("OK") for x in r), "rate restored to %s" % (rate or 5))
    r = cmd(dev, "SET UDPR=9999")
    check(any("range" in x.lower() for x in r), "out of range refused with a range message",
          r[0] if r else "(no reply)")

    # --- 3. telemetry push ---------------------------------------------------
    print("\n[3] telemetry push to this PC")
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    probe.connect((dev, 9))
    pcip = probe.getsockname()[0]
    probe.close()
    r = cmd(dev, "TLM HOST=%s PORT=%d ON" % (pcip, udp_tool.TLM_PORT))
    check(any(x.startswith("OK") for x in r), "destination set to %s" % pcip,
          r[1] if len(r) > 1 else r[0] if r else "")

    got = collect(udp_tool.TLM_PORT, secs)
    kinds, bad, rows, nsv, seqs, last_hdg = {}, [], 0, set(), set(), None
    for line, cs_ok in got:
        if not cs_ok:
            bad.append("checksum: " + line[:60])
            continue
        try:
            udp_tool.render(line)                    # raises if the layout is wrong
        except Exception as exc:                     # noqa: BLE001
            bad.append("layout %s: %s" % (line[:40], exc))
            continue
        fld = fields(line)
        kinds[fld[0]] = kinds.get(fld[0], 0) + 1
        seqs.add(fld[1])
        if fld[0] == "$HCLP1" and len(fld) > 9:
            last_hdg = fld[9]
        if fld[0] == "$HCLS":
            body = line.split("*")[0]
            nsv.add(int(body.split(",")[3]))
            rows += len([r for r in body.split(",", 4)[4].split(";") if r])
    check(bool(got), "sentences arrive", "%d in %ds" % (len(got), int(secs)))
    check(not bad, "every sentence: checksum + field layout ok",
          ("%d bad, first: %s" % (len(bad), bad[0])) if bad else "")
    for t in ("$HCLP1", "$HCLPI", "$HCLS", "$HCLXB"):
        check(kinds.get(t, 0) > 0, "%s received" % t, "%d" % kinds.get(t, 0))
    check(bool(nsv) and rows >= max(nsv), "satellite groups cover the whole sky",
          "%d rows for nsv=%s" % (rows, sorted(nsv)))
    check(len(seqs) > 1, "sequence numbers advance", "%d distinct" % len(seqs))

    # --- 4. web UI -----------------------------------------------------------
    print("\n[4] Web UI")
    try:
        status, body = http_get(dev, "/status.json")
        js = json.loads(body.decode("utf-8"))
        check(status == 200 and isinstance(js, dict), "GET /status.json", "%d bytes" % len(body))
        want = ("ip", "valid", "hdg_mag", "nsat", "rssi", "wifi", "udp", "svs")
        check(all(k in js for k in want), "JSON carries nav/solver/net/sky keys",
              "missing: " + ",".join(k for k in want if k not in js) or "ok")
        check(str(js.get("ip")) == dev, "JSON reports this IP", str(js.get("ip")))
        # Published heading has to match over both paths - and be SUPPRESSED over
        # both of them. JSON null / UDP nan means "no legal source"; a number on one
        # side and nothing on the other is a bug, not a rounding difference.
        jm = js.get("hdg_mag")
        um = None if (last_hdg is None or last_hdg == "nan") else float(last_hdg)
        if jm is not None and um is not None:
            check(abs(jm - um) < 0.5, "Web and UDP agree on the magnetic heading",
                  "json %.2f vs udp %.2f" % (jm, um))
        elif jm is None and um is None:
            check(True, "Web and UDP both suppress the heading (no legal source)",
                  "json null / udp nan")
        else:
            check(False, "Web and UDP disagree on whether a heading exists",
                  "json %s vs udp %s" % (jm, last_hdg))
        # The raw, per-sensor angles are diagnostics and must be present no matter
        # what the output gate decided.
        rawk = ("gnsshd", "gnsspt", "gnss2rms", "gnss2sep", "gnssar", "gnssage",
                "maghdg", "magdec", "maghdgtrue", "magage", "hdgdiff", "imuage",
                "pairwhy", "pairdt", "pairch", "paircnt", "itowdiff",
                "pairkey", "pairpps", "pairedge", "pairlock", "pairlok",
                "pairlbad", "pairresid", "pairemit")
        missing = [k for k in rawk if k not in js]
        check(not missing, "JSON carries the raw per-sensor angles",
              "missing: " + ",".join(missing) if missing else "ok")
        # With no bandwidth excuse on the receiver UARTs, the page shows BOTH
        # modules' own fixes; the load figures belong to the same debug surface.
        posk = ("posa", "posb", "f2f", "gnssbaud", "gnsskbps", "gnssbus")
        missing = [k for k in posk if k not in js]
        check(not missing, "JSON carries both modules' positions and the UART load",
              "missing: " + ",".join(missing) if missing else "ok")
        f2f = js.get("f2f") or [None, None]
        print("  positions: a1 %s m(h) | a2 %s m(h) | fix-to-fix %s m @ %s deg "
              "(code-level, not the baseline)"
              % ((js.get("posa") or [None] * 6)[4], (js.get("posb") or [None] * 6)[4],
                 f2f[0], f2f[1]))
        print("  receiver UART load: %s kB/s = %s%% | %s kB/s = %s%% of %s bps"
              % (js.get("gnsskbps"), js.get("gnssbus"),
                 (js.get("gnsskbps") or [0, 0])[1], (js.get("gnssbus") or [0, 0])[1],
                 js.get("gnssbaud")))
        print("  time base: key=%s 1PPS edge offset %s ms | epoch-base locks %s "
              "(ok %s, bad %s)"
              % (js.get("pairkey"), js.get("pairpps"), js.get("pairlock"),
                 js.get("pairlok"), js.get("pairlbad")))
        print("  raw angles: GNSS %s deg | compass %s mag = %s true | GNSS-compass %s"
              " | pairing %s (%s ms) | nav-time diff %s s"
              % (js.get("gnsshd"), js.get("maghdg"), js.get("maghdgtrue"),
                 js.get("hdgdiff"), js.get("pairwhy"), js.get("pairdt"),
                 js.get("itowdiff")))
        check(len(js.get("svs", [])) > 0, "JSON carries the sky table",
              "%d satellites" % len(js.get("svs", [])))
        check(isinstance(js.get("funnel"), list) and len(js["funnel"]) == 5,
              "JSON carries the solver channel funnel", str(js.get("funnel")))
        status, body = http_get(dev, "/")
        html = body.decode("utf-8", "replace")
        check(status == 200 and "HybridCompass" in html, "GET / serves the page",
              "%d bytes" % len(html))
        status, body = http_get(dev, "/cmd?c=IP")
        check(status == 200 and b"IP role=" in body, "GET /cmd runs the same interpreter",
              body.decode("ascii", "replace")[:56])
        status, body = http_get(dev, "/nope")
        check(status == 404, "unknown path is 404", str(status))
    except Exception as exc:                         # noqa: BLE001
        check(False, "Web UI reachable", repr(exc))

    print("\n%s" % ("ALL CHECKS PASSED" if not fails else
                    "%d CHECK(S) FAILED: %s" % (len(fails), "; ".join(fails))))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
