# SPDX-License-Identifier: GPL-3.0-or-later
"""What NamiBridge32 can take over from the backup of a Tasmota bridge.

The import file has a JSON object per line (docs/import.md): a head, the
bridge's own answers about its Zigbee network, which the firmware reads as if
it asked the bridge itself (nb_move.c), documents for the HTTP API, and notes
on what has no counterpart.

Berry scripts are programs, so only what is a list in them comes along: the
pairs and groups that the scripts of the first bridge this was written for
keep in _persist.json, remotes named after what they switch, and rules made of
known commands. All else is a note with the line it is in.
"""
import json
import re
import struct
import time
import urllib.parse
from pathlib import Path

PRESS = {"DimmerStepUp": "turn_up", "DimmerStepDown": "turn_down", "ColorTempStepUp": "press_turn_up",
         "ColorTempStepDown": "press_turn_down"}
LIDL = {"0": "single", "1": "double", "2": "hold"}
# Scripts whose work is part of NamiBridge32, or is read from _persist.json.
BUILT_IN = {"zb_sensor.be", "zb_switch.be", "zb_two_way_switch.be", "zb_two_way_switchV2.be", "zb_group_switch.be",
            "zb_remote_switch.be", "zb_watcher.be", "yeelight.be"}
BUILT_IN_JOBS = {"check_zigbee_devices", "zb0_watch"}


class No(Exception):
    """Has no counterpart, or isn't understood."""


# ---- Tasmota's settings --------------------------------------------------------------------


def settings_bytes(config):
    """config.dmp is scrambled from its third byte on."""
    b = bytearray(config[:4096])
    for i in range(2, len(b)):
        b[i] ^= (0x5A + i) & 0xFF
    return bytes(b) if len(b) == 4096 and struct.unpack("<H", b[2:4])[0] == 4096 else None


def settings_texts(config):
    b = settings_bytes(config)
    return [x.decode("utf-8", "replace") for x in b[0x17:0x17 + 699].split(b"\0")] if b else []


def mqtt(folder, status):
    text = settings_texts((folder / "config.dmp").read_bytes())
    if len(text) < 18 or not text[12]:
        return None
    port = struct.unpack("<H", settings_bytes((folder / "config.dmp").read_bytes())[0xEFC:0xEFE])[0]
    doc = {"enabled": status.get("StatusMQT", {}).get("MqttCount", 0) > 0, "host": text[12], "port": port or 1883, "user": text[14],
           "password": text[15]}
    if text[17] and "%" not in text[17]:
        doc["topic"] = text[17]
    return doc


# ---- Devices and commands ------------------------------------------------------------------


class Home:
    def __init__(self, answers):
        self.devices = [x["answer"]["ZbStatus3"][0] for x in answers if x["cmd"].startswith("ZbStatus3 ")]
        self.at = {}
        for d in self.devices:
            ieee = d.get("IEEEAddr", "").upper().replace("0X", "")
            if not ieee:
                continue
            for name, ep in [(d.get("Name"), 0), (d["Device"], 0)] + [(n, int(e)) for e, n in d.get("Names", {}).items()]:
                if name:
                    self.at.setdefault(name.lower(), (ieee, ep, d))

    def find(self, name):
        got = self.at.get(name.strip().lower())
        if not got:
            raise No(f"no device is called {name}")
        return got


def target(home, name):
    ieee, ep, _ = home.find(name)
    return {"dev": ieee, **({"ep": ep} if ep else {})}


def sources(home, name):
    """Where the messages with this name come from. Those of an endpoint with a
    name of its own have that one, not the device's: heard as well, the answer
    of the second key would undo what the first has just switched."""
    ieee, ep, d = home.find(name)
    if ep or not d.get("Names"):
        return [target(home, name)]
    left = [e for e in d.get("Endpoints", []) if e != 242 and str(e) not in d["Names"]]
    if not left:
        raise No(f"each endpoint of {name} has a name of its own, so it never happens")
    return [{"dev": ieee, "ep": e} for e in left]


def number(text):
    text = str(text).strip().strip("\"'")
    if text in ("value", "%value%"):
        return "$"
    if re.fullmatch(r"-?\d+(\.\d+)?", text):
        return float(text) if "." in text else int(text)
    raise No(f"the value {text}")


def zbsend(home, doc):
    doc = {k.lower(): v for k, v in doc.items()}
    send = doc.get("send")
    if not isinstance(send, dict) or not send or set(doc) - {"device", "group", "send", "endpoint"}:
        raise No("this ZbSend")
    out = []
    for cmd, v in send.items():
        v = [number(x) for x in str(v).split(",")] if v not in ("", None) else []
        if not re.fullmatch(r"[A-Za-z]+", cmd) or len(v) > 3:
            raise No("this ZbSend")
        cmd = "Power" if cmd.lower() == "power" else cmd
        if "group" in doc:
            out.append({"a": "group", "group": int(doc["group"]), "cmd": cmd, "v": v})
        else:
            to = target(home, str(doc.get("device", "")))
            if "endpoint" in doc:
                to["ep"] = int(doc["endpoint"])
            out.append({"a": "set", **to, "cmd": cmd, "v": v})
    return out


def command(home, text):
    """One of Tasmota's commands as actions."""
    name, _, rest = text.strip().partition(" ")
    name, rest = name.lower(), rest.strip()
    if name in ("backlog", "backlog0"):
        out = []
        for x in rest.split(";"):
            out += command(home, x) if x.strip() else []
        return out
    if name == "zbsend":
        try:
            # Tasmota puts the value in before it reads this, so it stands there without quotes.
            return zbsend(home, json.loads(re.sub(r"(?<=[:,\s])%value%(?=[,}\s])", '"%value%"', rest)))
        except ValueError:
            raise No("this ZbSend")
    if name == "event":
        what, _, v = rest.partition("=")
        return [{"a": "event", "name": what.strip(), **({"v": str(number(v))} if v else {})}]
    if name in ("publish", "publish2"):
        topic, _, payload = rest.partition(" ")
        if "%" in topic + payload.replace("%value%", ""):
            raise No("this Publish")
        return [{"a": "mqtt", "topic": topic, "payload": payload.replace("%value%", "{value}"), "retain": name == "publish2"}]
    if name == "delay":
        return [{"a": "wait", "s": max(1, round(int(rest) / 10))}]
    raise No(f"the command {name}")


def presses(to, kinds):
    return [{"t": "press", **to, "press": k} for k in kinds]


def condition(home, text):
    """ZbReceived#name#attribute=value and the like: what sets a rule off, any
    one of the list."""
    what, _, rest = text.strip().partition("#")
    what = what.lower()
    if what == "event":
        if re.search(r"[=<>!|]", rest):
            raise No("an event with a value")
        return [{"t": "event", "name": rest}]
    if (what, rest.lower()) in {("zbstate", "status=0"), ("system", "boot"), ("system", "init"), ("mqtt", "connected")}:
        return [{"t": "start"}]
    if what == "time" and (m := re.fullmatch(r"(?i)minute=(\d+)", rest)):
        return [{"t": "time", "at": f"{int(m[1]) // 60:02d}:{int(m[1]) % 60:02d}"}]
    if what == "time" and (m := re.fullmatch(r"(?i)(sunrise|sunset)", rest)):
        return [{"t": "sun", "at": m[1].lower()}]
    name, _, attr = rest.rpartition("#")
    m = re.fullmatch(r"([A-Za-z]\w*?)(?:(==?|!=|<|>)(-?[\w.]+))?", attr)
    if what != "zbreceived" or not name or not m:
        raise No(f"what sets it off: {text}")
    attr, op, v = m.groups()
    attr = "Power" if attr.lower() == "power" else attr
    when = [w for to in sources(home, name) for w in heard(to, home.find(name)[2], attr, op, v)]
    if len(when) > 8: # as many as a trigger can have
        raise No(f"{name} has too many keys for one trigger")
    return when


def heard(to, d, attr, op, v):
    if attr in PRESS and not op:
        return presses(to, [PRESS[attr]])
    if attr == "LidlPower":
        return presses(to, [LIDL[v]] if v in LIDL else LIDL.values())
    if attr == "Click":
        return presses(to, [v or "any"])
    if attr == "Power" and not any(k.startswith("Power") for k in d):
        # It has no state of its own: a remote or a knob that sends commands.
        kinds = {"0": "off", "1": "on", "2": "toggle"}
        return presses(to, [kinds[v]] if v in kinds else kinds.values())
    # Tasmota's rules fire with every message, whether or not it is news.
    if not op:
        return [{"t": "value", **to, "attr": attr, "op": "changes", "each": True}]
    return [{"t": "value", **to, "attr": attr, "op": op.replace("==", "="), "v": number(v), "each": True}]


# ---- Berry -----------------------------------------------------------------------------------


def uncomment(text):
    """Comments become spaces, so that places and lines stay."""
    out, i, quote = list(text), 0, None
    while i < len(text):
        c = text[i]
        if quote:
            if c == "\\":
                i += 1
            elif c == quote or c == "\n":
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "#":
            end = text.find("-#", i) + 2 if text.startswith("#-", i) else text.find("\n", i)
            end = len(text) if end <= 1 else end
            for j in range(i, end):
                if text[j] != "\n":
                    out[j] = " "
            i = end
            continue
        i += 1
    return "".join(out)


def arguments(text, at):
    """The arguments of a call whose '(' is at `at`, and where it ends."""
    out, depth, start, quote, i = [], 0, at + 1, None, at
    while i < len(text):
        c = text[i]
        if quote:
            if c == "\\":
                i += 1
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
            if not depth:
                out.append(text[start:i].strip())
                return out, i + 1
        elif c == "," and depth == 1:
            out.append(text[start:i].strip())
            start = i + 1
        i += 1
    raise No("its brackets")


def string(text):
    if len(text) < 2 or text[0] not in "\"'" or text[-1] != text[0] or text[0] in re.sub(r"\\.", "", text[1:-1]):
        raise No(f"{text[:40]}, which isn't a plain text")
    return re.sub(r"\\(.)", r"\1", text[1:-1])


class Script:
    def __init__(self, home, text, lamps):
        self.home, self.text, self.lamps = home, uncomment(text), lamps
        for job in BUILT_IN_JOBS:
            self.text = re.sub(r"(?ms)^def %s\b.*?^end\b" % job, lambda m: "\n" * m[0].count("\n"), self.text)

    def line(self, at):
        return self.text.count("\n", 0, at) + 1

    def web(self, event):
        """https_trigger(event): one address, filled in by a chain of ifs."""
        m = re.search(r"def\s+https_trigger\s*\(\s*(\w+)\s*\)(.*?)\nend", self.text, re.S)
        url = m and re.search(r'url\s*=\s*("[^"\n]*")', m[2])
        fill = m and re.search(r"string\.format\(\s*url\s*,([^)]*)\)", m[2])
        branch = m and re.search(r'%s\s*==\s*"%s"(.*?)\n\s*(?:elif|else|end)' % (m[1], re.escape(event)), m[2], re.S)
        if not (url and fill and branch):
            raise No(f"https_trigger for {event}")
        have = dict(re.findall(r'(\w+)\s*=\s*"([^"\n]*)"', branch[1]))
        out = string(url[1])
        for name in fill[1].split(","):
            if name.strip() not in have or "%s" not in out:
                raise No(f"https_trigger for {event}")
            out = out.replace("%s", have[name.strip()], 1)
        return {"a": "web", "url": urllib.parse.quote(out, safe=":/?&=#%+,;@~!*'()[]"), "any_cert": out.startswith("https:")}

    def call(self, name, args):
        if name == "tasmota.cmd":
            return command(self.home, string(args[0]))
        if name == "zbsend_switch":
            return [{"a": "set", **target(self.home, string(args[0])), "cmd": "Power", "v": [number(args[1])]}]
        if name == "zbsend_group":
            return [{"a": "group", "group": int(args[0]), "cmd": "Power", "v": [number(args[1])]}]
        if name == "zbsend_cmd":
            return zbsend(self.home, {"device": string(args[0]), "send": {string(args[1]): args[2]}})
        if name in ("zb_off_after", "zb_off_then_on"):
            to = {"a": "set", **target(self.home, string(args[0])), "cmd": "Power"}
            first = [{**to, "v": [0]}] if name == "zb_off_then_on" else []
            return first + [{"a": "wait", "s": int(args[1])}, {**to, "v": [1 if first else 0]}]
        if name == "https_trigger":
            return [self.web(string(args[0]))]
        if name in ("yeeight_switch", "yeelight_switch"):
            lamp = string(args[0])
            if lamp not in self.lamps:
                raise No(f"the address of the Yeelight {lamp}")
            v = number(args[1])
            # On is at full brightness there.
            what = {0: "off", 1: "on", 2: "toggle"}.get(v, "$")
            return [{"a": "yeelight", "host": self.lamps[lamp], "v": what, **({"bright": 100} if what in ("on", "$") else {})}]
        raise No(f"{name}()")

    def body(self, text):
        """[(only at night, actions)] of a function's body."""
        always, night, at, deep = [], [], 0, False
        while True:
            m = re.compile(r"[\s;]*(?:(if)\s+isNight\(\)|(end)\b|([\w.]+)\s*(?=\())").match(text, at)
            if not m:
                if text[at:].strip(" \t\n;"):
                    raise No(text[at:].strip().split("\n")[0][:60])
                break
            at = m.end()
            if m[1]:
                deep = True
            elif m[2]:
                if not deep:
                    raise No("its end")
                deep = False
            else:
                args, at = arguments(text, at)
                (night if deep else always).extend(self.call(m[3], args))
        return [(n, a) for n, a in ((False, always), (True, night)) if a]

    def rules(self):
        """(line, (triggers, whether all are wanted), actions, night) or (line, None, why, text) for each add_rule."""
        for m in re.finditer(r"\btasmota\.(add_rule|add_cron|add_driver|add_cmd|add_fast_loop)\s*(?=\()", self.text):
            line = self.line(m.start())
            source = self.text[m.start():].split("\n")[0].strip()
            try:
                args, _ = arguments(self.text, m.end())
                if m[1] != "add_rule":
                    if len(args) > 1 and args[1] in BUILT_IN_JOBS:
                        continue
                    raise No(m[1] + "()")
                names = arguments(args[0], 0)[0] if args[0].startswith("[") else [args[0]]
                conditions = [condition(self.home, string(n)) for n in names]
                # A list of patterns wants all of them in one message.
                when, every = conditions[0], len(conditions) > 1
                if every:
                    when = [{k: v for k, v in c[0].items() if k != "each"} for c in conditions]
                f = re.fullmatch(r"def\s*\([^)]*\)(.*)\bend", args[1], re.S)
                if not f:
                    raise No(f"the function {args[1][:40]}")
                if every and (any(len(c) > 1 or "dev" not in c[0] for c in conditions) or len({c[0]["dev"] for c in conditions}) > 1):
                    raise No("several things at once")
                for night, actions in self.body(f[1]):
                    yield line, (when, every), actions, night
            except (No, IndexError, ValueError) as e:
                yield line, None, str(e), source


# ---- All together ------------------------------------------------------------------------------


class Rules:
    def __init__(self, home):
        self.home, self.rules, self.links, self.used = home, [], [], set()

    def name(self, dev, extra=""):
        for want in (dev.get("ep", 0), 0):
            for name, (ieee, ep, d) in self.home.at.items():
                if ieee == dev.get("dev") and ep == want and not name.startswith("0x"):
                    return ((d.get("Names", {}).get(str(ep)) if ep else d.get("Name")) or name) + extra
        return "Tasmota" + extra

    def add(self, when, actions, night=False, name=None, every=False):
        first = when[0]
        rule = {"id": f"t{len(self.rules) + 1}", "name": (name or first.get("name") or (self.name(first) if "dev" in first else "Tasmota"))[:40], "on": True, "when": when}
        if every:
            rule["all"] = True
        if night:
            rule["if"] = [{"c": "night"}]
        rule["do"] = actions
        # Two rules on the same thing are one here, unless the first one waits.
        for r in self.rules:
            if any(a["a"] == "wait" for a in r["do"]):
                continue
            if r["when"] == rule["when"] and all(r.get(k) == rule.get(k) for k in ("all", "if")) and len(r["do"]) + len(actions) <= 12:
                r["do"] += actions
                return
        self.rules.append(rule)


def convert(folder):
    folder = Path(folder)
    commands = json.loads((folder / "commands.json").read_text())
    answers = [json.loads(x) for x in (folder / "zigbee.jsonl").read_text().splitlines()]
    status, files, notes = commands["Status 0"], folder / "files", []
    home, version = Home(answers), status["StatusFWR"]["Version"]
    rules = Rules(home)

    def note(kind, name, line=0, text="", why=""):
        notes.append({"note": kind, "name": name, "line": line, "text": text[:200], "why": why[:120]})

    persist = {}
    if (files / "_persist.json").exists():
        persist = json.loads((files / "_persist.json").read_text("utf-8", "replace"))
    # Only what is started: by autoexec.be, or as an extension.
    scripts = {}
    todo = ["autoexec.be"]
    while todo:
        name = todo.pop(0)
        at = files / name
        if name in scripts or not at.is_file():
            continue
        text = scripts[name] = at.read_text("utf-8", "replace")
        todo += re.findall(r"""\bload\(\s*["']/?([^"']+)["']""", uncomment(text))

    if any(n.startswith("zb_two_way_switch") for n in scripts):
        for group in persist.get("ZbBindTwoWaySwitch", []):
            try:
                members = [target(home, n) for n in group]
                members = [{"ep": 1, **m} for m in members]
                rules.links.append({"id": f"t{len(rules.links) + 1}", "name": group[0][:40], "on": True, "members": members})
            except No as e:
                note("pair", " / ".join(map(str, group)), why=str(e))
    if "zb_group_switch.be" in scripts:
        for name, group in persist.get("ZbGroupSwitch", {}).items():
            try:
                rules.add([{"t": "value", "ep": 1, **target(home, name), "attr": "Power", "op": "changes"}],
                          [{"a": "group", "group": int(group), "cmd": "Power", "v": ["$"]}], name=name)
            except No as e:
                note("group", name, why=str(e))
    if "zb_remote_switch.be" in scripts:
        for d in home.devices:
            ieee = d.get("IEEEAddr", "").upper().replace("0X", "")
            if any(k.startswith("Power") for k in d):
                continue
            names = {int(e): n for e, n in d.get("Names", {}).items()} or {0: d.get("Name", "")}
            for ep, name in names.items():
                # The first of these that is anywhere in the name.
                m = next(filter(None, (re.search(r"(%s)(.+)" % p, name) for p in ("g_", "e_", "#"))), None)
                if not m:
                    continue
                when = {"t": "press", "dev": ieee, **({"ep": ep} if ep else {}), "press": "single"}
                try:
                    if m[1] == "#":
                        do = {"a": "set", **target(home, m[2]), "cmd": "Power", "v": [2]}
                    elif m[1] == "g_":
                        do = {"a": "group", "group": int(m[2]), "cmd": "Power", "v": ["alt"]}
                    else:
                        do = {"a": "event", "name": m[2], "v": "{alt}"}
                    if m[1] != "#" and "#" in name:
                        do["v"] = [2] if do["a"] == "group" else "2" # then it doesn't alternate
                    rules.add([when], [do], name=name)
                except (No, ValueError) as e:
                    note("remote", name, why=str(e))
    for name, text in scripts.items():
        if name in BUILT_IN:
            continue
        for line, conditions, what, extra in Script(home, text, persist.get("YeeLight", {})).rules():
            if conditions:
                rules.add(conditions[0], what, extra, every=conditions[1])
            elif not (name == "autoexec.be" and "on_boot_bind" in extra):
                note("script", name, line, extra, what)
    for i in (1, 2, 3):
        r = commands.get(f"Rule{i}", {}).get(f"Rule{i}", {})
        if not isinstance(r, dict) or not r.get("Rules"):
            continue
        for m in re.finditer(r"(?is)\bon\s+(\S+)\s+do\s+(.*?)\s*(?:endon|break)\b", r["Rules"]):
            try:
                if r.get("State") != "ON":
                    raise No("it is switched off")
                when = condition(home, m[1])
                if r.get("Once") == "ON":
                    when = [{k: v for k, v in w.items() if k != "each"} for w in when]
                rules.add(when, command(home, m[2]))
            except (No, ValueError) as e:
                note("rule", f"Rule{i}", text=m[0], why=str(e))
    for k, v in commands.get("Timers", {}).items():
        if isinstance(v, dict) and v.get("Enable"):
            note("timer", k, text=json.dumps(v))

    lines = [{"namibridge32": "import", "v": 1, "host": status["StatusNET"]["IPAddress"], "name": status["StatusNET"]["Hostname"],
              "tasmota": version, "at": int(time.time()), "devices": len(home.devices)}] + answers
    doc = mqtt(folder, status)
    if doc:
        lines.append({"put": "mqtt", "body": doc})
    drivers = [f for f in sorted(files.glob("*.zb")) if f.read_text("utf-8", "replace").startswith("#Z2Tv1")]
    lines += [{"put": f"drivers/{f.name}", "text": f.read_text("utf-8", "replace")} for f in drivers]
    # What its YeeLight command calls them.
    lamps = [{"name": k, "host": v} for k, v in persist.get("YeeLight", {}).items()] if "yeelight.be" in scripts else []
    if rules.rules or rules.links or lamps:
        body = {"rules": rules.rules[:64], "links": rules.links[:32], **({"yeelights": lamps} if lamps else {})}
        for r in rules.rules[64:]:
            note("limit", r["name"])
        place = [commands.get(k, {}).get(k) for k in ("Latitude", "Longitude")]
        if all(place) and place != ["48.858360", "2.294442"]:   # Tasmota's own default
            body["place"] = {"lat": float(place[0]), "lon": float(place[1])}
        lines.append({"put": "rules", "body": body})
    keys = sum(x["cmd"].startswith("ZbZNPSend") for x in answers)
    return lines + notes, report(status, home, answers, keys, doc, drivers, rules, notes)


def report(status, home, answers, keys, doc, drivers, rules, notes):
    out = [f"# {status['StatusNET']['Hostname']}: what NamiBridge32 takes over", "",
           f"- Zigbee: {len(home.devices)} devices" + ("" if answers else ", since there is no network") +
           (", with their keys" if keys else ", without their own keys: some may have to be paired again" if answers else ""),
           f"- Triggers: {len(rules.rules)}, two-way switches: {len(rules.links)}",
           f"- Drivers: {', '.join(f.name for f in drivers) or 'none'}",
           f"- MQTT server: {doc['host'] if doc else 'none'}", ""]
    if notes:
        out += ["To be done by hand, if it is still needed:", ""]
        for n in notes:
            where = f"{n['name']}:{n['line']}" if n["line"] else n["name"]
            out.append(f"- {n['note']} {where}" + (f": `{n['text']}`" if n["text"] else "") + (f" ({n['why']})" if n["why"] else ""))
    return "\n".join(out) + "\n"
