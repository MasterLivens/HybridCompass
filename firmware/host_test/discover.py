#!/usr/bin/env python3
"""List every HybridCompass on the LAN - no IP typing, no serial cable.

Browses mDNS for the _http._tcp services the devices advertise, then GETs
each one's /status.json and prints NAME / MAC / url / heading so several
devices on one network are told apart by identity, not by guessing IPs.

Usage:  python host_test/discover.py [seconds]

Note for Windows users running a fake-ip proxy (Clash & friends): add
'*.local' to fake-ip-filter, or answers can be masked.
"""
import json
import sys
import time
import urllib.request

from zeroconf import ServiceBrowser, Zeroconf


from zeroconf import ServiceListener


class Listener(ServiceListener):
    def __init__(self):
        self.found = {}   # alias -> (ip, port, instance name)

    def add_service(self, zc, stype, name):
        try:
            info = zc.get_service_info(stype, name)
        except Exception:
            return
        if info is None or not info.parsed_addresses():
            return
        ip = info.parsed_addresses()[0]
        alias = name.split(".local")[0]
        self.found[alias] = (ip, info.port or 80, name)

    def remove_service(self, zc, stype, name):
        self.found.pop(name.split(".local")[0], None)

    def update_service(self, zc, stype, name):
        pass


def main() -> int:
    secs = float(sys.argv[1]) if len(sys.argv) > 1 else 3.0
    zc = Zeroconf()
    stype = "_http._tcp.local."
    print(f"browsing {stype} for {secs:.0f} s ...")
    lst = Listener()
    ServiceBrowser(zc, stype, lst)
    time.sleep(secs)

    rows = []
    for alias, (ip, port, name) in sorted(lst.found.items()):
        ident = {}
        try:
            with urllib.request.urlopen(
                    f"http://{ip}:{port}/status.json", timeout=3) as r:
                ident = json.loads(r.read().decode("utf-8", "replace"))
        except Exception:
            pass
        rows.append((
            ident.get("name") or "(unnamed)",
            alias,
            ident.get("mac") or "?",
            f"http://{ip}:{port}/",
            ident.get("hdg_true"),
            ident.get("src") or "?",
            ident.get("ip") or ip,
        ))
    zc.close()

    if not rows:
        print("nothing found. Check: device powered, same LAN/subnet, "
              "proxy fake-ip filter for *.local, AP multicast not isolated.")
        return 1
    print(f"{'NAME':<16} {'mDNS':<26} {'MAC':<18} {'web':<24} {'HDG':>7}  {'SRC':<6} IP")
    for name, alias, mac, url, hdg, src, ip in rows:
        h = "  --" if hdg is None else f"{hdg:7.1f}"
        print(f"{name:<16} {alias:<26} {mac:<18} {url:<24} {h}  {src:<6} {ip}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
