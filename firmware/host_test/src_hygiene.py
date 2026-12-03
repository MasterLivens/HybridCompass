#!/usr/bin/env python3
"""Source hygiene check (host test step 0).

Patch scripts and copy/paste through a shell occasionally leave a raw control
byte inside a C source: either a NUL where '\0' was meant, or a real CR/LF
inside a string literal where the two-character escape was meant. gcc reports
that as 'missing terminating " character' somewhere far away from the cause, so
catch it here, at the byte level, before anything compiles.

Whole files that use CRLF line endings consistently are left alone: they are a
style choice, not corruption (git checks them out that way on Windows).
"""
import io
import os
import sys

EXT = (".c", ".h", ".py", ".sh", ".ps1", ".md", ".csv", ".defaults", ".txt")


def check_comments(path):
    """Unbalanced C comments.

    A patch script that drops the closing '*/' of a trailing comment turns the
    next hundred lines into a comment, and the compiler then complains about
    something 100 lines away ('unknown type name TaskHandle_t'). Same failure
    class as a raw newline inside a string literal, so check it here.
    """
    s = io.open(path, encoding="utf-8", errors="replace").read()
    bad = []
    i, depth, opened_at, line = 0, 0, 0, 1
    n = len(s)
    while i < n:
        c = s[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if depth == 0 and c in "\"'":
            quote, start = c, line
            i += 1
            while i < n and s[i] != quote:
                if s[i] == "\\":
                    i += 2
                    continue
                if s[i] == "\n":
                    bad.append("raw newline inside a %s literal opened at line %d "
                               "(did a patch script eat the escape?)" % (quote, start))
                    break
                i += 1
            i += 1
            continue
        if depth == 0 and s.startswith("//", i):
            while i < n and s[i] != "\n":
                i += 1
            continue
        if s.startswith("/*", i):
            if depth:
                bad.append("'/*' inside a comment at line %d (a comment inside a "
                           "comment is a warning, and usually a stray)" % line)
            depth += 1
            if opened_at == 0:
                opened_at = line
            i += 2
            continue
        if depth and s.startswith("*/", i):
            depth -= 1
            if depth == 0:
                opened_at = 0
            i += 2
            continue
        i += 1
    if depth:
        bad.append("comment opened at line %d is never closed" % opened_at)
    return bad


def check(path):
    b = io.open(path, "rb").read()
    bad = []

    for i, c in enumerate(b):
        if c == 0:
            bad.append("NUL byte at offset %d: %r" % (i, b[max(0, i - 40):i + 12]))

    cr = [i for i, c in enumerate(b) if c == 13]
    if cr:
        crlf = [i for i in cr if i + 1 < len(b) and b[i + 1] == 10]
        lf_only = [i for i, c in enumerate(b)
                   if c == 10 and (i == 0 or b[i - 1] != 13)]
        if len(crlf) != len(cr):
            for i in cr[:4]:
                if b[i + 1:i + 2] != b"\n":
                    bad.append("lone CR at offset %d: %r" % (i, b[max(0, i - 40):i + 12]))
        elif lf_only:
            for i in cr[:4]:
                bad.append("CR inside an otherwise LF file at offset %d: %r"
                           % (i, b[max(0, i - 40):i + 20]))
    if path.endswith((".c", ".h")):
        bad.extend(check_comments(path))
    return bad


def main(argv):
    fails = 0
    for root in argv[1:]:
        for d, _, files in os.walk(root):
            if "build" in d.split(os.sep):
                continue
            for f in sorted(files):
                if not f.endswith(EXT):
                    continue
                p = os.path.join(d, f)
                for m in check(p):
                    print("HYGIENE %s: %s" % (p, m))
                    fails += 1
    if fails:
        print("%d control-byte problem(s) - fix the escaping in whatever wrote "
              "these files" % fails)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
