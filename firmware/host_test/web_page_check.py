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
    # Find the terminating ';' by walking the concatenated literals: a raw
    # index('";') trips over escaped quotes inside the page ('\";'), which
    # silently truncates the extraction.
    end, i, n = len(body), 0, len(body)
    while i < n:
        c = body[i]
        if c == '"':
            i += 1
            while i < n:
                if body[i] == '\\':
                    i += 2
                    continue
                if body[i] == '"':
                    break
                i += 1
            i += 1  # past the closing quote
            j = i
            while j < n and body[j] in ' \t\r\n':
                j += 1
            if j < n and body[j] == ';':
                end = j
                break
            continue
        i += 1
    body = body[:end]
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
    if len(page) < 1200:
        raise SystemExit('extracted PAGE is suspiciously short: %d bytes' % len(page))
    if len(page) > 10000:  # grew on purpose: rate selector + log panel + mag cal button
        raise SystemExit('extracted PAGE grew past the compass budget '
                         '(%d bytes) - every page byte is flash .rodata; the '
                         'LC29H redesign deliberately dropped the debug panels'
                         % len(page))
    if '\n' in page and page.count('\n') > 4:
        raise SystemExit('extracted PAGE contains raw newlines - a C literal was '
                         'probably broken by a patch script')
    # The compass is the point: the needle must actually rotate, and a
    # suppressed heading must be announced rather than shown as a fake angle.
    for must in ('rotate(', 'SUPPRESSED', '/cmd?c='):
        if must not in page:
            raise SystemExit('the compass page no longer contains %r' % must)
    # The LC29H(EA) backend removed the carrier-phase debug panels from BOTH
    # the page and the JSON. A page-side reference to those keys means one
    # half came back and the other did not (undefined fields in the browser).
    for need in ('id=log', 'id=fol', '/log?since=', 'id=hz', 'location.reload',
                 'id=calb', 'CAL START', 'calspan'):
        if need not in page:
            raise SystemExit('the page lost required wiring: %r' % need)
    for dead in ('d.pairwhy', 'd.svs', 'd.funnel', 'd.pairdt'):
        if dead in page:
            raise SystemExit('the page references the removed monitor key %r' % dead)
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
