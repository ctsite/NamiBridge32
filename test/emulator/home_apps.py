# SPDX-License-Identifier: GPL-3.0-or-later
"""The app of a smart home, for the emulator's tests: HomeKit's and Matter's side of
nb_home, which both show in the same way.

HomeKit's needs aiohomekit (pip install aiohomekit) in the Python of NB_HAP_PYTHON,
or in this one; Matter's needs matter.js, in the folder of NB_MATTER_JS:

    npm install @matter/main@0.18.2 @matter/nodejs@0.18.2
"""
import json
import os
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent


class AppError(Exception):
    pass


class App:
    host = "127.0.0.1"              # a board has an address

    def __init__(self, cmd, **more):
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=open(os.environ.get("NB_APP_LOG", os.devnull), "a"), text=True, **more)
        self.parts = {}             # of look(), by device
        self.wrong = []             # what it was last told of what it wanted
        self.answer()

    def answer(self):
        line = self.p.stdout.readline()
        if not line:
            raise AppError(f"{self.p.args[:2]} ended: are its packages there? See home_apps.py")
        r = json.loads(line)
        if "error" in r:
            raise AppError(r["error"])
        return r["r"]

    def ask(self, do, **q):
        self.p.stdin.write(json.dumps({"do": do, **q}) + "\n")
        self.p.stdin.flush()
        return self.answer()

    def close(self):
        self.p.stdin.close()
        self.p.kill()
        self.p.wait()

    def of(self, ieee, kind, at=0):
        """One part of a device: {"name", "number", …} by its kind, and which of them."""
        return [p for p in self.parts.get(ieee, []) if p["kind"] == kind][at]


class HomeKit(App):
    OUTLET = "outlet"
    KINDS = {0x49: "switch", 0x47: "outlet", 0x43: "lamp", 0x8C: "cover", 0x80: "contact", 0x83: "leak", 0x85: "motion",
             0x8A: "temperature", 0x82: "humidity", 0x84: "lux", 0x89: "button", 0x96: "battery", 0x87: "smoke", 0x7F: "co"}
    VALUES = {0x25: "on", 0x08: "dim", 0xCE: "ct", 0x13: "hue", 0x2F: "sat", 0x11: "temperature", 0x10: "humidity", 0x6A: "open", 0x22: "motion",
              0x68: "battery", 0x23: "name", 0x73: "press", 0x6B: "lux"}
    PRESS = {0: "single", 1: "double", 2: "hold"}

    def __init__(self, port):
        super().__init__([os.environ.get("NB_HAP_PYTHON", sys.executable), str(HERE / "hap_controller.py"), self.host, str(port)])

    def pair(self, pairing):
        # One pairing in a hundred fails with aiohomekit: it fills a number that begins with a
        # zero up to its length before it takes the hash, where the SDK and Apple's own ADK
        # leave the zeros out. The next one has other numbers.
        try:
            self.ask("pair", code=pairing["code"])
        except AppError as e:
            if "AuthenticationError" not in str(e):
                raise
            print("  the pairing needed a second try:", e, flush=True)
            self.ask("pair", code=pairing["code"])
        self.again()

    def look(self):
        self.parts = {}
        short = lambda t: int(t.split("-")[0], 16)
        for a in self.ask("list"):
            info = {short(c["type"]): c.get("value") for s in a["services"] if short(s["type"]) == 0x3E for c in s["characteristics"]}
            if a["aid"] == 1:
                continue
            for s in a["services"]:
                if short(s["type"]) in self.KINDS:
                    chars = {self.VALUES[short(c["type"])]: c for c in s["characteristics"] if short(c["type"]) in self.VALUES}
                    self.parts.setdefault(info[0x30].removeprefix("0x"), []).append(
                        {"kind": self.KINDS[short(s["type"])], "number": (a["aid"], s["iid"]), "ids": {k: (a["aid"], c["iid"]) for k, c in chars.items()},
                         "name": chars["name"]["value"] if "name" in chars else None, "device": info[0x23], "maker": info[0x20], "model": info[0x21]})
        return self.parts

    def again(self):
        """After the pairing, and when the bridge was away."""
        self.look()
        self.ask("listen", ids=[i for d in self.parts.values() for p in d for k, i in p["ids"].items() if k != "name"])

    def crowd(self, many):
        """That many more connections, each as a hub's. What went wrong."""
        return self.ask("crowd", many=many, ids=[i for d in self.parts.values() for p in d for k, i in p["ids"].items() if k != "name"])

    def value(self, part, what):
        """None where it says that it can't reach it."""
        (_, _, v), = self.ask("get", ids=[part["ids"][what]])
        return v.get("value") if not v.get("status") else None

    def set(self, part, **to):
        return self.put([[*part["ids"][k], v] for k, v in to.items()])

    def set_all(self, parts, on):
        return self.put([[*p["ids"]["on"], on] for p in parts])

    def put(self, values):
        self.wrong = [x for x in self.ask("put", values=values) if x[2].get("status")]
        return not self.wrong

    def presses(self):
        by = {tuple(p["ids"]["press"]): (ieee, [q for q in d if q["kind"] == "button"].index(p)) for ieee, d in self.parts.items() for p in d
              if p["kind"] == "button"}
        return [(*by[(a, i)], self.PRESS[v]) for a, i, v in self.ask("heard") if (a, i) in by]

    def reached(self, part):
        return self.value(part, "on") is not None

    def leave(self):
        self.ask("unpair")


class Matter(App):
    OUTLET = "switch"               # one kind for a key and an outlet
    KINDS = {0x100: "lamp", 0x101: "lamp", 0x10C: "lamp", 0x10D: "lamp", 0x10A: "switch", 0x202: "cover", 0x15: "contact", 0x43: "leak", 0x107: "motion",
             0x302: "temperature", 0x307: "humidity", 0x106: "lux", 0x0F: "button", 0x76: "smoke"}
    VALUES = {"on": lambda e: e["onOff"]["onOff"], "dim": lambda e: round(e["levelControl"]["currentLevel"] / 2.54),
              "ct": lambda e: e["colorControl"]["colorTemperatureMireds"], "temperature": lambda e: Matter.hundredth(e["temperatureMeasurement"]),
              "humidity": lambda e: Matter.hundredth(e["relativeHumidityMeasurement"]), "open": lambda e: not e["booleanState"]["stateValue"],
              "motion": lambda e: e["occupancySensing"]["occupancy"]["occupied"], "battery": lambda e: e["powerSource"]["batPercentRemaining"] / 2}

    def __init__(self, port):
        self.kept, self.port = tempfile.TemporaryDirectory(), port
        self.open()

    def open(self):
        super().__init__(["node", str(HERE / "matter_controller.mjs"), self.host, str(self.port), self.kept.name])

    @staticmethod
    def hundredth(cluster):
        return None if cluster["measuredValue"] is None else cluster["measuredValue"] / 100

    def close(self):
        super().close()
        self.kept.cleanup()

    def pair(self, pairing):
        self.ask("pair", code=pairing["code"])
        self.look()

    def again(self):
        """It would hear from a bridge in the network that it is back. So here it is as if
        somebody had opened the app."""
        super().close()
        self.open()
        self.ask("known")
        self.look()

    def look(self):
        self.parts = {}
        all_ = {int(n): e for n, e in self.ask("list").items()}
        about = lambda e: e.get("bridgedDeviceBasicInformation")
        above = {c: n for n, e in all_.items() if about(e) for c in e["descriptor"]["partsList"]}
        rows = []
        for n, e in all_.items():
            i = about(all_[above.get(n, n)])
            if not i or not i.get("uniqueId"):
                continue            # the bridge itself, and what holds its devices
            ieee, ep, _ = i["uniqueId"].split("-")
            more = {"device": i["nodeLabel"], "name": i["nodeLabel"], "maker": i["vendorName"], "model": i["productName"], "top": above.get(n, n)}
            kinds = [self.KINDS[t["deviceType"]] for t in e["descriptor"]["deviceTypeList"] if t["deviceType"] in self.KINDS]
            rows += [(ieee, int(ep), n, {"kind": k, "number": n, **more}) for k in kinds + ["battery"] * ("powerSource" in e)]
        for ieee, _, _, p in sorted(rows, key=lambda r: r[:3]):
            self.parts.setdefault(ieee, []).append(p)
        return self.parts

    def value(self, part, what):
        return self.VALUES[what](self.ask("list")[str(part["number"])])

    def set(self, part, **to):
        n, plain = part["number"], {"transitionTime": 0, "optionsMask": {}, "optionsOverride": {}}
        calls = [[n, "onOff", "on" if to["on"] else "off", None]] if "on" in to else []
        calls += [[n, "levelControl", "moveToLevelWithOnOff", {"level": round(to["dim"] * 2.54), **plain}]] if "dim" in to else []
        calls += [[n, "colorControl", "moveToColorTemperature", {"colorTemperatureMireds": to["ct"], **plain}]] if "ct" in to else []
        return self.call(calls)

    def set_all(self, parts, on):
        return self.call([[p["number"], "onOff", "on" if on else "off", None] for p in parts])

    def call(self, calls):
        """A scene for a room is sent all at once, and one for a whole home as Matter has it, five
        under way: each message has a number, what is 32 older than the newest counts for
        nothing, and so what was lost on the way can't be sent again if there are many."""
        self.wrong = [x for x in self.ask("call", calls=calls, many=int(os.environ.get("NB_AT_ONCE", len(calls) if len(calls) <= 16 else 5))) if x]
        return not self.wrong

    def presses(self):
        by = {p["number"]: (ieee, [q for q in d if q["kind"] == "button"].index(p)) for ieee, d in self.parts.items() for p in d if p["kind"] == "button"}
        return [(*by[n], how) for n, how in self.ask("heard") if n in by]

    def reached(self, part):
        return self.ask("list")[str(part["top"])]["bridgedDeviceBasicInformation"]["reachable"]

    def leave(self):
        self.ask("unpair")
