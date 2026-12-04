#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""Extract the PAGE[] string that hc_web.c serves and render it with node.

    python host_test/web_page_check.py

Writes host_test/build/page.html (git-ignored), then runs web_dom_check.js
against it.  Skips with a warning when node is not installed - the C side is
still syntax-checked separately by run_host_tests.sh.
"""
from __future__ import print_function
import io
import os
import re
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, '..', 'main', 'hc_web.c')
OUT = os.path.join(HERE, 'build', 'page.html')

ESC = {'"': '"', '\\': '\\', 'n': '\n', 'r': '\r', 't': '\t', "0": '\0'}


def extract_page(text):
    m = re.search(r'static const char PAGE\[\]\s*=', text)
    if not m:
        raise SystemExit('PAGE[] not found in hc_web.c')
    body = text[m.end():]
    end = body.index('";')
    body = body[:end + 1]
    out, i = [], 0
    while i < len(body):
        if body[i] == '"':
            j = i + 1
            lit = []
            while j < len(body):
                c = body[j]
                if c == '\\':
                    nxt = body[j + 1]
                    if nxt.isdigit() and len(body[j + 1:j + 4]) >= 3 \
                            and body[j + 1:j + 4].isdigit():
                        lit.append(chr(int(body[j + 1:j + 4], 8)))
                        j += 4
                        continue
                    lit.append(ESC.get(nxt, nxt))
                    j += 2
                    continue
                if c == '"':
                    break
                lit.append(c)
                j += 1
            out.append(''.join(lit))
            i = j + 1
            continue
        i += 1
    return ''.join(out)


def main():
    text = io.open(SRC, encoding='utf-8').read()
    page = extract_page(text)
    if '<script>' not in page or 'status.json' not in page:
        raise SystemExit('extracted PAGE looks wrong (%d bytes, no script/fetch)'
                         % len(page))
    if len(page) < 1500:
        raise SystemExit('extracted PAGE is suspiciously short: %d bytes' % len(page))
    if '\n' in page and page.count('\n') > 4:
        raise SystemExit('extracted PAGE contains raw newlines - a C literal was '
                         'probably broken by a patch script')
    # The sky table's azimuth is a true-north (ENU) angle the receiver computes from
    # its position and the broadcast ephemerides. The page used to describe it as an
    # angle in "the ANTENNA body frame ... NOT in true north", which is simply not
    # what 0x01 0x30 reports - and a wrong frame claim on a debug page is how someone
    # "corrects" a mounting offset that was already right.
    low = page.lower()
    if 'body frame' in low:
        raise SystemExit("the sky-table text calls azimuth an antenna-frame angle again")
    if 'true north' not in low:
        raise SystemExit('the sky-table text no longer says azimuth is referenced to true north')
    d = os.path.dirname(OUT)
    if not os.path.isdir(d):
        os.makedirs(d)
    io.open(OUT, 'w', encoding='utf-8').write(page)
    print('extracted PAGE: %d bytes -> %s' % (len(page), OUT))

    node = shutil.which('node')
    if not node:
        print('SKIP: node not installed, page JavaScript not rendered')
        return 0
    r = subprocess.call([node, os.path.join(HERE, 'web_dom_check.js'), OUT])
    if r:
        raise SystemExit('web_dom_check.js failed (exit %d)' % r)
    return 0


if __name__ == '__main__':
    sys.exit(main())
