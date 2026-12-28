#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What tools/tasmota_convert.py makes of a Tasmota bridge's backup: its
devices, scripts and rules here are made up."""
import json
import struct
import sys
import tempfile
import urllib.parse
import urllib.request
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import tasmota_backup  # noqa: E402
import tasmota_convert  # noqa: E402

done = failed = 0


def check(got, want, what):
    global done, failed
    done += 1
    if got != want:
        failed += 1
        print(f"FAILED: {what}\n  got  {got}\n  want {want}")


def device(node, name, names=None, **more):
    return {"Device": f"0x{node:04X}", "Name": name, **({"Names": names} if names else {}), "IEEEAddr": f"0x{node:016X}", "Endpoints": [1], **more}


HALL, STAIRS, REMOTE, DOOR, KNOB, LAMP = (f"{n:016X}" for n in range(0x101, 0x107))
BODY = f"{0x107:016X}"
DEVICES = [device(0x101, "Hall", {"1": "Ceiling", "2": "Porch"}, Power=0, Power2=1), device(0x102, "Stairs", Power=0),
           device(0x103, "Remote", {"1": "#Porch", "2": "g_12", "3": "e_Tea", "4": "#Gone"}), device(0x104, "Door", Contact=0),
           device(0x105, "Knob"), device(0x106, "Lamp", Power=1, Dimmer=9), device(0x107, "Body", Occupancy=0, Illuminance=1)]
AUTOEXEC = "load('rules.be')\nload('zb_remote_switch.be')\nload('zb_group_switch.be')\nload('zb_two_way_switchV2.be')\nload('yeelight.be')\n# load('old.be')\n"
RULES = r'''import webclient
#- a block
tasmota.add_rule("ZbReceived#Hall#Power", def () zbsend_switch("Lamp", 0) end) -#
def zbsend_switch(name, value)
  tasmota.cmd(string.format('ZbSend {"Device":"%s","Send":{"POWER":%s}}', name, value))
end
def https_trigger(event)
  var url = "https://192.0.2.8/hook?token=%s&name=%s"
  if event == "Door"
    var token = "made-up"
    var name = "Front door"
  else
    return
  end
  url = string.format(url, token, name)
end
tasmota.add_rule("ZbReceived#Door#Contact=1", def () https_trigger("Door") end)
tasmota.add_rule("ZbReceived#Door#Contact==0", def ()
  zbsend_switch("Porch", 1)   # with a comment, and "quotes"
  if isNight()
    zb_off_after("Lamp", 60)
  end
end)
tasmota.add_rule("ZbReceived#Stairs#Power", def (value) zbsend_group(12, value) zb_off_after("Lamp", 5) end)
tasmota.add_rule("ZbReceived#Stairs#Power", def (value) zbsend_switch("Lamp", 1) end)
tasmota.add_rule("ZbReceived#Knob#DimmerStepUp", def (value) zbsend_cmd("Lamp", "DimmerUp", value) end)
tasmota.add_rule("ZbReceived#Knob#Power", def () zbsend_switch("Lamp", 2) end)
tasmota.add_rule("ZbReceived#Nobody#Power", def () zbsend_switch("Lamp", 2) end)
tasmota.add_rule("ZbReceived#Hall#Power", def () my_own("Lamp") end)
tasmota.add_rule("Event#Tea", def () yeeight_switch("Tea lamp", 2) end)
tasmota.add_rule("Event#Tea2", def (value) yeeight_switch("Tea lamp", value) end)
tasmota.add_rule(["ZbReceived#Body#Occupancy=1", "ZbReceived#Body#Illuminance=0"], def () zbsend_switch("Lamp", 1) end)
tasmota.add_rule(["ZbReceived#Body#Occupancy=1", "ZbReceived#Body#Illuminance=0"], def () zbsend_switch("Porch", 1) end)
tasmota.add_rule(["ZbReceived#Body#Occupancy=1", "ZbReceived#Door#Contact=0"], def () zbsend_switch("Porch", 1) end)
tasmota.add_rule("ZbReceived#Body#Occupancy=1", def () zbsend_switch("Lamp", 2) end)
tasmota.add_rule("Event#Tea", def () for i:0..3 zbsend_switch("Lamp", 2) end end)
tasmota.add_cron("0 0 7 * * *", def () zbsend_switch("Lamp", 1) end, "early")
'''
PERSIST = {"YeeLight": {"Tea lamp": "192.0.2.9"}, "ZbGroupSwitch": {"Ceiling": 40}, "ZbBindTwoWaySwitch": [["Ceiling", "Stairs"], ["Porch", "Gone"]]}
RULE1 = 'on ZbReceived#Door#Contact=1 do backlog ZbSend {"Device":"Porch","Send":{"Power":1}}; Publish home/door %value% endon on Time#Minute=425 do ZbSend {"Group":12,"Send":{"Power":0}} endon on Wifi#Connected do Led 1 endon'


def convert(devices, files, commands=None, config=bytes(4096)):
    with tempfile.TemporaryDirectory() as d:
        d = Path(d)
        (d / "files").mkdir()
        for name, text in files.items():
            (d / "files" / name).write_text(text if isinstance(text, str) else json.dumps(text), "utf-8")
        (d / "config.dmp").write_bytes(config)
        answers = [{"cmd": "ZbConfig", "answer": {"ZbConfig": {}}}] + [{"cmd": "ZbStatus3 " + x["Device"], "answer": {"ZbStatus3": [x]}} for x in devices]
        (d / "zigbee.jsonl").write_text("".join(json.dumps(x, ensure_ascii=False) + "\n" for x in answers), "utf-8")
        status = {"StatusNET": {"IPAddress": "192.0.2.7", "Hostname": "old"}, "StatusFWR": {"Version": "13.0.0.1"}}
        (d / "commands.json").write_text(json.dumps({"Status 0": status, **(commands or {})}))
        return tasmota_convert.convert(d)


lines, report = convert(DEVICES, {"autoexec.be": AUTOEXEC, "rules.be": RULES, "old.be": "tasmota.add_rule('Odd', nil)", "_persist.json": PERSIST,
                                  "zb_remote_switch.be": "", "zb_group_switch.be": "", "yeelight.be": "", "zb_two_way_switchV2.be": "",
                                  "a.zb": "#Z2Tv1\n:X*\n", "b.zb": "something else"},
                        {"Rule1": {"Rule1": {"State": "ON", "Rules": RULE1}}, "Rule2": {"Rule2": {"State": "OFF", "Rules": "on Event#x do Event y endon"}},
                         "Timers": {"Timers": "ON", "Timer1": {"Enable": 1, "Time": "07:00"}, "Timer2": {"Enable": 0}},
                         "Latitude": {"Latitude": "12.500000"}, "Longitude": {"Longitude": "34.250000"}})
check(lines[0] | {"at": 0}, {"namibridge32": "import", "v": 1, "host": "192.0.2.7", "name": "old", "tasmota": "13.0.0.1", "at": 0, "devices": 7}, "the head")
check([x["cmd"] for x in lines if "cmd" in x], ["ZbConfig"] + [f"ZbStatus3 0x01{n:02X}" for n in range(1, 8)], "the answers, as they were")
check([x["put"] for x in lines if "put" in x], ["drivers/a.zb", "rules"], "what is put where: a file that isn't a driver stays")
body = next(x["body"] for x in lines if x.get("put") == "rules")
check(body["place"], {"lat": 12.5, "lon": 34.25}, "where the sun rises")
check([x["members"] for x in body["links"]], [[{"ep": 1, "dev": HALL}, {"ep": 1, "dev": STAIRS}]], "two-way switches")


def of(when):
    return [r["do"] if "if" not in r else (r["if"], r["do"]) for r in body["rules"] if r["when"][0] == when]


press = {"t": "press", "dev": REMOTE, "press": "single"}
lamp = {"a": "set", "dev": LAMP, "cmd": "Power"}
check(of({"t": "value", "ep": 1, "dev": HALL, "attr": "Power", "op": "changes"}), [[{"a": "group", "group": 40, "cmd": "Power", "v": ["$"]}]], "a group switch, and nothing from the comment")
check(of({**press, "ep": 1}), [[{"a": "set", "dev": HALL, "ep": 2, "cmd": "Power", "v": [2]}]], "a button for a device")
check(of({**press, "ep": 2}), [[{"a": "group", "group": 12, "cmd": "Power", "v": ["alt"]}]], "a button for a group")
check(of({**press, "ep": 3}), [[{"a": "event", "name": "Tea", "v": "{alt}"}]], "a button for an event")
check(of({"t": "value", "dev": DOOR, "attr": "Contact", "op": "=", "v": 1, "each": True}),
      [[{"a": "web", "url": "https://192.0.2.8/hook?token=made-up&name=Front%20door", "any_cert": True},
        {"a": "set", "dev": HALL, "ep": 2, "cmd": "Power", "v": [1]}, {"a": "mqtt", "topic": "home/door", "payload": "{value}", "retain": False}]], "a web hook, and a rule of Tasmota's own for the same")
check(of({"t": "value", "dev": DOOR, "attr": "Contact", "op": "=", "v": 0, "each": True}),
      [[{"a": "set", "dev": HALL, "ep": 2, "cmd": "Power", "v": [1]}], ([{"c": "night"}], [{"a": "wait", "s": 60}, {**lamp, "v": [0]}])], "what happens at night only")
check(of({"t": "value", "dev": STAIRS, "attr": "Power", "op": "changes", "each": True}), [[{"a": "group", "group": 12, "cmd": "Power", "v": ["$"]}, {"a": "wait", "s": 5}, {**lamp, "v": [0]}], [{**lamp, "v": [1]}]], "nothing waits for another rule")
check(of({"t": "press", "dev": KNOB, "press": "turn_up"}), [[{"a": "set", "dev": LAMP, "cmd": "DimmerUp", "v": ["$"]}]], "a knob")
check([[w["press"] for w in r["when"]] for r in body["rules"] if r["when"][0].get("dev") == KNOB], [["turn_up"], ["off", "on", "toggle"]], "a knob's button isn't its turning")
check(of({"t": "event", "name": "Tea"}), [[{"a": "yeelight", "host": "192.0.2.9", "v": "toggle"}]], "a Yeelight lamp")
check(of({"t": "event", "name": "Tea2"}), [[{"a": "yeelight", "host": "192.0.2.9", "v": "$", "bright": 100}]], "at full brightness when it is switched on")
check(body["yeelights"], [{"name": "Tea lamp", "host": "192.0.2.9"}], "and what the command calls it")
there = {"t": "value", "dev": BODY, "attr": "Occupancy", "op": "=", "v": 1}
check([(r.get("all"), r["when"], r["do"]) for r in body["rules"] if r["when"][0].get("dev") == BODY],
      [(True, [there, {"t": "value", "dev": BODY, "attr": "Illuminance", "op": "=", "v": 0}], [{**lamp, "v": [1]}, {"a": "set", "dev": HALL, "ep": 2, "cmd": "Power", "v": [1]}]),
       (None, [{**there, "each": True}], [{**lamp, "v": [2]}])], "a list wants all of one message")
check(of({"t": "time", "at": "07:05"}), [[{"a": "group", "group": 12, "cmd": "Power", "v": [0]}]], "a time")
check(len(body["rules"]), 16, "and no other triggers")
check(len({r["id"] for r in body["rules"]}), 16, "each with an id of its own")
notes = [(x["note"], x["name"], x["line"]) for x in lines if "note" in x]
check(sorted(notes), sorted([("pair", "Porch / Gone", 0), ("remote", "#Gone", 0), ("script", "rules.be", 28), ("script", "rules.be", 29), ("script", "rules.be", 34),
                             ("script", "rules.be", 36), ("script", "rules.be", 37), ("rule", "Rule1", 0), ("rule", "Rule2", 0), ("timer", "Timer1", 0)]), "what is left to do by hand is told")
check("Triggers: 16, two-way switches: 1" in report and "- timer Timer1" in report, True, "the report says the same")

# A device's name is only that of the endpoints without one of their own.
def heard(names, eps, rule="ZbReceived#Hall#Power"):
    lines, _ = convert([{**device(0x101, "Hall", names, Power=0), "Endpoints": eps}, device(0x106, "Lamp", Power=1)],
                       {"autoexec.be": f"""tasmota.add_rule("{rule}", def () tasmota.cmd('ZbSend {{"Device":"Lamp","Send":{{"Power":0}}}}') end)"""})
    return [(w["dev"] == HALL, w.get("ep")) for x in lines if x.get("put") == "rules" for r in x["body"]["rules"] for w in r["when"]], [x["why"] for x in lines if "note" in x]


check(heard(None, [1, 2, 242]), ([(True, None)], []), "no endpoint has a name: any of them")
check(heard({"2": "Porch"}, [1, 2, 242]), ([(True, 1)], []), "the second one has a name: the first")
check(heard({"2": "Porch"}, [1, 2, 3]), ([(True, 1), (True, 3)], []), "one of three has a name: the others")
check(heard({"2": "Porch"}, [1, 2], "ZbReceived#Porch#Power"), ([(True, 2)], []), "by the name of an endpoint: that one")
check(heard({"1": "Ceiling", "2": "Porch"}, [1, 2])[0], [], "all have names: it never happened")
check(len(heard({"1": "Ceiling", "2": "Porch"}, [1, 2])[1]), 1, "which is told")
check(heard({"1": "Ceiling"}, list(range(1, 11)))[0], [], "more keys than a trigger can have")

lines, report = convert([], {})
check([x for x in lines if "namibridge32" not in x and "cmd" not in x], [], "a bridge with nothing on it")
# A lamp that copies a key: Tasmota puts the value in first, so that it stands there without quotes, or with.
for value in ("%value%", '"%value%"', " %value% "):
    lines, _ = convert([device(0x201, "Wall", {"2": "Yard"}, Power=0, Power2=0), device(0x202, "Lamp", Power=0)], {},
                       {"Rule1": {"Rule1": {"State": "ON", "Rules": 'on zbreceived#Yard#power do ZbSend {"Device" : "Lamp", "Send":{"POWER":%s}} endon' % value}}})
    got = [r for x in lines if x.get("put") == "rules" for r in x["body"]["rules"]]
    check([(r["when"], r["do"]) for r in got], [([{"t": "value", "dev": got[0]["when"][0]["dev"], "ep": 2, "attr": "Power", "op": "changes", "each": True}],
                                                 [{"a": "set", "dev": got[0]["do"][0]["dev"], "cmd": "Power", "v": ["$"]}])] if got else None, "a lamp copies a key: " + value)

lines, _ = convert([device(0x200 + i, f"S{i}", Power=0) for i in range(70)], {"autoexec.be": "".join(f'tasmota.add_rule("ZbReceived#S{i}#Power", def (value) zbsend_group(1, value) end)\n' for i in range(70))})
check((len(next(x for x in lines if x.get("put") == "rules")["body"]["rules"]), sum(x.get("note") == "limit" for x in lines)), (64, 6), "more triggers than there is room for")
# Which board a backup is of, and an image is for.
def pins(**at):
    return {"Template": {"NAME": "Any name", "GPIO": [at.get(f"p{i}", 0) for i in range(36)]}}


check([tasmota_backup.board_with(x) for x in (pins(p15=3552, p19=3584), pins(p2=3552, p4=3584), pins(p16=3552, p17=3584), pins(), {})],
      ["zbbpro", "zbgw03", None, None, None], "the board by its radio's pin")


class Efr32:
    """A ZB-GW03 with Tasmota: its radio knows no ZbZNPSend."""
    levels = {"WebLog": 2, "MqttLog": 0, "SysLog": 0}

    def ask(self, command, *_):
        name, _, arg = command.partition(" ")
        if name in self.levels:
            self.levels[name] = int(arg)
        return {"ZbConfig": {"ZbConfig": {}}, "ZbStatus0": {"ZbStatus0": {}}, "ZbStatus1": {"ZbStatus1": [{"Device": "0x0101"}]},
                "ZbStatus3": {"ZbStatus3": [{"Device": "0x0101", "IEEEAddr": "0xFADEC000A55A1A01"}]}, "SetOption66": {"SetOption66": "OFF"},
                "Status": {"StatusLOG": dict(self.levels)}}.get(name, {"Command": "Unknown"})

    def get(self, path):
        return b"5}12}1", {}


got, count, links = tasmota_backup.read_zigbee(Efr32())
check(([x["cmd"] for x in got], count, links), (["ZbConfig", "ZbStatus0", "ZbStatus1", "ZbStatus3 0x0101"], 1, 0), "a radio without keys to read is no failure")
check(Efr32.levels, {"WebLog": 2, "MqttLog": 0, "SysLog": 0}, "and its logs are as they were")
image = b"\xe9" + bytes(0x11F) + struct.pack("<I", 0x4E425244) + b"zbbpro".ljust(28, b"\0")
check([tasmota_backup.board_of(x) for x in (image, image[:0x120] + bytes(32), b"PK" + image[2:], b"")], ["zbbpro", None, None, None], "the board an image is for")



class Small:
    """Tasmota with a file system of 100 KB: the files go back into it."""
    host = "127.0.0.1"

    def __init__(self):
        self.files, self.asked = {"/same.be": b"same"}, []

    def ask(self, command, *_):
        name, _, arg = command.partition(" ")
        self.asked.append(name)
        if name == "UfsFree":
            return {"UfsFree": 100 - sum(len(x) for x in self.files.values()) // 1024}
        if name == "UrlFetch":
            self.files["/" + arg.split("/", 4)[4]] = urllib.request.urlopen(arg, timeout=5).read()
        return {name: "Done"}

    def get(self, path, *_, **__):
        name = urllib.parse.unquote(path.partition("=")[2])
        if name not in self.files:
            raise tasmota_backup.Failed(name)
        return self.files[name], {}


with tempfile.TemporaryDirectory() as folder:
    want = {"/same.be": b"same", "/autoexec.be": b"load" * 100, "/sub/rule.be": b"x" * 5000, "/radio.hex": b":" * 500000}
    for name, data in want.items():
        Path(folder + name).parent.mkdir(exist_ok=True)
        Path(folder + name).write_bytes(data)
    small, said = Small(), []
    was, tasmota_backup.say = tasmota_backup.say, said.append
    tasmota_backup.put_files(small, folder)
    tasmota_backup.say = was
    del want["/radio.hex"]
    check(small.files, want, "scripts go back, and a file there is no room for doesn't")
    check([x for x in said if "/radio.hex" in x], ["  /radio.hex: left in the backup, since it has 489 KB and Tasmota's file system 95 KB of room now"], "which is said")
    check(small.asked.count("UrlFetch"), 2, "nor is it tried")

print(f"test_tasmota_convert: {done} checks, {failed} failed")
sys.exit(1 if failed else 0)
