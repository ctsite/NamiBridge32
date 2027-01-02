# SPDX-License-Identifier: GPL-3.0-or-later
"""HomeKit and Matter for tools/mock_server.py (docs/smart-home.md): what
`home`, `home/devices` and `home/pairing` answer about the devices of
tools/mock_home.py. No app can pair with it, and its QR codes lead nowhere.

    curl -d '{"smart": {"paired": 1}}' localhost:8090/api/mock/home      (an app has paired)
    curl -d '{"smart": {"state": "starting"}}' localhost:8090/api/mock/home
    curl -d '{"smart": {"quiet": {"FADEC000A55A1A01": 95}}}' …           (days without a word from it)
    curl -d '{"smart": {"max": 12}}' …                                   (less room than there is)
    curl -d '{"smart": {"change": 1}}' …                                 (the next time somebody saves, a device came meanwhile)
"""

import base64
import random
import time
import zlib

MAX = {"homekit": 149, "matter": 130}
CODE = {"homekit": "482-19-365", "matter": "3497-011-2332"}
URI = {"homekit": "X-HM://0023KZJ0XNAMI", "matter": "MT:Y.K9042C00KA0648G00"}
APPS = [{"id": 1, "vendor": 4937, "name": "Home"}, {"id": 2, "vendor": 4996, "name": ""}, {"id": 3, "vendor": 24582, "name": ""}, {"id": 4, "vendor": 65521, "name": "Test"}]


def modules(size, seed):
    """Looks like a QR code of that size, in the bridge's form."""
    r, out = random.Random(seed), bytearray()
    for y in range(size):
        row = bytearray((size + 7) // 8)
        for x in range(size):
            a, b = min(x, size - 1 - x), min(y, size - 1 - y)
            corner = a < 8 and b < 8 and not (x > 8 and y > 8)
            if (max(abs(a - 3), abs(b - 3)) in (0, 1, 3)) if corner else r.random() < 0.48:
                row[x >> 3] |= 0x80 >> (x & 7)
        out += row
    return base64.b64encode(bytes(out)).decode()


def parts(d):
    """The keys of a device, and how many things it measures or says besides."""
    ins = lambda e: e.get("in", [])
    if d.get("type") != "end" and not d.get("sleepy") and not d.get("ble") and any(c in ins(e) for e in d["eps"] for c in (8, 768, 258, 257, 513)):
        return [], 1
    keys = [e["id"] for e in d["eps"] if e["id"] <= 240 and (6 in ins(e) or d.get("sleepy") and 6 in e.get("out", []))]
    other = sum(c in ins(e) for e in d["eps"] for c in (1026, 1029, 1027, 1030, 1024, 1280))
    return keys, other


class Smart:
    def __init__(self, home, scenario):
        self.home = home
        self.platform, self.state, self.error = "off", "off", None
        self.paired, self.auto, self.out, self.known = 0, True, [], None
        self.quiet, self.max, self.tricks = {}, None, 0
        if scenario in MAX:
            self.platform, self.state, self.paired = scenario, "on", 1 if scenario == "homekit" else 3
            self.known = set(home.devices)
        elif scenario == "failed":
            self.platform, self.state, self.error = "homekit", "failed", "crashes"

    def poke(self, d):
        for k in ("platform", "state", "error", "paired", "auto", "quiet", "max", "out"):
            if k in d:
                setattr(self, k, d[k])
        if "first" in d:
            self.known = None if d["first"] else set(self.home.devices)
        self.tricks = d.get("change", self.tricks)

    def items(self, platform):
        out = []
        for d in self.home.devices.values():
            keys, other = parts(d)
            o = {"id": d["ieee"]}
            kind = d.get("scale") or d.get("model") in ("XMTZC05HM", "MUE4094RT-S")
            if not d.get("ready", True) and not d["eps"]:
                o["no"] = "wait"
            elif kind:
                o["no"] = "kind"
            elif not keys and not other:
                o["no"] = "none"
            elif platform == "homekit":
                o["n"] = 1
            else:
                o["n"] = other if len(keys) > 1 else len(keys) + other
            if self.quiet.get(d["ieee"], 0) >= 30:
                o["quiet"] = self.quiet[d["ieee"]]
            out.append(o)
            if len(keys) > 1 and "n" in o:
                out += [{"id": "%s/%d" % (d["ieee"], k), "n": int(platform == "matter")} for k in keys]
        return out

    def devices(self, platform):
        items, out = self.items(platform), list(self.out)
        o = {"auto": self.auto, "out": out}
        if self.known is None:
            o["first"] = True
        most = self.max or MAX[platform]
        o.update(rev=zlib.crc32(repr((sorted(d for d in self.home.devices), self.out, self.auto)).encode()) & 0x7FFFFFFF,
                 platform=self.platform, paired=self.paired if self.state == "on" else 0, max=most, items=items)
        used = self.used(items, out)
        for i in items:     # what becomes by itself of those nobody has decided about
            if "/" in i["id"] or "no" in i or i["id"] in (self.known or ()):
                continue
            n = self.used([x for x in items if x["id"].split("/")[0] == i["id"]], [])
            if not self.auto or "quiet" in i or used - n + n > most:
                out.append(i["id"])
                used -= n
        return o

    @staticmethod
    def used(items, out):
        away, n = set(out), 0
        keys = {}
        for i in items:
            if "/" in i["id"]:
                keys.setdefault(i["id"].split("/")[0], []).append(i)
        for i in items:
            if "/" in i["id"] or "no" in i or i["id"] in away:
                continue
            ks = keys.get(i["id"], [])
            there = [k for k in ks if k["id"] not in away]
            n += 0 if ks and not there else i["n"] + sum(k["n"] for k in there)
        return n

    def pairing(self):
        p = self.platform
        o = {"platform": p, "paired": self.paired, "code": CODE[p], "uri": URI[p], "qr": {"size": 29 if p == "homekit" else 25, "modules": modules(29 if p == "homekit" else 25, len(p))}}
        if p == "matter":
            o["apps"] = APPS[:self.paired + 1] if self.paired > 1 else APPS[2:2 + self.paired]
        return o

    def answer(self, what, query, d):
        method, path = what
        if path == "home":
            if method == "GET":
                o = {"platform": self.platform, "state": self.state}
                if self.error:
                    o["error"] = self.error
                if self.state == "on":
                    x = self.devices(self.platform)
                    o.update(shown=self.used(x["items"], x["out"]), max=x["max"], paired=self.paired)
                return o
            if d.get("platform") not in ("off", "homekit", "matter"):
                return "bad_request"
            changes = d["platform"] != self.platform
            if changes:
                self.platform, self.state, self.error, self.paired = d["platform"], "off" if d["platform"] == "off" else "on", None, 0
            return {"restart": changes}
        if path == "home/devices":
            asked = d.get("for") if method == "PUT" else (query.get("for") or [None])[0]
            if asked not in (None, *MAX):
                return "bad_request"
            asked = asked or (self.platform if self.platform in MAX else "homekit")
            now = self.devices(asked)
            if method == "GET":
                return now
            if self.tricks:
                self.tricks -= 1
                self.home.devices[next(reversed(self.home.devices))]["name"] += "."     # the page reads again
                return 409, {"error": "changed"}
            if d.get("rev") != now["rev"]:
                return 409, {"error": "changed"}
            self.auto = d.get("auto", self.auto)
            if "out" in d:
                self.out = [u for u in d["out"] if u.split("/")[0] in self.home.devices]
                self.known = set(self.home.devices)
            return None
        if self.state != "on":
            return 409, {"error": "not_running"}
        if method == "GET" and path == "home/pairing":
            return self.pairing()
        if method == "DELETE":
            if path == "home/pairing":
                n, self.paired = self.paired, 0
                return {"removed": n, "restart": self.platform == "homekit"}
            self.paired = max(0, self.paired - 1)
            return {"removed": 1}
        return "bad_request"
