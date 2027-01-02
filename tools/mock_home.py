# SPDX-License-Identifier: GPL-3.0-or-later
"""The Zigbee side of tools/mock_server.py: a made-up home that answers like
the firmware (docs/http-api.md), or a way through to a bridge that does.

Names, addresses and models are invented. Things happen by themselves every
few seconds, unless --still is given; then only what is posted to the mock:

    curl -d '{"node":11009,"ep":1,"press":"single"}' localhost:8090/api/mock/home
    curl -d '{"node":11013,"ep":1,"attr":"Contact","v":1}' localhost:8090/api/mock/home
    curl -d '{"node":11013,"heard":true}' localhost:8090/api/mock/home
    curl -d '{"scale":-45}' localhost:8090/api/mock/home     (a Bluetooth scale, carried to the bridge)
    curl -d '{"quiet":true}' localhost:8090/api/mock/home    (no Bluetooth sensor is heard)
    curl -d '{"loop":"link/l1"}' localhost:8090/api/mock/home    (it rests, as one that kept setting itself off)

Pairing brings two new devices, one of which falls asleep on the way.
"""

import json
import random
import re
import threading
import time
import urllib.error
import urllib.request
from urllib.parse import quote

ON_OFF, DIM, COLOUR = [0, 4, 5, 6], [0, 4, 5, 6, 8], [0, 4, 5, 6, 8, 768]
# name, model, keys (name or None), in, out, more; the node is 0x1A01 on for
# what relays and 0x2B01 on for what sleeps.
# What a test lets join.
FOUND = {
    "switch": ("TS0003", 3, ON_OFF, [], {"Power": 0}, None),
    "one": ("TS0001", 1, ON_OFF, [], {"Power": 0}, None),
    "lamp": ("TS0502B", 1, COLOUR, [], {"Power": 1, "Dimmer": 200, "CT": 300}, None),
    "remote": ("TS0044", 4, [0, 1], [6, 8], {}, 80),
    "pad": ("TS1002", 8, [0, 1], [6], {}, 100),
    "sensor": ("SNZB-02D", 1, [0, 1, 1026, 1029], [], {"Temperature": 21.0, "Humidity": 50}, 90),
}
RELAYS = [
    ("Hall switch", "TS0002", ["Hall light", "Porch light"], ON_OFF, {"Power": 1}),
    ("Living room switch", "TS0003", ["Ceiling light", "Wall lights", "Corner lamp"], ON_OFF, {"Power": 0}),
    ("Desk plug", "TS011F", [None], ON_OFF + [1794, 2820], {"Power": 1, "ActivePower": 48, "RMSVoltage": 112, "EnergyTotal": 31.4}),
    ("Bedroom lamp", "TS0502B", [None], COLOUR, {"Power": 1, "Dimmer": 153, "CT": 370}),
    ("Landing repeater", "TS0207", [None], [0], {}),
    ("Bathroom switch", "TS0001", [None], ON_OFF, {"Power": 0}),
    ("樓梯開關", "TS0002", ["樓下樓梯燈", "樓上樓梯燈"], ON_OFF, {"Power": 0}),
    ("Reading lamp", "TS0505B", [None], COLOUR, {"Power": 0, "Dimmer": 80, "Hue": 20, "Sat": 200}),
    ("Kitchen presence", "SNZB-06P", [None], [0, 1030], {"Occupancy": 1}),
    ("Study switch", "TS0004", ["Study light", "Shelf light", "Fan", "Heater"], ON_OFF, {"Power": 0}),
    ("Balcony curtain", "TS0601", [None], [0, 4, 5, 258], {"CurrentPositionLiftPercentage": 30}),
    ("Garage switch", "TS0001", [None], ON_OFF, {"Power": 0}),
]
SLEEPERS = [
    ("Bedside remote", "TS0044", [None] * 4, [0, 1], [6, 8], {}, 65),
    ("Dimmer knob", "TS004F", [None], [0, 1], [6, 8], {}, 88),
    ("Landing climate", "SNZB-02D", [None], [0, 1, 1026, 1029], [], {"Temperature": 23.5, "Humidity": 58}, 76),
    ("主臥室溫濕度計", "SNZB-02D", [None], [0, 1, 1026, 1029], [], {"Temperature": 26.1, "Humidity": 61.2}, 81),
    ("Front door", "SNZB-04", [None], [0, 1, 1280], [], {"Contact": 0}, 12),
    ("Study motion", "SNZB-03", [None], [0, 1, 1280], [], {"Occupancy": 0}, 54),
    ("Sink leak sensor", "SNZB-05", [None], [0, 1, 1280], [], {"Water": 0}, 97),
]
ZONE = {"SNZB-04": 21, "SNZB-03": 13, "SNZB-05": 42}
# A large home has these as well, each with something the others don't say:
# name, model, keys, in, out, values, battery, and what differs per endpoint.
MORE = [
    ("Radiator valve", "TS0601", [None], [0, 1, 513], [], {"LocalTemperature": 20.5, "OccupiedHeatingSetpoint": 21.5, "PIHeatingDemand": 35}, 44, {}),
    ("Freezer probes", "TS0222", ["冷凍", "冷藏"], [0, 1, 1026], [], {"Temperature": -18.2}, 71, {2: {"Temperature": 4.1}}),
    ("Office air", "SNZB-CO2", [None], [0, 1026, 1027, 1029, 1037], [], {"Temperature": 24.6, "Humidity": 47.5, "Pressure": 1009, "CO2": 812}, None, {}),
    ("Shelf strip", "TS0503B", [None], COLOUR, [], {"Power": 1, "Dimmer": 254, "X": 10000, "Y": 4500, "ColorMode": 1}, None, {}),
    ("Hall colour lamp", "TS0505B", [None], COLOUR, [], {"Power": 1, "Dimmer": 120, "CT": 250, "Hue": 20, "Sat": 200, "ColorMode": 2}, None, {}),
    # For white only, and still with a colour's mode and zeros for its place.
    ("Pantry lamp", "TS0502B", [None], COLOUR, [], {"Power": 1, "Dimmer": 41, "CT": 200, "Hue": 0, "X": 0, "ColorMode": 0}, None, {}),
    ("Cabinet lights", "TS0502B", ["Upper shelf", "Counter"], COLOUR, [], {"Power": 1, "Dimmer": 203, "CT": 370}, None, {2: {"Power": 1, "Dimmer": 64, "CT": 250}}),
    ("Loft strip", "TS0505B", [None], COLOUR, [], {"Power": 1, "Dimmer": 254, "CT": 0, "Hue": 0, "Sat": 254, "X": 20000, "Y": 21000, "ColorMode": 2}, None, {}),
]
# And one that isn't Tuya's and has a setting all the same, in a room's plug.
CHARGER = ("Shelf charger", "ZBMicro", [None], ON_OFF + [64599, 64529], [], {"Power": 1}, None, {})
# Who goes through whom, and how well each step is heard.
UP = {0x1A01: (0, 215), 0x1A02: (0, 206), 0x1A03: (0x1A01, 118), 0x1A04: (0x1A02, 166), 0x1A05: (0x1A01, 179), 0x1A06: (0x1A05, 149),
      0x1A07: (0x1A02, 161), 0x1A08: (0x1A07, 95), 0x1A09: (0, 108), 0x1A0A: (0x1A05, 134), 0x1A0B: (0x1A04, 88), 0x1A0C: (0x1A0A, 52),
      0x2B01: (0x1A01, 201), 0x2B02: (0x1A04, 100), 0x2B03: (0x1A05, 129), 0x2B04: (0x1A07, 158), 0x2B05: (0, 100), 0x2B06: (0x1A0A, 216),
      0x2B07: (0x1A09, 61)}
SIDE = [(0x1A01, 0x1A02, 133), (0x1A03, 0x1A05, 64), (0x1A01, 0x1A09, 184), (0x1A02, 0x1A03, 90), (0x1A04, 0x1A07, 123), (0x1A04, 0x1A08, 134),
        (0x1A06, 0x1A0A, 80), (0x1A03, 0x1A06, 75), (0x1A07, 0x1A0B, 70), (0x1A09, 0x1A02, 97),
        (0x1A0A, 0x1A05, 0), (0x1A0B, 0x1A08, 0)]   # not told: one way of a link, and both


def device(node, name, model, keys, ins, outs, values, battery=None):
    d = {"ieee": "FADEC000A55A%04X" % node, "node": node, "name": name, "model": model, "manuf": "Made up", "type": "end" if battery else "router",
         "sleepy": bool(battery), "ready": True, "seen": int(time.time()) - 40, "lqi": UP.get(node, (0, 120))[1], "failed": False, "eps": []}
    if battery:
        d["battery"] = battery
    if model in ZONE:
        d["zone"] = ZONE[model]
    for i, k in enumerate(keys):
        e = {"id": i + 1, "profile": 260, "device": 256, "in": list(ins), "out": list(outs), "values": dict(values)}
        if i and "Power" in values:
            e["values"]["Power"] = 0
        if k:
            e["name"] = k
        d["eps"].append(e)
    return d


def settable(x):
    ins = [c for e in x["eps"] for c in e.get("in", [])]
    return (x.get("model", "").startswith("TS") or x.get("model") == "ZBMicro") and not x["sleepy"] and x["ready"] and any(c in ins for c in (6, 258, 768))


def own_settings(x):
    ins, n, m = x["eps"][0]["in"], [e["id"] for e in x["eps"]], x["model"]
    if m == "ZBMicro":
        return [{"key": "turbo", "value": 0}]
    if 768 in ins:
        return [{"key": "stay_off", "value": 0}]
    if 258 in ins:
        return [{"key": "backlight", "value": 1}, {"key": "reverse", "ep": 1, "value": 0}]
    if m == "TS0001":
        return []
    if m == "TS0014" or m == "TS0004":
        return [{"key": "level", "value": 1}, {"key": "start", "value": 2}]
    if m == "TS011F":
        return [{"key": "led", "value": 3}, {"key": "start", "value": 2}, {"key": "lock", "value": 0}]
    return [{"key": "backlight", "value": 1}, {"key": "led", "value": 1}] + [{"key": "start", "ep": e, "value": 2 if e == 1 else 0} for e in n] + [
        {"key": "mode", "ep": e, "value": int(e == 3)} for e in n if m == "TS0003"]


OLD_NAMES = ["Stairs switch", "Porch light", "Kitchen fan", "Hall sensor", "Garage door", "Balcony lamp", "Study plug",
             "臥室開關", "餐桌吊燈", "浴室窗簾", "陽台燈", "書房插座"]

# What a Xiaomi account has that isn't heard, and a code that leads nowhere.
ACCOUNT = [("0000A4C138005C21", "Bedside button"), ("0000A4C138005C22", "Leak under the sink")]


def qr():
    n, bits, r = 33, [], random.Random(5)
    for y in range(n):
        for x in range(n):
            a, b = min(x, n - 1 - x), min(y, n - 1 - y)
            corner = a < 8 and b < 8 and not (x > 8 and y > 8)
            if (max(abs(a - 3), abs(b - 3)) in (0, 1, 3)) if corner else r.random() < 0.48:
                bits.append("M%d %dh1v1h-1z" % (x, y))
    return "data:image/svg+xml," + quote('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 %d %d" shape-rendering="crispEdges"><path d="%s"/></svg>' % (n, n, "".join(bits)))


QR = qr()


class Home:
    def __init__(self, url, still, board="zbgw03", large=False, keys=False, groups="named"):
        self.radio, self.board = "online", board
        self.zb_on, self.tight = True, False
        self.th = None      # Thread, see thread_begin()
        self.smart = None   # HomeKit or Matter, tools/mock_smart.py
        self.after = None           # the old bridge that somebody has to have unplugged first
        self.rp = None      # as a repeater: what the radio does
        self.url, self.still = url, still
        self.lock = threading.RLock()
        self.places, self.waiting = 2, 0    # for those who wait for news (nb_web_wait.c), and how many do; None: a version without
        self.rev = 1000
        self.changed, self.presses = {}, []
        self.with_bluetooth = board != "zbgw03"
        self.reads = {}         # of those that sleep, by ieee
        self.with_updates, self.fw, self.fw_runs = False, {}, {}    # USE_DEVICE_UPDATES, and the one under way
        self.fw_room, self.fw_told = 200000, None   # the largest file
        self.own, self.asked = {}, {}   # what Tuya's devices can set, and who was asked last
        self.kinds = set()              # of which that is known (nb_kinds.c)
        self.full = self.rev
        self.devices = {}
        for i, r in enumerate(RELAYS):
            self.add(device(0x1A01 + i, r[0], r[1], r[2], r[3], [], r[4]))
        for i, r in enumerate(SLEEPERS):
            self.add(device(0x2B01 + i, *r))
        self.at(0x1A0C)["failed"] = True
        self.up, self.side = dict(UP), list(SIDE)
        if large:
            self.grow()
        self.asleep = {n for n in self.up if self.at(n)["sleepy"]}
        self.permit_until = 0
        self.joining = False
        self.bt = {"on": True, "state": "none" if board == "zbgw03" else "on"}
        self.lamp, self.scale = {}, None
        self.yl, self.lamps_answer = {"at": 0, "host": ""}, True
        self.nearby = [{"id": "0000A4C138005A%02X" % i, "model": m, "name": "", "rssi": r, "age": 1, "encrypted": not v and not b, "buttons": b, "values": v, **({"key": "none"} if keys and not v and not b else {})} for i, (m, r, b, v) in enumerate([
            ("LYWSD03MMC", -44, 0, {"Temperature": 24.1, "Humidity": 55, "BatteryPercentage": 71}),
            ("HHCCJCY01", -63, 0, {"SoilMoisture": 31, "Temperature": 22.6, "Lux": 340}),
            ("BTHome", -66, 4, {"BatteryPercentage": 92}), ("MCCGQ02HL", -70, 0, {}),
            ("ATC", -83, 0, {"Temperature": 19.4, "Humidity": 62.31}), ("XMTZC04HM", -60, 0, {"Weight": 72.35}),
            ("ZNMS16LM", -72, 0, {"LockState": 1, "Contact": 0, "BatteryPercentage": 80}), ("M1S-T500", -79, 0, {"Brushing": 0, "Score": 92}),
            ("JQJCY01YM", -81, 0, {"Formaldehyde": 0.03, "Temperature": 23.1, "Humidity": 51})])]
        self.with_keys = keys
        self.mi = {"state": "off", "from": 0, "view": "", "error": None, "keys": []}
        self.move, self.moved = {"state": "none", "error": None}, 0
        self.old = {"running": False, "done": 0, "total": 0, "waiting": 0, "error": None}
        self.scan = {"running": False, "asked": len(RELAYS), "total": len(RELAYS), "at": int(time.time()) - 2400}
        a, b = self.at(0x1A07)["ieee"], self.at(0x1A01)["ieee"]
        self.rules_rev = 500
        self.rules = {
            "links": [{"id": "l1", "name": "樓梯燈", "on": True, "members": [{"dev": a, "ep": 1}, {"dev": b, "ep": 2}]}],
            "rules": [
                {"id": "r1", "name": "Night light", "on": True, "when": [{"t": "value", "dev": self.at(0x2B05)["ieee"], "ep": 1, "attr": "Contact", "op": "=", "v": 1}],
                 "if": [{"c": "night"}], "do": [{"a": "set", "dev": b, "ep": 1, "cmd": "PowerOnTimer", "v": [0, 3000, 0]}]},
                {"id": "r2", "name": "Good night", "on": True, "when": [{"t": "press", "dev": self.at(0x2B01)["ieee"], "ep": 4, "press": "hold"}],
                 "do": [{"a": "group", "group": 100, "cmd": "Power", "v": [0]}, {"a": "wait", "s": 5}, {"a": "mqtt", "topic": "home/night", "payload": "1"}]},
            ], "place": {"lat": 25.0, "lon": 121.5}}
        self.groups = {"groups": [{"id": 100, "name": "Downstairs", "members": [{"dev": b, "ep": 1}, {"dev": self.at(0x1A02)["ieee"], "ep": 1}]}]}
        self.groups_rev = 7
        if groups != "named":
            self.groups["groups"].append({"id": 20, "members": [{"dev": a, "ep": 1}, {"dev": self.at(0x1A02)["ieee"], "ep": 2}]})
            self.rules["rules"] += [
                {"id": "r3", "name": "Kitchen button", "on": True, "when": [{"t": "press", "dev": self.at(0x2B01)["ieee"], "ep": i, "press": "single"}],
                 "do": [{"a": "group", "group": g, "cmd": "Power", "v": [2]}]} for i, g in ((1, 10), (2, 20))]
            self.rules["rules"][-1].update(id="r4", name="Hall button")
        if groups == "many":
            who = lambda *l: [{"dev": self.at(n)["ieee"], "ep": e} for n, e in l]
            self.groups["groups"] += [
                {"id": 30, "name": "Evening", "members": who((0x1A01, 1), (0x1A02, 1), (0x1A02, 3), (0x1A04, 1), (0x1A0A, 1), (0x1A0C, 1))},
                {"id": 31, "name": "樓上全部的燈", "members": who((0x1A07, 2), (0x1A04, 1), (0x1A0A, 1))}]
        self.drivers = {"TS0044_buttons": 4}
        self.status = {"r1": {"count": 3, "last": int(time.time()) - 5400}}
        if not url:
            threading.Thread(target=self.live, daemon=True).start()

    def at(self, node):
        return next(d for d in self.devices.values() if d.get("node") == node)

    def grow(self):
        now = int(time.time())
        for i, (name, model, keys, ins, outs, values, battery, other) in enumerate(MORE):
            d = device(0x3C01 + i, name, model, keys, ins, outs, values, battery)
            for e in d["eps"]:
                e["values"].update(other.get(e["id"], {}))
            if battery:
                d["battery_at"] = now - 7 * 3600
            self.up[0x3C01 + i] = (0x1A02, min(254, 60 + 45 * i))
            self.add(d)
        for i in range(28):
            node, far = 0x4D01 + i, i % 3 == 2      # every third one sleeps
            name, model, keys, ins, *rest = SLEEPERS[2] if far else RELAYS[(5, 2)[i % 2]]
            outs, values = (rest[0], rest[1]) if far else ([], rest[0])
            name = "Room %d %s" % (i // 3 + 1, "climate" if far else ("switch", "plug")[i % 2])
            if i == 27:
                name, model, keys, ins, outs, values, *_ = CHARGER
            d = device(node, name, model, keys, ins, outs, values, far and 100 - 3 * i)
            d["seen"] = now - 47 * i * i
            self.up[node] = ((0, 0x1A01, 0x1A02, 0x1A05, 0x1A07)[i % 5] if not far else node - 1, 40 + 37 * i % 214)
            self.add(d)
        self.at(0x3C03)["seen"] = now - 9 * 3600    # not heard from since
        # Everything that relays hears some of the others.
        r, relays = random.Random(7), [n for n in self.up if not self.at(n)["sleepy"]]
        have = {frozenset(x[:2]) for x in self.side} | {frozenset((n, u)) for n, (u, q) in self.up.items()}
        for i, a in enumerate(relays):
            for b in relays[i + 1:]:
                if r.random() < 0.22 and frozenset((a, b)) not in have:
                    self.side.append((a, b, r.randrange(20, 230)))
        for n, (u, q) in self.up.items():
            self.at(n)["lqi"] = q
        self.up[0x4D01] = (0, 0)                    # nobody has told how well it is heard
        del self.at(0x4D01)["lqi"]

    def add(self, d):
        self.devices[d["ieee"]] = d
        self.touch(d)

    def touch(self, d):
        self.rev += 1
        self.changed[d["ieee"]] = self.rev

    # ---- over Wi-Fi (nb_relay.c) ----

    def zigrouters(self, what):
        """Two ZigRouters; with "door" and "away" the first carries for the bedroom's lamp."""
        self.rl_says, self.rl_at, self.rl_test = "ready", {}, {}
        self.carries = what != "off" and self.board != "cable"
        self.rl_result, self.rl_after = "delivered", 0.3 if self.still else 2
        self.wired, self.rl_wired = False, False    # on a cable: the bridge, the ZigRouters
        if what in ("none", "off"):
            return
        for node, name, up, side in ((0x1A21, "Stairs ZigRouter", (0x1A02, 171), (0x1A04, 188)), (0x1A22, "陽台 ZigRouter", (0x1A09, 120), (0x1A0A, 96))):
            self.add(device(node, name, "ZBBridge", [None], [0, 0xFCA0], [], {}))
            self.up[node] = up
            self.side.append((node, *side))
        if what in ("door", "away"):
            self.at(0x1A04)["relay"] = {"by": self.at(0x1A21)["ieee"]}
            self.rl_at[self.at(0x1A21)["ieee"]] = {"since": 0, "used": time.time() - 12}
            self.door(what == "door")
            self.rl_says = "ready" if what == "door" else "away"

    def door(self, closed):
        """Zigbee doesn't reach the bedroom's lamp any more, or it does again."""
        self.at(0x1A04)["relay"]["now"] = closed
        self.touch(self.at(0x1A04))

    def rl_state(self, by):
        r = self.rl_at.setdefault(by, {"since": time.time(), "used": None})
        says = "no_key" if time.time() - r["since"] < self.rl_after and self.rl_says == "ready" else self.rl_says
        if r.get("says") != says:   # the page is told of the devices that go by it
            r["says"] = says
            for x in self.devices.values():
                if (x.get("relay") or {}).get("by") == by:
                    self.touch(x)
        return says

    def rl_list(self):
        out, used = [], {x["relay"]["by"] for x in self.devices.values() if x.get("relay")}
        for i, x in self.devices.items():
            if any(0xFCA0 in e["in"] for e in x["eps"]):
                r = {"ieee": i}
                if i in used:
                    r.update(state=self.rl_state(i), host="ZigRouter-%s" % i[-4:], ip="192.168.1.41")
                    if r["state"] == "ready":
                        r["rssi"] = 0 if self.rl_wired else -64
                    if self.rl_at[i]["used"]:
                        r["used"] = int(time.time() - self.rl_at[i]["used"])
                out.append(r)
        return out

    def set_relay(self, x, d):
        if "relay" not in d:
            return None
        by = (d["relay"] or {}).get("by")
        if by and (x["sleepy"] or by == x["ieee"] or by not in {r["ieee"] for r in self.rl_list()}):
            return "relay"
        x.pop("relay", None)
        if by:
            if not any((o.get("relay") or {}).get("by") == by for o in self.devices.values()):
                self.rl_at[by] = {"since": time.time(), "used": None}
            x["relay"] = {"by": by, "now": False}

    # ---- lamps on a key of the wall (nb_circuits.c) ----

    def circuits(self, what):
        if what == "none":
            return
        def lamp(node, name, key, ep, **more):
            v = {"Power": 1, "Dimmer": 153, "CT": 250}
            d = device(node, name, "TS0502B", [None], COLOUR, [], v)
            d["fed"] = {"dev": self.at(key)["ieee"], "ep": ep} if key else {"plain": True}
            if key and not self.key_on(d["fed"]):
                d["power"] = "off"
                d["eps"][0]["values"]["Power"] = 0
                d["seen"] -= 9 * 3600       # and that is no fault
            d.update(more)
            self.up[node] = (0x1A01, 150)
            self.add(d)
        self.at(0x1A04)["fed"] = {"dev": self.at(0x1A01)["ieee"], "ep": 1}
        self.at(0x1A01)["others"] = [1]
        lamp(0x5E01, "Coat rack spot", 0x1A01, 1, failed=True, broken=True)
        lamp(0x5E02, "門廊吊燈", 0x1A01, 2, held={"Dimmer": 64})
        lamp(0x5E03, "Mirror lamp", 0x1A06, 1)
        lamp(0x5E04, "Shed lamp", None, 0, failed=True)
        if what == "many":
            for i in range(8):
                lamp(0x5F01 + i, "Study downlight %d" % (i + 1), 0x1A0A, 2)

    def key_on(self, fed):
        return next(e for e in self.devices[fed["dev"]]["eps"] if e["id"] == fed["ep"])["values"].get("Power") == 1

    def fed_by(self, ieee, ep):
        return [x for x in self.devices.values() if x.get("fed") == {"dev": ieee, "ep": ep}]

    def feed(self, ieee, ep, on):
        for x in self.fed_by(ieee, ep):
            x["power"] = "waking" if on else "off"
            x["failed"] = False
            if not on:
                x["eps"][0]["values"]["Power"] = 0
            else:
                threading.Timer(0.6 if self.still else 1.5, self.woken, [x]).start()
            self.touch(x)

    def woken(self, x):
        with self.lock:
            if x.get("power") == "waking":
                if x.get("broken"):
                    x["failed"] = True
                else:
                    x.pop("power")
                    x["eps"][0]["values"].update({"Power": 1}, **x.pop("held", {}))
                    if not x.get("ble"):
                        x["seen"] = int(time.time())
                self.touch(x)

    # What the bridge does with a command to such a lamp, or to its key.
    def routed(self, x, ep, d):
        cmd, v = d.get("cmd"), (d.get("v") or [0])[0]
        if x.get("power"):
            if cmd == "Power" and v and x["power"] == "off":
                self.command(x["fed"]["dev"], {"ep": x["fed"]["ep"], "cmd": "Power", "v": [1]})
            elif cmd in ("Dimmer", "CT"):
                x.setdefault("held", {})[cmd] = v
                self.touch(x)
            return True
        lamps = self.fed_by(x["ieee"], ep)
        if lamps and cmd in ("Dimmer", "CT"):
            for l in lamps:
                self.command(l["ieee"], {"ep": 1, "cmd": cmd, "v": [v]})
            return True
        return False

    def names(self, x, d):
        """Each name that can't be, and who has it, as names_check() in nb_bridge.c tells them."""
        new = {k: v for k, v in {0: d.get("name"), **{int(k): v for k, v in d.get("eps", {}).items()}}.items() if v is not None}
        long = [{"ep": k} for k, v in new.items() if len(v.encode()) > 64]
        if long:
            return 400, {"error": "name", "names": long}
        was = lambda o: {0: o["name"] or "", **{e["id"]: e.get("name") or "" for e in o["eps"]}}
        tells = lambda o: o["type"] == "end" and any(6 in e["out"] and 6 not in e["in"] for e in o["eps"])
        mine, wrong = {**was(x), **new}, []
        fresh = {k for k, v in new.items() if v and v.lower() != was(x).get(k, "").lower()}
        for k in sorted(fresh):
            it = [(o["ieee"], i) for o in self.devices.values() if o is not x for i, n in was(o).items() if n.lower() == mine[k].lower() and not (k and i and tells(x) and tells(o))]
            it += [(x["ieee"], i) for i, n in mine.items() if i != k and (i not in fresh or i < k) and n.lower() == mine[k].lower()]
            wrong += [{"ep": k, "dev": dev, "at": at} for dev, at in it[:1]]
        return (400, {"error": "name_taken", "names": wrong}) if wrong else None

    def set_fed(self, x, d):
        if d.get("fed"):
            k = self.devices.get(d["fed"].get("dev"))
            if not d["fed"].get("plain") and (not k or k is x or k.get("fed") or not any(e["id"] == d["fed"].get("ep") for e in k["eps"])):
                return "fed"
        if "fed" in d:
            x.pop("power", None), x.pop("fed", None)
            if d["fed"]:
                x["fed"] = d["fed"]
                if "dev" in d["fed"] and not self.key_on(d["fed"]):
                    x["power"] = "off"
                    x["eps"][0]["values"]["Power"] = 0
        if "others" in d:
            x["others"] = d["others"]
        return None

    # ---- by itself --------------------------------------------------------------------

    def live(self):
        n = 0
        while True:
            time.sleep(1)
            n += 1
            with self.lock:
                if n % 7 == 0 and not self.still:
                    d = self.at(0x2B03)
                    d["eps"][0]["values"]["Temperature"] = round(23 + (n % 21) / 10, 1)
                    d["seen"] = int(time.time())
                    self.touch(d)
                if n % 11 == 0 and not self.still:
                    self.press(0x2B01, n // 11 % 4 + 1, ("single", "double", "hold")[n // 11 % 3])
                if n % 17 == 0 and not self.still:
                    d = self.at(0x2B05)
                    d["eps"][0]["values"]["Contact"] ^= 1
                    self.touch(d)
                if self.permit_until > time.time() and not self.joining:
                    self.joining = True
                    threading.Thread(target=self.join, daemon=True).start()
                if self.old["running"]:
                    self.old["done"] += 4
                    if self.old["done"] >= 12:
                        self.old.update(running=False, waiting=12)
                if self.scan["running"]:
                    self.scan["asked"] += 1
                    if self.scan["asked"] >= self.scan["total"]:
                        self.scan.update(running=False, at=int(time.time()))

    def press(self, node, ep, what):
        d = self.at(node)
        self.rev += 1
        self.presses = self.presses[-7:] + [{"rev": self.rev, "dev": d["ieee"], "ep": ep, "press": what}]

    def join(self):
        k = len(self.devices)
        new = [device(0x3C00 + k, None, "TS0003", [None] * 3, ON_OFF, [], {"Power": 0}),
               device(0x3C01 + k, None, "SNZB-02D", [None], [0, 1, 1026, 1029], [], {"Temperature": 21.0, "Humidity": 50}, 90)]
        for i, d in enumerate(new):
            time.sleep(1 if self.still else 4)
            full = d["eps"]
            with self.lock:
                d.update(ready=False, eps=[], step=2, asleep=False)
                self.add(d)
            time.sleep(1 if self.still else 4)
            if i:
                with self.lock:
                    d["asleep"] = True
                    self.touch(d)
                time.sleep(2 if self.still else 5)
            with self.lock:
                d.update(ready=True, eps=full)
                d.pop("step"), d.pop("asleep")
                self.touch(d)
        self.joining = False

    def bt_state(self):
        return "none" if self.board == "zbgw03" else "off" if not self.bt["on"] else "cable" if self.tight and self.zb_on else "on"

    def poke(self, d):
        with self.lock:
            if "smart" in d:
                return self.smart.poke(d["smart"])
            if "thread" in d:   # {"thread": "off"}: see thread_begin()
                return self.thread_begin(d["thread"])
            if "tight" in d:    # a ZB-GW03 on Wi-Fi: Zigbee or Bluetooth
                self.tight = d["tight"]
                return self.bt.update(state=self.bt_state())
            if "taken" in d:    # just taken over from another bridge, and nobody has said much yet
                return self.just_taken()
            if "carrier" in d:  # as a repeater: what the other network's bridge does with it
                self.rp["carrier"] = dict(self.rp.get("carrier", {}), **d["carrier"])
                return
            if "rp" in d:       # as a repeater: any state, and what it says of its link: {"state": "online", "lqi": 0}
                self.rp.update({"pan": "0x5A11", "until": time.time() + 26, "says": {}} if "state" in d["rp"] else {})
                self.rp.update({k: d["rp"][k] for k in ("state", "error") if k in d["rp"]})
                self.rp["says"].update({k: v for k, v in d["rp"].items() if k not in ("state", "error", "names")})
                # Where the coordinator is that tells the names, and whether it is found: {"at": "…", "how": "hidden" or "locked"}
                if "names" in d["rp"]:
                    self.rp["names"] = {"at": "192.0.2.10", **d["rp"]["names"]}
                return
            if "map" in d:      # nobody has drawn one yet
                self.scan.update(running=False, at=0)
                return
            if "called" in d:   # names as another bridge's settings bring them, in use or not: {"<ieee>": {"0": "…", "1": "…"}}
                for ieee, names in d["called"].items():
                    x = self.devices[ieee]
                    x["name"] = names.get("0", x["name"])
                    for e in x["eps"]:
                        e["name"] = names.get(str(e["id"]), e.get("name"))
                    self.touch(x)
                return
            if "scale" in d:
                self.scale = d["scale"]
                return
            if "scan" in d:     # somebody signs in at Xiaomi's; or what goes wrong
                self.mi.update({"state": "fetch", "from": time.time()} if d["scan"] is True else {"state": "failed", "error": d["scan"]})
                return
            if "lock" in d:     # a kept Bluetooth sensor whose key doesn't fit any more
                x = self.devices[d["lock"]]
                x["key"] = "wrong"
                return self.touch(x)
            if "fw_room" in d:  # what it can hold, and what it said beforehand
                self.fw_room, self.fw_told = d["fw_room"], d.get("told")
                return
            if "found" in d:    # these join now, all at once, and none of join()'s: [["switch", 15617]]
                self.joining = True
                for kind, node in d["found"]:
                    model, keys, ins, outs, values, battery = FOUND[kind]
                    x = device(node, None, model, [None] * keys, ins, outs, values, battery)
                    x.update(ready=False, step=2, asleep=False, full=x["eps"], eps=[])
                    self.add(x)
                return
            if "known" in d:    # one of them has said what it is
                x = self.at(d["known"])
                x.update(ready=True, eps=x.pop("full"))
                x.pop("step"), x.pop("asleep")
                return self.touch(x)
            if "again" in d:    # one that is here already is paired again: until "known" the bridge has only its name and those of its keys
                x = self.at(d["again"])
                x.update(ready=False, step=2, asleep=False, full=x.get("full") or x["eps"], paired_again=x.get("paired_again", 0) + 1)
                x["eps"] = [{"id": e["id"], "name": e["name"]} for e in x["eps"] if e.get("name")]
                return self.touch(x)
            if "asleep" in d:
                x = self.at(d["asleep"])
                x["asleep"] = True
                return self.touch(x)
            if "quiet" in d:
                self.nearby.clear()
                return
            if "radio" in d:
                self.radio = d["radio"]
                self.devices.clear()
                return
            if "loop" in d:     # a trigger, or link/<id>, that kept setting itself off
                self.status.setdefault(d["loop"], {"count": 0})["loop"] = True
                return
            if "door" in d:     # it closes, or is open again
                return self.door(d["door"])
            if "wired" in d:        # which of the two ends are on a cable
                self.wired, self.rl_wired = "bridge" in d["wired"], "zigrouter" in d["wired"]
                return
            if "zigrouter" in d:    # how it is found, and what a test comes to
                self.rl_says, self.rl_result = d["zigrouter"], d.get("result", self.rl_result)
                return
            if "wakes" in d:    # a device that is read, and how it takes that: "answers", "dumb" or "misses"
                return self.wakes(self.at(d["wakes"]), d.get("does", "answers"), d.get("lacks", []))
            if "press" in d:
                return self.press(d["node"], d["ep"], d["press"])
            x = self.at(d["node"])
            if "sleepy" in d:   # said to sleep, as one taken over may be until it was asked
                x["sleepy"] = d["sleepy"]
                return self.touch(x)
            if "clusters" in d:     # of its first endpoint, more or fewer than it had; None: it never said
                x["eps"][0]["in"] = d["clusters"]
                if d["clusters"] is None:
                    x["ready"] = False
                    for k in ("in", "out"):
                        x["eps"][0].pop(k, None)
                return self.touch(x)
            if "heard" in d:
                x["seen"] = int(time.time())
                return self.touch(x)
            next(e for e in x["eps"] if e["id"] == d["ep"])["values"][d["attr"]] = d["v"]
            self.touch(x)

    def just_taken(self):
        """Known by what the other bridge had written down: the names, the
        model, the endpoints. What is on the mains has answered since, but for
        a lamp without power; what sleeps hasn't, or not to the end."""
        for x in self.devices.values():
            if x.get("ble") or not x["sleepy"] and x["node"] != 0x1A04:
                continue
            x.update(ready=False, step=0, asleep=False)
            for k in ("type", "code"):
                x.pop(k, None)
            for e in x["eps"]:
                for k in ("in", "out", "profile", "device", "values"):
                    e.pop(k, None)
            x["seen"] = int(time.time()) - 15 * 3600
        lamp, remote, knob, leak = (self.at(n) for n in (0x1A04, 0x2B01, 0x2B02, 0x2B07))
        lamp.update(step=1, asleep=True, seen=int(time.time()) - 5 * 86400)
        remote.update(step=1, asleep=True, seen=int(time.time()) - 30)      # pressed, and it never answers
        remote["eps"][0]["name"], remote["eps"][1]["name"] = "Ceiling", "壁燈"
        knob.update(model="lumi.remote.acn004", seen=int(time.time()) - 5 * 86400,
                    eps=[{"id": 1, "name": "Desk"}, {"id": 2}, {"id": 3}])      # two keys, and both at once
        leak.pop("model")                                                   # of no known kind
        for x in self.devices.values():
            self.touch(x)

    # ---- requests ---------------------------------------------------------------------

    # ---- Thread, on a board with a second radio ----

    def thread_begin(self, state):
        """on, off, failed, no_firmware, old_firmware, new_firmware"""
        fw = None if state == "no_firmware" else "SL-OPENTHREAD/%s_GitHub-0123456; EFR32; Dec  4 2026 13:34:45" % {"old_firmware": "2.2.2.0", "new_firmware": "4.0.1.0"}.get(state, "3.1.2.0")
        self.th = {"on": state != "off", "state": "running" if state == "on" else state, "firmware": fw, "since": 0,
                   "devices": 3 if state == "on" else 0, "channel": 25, "pan": "0x5A20", "name": "Nami-0A1B",
                   "dataset": self.thread_dataset(1)}

    @staticmethod
    def thread_dataset(n):
        """As long as a real one, with nothing of anybody's network in it."""
        return "0e080000000000010000" + "000300001935060004001fffe00208" + "%016x" % n + "0708fd00000000000001" + "0510" + "%032x" % n + "03094e616d692d30413142" + "01025a20" + "0410" + "%032x" % (n + 1) + "0c0402a0f7f8"

    def thread_answer(self, what, d, body):
        x = self.th
        if what == ("GET", "thread"):
            o = {"on": x["on"], "state": x["state"]}
            if x["state"] == "failed":
                o["error"] = "crashes"
            if x["firmware"]:
                o["firmware"] = x["firmware"]
            if x["state"] == "running":
                joined = time.time() - x["since"] > 3
                o.update(role="leader" if joined else "detached", name=x["name"], channel=x["channel"], pan=x["pan"], routers=1,
                         children=x["devices"] if joined else 0, devices=x["devices"] if joined else 0, via="wifi", others=0)
            return o
        if what == ("PUT", "thread"):
            if not isinstance(d.get("on"), bool):
                return "bad_request"
            if x["state"] in ("no_firmware", "old_firmware", "new_firmware"):
                x["on"] = d["on"]
                return None
            x.update(on=d["on"], state="running" if d["on"] else "off", since=time.time())
            return None
        if what == ("POST", "thread/firmware"):
            if b"zigbee" in body[:200] or len(body) < 100:
                return "not_radio_firmware"
            time.sleep(1)
            self.thread_begin("on")
            x = self.th
            x["devices"], x["since"] = 0, time.time()
            return None
        if x["state"] != "running":
            return "thread_offline"
        if what == ("GET", "thread/network"):
            return {"dataset": x["dataset"]}
        if what == ("PUT", "thread/network"):
            s = d.get("dataset", "")
            if len(s) < 100 or len(s) % 2 or not re.fullmatch("[0-9a-fA-F]+", s):
                return "bad_dataset"
            x.update(dataset=s, since=time.time(), name="MyHome", channel=15, devices=0)
            return None
        if what == ("POST", "thread/new-network"):
            x.update(dataset=self.thread_dataset(int(time.time())), since=time.time(), devices=0)
            return None
        return "bad_request"

    def request(self, method, path, query, body):
        if self.url:
            return self.forward(method, path, query, body)
        try:
            d = json.loads(body) if body and not path.startswith(("drivers/", "zigbee/firmware", "zigbee/move/file")) and not path.endswith("/firmware") else {}
        except ValueError:
            return 400, {"error": "bad_request"}
        waited = (method, path) != ("GET", "devices") or self.wait(query)
        with self.lock:
            why = self.answer(method, path, query, d, body)
            if not waited and isinstance(why, dict):
                why["waited"] = False
        if isinstance(why, tuple):
            return why
        return (400 if why not in ("no_device", "no_rule", "no_driver") else 404, {"error": why}) if isinstance(why, str) else (200, {} if why is None else why)

    def wait(self, query):
        """GET devices?since=&wait=: until there is news or its time is up. False when there is no room for one more."""
        try:
            since, seconds = (int(query.get(k, ["0"])[-1]) for k in ("since", "wait"))
        except ValueError:
            return True
        if not since or seconds <= 0 or self.places is None:
            return True
        with self.lock:
            if self.waiting >= self.places:
                return False
            self.waiting += 1
        is_now = lambda: (self.zb_on, self.radio, bool(self.rp), self.permit_until > time.time())
        begun, was, news = time.time(), is_now(), None
        try:
            while time.time() < begun + min(seconds, 25):
                with self.lock:
                    if since < self.full or since > self.rev or any(p["rev"] > since for p in self.presses):
                        return True
                    if news is None and (self.rev > since or is_now() != was):
                        news = time.time()
                if news and time.time() >= news + 0.1:
                    return True
                time.sleep(0.02)
            return True
        finally:
            with self.lock:
                self.waiting -= 1

    def forward(self, method, path, query, body):
        q = "?" + "&".join("%s=%s" % (k, v[-1]) for k, v in query.items()) if query else ""
        r = urllib.request.Request(self.url.rstrip("/") + "/api/" + path + q, data=body or None, method=method,
                                   headers={"X-Nami": "1", "Host": "10.0.2.15" if "127.0.0.1" in self.url else self.url.split("/")[2]})
        try:
            with urllib.request.urlopen(r, timeout=45) as a:
                return a.status, json.loads(a.read() or b"{}")
        except urllib.error.HTTPError as e:
            return e.code, json.loads(e.read() or b"{}")

    def radio_is(self, firmware=None):
        znp = self.board == "zbbpro"
        return {"firmware": ("Z-Stack 3.x.0 20250321" if znp else "EmberZNet 8.0.2.0" if self.board == "mr5u" else "EmberZNet 9.1.2.0") if firmware is None else firmware,
                "firmware_file": "hex" if znp else "gbl"}

    # A Tasmota bridge of 12 devices. By its address: 0.0.0.0 doesn't answer,
    # 0.0.0.1 has SetOption66 on; the first take-over finds it still on.
    def around(self):
        """What is heard but can't be added. One is being carried to the bridge."""
        near = self.scale or -78 if self.scale or self.still else -84 + int(time.time() * 2) % 45
        said = [("Kitchen scale", "", 0x0000, 0x181D, 0, near, True), ("", "LYWSD03MMC", 0, 0xFE95, 0x055B, -61, True), ("", "", 0, 0xFE95, 0x0863, -66, True),
                ("[TV] Den", "", 0x0075, 0, 0, -58, True), ("", "", 0x004C, 0, 0, -49, False), ("", "", 0x0B0B, 0, 0, -72, True)]
        said += [("", "", c, u, 0, r, False) for c, u, r in ((0x4C, 0, -63), (0x4C, 0, -68), (0x4C, 0, -71), (0, 0xFEF3, -70), (6, 0, -73), (0, 0, -69),
                                                             (0x4C, 0, -84), (0x4C, 0, -88), (0x75, 0xFD5A, -86), (0, 0, -90), (0, 0, -91))]
        return [{"mac": "%s:00:00:5A:01:%02X" % ("C0" if f else "5A", i), "fixed": f, "name": n, "model": m, "company": c, "service": u, "product": p, "rssi": r}
                for i, (n, m, c, u, p, r, f) in enumerate(said)]

    def keys(self, method, q, d):
        """The sign-in to a Xiaomi account: the code is for the page that asked."""
        m, at = self.mi, time.time() - self.mi["from"]
        if method == "GET":
            if m["state"] == "start" and at > 0.7:
                m.update({"state": "wait", "from": time.time()})
            elif m["state"] == "wait" and at > (300 if self.still else 12):
                m.update({"state": "failed", "error": "expired"} if self.still else {"state": "fetch", "from": time.time()})
            elif m["state"] == "fetch" and at > 3.2:
                m.update(state="done", keys=list(ACCOUNT))
                for x in self.nearby:
                    if x["model"] == "MCCGQ02HL":
                        x.update(name="Front door", encrypted=False, values={"Contact": 0, "BatteryPercentage": 90})
                        x.pop("key", None)
                        m["keys"].append((x["id"], "Front door"))
            fetch = m["state"] == "fetch"
            r = {"state": m["state"], "region": min(8, 1 + int(at / 0.4)) if fetch else 0, "regions": 8, "found": len(ACCOUNT) + 1 if m["state"] == "done" else min(3, int(at)) if fetch else 0,
                 "devices": [{"id": i, "name": n} for i, n in m["keys"] if i not in self.devices]}
            if m["state"] == "wait":
                r["left"] = max(0, 300 - int(time.time() - m["from"]))
                if q.get("view") == [m["view"]]:
                    r.update(qr=QR, link="https://account.xiaomi.com/longPolling/login?ticket=lp_made-up")
            if m["state"] == "failed":
                r["error"] = m["error"]
            return r
        if method == "POST":
            if m["state"] in ("start", "wait", "fetch"):
                return "busy"
            self.mi = {"state": "start", "from": time.time(), "view": d["view"], "error": None, "keys": []}
        elif method == "DELETE":
            m.update(state="off", keys=[])
        else:
            x = next((x for x in [*self.nearby, *self.devices.values()] if d["id"] in (x.get("id"), x.get("ieee")) and x.get("key")), None)
            if not x:
                return "no_device"
            if not re.fullmatch("[0-9a-fA-F]{32}|[0-9a-fA-F]{24}", d["key"]):
                return "bad_key"
            if d["key"] != "00112233445566778899aabbccddeeff":
                return "wrong_key"
            del x["key"]
            if "ieee" in x:
                self.touch(x)
            else:
                x.update(encrypted=False, values={"Contact": 1})
        return None

    def moving(self, method, d):
        m = self.move
        if self.board != "zbbpro":
            return "not_supported"
        if method == "GET":
            if m["state"] == "reading":
                at = (time.time() - m["from"]) * (4 if self.still else 1)
                bad = {"0.0.0.0": "no_answer", "0.0.0.1": "option66"}.get(m["host"])
                if at > 1 and bad:
                    self.move = m = {"state": "none", "error": bad}
                elif at > 14:
                    self.move = m = {"state": "ready", "error": None, "host": m["host"], "devices": 12, "links": 7, "channel": 20, "at": int(time.time()), "file": m.get("file", False), "here": m.get("file", False), "same": m.get("file", False)}
                else:
                    n = max(0, min(12, int(at * 2) - 1))
                    step = "network" if at < 1 else "devices" if at < 7 else "keys"
                    m.update(step=step, devices=n, done=n if step != "keys" else int((at - 7) * 28), total={"network": 0, "devices": 12, "keys": 200}[step])
            return dict({k: v for k, v in m.items() if k != "from"}, own=0 if self.moved else sum(not x.get("ble") and not x.get("lan") for x in self.devices.values()))
        if method == "POST":
            if not d.get("host"):
                return "host"
            self.move = {"state": "reading", "error": None, "host": d["host"], "from": time.time()}
        elif method == "DELETE":
            self.move = {"state": "none", "error": None}
        elif m["state"] != "ready":
            return "not_read"
        elif not d.get("replace"):
            return "has_devices"
        elif not self.zb_on:
            self.move, self.moved, self.after = {"state": "none", "error": None}, 1, m["host"]
            for x in self.devices.values():     # known by name only, until they are asked
                x["ready"] = bool(x.get("ble"))
            return {"restart": True}
        else:       # mock_server.py restarts then
            self.move, self.moved = {"state": "none", "error": None}, 1
            return {"restart": True}
        return None

    def role(self):
        return "repeater" if self.rp else "coordinator"

    # Of the made-up networks, the first search finds none that is open, the
    # second one two of them.
    def repeater(self):
        r, over = self.rp, time.time() >= self.rp["until"]
        if r["state"] == "searching" and over:
            r.update(state="no_network", error="closed") if r["tries"] == 1 else r.update(state="choosing")
        elif r["state"] == "joining" and over:
            r["state"] = "online"
        o = {"on": True, "role": "repeater", "repeater": True, "state": r["state"], **self.radio_is({"old_firmware": "7.4.5.0", "no_answer": ""}.get(r["state"])), "permit": 0,
             "devices": sum(not x.get("ble") and not x.get("lan") for x in self.devices.values()), "error": r["error"],
             "left": max(0, 26 + int(r["until"] - time.time())) if r["state"] == "searching" else 0}
        if r["state"] == "choosing":
            o["networks"] = [{"pan": "0x5A11", "channel": 15, "lqi": 168}, {"pan": "0x5A22", "channel": 25, "lqi": 61}]
        if r["state"] == "online":
            weak = r["pan"] == "0x5A22"
            o.update(pan=r["pan"], channel=25 if weak else 15, lqi=61 if weak else 168, direct=not weak, children=0 if weak else 2)
            o.update(node="0x3B9C", ieee="FADEC000A55A9F9C", via="0x1E64" if weak else "0x0000", near=len(self.rp_near(weak)), power=20)
            o.update(r.get("says", {}))
            if r.get("test"):
                o["test"] = self.rp_test()
            o["names"] = self.rp_names()
            if "read" in self.rp["names"] and o["via"] in self.RP_NAMES:
                o["via_name"] = self.RP_NAMES[o["via"]]
        if self.carries:
            o["carrier"] = dict({"on": True, "key": False, "linked": False}, **r.get("carrier", {}))
        return o

    # What those are called, once their coordinator was asked. One has no name.
    RP_NAMES = {"0x4F2A": "Hall ceiling light", "0x91C3": "客廳插座", "0x2D07": "Balcony door", "0xB6E0": "Kitchen counter lights and the extractor hood",
                "0x7A15": "臥室溫溼度計", "0x1E64": "Landing repeater"}

    def rp_ask(self, d):
        n = self.rp["names"]
        if self.rp["state"] != "online":
            return "offline"
        if "until" in n:
            return "busy"
        if d.get("host") == "":
            return "host"
        n.update(until=time.time() + 1.5, ask=d)

    def rp_names(self):
        n, now = self.rp["names"], time.time()
        if n.get("until", now + 1) <= now:
            d, how = n.pop("ask"), n.get("how")
            n.pop("until")
            host = d.get("host") or n["at"]
            n["error"] = {"0.0.0.0": "no_answer", "0.0.0.1": "other", "0.0.0.2": "not_tasmota"}.get(d.get("host")) or (
                "not_found" if how == "hidden" and not d.get("host") else "password" if how == "locked" and d.get("password") != "secret" else None)
            n["failed"] = now if n["error"] else 0
            n["times"] = n.get("times", 0) + 1 if n["error"] else 0
            if not n["error"]:
                n.update(read=now, host=host)
        locked, tries = n.get("how") == "locked" and ("read" in n or n.get("error") == "password"), n.get("times", 0)
        o = {"running": "until" in n, "locked": locked, "error": n.get("error")}
        o["due"] = not o["running"] and not locked and now - n.get("failed", 0) > (600 if tries > 2 else 60) and (tries < 3 or "read" in n) and now - n.get("read", 0) > 3600
        if locked or "read" in n:
            o["host"] = n.get("host", n["at"])
        if "read" in n:
            o.update(count=55, named=54, age=int(now - n["read"]) + n.get("old", 0))
        return o

    # Who a repeater hears: the coordinator, routers and what sleeps behind it.
    def rp_near(self, weak):
        far = [("0x1E64", "router", 61), ("0xC3D8", "router", 34)]
        named = self.RP_NAMES if "read" in self.rp["names"] else {}
        return [dict(node=n, type=k, lqi=q, ieee="FADEC000A55A%s" % n[2:], **({"name": named[n]} if n in named else {})) for n, k, q in (far if weak else [
            ("0x0000", "coordinator", 168), ("0x4F2A", "router", 231), ("0x91C3", "router", 188), ("0x2D07", "end", 0), ("0xB6E0", "router", 152),
            ("0x7A15", "end", 0), ("0xC3D8", "router", 96), ("0x1E64", "router", 58)])]

    # Its map: [who, by whom it gets to the coordinator, how that hears it, kind].
    # The coordinator's own numbers are half of the others': a CC2652's are lower as well.
    RP_WAYS = [("0x4F2A", "0x0000", 214, "router"), ("0x91C3", "0x0000", 176, "router"), ("0xB6E0", "0x3B9C", 152, "router"), ("0x1E64", "0x4F2A", 92, "router"),
               ("0xC3D8", "0x3B9C", 96, "router"), ("0x2D07", "0x3B9C", 188, "end"), ("0x7A15", "0x3B9C", 204, "end"), ("0x5D40", "0xB6E0", 47, "router"),
               ("0x66F1", "0x4F2A", 131, "end"), ("0x8B22", "0x1E64", 120, "end"), ("0x90AE", "0x91C3", 143, "end"), ("0xA771", "0x5D40", 101, "end")]
    RP_SIDE = [("0x4F2A", "0x91C3", 166), ("0xB6E0", "0xC3D8", 118), ("0x91C3", "0xC3D8", 71), ("0x1E64", "0x5D40", 38), ("0x3B9C", "0x4F2A", 231), ("0x3B9C", "0x91C3", 188), ("0x3B9C", "0x1E64", 58)]

    def rp_map(self, live):
        me, num, r = 0x3B9C, lambda t: int(t, 16), self.rp
        ways = [(me, 0, 168, "router")] + [(num(a), num(b), q, k) for a, b, q, k in self.RP_WAYS]
        named = {num(k): v for k, v in self.RP_NAMES.items()} | {0x5D40: "後陽台插座", 0x66F1: "Front door"} if "read" in r["names"] else {}
        scan = r.get("scan", {"at": 0, "from": 0})
        routers = [0] + [a for a, b, q, k in ways if k == "router" and a != me]
        asked = min(len(routers), int((time.time() - scan["from"]) / (0.3 if self.still else 1))) if scan["from"] else len(routers)
        if scan["from"] and asked == len(routers):
            r["scan"] = scan = {"at": int(time.time()), "from": 0}
        running, mute = bool(scan["from"]), 0xC3D8
        o = {"running": running, "live": running and live, "asked": asked if scan["at"] or running else 0, "total": len(routers) if scan["at"] or running else 0, "at": scan["at"],
             "silent": [], "self": 0, "nodes": [], "links": [], "routes": []}
        if not (running and live or scan["at"]):
            return o
        told = {me, *routers[:asked]} if running and live else {me, *routers}
        both = lambda a, b, q: [[a, b, q if a else q // 2, 2], [b, a, q if b else q // 2, 2]]
        links = [x for a, b, q, k in ways for x in ([[b, a, q, 1]] if k == "end" else both(a, b, q))] + [x for a, b, q in self.RP_SIDE for x in both(num(a), num(b), q)]
        links = [x for x in links if x[0] in told and x[0] != mute]
        there = [me, 0] + [n for n in dict.fromkeys(x[1] for x in links) if n not in (0, me)]
        kind = {0: "coordinator", **{a: k for a, b, q, k in ways}}
        o.update(self=me, links=links, routes=[[a, 0, b] for a, b, q, k in ways if k == "router" and a in told and a != mute], silent=[mute] if not running and mute in there else [],
                 nodes=[[n, kind[n]] + ([named[n]] if n in named else [self.RP_NAME] if not n and named else []) for n in there])
        return o

    RP_NAME = "Upstairs bridge"

    # Four questions to the next hop, one after the other.
    def rp_test(self):
        ms, n = [18, 27, 41, 22], min(4, int((time.time() - self.rp["test"]) / 0.5))
        got = [] if self.rp.get("says", {}).get("mute") else ms[:n]
        o = {"running": n < 4, "sent": min(4, n + 1), "answered": len(got)}
        return dict(o, avg=round(sum(got) / len(got)), min=min(got), max=max(got)) if got else o

    # As nb_groups.c: a list from before a change is refused, and while Zigbee
    # rests only names change.
    def put_groups(self, d, resting):
        if d.pop("rev", self.groups_rev) != self.groups_rev:
            return "changed"
        who = lambda doc: {(g["id"], m["dev"], m["ep"]) for g in doc["groups"] for m in g.get("members", [])}
        if resting and who(d) != who(self.groups):
            return resting
        self.groups = d
        self.groups_rev += 1
        return None

    def repeater_do(self, d):
        r, do = self.rp, d.get("do")
        if do == "search":
            r.update(state="searching", error="", tries=r["tries"] + 1, until=time.time() + 4)
        elif do == "join":
            r.update(state="joining", pan=d["pan"], until=time.time() + 1.5)
        elif do == "leave":
            r.update(state="no_network", error="")
            r.pop("scan", None)
        elif do == "test":
            if r["state"] != "online":
                return "offline"
            r["test"] = time.time()
        elif do == "carry" and isinstance(d.get("on"), bool):
            r["carrier"] = dict(r.get("carrier", {}), on=d["on"])
        else:
            return "bad_request"

    def shown(self, x):
        on = self.board in ("zbbpro", "mr5u") and self.zb_on
        return dict({k: v for k, v in x.items() if k not in ("broken", "full")}, **({"settings": True} if on and settable(x) else {}), **({"relay": dict(x["relay"], state=self.rl_state(x["relay"]["by"]))} if x.get("relay") else {}), **({"firmware": True} if self.with_updates and x["ready"] and not x.get("ble") and not x.get("lan") else {}))

    # Lamps on the network, as nb_yeelight.c finds them: two answer everybody,
    # one only when it is asked by its address, which ends in .9.
    def yeelight(self, method, d):
        now = time.time()
        there = [{"id": "00021A2B3C4D5E6F", "model": "desklamp", "host": "192.168.1.31"}, {"id": "000200000A0B0C0D", "model": "ceiling10", "host": "192.168.1.44"},
                 {"id": "0002000000EE0001", "model": "stripe", "host": "192.168.1.9"}]
        if method == "POST":
            host = d.get("host", "")
            if host and not re.fullmatch(r"\d+(\.\d+){3}", host):
                return "bad_address"
            self.yl = {"at": now, "host": host}
            return None
        spent = now - self.yl["at"]
        found = [x for i, x in enumerate(there) if (x["host"] == self.yl["host"] if self.yl["host"] else i < 2 and self.lamps_answer) and spent > 0.6 + 0.9 * i]
        if method == "GET":
            return {"searching": spent < 4, "found": [dict(x, known=x["id"] in self.devices) for x in found]}
        x = next((x for x in found if x["id"] == d.get("id")), None)
        if not x:
            return "no_device"
        if x["id"] not in self.devices:
            self.lamp_on_lan(x["id"], "Yeelight " + x["model"] + " " + x["id"][-4:], x["model"], x["host"])
        return None

    def lamp_on_lan(self, ieee, name, model, host, **more):
        dev = device(0, name, "Yeelight " + model, [None], [6, 8, 768], [], {"Power": 1, "Dimmer": 153, "CT": 250})
        del dev["node"], dev["manuf"], dev["lqi"]
        dev.update(ieee=ieee, lan=host, type="end", **more)
        dev["eps"][0]["device"] = 268
        self.add(dev)

    # What Tuya's devices can set: each answers for its own, as zb_tuya.c asks.
    # The garage's says nothing, and a plug's lock takes no other value. Of a
    # model that has answered once only the values are read, one by one.
    # Reading one that sleeps (docs/http-api.md). It wakes when a test says so
    # (poke()), or by itself after a while when nobody tests.
    def reads_of(self, method, x, d):
        if not x:
            return "no_device"
        now, o = time.time(), self.reads.get(x["ieee"])
        if method == "DELETE":
            self.reads.pop(x["ieee"], None)
            x.pop("reads", None)
            return self.touch(x)
        if method == "PATCH":
            if not o or o["state"] != "waiting":
                return "not_running"
            o["often"] = now if d["often"] else 0
            return None
        if method == "POST":
            what = [{"name": r} if isinstance(r, str) else r for r in d.get("read", [])]
            if not 0 < len(what) <= 8:
                return "bad_request"
            if any(not re.match(r"[A-Z][A-Za-z]{3,}$|[0-9A-Fa-f]{4}/[0-9A-Fa-f]{4}$", w["name"]) or w["name"] == "Nonsense" for w in what):
                return "unknown_attribute"
            self.reads[x["ieee"]] = {"state": "waiting", "from": now, "often": 0, "asked": 1, "got": 0, "woke": 0, "log": [(now, "asked", None)],
                                     "items": [{"name": w["name"], "ep": w.get("ep") or 1, "state": "waiting"} for w in what]}
            x["reads"] = "waiting"
            return self.touch(x)
        if not o:
            return {"state": "none"}
        if o["state"] == "waiting":
            at, last, _ = o["log"][-1]
            if last == "asked" and now - at > 3:
                o["log"].append((now, "lost", None))
            elif o["often"] and now - at > 3 and last != "asked":
                o["log"].append((now, "asked", None))
                o["asked"] += 1
            if not self.still and now - o["from"] > 12:
                self.wakes(x, "answers", [])
        return {"state": o["state"], "since": int(now - o["from"]), **({"often": max(0, int(300 - now + o["often"]))} if o["often"] else {}),
                "asked": o["asked"], "got": o["got"], "woke": o["woke"], "items": o["items"],
                "log": [{"ago": int(now - t), "what": w, **({"name": n} if n else {})} for t, w, n in o["log"][:-21:-1]]}

    def wakes(self, x, does, lacks):
        now, o = time.time(), self.reads[x["ieee"]]
        if o["log"][-1][1] == "asked":
            o["log"].append((now, "lost", None))
        o["woke"] += 1
        o["asked"] += 1
        o["log"] += [(now, "woke", None), (now, "asked", None)]
        x["seen"] = int(now)
        if does == "misses":
            o["log"].append((now, "lost", None))
            return self.touch(x)
        o["got"] += 1
        o["log"].append((now, "got", None))
        has = {"BatteryPercentage": 87, "BatteryVoltage": 2.9, "ModelId": x["model"], "SWBuildID": "3000-0001", "0402/0000": 2150}
        for i in (i for i in o["items"] if i["state"] in ("waiting", "silent")):
            v = next((e["values"][i["name"]] for e in x["eps"] if i["name"] in e.get("values", {})), has.get(i["name"]))
            i["state"] = "silent" if does == "dumb" else "none" if i["name"] in lacks or v is None else "value"
            i.update({"value": v} if i["state"] == "value" else {"status": 134} if i["state"] == "none" else {})
            o["log"].append((now, i["state"], i["name"]))
        if does != "dumb":
            o.update(state="done", often=0)
            x["reads"] = "done"
        self.touch(x)

    def settings(self, method, x, d):
        if not x:
            return "no_device"
        if not settable(x):
            return "not_supported"
        now, garage = time.time(), x["name"] == "Garage switch"
        kind = "garage" if garage else x["model"]
        if method == "POST":
            self.asked = {"dev": x["ieee"], "at": now, "known": kind in self.kinds and not d.get("anew")}
            return None
        mine = self.asked.get("dev") == x["ieee"]
        has = self.own.setdefault(x["ieee"], own_settings(x))
        if method == "PUT":
            for i in has:
                if mine and i["key"] == d.get("key") and i.get("ep", 0) == d.get("ep", 0):
                    i.update(want=d["value"], until=now + 1.2)
                    return None
            return "no_setting"
        if not mine:
            return {"state": "none", "items": []}
        known, since = self.asked["known"], now - self.asked["at"]
        if since < (6 if garage else 1.5) and not known:
            return {"state": "asking", "items": []}
        if garage:
            return {"state": "silent", "items": []}
        self.kinds.add(kind)
        out = []
        for n, i in enumerate(has):
            if known and since < 0.6 * (n + 1) or x["name"] == "Shelf strip":
                o = {k: i[k] for k in ("key", "ep") if k in i}
                out.append(dict(o, busy=True) if since < 0.6 * (n + 1) else o)  # one that doesn't say how it is
                continue
            if i.get("until") and now > i["until"]:
                i["refused"] = i["key"] == "lock"
                if not i["refused"]:
                    i["value"] = i["want"]
                i["until"] = None
            o = {k: i[k] for k in ("key", "ep") if k in i}
            o["value"] = i["want"] if i.get("until") else i["value"]
            o.update({"busy": True} if i.get("until") else {"refused": True} if i.get("refused") else {})
            out.append(o)
        return {"state": "ready", "items": out}

    # New firmware for a device: what zb_ota.c says on the way. The bathroom's
    # finds the file unfit, the garage's never answers.
    def device_firmware(self, method, x, body):
        if not self.with_updates:
            return "not_found"
        if not x:
            return "no_device"
        u, now = self.fw, time.time()
        mine = u.get("dev") == x["ieee"]
        going = u.get("state") in ("offered", "sending", "installing")
        if method == "POST":
            if going and not mine:
                return "busy"
            if not going:
                self.fw = {"dev": x["ieee"], "state": "asking", "at": now, "version": self.fw_runs.get(x["ieee"], 0x1005)}
            return None
        if method == "PUT":
            if going:
                return "busy"
            if not mine or u["state"] == "silent":
                return "ask_first"
            if body[:4] != b"\x1e\xf1\xee\x0b":
                return "not_ota_file"
            if len(body) > self.fw_room:
                return "too_large"
            u.update(state="offered", at=now, to=int.from_bytes(body[14:18], "little"), size=len(body), sent=0)
            return None
        if method == "DELETE":
            if not mine or u["state"] not in ("offered", "sending"):
                return "not_running"
            u.update(state="failed", why="stopped")
            return None
        if not mine:
            return {"state": "none", "busy": going, "room": self.fw_room}
        t = now - u["at"]
        if u["state"] == "asking" and t > 1:
            u["state"] = "silent" if x["name"] == "Garage switch" else "known"
        elif u["state"] == "offered" and t > 1.5:
            u.update(state="sending", at=now)
        elif u["state"] == "sending":
            u["sent"] = min(u["size"], int(u["size"] * t / 8))
            if u["sent"] == u["size"]:
                u.update(state="failed", why="refused") if x["name"] == "Bathroom switch" else u.update(state="installing", at=now)
        elif u["state"] == "installing" and t > 2:
            self.fw_runs[x["ieee"]] = u["to"]
            u.update(state="done", version=u["to"])
        o = {"room": self.fw_told or self.fw_room, **{k: u[k] for k in ("state", "version", "to", "why") if k in u}}
        if u["state"] not in ("asking", "silent"):
            o.update(manuf=4742, type=513)
        else:
            o.pop("version")
        if u["state"] == "sending":
            o.update(sent=u["sent"], size=u["size"], stopping=False, left=round((u["size"] - u["sent"]) / 200))
        return o

    def answer(self, method, path, query, d, body):
        left = max(0, int(self.permit_until - time.time()))
        what = (method, path)
        if what == ("PUT", "zigbee"):    # mock_server.py restarts then
            if d.get("on") and self.after:
                if d.get("after") != self.after:
                    return "changed"
                self.after = None
                for x in self.devices.values():
                    x["ready"] = True
            changed = self.zb_on != d.get("on", self.zb_on) or bool(self.rp) != d.get("repeater", bool(self.rp))
            self.zb_on = d.get("on", self.zb_on)
            if d.get("repeater", bool(self.rp)) != bool(self.rp):
                self.rp = {"state": "no_network", "error": "", "tries": 0, "until": 0, "says": {}, "names": {"at": "192.0.2.10"}} if d["repeater"] else None
            self.rev += 1
            self.full = self.rev
            self.bt["state"] = self.bt_state()
            return {"restart": changed}
        if not self.zb_on:
            if what == ("GET", "zigbee"):
                return {"on": False, "role": self.role(), "repeater": False, "state": "disabled", **self.radio_is(""), "devices": sum(not x.get("ble") and not x.get("lan") for x in self.devices.values()), "permit": 0, **({"after": self.after} if self.after else {})}
            if what == ("PUT", "groups"):
                return self.put_groups(d, "zigbee_off")
            if what in (("POST", "groups/command"), ("POST", "zigbee/permit"), ("POST", "map/scan")):
                return "zigbee_off"
        if self.rp:
            if what == ("GET", "zigbee"):
                return self.repeater()
            if what == ("GET", "zigbee/near"):
                return {"devices": self.rp_near(self.rp.get("pan") == "0x5A22")} if self.rp["state"] == "online" else "offline"
            if what == ("POST", "zigbee/near/names"):
                return self.rp_ask(d)
            if what == ("GET", "map"):
                return self.rp_map(bool(query.get("live")))
            if what == ("POST", "map/scan"):
                if self.rp["state"] != "online":
                    return "offline"
                scan = self.rp.setdefault("scan", {"at": 0, "from": 0})
                scan["from"] = scan["from"] or time.time()
                return None
            if what == ("POST", "zigbee/repeater"):
                return self.repeater_do(d)
            if what == ("PUT", "groups"):
                return self.put_groups(d, "repeater")
            if what in (("POST", "groups/command"), ("POST", "zigbee/new-network"), ("PUT", "zigbee/network")):
                return "repeater"
            if what in (("POST", "zigbee/permit"), ("GET", "zigbee/network")):
                return "offline"
        if what == ("GET", "zigbee"):
            if self.radio != "online":
                return {"on": True, "role": "coordinator", "state": self.radio, **self.radio_is("EZSP 13"), "devices": 0, "permit": 0}
            return {"on": True, "role": "coordinator", "repeater": False, "state": "online", **self.radio_is(), "devices": len(self.devices), "permit": left, "channel": 20, "pan": "0x147D", "ieee": "FADEC000A55A0000"}
        if what == ("POST", "zigbee/permit"):
            self.permit_until = time.time() + d.get("seconds", 0)
            return None
        if not self.with_bluetooth and what[1].startswith("bluetooth"):
            return {"on": False, "state": "none", "one_radio": False, "lamp_left": 0, "heard": []} if what == ("GET", "bluetooth") else "not_supported"
        if what == ("GET", "bluetooth"):
            return dict(self.bt, one_radio=self.tight, around=14, heard=self.nearby if self.bt["state"] == "on" else [],
                        lamp_left=max(0, int(self.lamp.get("until", 0) - time.time())))
        if what == ("GET", "bluetooth/around"):
            return {"devices": self.around() if self.bt["state"] == "on" else []}
        if what[1] == "bluetooth/keys":
            if not self.with_keys:
                return "not_found"
            return self.keys(method, query, d)
        if what == ("PUT", "bluetooth"):
            self.bt = {"on": d["on"], "state": "off" if not d["on"] else "cable" if self.tight and self.zb_on else "restart"}
            return None
        if what == ("POST", "bluetooth/keep"):
            x = next((x for x in self.nearby if x["id"] == d.get("id")), None)
            if not x or x["encrypted"]:
                return "encrypted" if x else "no_device"
            self.nearby.remove(x)
            v, dev = x["values"], device(0, "%s %s" % (x["model"], x["id"][-4:]), x["model"], [None] * (x["buttons"] or 1),
                                         [c for k, c in (("Temperature", 1026), ("Humidity", 1029), ("SoilMoisture", 1032)) if k in x["values"]],
                                         [6] if x["buttons"] else [], x["values"], x["values"].get("BatteryPercentage", 100))
            del dev["node"]
            zone = next((z for k, z in (("LockState", 32769), ("Brushing", 32770)) if k in v), None)
            if zone:
                dev["zone"] = zone
                dev["eps"][0]["in"].append(1280)
            dev.update(ieee=x["id"], ble=True, rssi=x["rssi"], lqi=max(0, min(255, (x["rssi"] + 100) * 11 // 3)))
            self.add(dev)
            return None
        if what == ("POST", "bluetooth/lamp"):
            # The made-up lamp understands the third way.
            do = d.get("do")
            if self.bt["state"] != "on":
                return "bluetooth_off"
            if do == "pair":
                self.lamp = {"until": time.time() + 40}
            elif do == "stop":
                self.lamp.pop("until", None)
            elif do == "follow":
                self.lamp = {"hear": d["id"], "at": time.time()}
            elif do == "unfollow":
                self.devices[d["id"]]["lamp"] = 0
                self.touch(self.devices[d["id"]])
            elif do == "blink":
                self.lamp["blink"] = d["way"]
            elif do == "keep":
                dev = device(0, "LampSmart Pro 5A1E", "LampSmart Pro", [None], [6, 8, 768], [], {"Power": 1, "Dimmer": 254, "CT": 217})
                del dev["node"], dev["seen"], dev["manuf"], dev["lqi"]  # it never says anything
                dev.update(ieee="0001C0FFEE005A1E", ble=True, lamp=0, type="end")
                dev["eps"][0]["device"] = 268
                self.lamp = {}
                self.add(dev)
                return {"id": dev["ieee"]}
            return None
        if path == "yeelight":
            return self.yeelight(method, d)
        if path == "zigbee/names":
            if method == "DELETE":
                self.old.update(waiting=0, error=None)
            if method == "POST":
                if d.get("host") == "0.0.0.0":
                    self.old.update(error="no_answer")
                else:
                    self.old = {"running": True, "done": 0, "total": 12, "waiting": 0, "error": None}
            return dict(self.old, names=OLD_NAMES[:self.old["waiting"]])
        if what == ("POST", "zigbee/move/file"):
            head = json.loads(body.split(b"\n")[0])
            if head.get("namibridge32") != "import":
                return "bad_file"
            self.move = {"state": "reading", "error": None, "host": head["host"], "from": time.time(), "file": True, "tried": True}
            return None
        if path == "zigbee/move":
            return self.moving(method, d)
        if path.split("/")[0] == "home":
            return self.smart.answer(what, query, d) if self.smart else (404, {"error": "not_found"})
        if path.startswith("thread"):
            return self.thread_answer(what, d, body) if self.th else ("bad_request" if method != "GET" else (404, {"error": "not_found"}))
        if what == ("POST", "zigbee/firmware"):
            return None if body[:4] == b"\xeb\x17\xa6\x03" or self.board == "zbbpro" and body[:1] == b":" else "not_radio_firmware"
        if what == ("GET", "zigbee/network"):
            return {"type": "namibridge32-zigbee", "pan": 5245, "channel": 20, "key": "made up"}
        if path in ("zigbee/network", "zigbee/new-network"):
            return None
        for x in list(self.devices.values()):
            if x.get("relay"):
                self.rl_state(x["relay"]["by"])
        if what == ("GET", "devices"):
            for x in self.devices.values():     # the app, a moment after it is asked for
                if x["ieee"] == self.lamp.get("hear") and time.time() > self.lamp["at"] + 1:
                    self.lamp = {}
                    x["lamp"] += 1
                    self.touch(x)
            since = int(query.get("since", ["0"])[-1])
            every = since < self.full or since > self.rev
            return {"rev": self.rev, "all": every, "state": "disabled" if not self.zb_on else "repeater" if self.rp else self.radio, "permit": left,
                    "presses": [{k: p[k] for k in ("dev", "ep", "press")} for p in self.presses if since and p["rev"] > since],
                    "devices": [self.shown(x)
                                for i, x in self.devices.items() if every or self.changed[i] > since]}
        if what == ("GET", "relays"):
            return self.rl_list()
        if what == ("GET", "map"):
            links = [[u, n, q, 1 if n in self.asleep else 2] for n, (u, q) in self.up.items()] + [[a, b, q, 2] for a, b, q in self.side]
            routes = [[n, 0, u] for n, (u, q) in self.up.items() if n not in self.asleep]
            if self.scan["running"] and query.get("live"):
                # Those nearest to the bridge have answered first.
                hops = lambda n: 0 if n == 0 else 1 + hops(self.up[n][0])
                told = {0, *sorted((r[0] for r in routes), key=lambda n: (hops(n), n))[:self.scan["asked"]]}
                return dict(self.scan, live=True, silent=[], links=[x for x in links if x[0] in told], routes=[r for r in routes if r[0] in told])
            if not self.scan["at"]:
                return dict(self.scan, live=False, silent=[], links=[], routes=[])
            return dict(self.scan, live=False, silent=[0x1A0C], links=links, routes=routes)
        if what == ("POST", "map/scan"):
            self.scan.update(running=True, asked=0)
            return None
        if path == "rules":
            return {"rev": self.rules_rev, **self.rules} if method == "GET" else self.put_rules(d)
        if what == ("GET", "rules/status"):
            return self.status
        if what == ("POST", "rules/run"):
            if not any(r["id"] == d.get("id") for r in self.rules["rules"]):
                return "no_rule"
            s = self.status.setdefault(d["id"], {"count": 0})
            s.update(count=s["count"] + 1, last=int(time.time()))
            return None
        if path == "groups":
            return {**self.groups, "rev": self.groups_rev} if method == "GET" else self.put_groups(d, None)
        if re.match(r"devices/\w+/firmware$", path):
            return self.device_firmware(method, self.devices.get(path.split("/")[1]), body)
        if path.endswith("/reads"):
            return self.reads_of(method, self.devices.get(path.split("/")[1]), d)
        if path.endswith("/settings"):
            return self.settings(method, self.devices.get(path.split("/")[1]), d)
        if what == ("POST", "groups/command"):
            for g in self.groups["groups"]:
                if g["id"] == d.get("id"):
                    for m in g["members"]:
                        self.command(m["dev"], {"ep": m["ep"], "cmd": d["cmd"], "v": d.get("v", [])})
            return None
        if what == ("GET", "restarts"):
            t = int(time.time())
            return [{"boot": 7, "why": "update", "version": "0.5.1", "at": t - 90000}, {"boot": 8, "why": "crash", "version": "0.5.1", "at": t - 40000},
                    {"boot": 9, "why": "power_on", "version": "0.5.1"}, {"boot": 10, "why": "zigbee_silent", "version": "0.6.0", "at": t - 600}]
        if what == ("GET", "drivers"):
            count = lambda model: {} if not self.zb_on or self.rp else {"devices": sum(x.get("model") == model for x in self.devices.values())}
            own = [("TS0601", "_TZE200_68nvbio9"), ("TS0201", "_TZ3000_ywagc4rj"), ("TS0207", "_TZ3000_k4ej3ww2"), ("SNZB-06P", "SONOFF"), ("ZBMicro", "SONOFF")]
            return {"drivers": [{"name": n + ".zb", "rules": 3, **count("TS0044"), **({"builtin": "same" if n == "ZBMicro" else "other"} if n in ("ZBMicro", "_TZE200_68nvbio9") and self.board in ("zbbpro", "mr5u") else {})} for n in self.drivers],
                    **({"builtin": [{"model": a, "manuf": b, **count(a)} for a, b in own]} if self.board in ("zbbpro", "mr5u") else {})}
        if path.startswith("drivers/"):
            name = path[8:-3]
            if method == "DELETE":
                return None if self.drivers.pop(name, None) else "no_driver"
            if not body.startswith(b"#Z2Tv1"):
                return "bad_document"
            self.drivers[name] = 1
            return None
        m = re.match(r"devices/([0-9A-F]{16})(?:/(\w+))?$", path)
        if not m or m.group(1) not in self.devices:
            return "no_device"
        x = self.devices[m.group(1)]
        if method == "DELETE":
            del self.devices[x["ieee"]]
            self.rev += 1
            self.full = self.rev
        elif method == "PATCH":
            why = self.names(x, d)
            if why:
                return why
            if "mqtt" in d:
                alone = (d["mqtt"] or {}).get("alone", {})
                if any(v is not False and re.search(r"[+#/\s]|^SENSOR$|^$", v.get("name", k)) for k, v in alone.items()):
                    return "topic"
                x["mqtt"] = d["mqtt"]
                if not alone and not (d["mqtt"] or {}).get("retain"):
                    del x["mqtt"]
            if self.set_fed(x, d):
                return "fed"
            if self.set_relay(x, d):
                return "relay"
            x["name"] = d.get("name", x["name"])
            for e in x["eps"]:
                e["name"] = d.get("eps", {}).get(str(e["id"]), e.get("name"))
            self.touch(x)
        elif m.group(2) == "relay":
            by = (x.get("relay") or {}).get("by")
            if method == "GET":
                at = self.rl_test.get(x["ieee"])
                if not at:
                    return {"state": "none"}
                if time.time() - at < (0.4 if self.still else 1.5):
                    return {"state": "working"}
                says = self.rl_state(by) if by else "unknown"
                if says == "ready" and self.rl_result == "delivered":
                    self.rl_at[by]["used"] = time.time()
                return {"state": "done", "result": self.rl_result if says == "ready" else says}
            if not by:
                return "relay"
            self.rl_test = {x["ieee"]: time.time()}
        elif m.group(2) == "command":
            return self.command(x["ieee"], d)
        elif m.group(2) == "interview" and self.with_updates:
            def ends():
                time.sleep(1 if self.still else 3)
                with self.lock:
                    x["ready"] = True
                    x.pop("step", None), x.pop("asleep", None)
                    self.touch(x)
            x.update(ready=False, step=2, asleep=False)
            self.touch(x)
            threading.Thread(target=ends, daemon=True).start()
        return None

    def command(self, ieee, d):
        x, v = self.devices[ieee], d.get("v", [])
        e = next((e for e in x["eps"] if e["id"] == (d.get("ep") or 1)), None)
        if not e:
            return "no_endpoint"
        if self.routed(x, e["id"], d):
            return None
        if x["failed"]:
            return None  # taken, but the device never confirms
        set_to = {"Power": lambda: {"Power": 1 - e["values"].get("Power", 0) if v[0] == 2 else v[0]}, "Dimmer": lambda: {"Dimmer": v[0], "Power": 1},
                  "CT": lambda: {"CT": v[0]}, "HueSat": lambda: {"Hue": v[0], "Sat": v[1]}, "PowerOnTimer": lambda: {"Power": 1},
                  "ShutterOpen": lambda: {"CurrentPositionLiftPercentage": 0}, "ShutterClose": lambda: {"CurrentPositionLiftPercentage": 100},
                  "ShutterLift": lambda: {"CurrentPositionLiftPercentage": v[0]}, "ShutterStop": dict}
        if d.get("cmd") not in set_to:
            return "unknown_command"
        if (x.get("relay") or {}).get("now"):
            self.rl_at[x["relay"]["by"]]["used"] = time.time()
        was = e["values"].get("Power")
        e["values"].update(set_to[d["cmd"]]())
        x["seen"] = int(time.time())
        if e["values"].get("Power") != was:
            self.feed(ieee, e["id"], e["values"]["Power"])
        self.touch(x)
        return None

    def put_rules(self, d):
        if d.pop("rev", self.rules_rev) != self.rules_rev:
            return "changed"
        used = set()
        for l in d.get("links", []):
            for m in l["members"]:
                k = (m["dev"], m["ep"])
                if k in used:
                    return "twice"
                used.add(k)
        self.rules = d
        self.rules_rev += 1
        return None
