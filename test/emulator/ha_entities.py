#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Reads the bridge's messages as Home Assistant's MQTT integration does.

No Home Assistant is needed, and this is none: it holds each message to the rules
of its source (homeassistant/components/mqtt, read in December 2026) and says what
state every entity would have. A key it doesn't know, a unit that a class doesn't
take, two entities with one id or a value that isn't one are errors.

  ha_entities.py <file>   lines of topic, retained (0 or 1) and payload, by tabs

With Jinja2 the templates are Home Assistant's own; ESP-IDF brings it along.
Without it a stand-in understands the two forms the bridge uses.
"""

import json
import re
import sys

try:
    from jinja2.sandbox import ImmutableSandboxedEnvironment
    ENV = ImmutableSandboxedEnvironment()
except ImportError:
    ENV = None

ROOT = {"dev", "o", "cmps", "avty", "avty_mode"}
DEVICE = {"ids", "name", "mf", "mdl", "sw", "cu", "via_device"}
COMMON = {"p", "uniq_id", "name", "dev_cla", "ent_cat"}
OWN = {
    "binary_sensor": {"stat_t", "val_tpl", "pl_on", "pl_off"},
    "sensor": {"stat_t", "val_tpl", "unit_of_meas", "stat_cla"},
    "switch": {"stat_t", "cmd_t", "val_tpl"},
    "light": {"stat_t", "cmd_t", "schema", "sup_clrm", "brightness", "bri_scl", "min_mirs", "max_mirs"},
    "cover": {"cmd_t", "pos_t", "pos_tpl", "set_pos_t"},
    "event": {"stat_t", "evt_typ"},
}
# The classes the bridge names, with the units Home Assistant takes for them.
CLASSES = {
    "sensor": {"temperature": {"°C"}, "humidity": {"%"}, "moisture": {"%"}, "atmospheric_pressure": {"hPa"}, "illuminance": {"lx"},
               "conductivity": {"µS/cm", "μS/cm"}, "carbon_dioxide": {"ppm"}, "pm25": {"µg/m³", "μg/m³"}, "pm10": {"µg/m³", "μg/m³"},
               "weight": {"kg"}, "power": {"W"}, "voltage": {"V"}, "current": {"A"}, "energy": {"kWh"}, "battery": {"%"}},
    "binary_sensor": {"door", "occupancy", "moisture", "smoke", "gas", "vibration", "lock", "running", "light", "connectivity"},
    "switch": {"outlet", "switch"},
    "event": {"button", "doorbell", "motion"},
    "light": set(),
    "cover": set(),
}
CONFIG = re.compile(r"homeassistant/device/([A-Za-z0-9_-]+)/config")


class Wrong(Exception):
    pass


def need(ok, *what):
    if not ok:
        raise Wrong(" ".join(str(w) for w in what))


def render(template, payload):
    """A value template over a payload, as text."""
    if not template:
        return payload
    try:
        value = json.loads(payload)
    except ValueError:
        value = None
    if ENV:
        return ENV.from_string(template).render(value=payload, value_json=value).strip()
    m = re.fullmatch(r"\{\{ value_json\.(\w+)( \| default\(''\))? \}\}", template)
    need(m, "a template the stand-in doesn't know:", template)
    v = (value or {}).get(m[1], "")
    return "None" if v is None else str(v)


def topic_ok(t):
    return isinstance(t, str) and t and not re.search(r"[+#\x00-\x1f\x7f-\x9f]", t)


class Entity:
    def __init__(self, device, key, c, availability):
        self.device, self.key, self.c, self.availability = device, key, c, availability
        self.platform = p = c.get("p")
        need(p in OWN, key, "is no platform of ours:", p)
        extra = set(c) - COMMON - OWN[p]
        need(not extra, key, "has keys a", p, "doesn't know:", extra)
        need(re.fullmatch(r"[A-Za-z0-9_]+", c.get("uniq_id") or ""), key, "has no unique id")
        need("name" not in c or c["name"] is None or (isinstance(c["name"], str) and c["name"].strip()), key, "has an empty name")
        for k in ("stat_t", "cmd_t", "pos_t", "set_pos_t"):
            need(k not in c or topic_ok(c[k]), key, "has a bad topic in", k)
        need(p == "cover" or "stat_t" in c, key, "has no state topic")
        need(p not in ("switch", "light", "cover") or "cmd_t" in c, key, "has no command topic")
        cla, unit = c.get("dev_cla"), c.get("unit_of_meas")
        need(cla is None or cla in CLASSES[p], key, "has a class that isn't one of a", p, cla)
        if p == "sensor" and cla:
            need(unit in CLASSES[p][cla], key, "has a unit its class doesn't take:", unit)
            need(c.get("stat_cla") == ("total_increasing" if cla == "energy" else "measurement"), key, "has the wrong state class")
        if p == "light":
            modes = c.get("sup_clrm")
            need(c.get("schema") == "json", key, "isn't a JSON light")
            need(isinstance(modes, list) and modes and len(set(modes)) == len(modes), key, "has no colour modes")
            need(modes in (["onoff"], ["brightness"]) or set(modes) <= {"color_temp", "hs", "xy"}, key, "mixes modes:", modes)
        if p == "event":
            need(isinstance(c.get("evt_typ"), list) and len(set(c["evt_typ"])) == len(c["evt_typ"]) > 0, key, "has no event types")
        self.name = c["name"] if "name" in c else c.get("dev_cla")
        need("name" in c or cla, key, "has neither a name nor a class")
        self.state = None           # unknown
        self.attributes = {}
        self.fired = []
        self.optimistic = p != "event" and not ("stat_t" in c or "pos_t" in c)

    def message(self, topic, payload, retained):
        c, p = self.c, self.platform
        if p == "event":
            if topic != c["stat_t"] or retained:
                return
            o = json.loads(payload)
            need(o.get("event_type") in c["evt_typ"], self.key, "isn't told of an event it knows:", payload)
            self.fired.append(o)
        elif p == "light" and topic == c["stat_t"]:
            self.light(json.loads(payload))
        elif p == "cover" and topic == c["pos_t"]:
            v = render(c.get("pos_tpl"), payload)
            if v:
                self.attributes["position"] = int(float(v))
                need(0 <= int(float(v)) <= 100, self.key, "is at an odd place:", v)
                self.state = "closed" if int(float(v)) == 0 else "open"
        elif topic == c.get("stat_t"):
            v = render(c.get("val_tpl"), payload)
            if v == "":
                return              # ignored: it stays as it was
            if v == "None":
                self.state = None
            elif p == "sensor":
                self.state = float(v)
            else:
                on, off = c.get("pl_on", "ON"), c.get("pl_off", "OFF")
                need(v in (on, off), self.key, "is told neither on nor off:", v)
                self.state = v == on

    def light(self, o):
        need("state" in o, self.key, "is told without a state, which Home Assistant can't stand")
        need(o["state"] in ("ON", "OFF", None), self.key, "is told an odd state:", o["state"])
        self.state = None if o["state"] is None else o["state"] == "ON"
        modes = self.c["sup_clrm"]
        mode = o.get("color_mode", modes[0] if len(modes) == 1 else None)
        if "color_mode" in o:
            need(mode in modes, self.key, "is told a colour mode it hasn't:", mode)
            if mode == "color_temp":
                float(o["color_temp"])
            else:
                keys = {"hs": ("h", "s"), "xy": ("x", "y")}[mode]
                self.attributes["color"] = tuple(float(o["color"][k]) for k in keys)
                top = (360, 100) if mode == "hs" else (1, 1)
                need(all(0 <= v <= t for v, t in zip(self.attributes["color"], top)), self.key, "has an odd colour:", o)
        self.attributes["mode"] = mode
        self.attributes["mireds"] = o.get("color_temp")
        if "brightness" in o:
            need(0 < o["brightness"] <= self.c["bri_scl"], self.key, "has an odd brightness:", o["brightness"])
            self.attributes["brightness"] = round(o["brightness"] * 255 / self.c["bri_scl"])


class Home:
    """What Home Assistant would have made of all messages so far."""

    def __init__(self):
        self.kept = {}
        self.devices = {}           # object id: its config
        self.entities = {}          # unique id: Entity
        self.configs = 0

    def message(self, topic, payload, retained):
        if retained:
            if payload:
                self.kept[topic] = payload
            else:
                self.kept.pop(topic, None)
        m = CONFIG.fullmatch(topic)
        if m:
            self.configure(m[1], payload)
        else:
            need(not topic.endswith("/config"), "a config where Home Assistant doesn't look:", topic)
            for e in list(self.entities.values()):
                e.message(topic, payload, False)

    def configure(self, oid, payload):
        old = {u: e for u, e in self.entities.items() if e.device == oid}
        if not payload:
            self.devices.pop(oid, None)
            for u in old:
                del self.entities[u]
            return
        self.configs += 1
        o = json.loads(payload)
        need(not set(o) - ROOT, oid, "has keys nobody knows:", set(o) - ROOT)
        dev, origin, cmps = o.get("dev", {}), o.get("o", {}), o.get("cmps", {})
        need(not set(dev) - DEVICE, oid, "has device keys nobody knows:", set(dev) - DEVICE)
        need(dev.get("ids") and dev.get("name"), oid, "has no identifier or name")
        need(origin.get("name"), oid, "doesn't say where it comes from")
        need(isinstance(cmps, dict) and cmps, oid, "has no components")
        via = dev.get("via_device")
        need(not via or via in {d["dev"]["ids"] for d in self.devices.values()}, oid, "comes before the bridge it is behind:", via)
        avail = o.get("avty", [])
        for a in avail:
            need(topic_ok(a.get("t")) and not set(a) - {"t", "pl_avail", "pl_not_avail"}, oid, "has a bad availability:", a)
        need(o.get("avty_mode", "all") == "all" and (len(avail) == 1 or "avty_mode" in o), oid, "needs an availability mode")
        now = {}
        for key, c in cmps.items():
            e = Entity(oid, key, c, avail)
            u = c["uniq_id"]
            need(u not in now and (u not in self.entities or u in old), "two entities are called", u)
            if u in old and old[u].platform == e.platform:
                e.state, e.attributes, e.fired = old[u].state, old[u].attributes, old[u].fired
            now[u] = e
        for u in old:
            del self.entities[u]
        self.entities.update(now)
        self.devices[oid] = o
        # A new subscription is given what the server has kept.
        for topic, text in list(self.kept.items()):
            for u, e in now.items():
                if u not in old:
                    e.message(topic, text, True)

    def available(self, e):
        for a in e.availability:
            v = self.kept.get(a["t"])
            if v != a.get("pl_avail", "online"):
                need(v in (None, a.get("pl_not_avail", "offline")), a["t"], "says neither yes nor no:", v)
                return False
        return True

    def of(self, ieee, key):
        for e in self.entities.values():
            if e.device.endswith("_" + ieee) and e.key == key:
                return e
        return None


def main():
    home = Home()
    n = 0
    with open(sys.argv[1], encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            topic, retained, payload = line.rstrip("\n").split("\t", 2)
            try:
                home.message(topic, payload, retained == "1")
            except (Wrong, ValueError, KeyError, TypeError) as e:
                sys.exit(f"{sys.argv[1]}:{n}: {type(e).__name__}: {e}\n  {topic} {payload[:2000]}")
    if not home.entities:
        sys.exit("nothing was announced")
    print(f"ha_entities: {n} messages, {len(home.devices)} devices, {len(home.entities)} entities, 0 failed"
          + ("" if ENV else " (without Jinja2)"))


if __name__ == "__main__":
    main()
