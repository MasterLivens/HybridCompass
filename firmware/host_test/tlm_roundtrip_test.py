#!/usr/bin/env python3
"""PROTOCOL.md section 3 cross-check (host test step 5).

The firmware builds the $HC... sentences in C (main/hc_tlm.c) and the operator
reads them with host_test/udp_tool.py.  Those two sides are written
independently, so a field added on one side and forgotten on the other, or a
re-ordered column, would otherwise only show up on the bench as a garbled
column or a "BAD CHECKSUM" line.

This feeds the exact bytes the C builder produced (captured from
build/hc_tlm_test) through the PC tool's own splitter / checksum / renderer and
asserts the structural invariants PROTOCOL.md promises:

  * every sentence's XOR checksum verifies,
  * field counts per sentence id are exactly as documented,
  * a suppressed heading is the literal "nan", never a plausible 0.00,
  * satellite rows survive the ';' grouping (>= 1 row per $HCLS sentence),
  * a sentence that does not fit is dropped whole, not truncated mid-row.

Exit code 0 = the two implementations agree.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import udp_tool  # the tool the operator actually runs

FIELDS = {  # PROTOCOL.md 3.1-3.4, excluding the leading id and the *CS tail
    "$HCLP1": 28,
    "$HCLPI": 11,
    "$HCLS": None,    # variable: 3 header fields + 9 columns per row
    "$HCLXB": 28,
}

# Sentence ids are 2-3 characters after "$HC" ($HCLS has two, $HCLP1 has three).
SENT_RE = re.compile(r"\$HC[A-Z0-9]{2,3},[^*\r\n]*\*[0-9A-Fa-f]{2}")

fails = []


def check(cond, msg):
    if not cond:
        fails.append(msg)


def main(path):
    blob = open(path, "rb").read().decode("ascii", "replace")
    found = SENT_RE.findall(blob)
    check(len(found) >= 3, "expected at least 3 sentences in %s, got %d" % (path, len(found)))

    seen = {}
    for s in found:
        line, ok = list(udp_tool.sentences(s.encode("ascii")))[0]
        check(ok, "checksum does not verify: %s" % line)
        sid = line.split(",")[0]
        seen.setdefault(sid, []).append(line)
        want = FIELDS.get(sid)
        if want is None:
            continue
        got = len(line.split("*")[0].split(",")) - 1
        check(got == want, "%s: %d fields, PROTOCOL.md says %d" % (sid, got, want))
        # render() unpacking must not raise and must produce a line
        try:
            out = udp_tool.render(line)
        except Exception as exc:                     # noqa: BLE001 - that IS the bug
            check(False, "%s: udp_tool.render() raised %r for %s" % (sid, exc, line))
        else:
            check(bool(out.strip()), "%s: renderer produced nothing" % sid)

    # 3.1 the suppression semantics: the host test injects an invalid solution
    for p1 in seen.get("$HCLP1", []):
        fld = p1.split("*")[0].split(",")
        valid = fld[3]
        hdg = fld[8]
        if valid == "0":
            check(hdg == "nan",
                  "valid=0 must publish 'nan', got %r (%s)" % (hdg, p1))
            check(hdg != "0.00", "suppressed heading looked plausible: %s" % p1)

    for ls in seen.get("$HCLS", []):
        body = ls.split("*")[0]
        head, tail = body.split(",", 4)[1:4], body.split(",", 4)[4]
        rows = [r for r in tail.split(";") if r]
        n = int(head[2])
        check(len(rows) >= 1, "$HCLS with no rows: %s" % ls)
        check(not tail.endswith(";"), "$HCLS ends with ';' - reads as an empty row: %s" % ls)
        for r in rows:
            check(len(r.split(",")) == 9,
                  "$HCLS row has %d columns, expected 9: %r" % (len(r.split(",")), r))
        check(len(rows) <= 6, "$HCLS carries %d rows in one sentence (keep <=6 so a "
                              "datagram never splits a row)" % len(rows))
        check(n >= len(rows), "$HCLS header says %d sv but sentence carries %d rows"
                              % (n, len(rows)))

    for sid, want in FIELDS.items():
        check(sid in seen or sid == "$HCLS", "host test emitted no %s sentence" % sid)

    print("parsed %d sentences (%s)"
          % (len(found), ", ".join("%s x%d" % (k, len(v)) for k, v in sorted(seen.items()))))
    if fails:
        for x in fails:
            print("FAIL: %s" % x)
        print("%d failure(s)" % len(fails))
        return 1
    print("udp_tool <-> hc_tlm agree: wire format ok")
    return 0


if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: %s <dump of hc_tlm_test stdout>" % sys.argv[0])
        sys.exit(2)
    sys.exit(main(sys.argv[1]))
