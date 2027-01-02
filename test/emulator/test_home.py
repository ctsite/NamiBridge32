#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The whole bridge with a home around it: pairing, names, commands, MQTT as
Tasmota sends it, triggers, links, groups, the map, drivers, and what is left
after a restart and after the radio was replaced; Bluetooth sensors and lamps
as well.

    make -C test/host fake_home && tools/build.sh emulator
    test/emulator/test_home.py
"""
import base64
import datetime
import hmac
import http.client
import json
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import time
import traceback
from pathlib import Path
from zoneinfo import ZoneInfo

import ha_entities
import lamp_codec
from bench import BUILD, GUEST, HOST, NAMES, ApiError, Bench, ieee
from cryptography.hazmat.primitives.ciphers.aead import AESCCM
from home_apps import AppError, HomeKit, Matter
from mi_cloud import Cloud
from mini_broker import Broker

done = failed = 0


def check(ok, what, *more):
    global done, failed
    done += 1
    if not ok:
        failed += 1
        print("FAILED:", what, *more, flush=True)


def refused(b, method, path, body, code):
    try:
        b.api(method, path, body)
        check(False, f"{method} {path} is refused")
    except ApiError as e:
        check(e.body.get("error") == code, f"{method} {path} says {code}", e.body)


def value(b, node, attr, ep=1):
    for e in b.devices()[ieee(node)]["eps"]:
        if e["id"] == ep:
            return e.get("values", {}).get(attr)


def powers(b, node):
    return [int(e.split(":")[1]) for e in b.ask(f"state {node:x}").split()]


def soon(what, f, timeout=4):
    try:
        Bench.until(f, timeout, what, 0.05)
        check(True, what)
    except TimeoutError as e:
        check(False, what, e)


def names(b):
    b.name_all()
    d = b.devices()
    check(len(d) == 16 * b.copies and all(x["ready"] for x in d.values()), "all devices are ready")
    check(d[ieee(0x1A0A)]["name"] == "Study switch" and d[ieee(0x1A0A)]["eps"][2]["name"] == "Fan", "names are kept")
    check(d[ieee(0x2B05)]["type"] == "end" and d[ieee(0x1A01)]["type"] == "router", "types")
    one = "devices/" + ieee(0x1A06)
    b.api("PATCH", one, {"name": "浴室開關"})
    check(b.devices()[ieee(0x1A06)]["name"] == "浴室開關", "a name in Chinese")
    refused(b, "PATCH", one, {"name": "Fan"}, "name_taken")
    refused(b, "PATCH", one, {"name": "x" * 65}, "name")
    refused(b, "PATCH", "devices/0000000000000001", {"name": "a"}, "no_device")
    b.api("PATCH", one, {"name": NAMES[0x1A06][0]})

    # Only what changed since.
    rev = b.api("GET", "devices")["rev"]
    b.api("PATCH", one, {"name": "Bathroom"})
    new = b.api("GET", f"devices?since={rev}")
    check(not new["all"] and ieee(0x1A06) in [x["ieee"] for x in new["devices"]] and len(new["devices"]) < 8,
          "changes since a revision", [x["ieee"] for x in new["devices"]])


def asked(b):
    """As ZigRouter asks a Tasmota bridge for the names (zr_names.cpp there)."""
    def cm(command, password=None, host=GUEST):
        q = f"GET /cm?cmnd={command} HTTP/1.0\r\nHost: {host}\r\nReferer: http://{host}/\r\nUser-Agent: ZigRouter\r\n"
        if password:
            q += "Authorization: Basic " + base64.b64encode(("admin:" + password).encode()).decode() + "\r\n"
        with socket.create_connection(("127.0.0.1", b.port), 15) as c:
            c.sendall((q + "Connection: close\r\n\r\n").encode())
            c.settimeout(15)
            got = b""
            while b"\r\n\r\n" not in got or not got.rstrip().endswith(b"}"):
                part = c.recv(4096)
                if not part:
                    break
                got += part
        head, _, body = got.partition(b"\r\n\r\n")
        check(b"chunked" not in head, "in one piece", head)
        return int(head.split()[1]), body.decode()

    status, text = cm("ZbStatus1")
    d = json.loads(text)["ZbStatus1"]
    want = {f"0x{x['node']:04X}": x.get("name") for x in b.devices().values()}
    check(status == 200 and {x["Device"]: x.get("Name") for x in d} == want and len(d) == 16, "every device and its name", text)
    status, text = cm("ZbStatus2%200x1A0A")
    d = json.loads(text)["ZbStatus2"][0]
    check(list(d)[:2] == ["Device", "Name"] and d["Name"] == "Study switch" and d["ModelId"] == "TS0004" and d["Names"]["3"] == "Fan", "one by its address", text)
    first, last = json.loads(cm("ZbStatus2%201")[1]), json.loads(cm("ZbStatus2+16")[1])
    check(len(first["ZbStatus2"]) == 1 and first != last and len(last["ZbStatus2"]) == 1, "by its place in the list", first, last)
    check(json.loads(cm("ZbStatus2%20Study%20switch")[1])["ZbStatus2"][0]["Device"] == "0x1A0A", "by its name")
    for none in ("ZbStatus2%2017", "ZbStatus2%200x7777"):
        status, text = cm(none)
        check(status == 200 and text.startswith('{"ZbStatus') and "Unknown device" in text, f"{none}: no such device", text)
    # It only reads.
    before = powers(b, 0x1A06), b.devices()[ieee(0x1A06)]["name"]
    for no in ("ZbPermitJoin%201", "ZbName%200x1A06,x", "ZbSend%20%7B%22Device%22:%220x1A06%22,%22Send%22:%7B%22Power%22:2%7D%7D", "Event%20a", "Status%200", "", "%", "%2", "%zz"):
        status, text = cm(no)
        check(status == 200 and text == '{"Command":"Unknown"}', f"/cm refuses {no!r}", status, text)
    check((powers(b, 0x1A06), b.devices()[ieee(0x1A06)]["name"]) == before and not b.api("GET", "zigbee")["permit"], "and nothing changed")
    check(cm("ZbStatus1", host="evil.example")[0] == 403, "not for a page that calls itself something else")
    # With an admin password, that one is asked for.
    b.api("POST", "admin/password", {"password": "made-up p&w"})
    check(cm("ZbStatus1")[0] == 401 and cm("ZbStatus1", "wrong")[0] == 401, "the password is needed")
    status, text = cm("ZbStatus1", "made-up p&w")
    check(status == 200 and len(json.loads(text)["ZbStatus1"]) == 16, "and works", status)
    b.api("DELETE", "admin/password", {"password": "made-up p&w"})
    b.cookie = None
    check(cm("ZbStatus1")[0] == 200, "open again without one")


def commands(b):
    path = "devices/" + ieee(0x1A02) + "/command"
    b.api("POST", path, {"ep": 2, "cmd": "Power", "v": [1]})
    soon("the second gang is on", lambda: powers(b, 0x1A02) == [0, 1, 0])
    soon("and shown so", lambda: value(b, 0x1A02, "Power", 2) == 1)
    b.api("POST", "devices/" + ieee(0x1A04) + "/command", {"ep": 1, "cmd": "Dimmer", "v": [200]})
    soon("the lamp is dimmed", lambda: b.ask("state 1a04").split(":")[2] == "200")
    refused(b, "POST", path, {"ep": 2, "cmd": "NoSuchThing", "v": [1]}, "unknown_command")
    rev = b.api("GET", "devices")["rev"]
    b.ask("press 2b01 3 double")
    soon("a press is shown", lambda: {"dev": ieee(0x2B01), "ep": 3, "press": "double"}
         in b.api("GET", f"devices?since={rev}")["presses"])

    # A page that is open hears of it, though no value changes.
    def told(want):
        return [x["failed"] for x in b.api("GET", f"devices?since={rev}")["devices"] if x["ieee"] == ieee(0x1A06)] == [want]
    b.ask("mute 1a06 1")
    rev = b.api("GET", "devices")["rev"]
    b.api("POST", "devices/" + ieee(0x1A06) + "/command", {"ep": 1, "cmd": "Power", "v": [1]})
    soon("a device without power is shown as not responding", lambda: told(True), 30)
    b.ask("mute 1a06 0")
    rev = b.api("GET", "devices")["rev"]
    b.ask("flip 1a06 1")
    soon("and as back when it speaks", lambda: told(False), 10)


def mqtt(b, m):
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "the last will says Online")
    check(m.wait("tele/gw/INFO1", timeout=5), "INFO1")

    n = len(m.messages)
    b.ask("set 2b03 temperature 2150")
    got = m.wait("tele/gw/Landing_climate/SENSOR", lambda p: "21.5" in p, n)
    if not got:
        got = m.wait("tele/gw/+/SENSOR", lambda p: "21.5" in p, n)
        check(False, "the sensor's topic", got)
    else:
        z = json.loads(got[1])
        check(list(z) == ["ZbReceived"], "only ZbReceived", got)
        d = list(z["ZbReceived"].values())[0]
        check(list(d) == ["Device", "Name", "Temperature", "BatteryPercentage", "Endpoint", "LinkQuality"] and d["Temperature"] == 21.5 and
              d["Device"] == "0x2B03", "Tasmota's order", got)
    got = m.wait("tele/gw/Landing_climate/Temperature", since=n)
    check(got and got[1] == "21.5" and got[2], "the value alone, retained", got)
    n = len(m.messages)
    b.ask("flip 1a02 2")
    check(m.wait("tele/gw/Wall_lights/SENSOR", lambda p: '"Endpoint":2' in p, n), "an endpoint's own topic")

    def ask(command, payload, want):
        k = len(m.messages)
        m.publish(f"cmnd/gw/{command}", payload)
        r = m.wait("stat/gw/RESULT", since=k)
        check(r and want(r[1]), f"{command} {payload}", r)

    ask("ZbSend", '{"Device":"Porch light","Send":{"Power":1}}', lambda p: p == '{"ZbSend":"Done"}')
    soon("by the endpoint's name", lambda: powers(b, 0x1A01) == [0, 1])
    soon("which is then known", lambda: value(b, 0x1A01, "Power", 2) == 1)
    ask("ZbSwitch", '{"Porch light":1}', lambda p: "already synced" in p)
    ask("ZbSend", '{"Device":"Nobody","Send":{"Power":1}}', lambda p: "nknown" in p)
    ask("ZbStatus1", "", lambda p: len(json.loads(p)["ZbStatus1"]) == 16)
    ask("ZbStatus3", "Stairs switch", lambda p: json.loads(p)["ZbStatus3"][0]["ModelId"] == "TS0002")
    ask("Event", "hello=1", lambda p: p == '{"Event":"Done"}')


def noted(b, m):
    """The bridge's own list of its messages, against what the broker had."""
    def lines(since):
        status, data = b.raw("GET", f"/api/logs?of=mqtt&since={since}")
        return json.loads(data.decode("utf8", "replace"))["lines"]
    check(b.api("GET", "logs")["mqtt"] == "connected" and "messages" not in b.api("GET", "logs"), "the page is told that there is one")
    time.sleep(1.5)
    last, n = lines(0)[-1]["seq"], len(m.messages)
    b.ask("flip 1a02 1")
    b.ask("set 2b03 temperature 2210")
    time.sleep(0.6)
    m.publish("cmnd/gw/Event", "a=1")
    m.publish("cmnd/gw/Event", "")
    m.publish("cmnd/gw/Event", "kept=1", retain=True)
    m.publish("cmnd/gw/Event", "", retain=True)
    m.publish("cmnd/gw/<img src=x>", "\U0001F30A\n\"\\".encode() + b"\xff\xc3")
    begin = time.monotonic()
    while len([l for l in lines(last) if l.get("in")]) < 5 and time.monotonic() - begin < 8:
        time.sleep(0.3)
    time.sleep(0.5)
    got, had = lines(last), m.messages[n:]
    # The bridge's own state is sent by another task, at a time of its own.
    # A message with a flag for keeping comes to who listens already without it.
    way = lambda come: ([(l["topic"], l["msg"], bool(l.get("retained"))) for l in got if bool(l.get("in")) == come and l["topic"] != "tele/gw/STATE"],
                        [(t, p.replace("\n", " "), r and not come) for _, t, p, r in had if t.startswith("cmnd/") == come and t != "tele/gw/STATE"])
    came, went = way(True), way(False)
    check(len(went[1]) >= 6 and went[0] == went[1], "what went, each as the broker got it", *went)
    check(len(came[1]) == 5 and came[0] == came[1], "and what came", *came)
    check([l["seq"] for l in got] == list(range(last + 1, last + 1 + len(got))), "one after another")
    last = got[-1]["seq"]
    long = "wave " * 280
    m.publish("cmnd/gw/Event", long)
    begin = time.monotonic()
    while not [l for l in lines(last) if l.get("in")] and time.monotonic() - begin < 8:
        time.sleep(0.3)
    got = [l for l in lines(last) if l.get("in")]
    check(len(got) == 1 and got[0]["msg"] == long[:1020] + "…", "a long one is cut, and says so", got)


def at_once(b, m):
    """What many devices say in one moment is with the broker right after."""
    time.sleep(1.5)
    n, keys = len(m.messages), ("1a01 1", "1a02 1", "1a03 1", "1a06 1", "1a07 2")
    for key in keys * 2:
        b.ask("flip " + key)
    told = lambda: len([x for x in m.messages[n:] if x[1].endswith("/SENSOR")]) >= 2 * len(keys)
    soon("ten reports at once are told at once", told, 2.5)
    time.sleep(1.5)


def busy(b, m):
    """More at once than the bridge can tell the broker: it drops some, and
    doesn't fill its memory with what waits."""
    keys = [("1a02 1", 0x1A02), ("1a0a 2", 0x1A0A), ("1a03 1", 0x1A03)]
    before = [powers(b, n) for _, n in keys]
    end, since, sent = time.monotonic() + 6, len(m.messages), 0
    while time.monotonic() < end:
        m.publish("cmnd/gw/ZbStatus1", "")
        for key, _ in keys:
            b.ask("flip " + key)
        sent += 1
        time.sleep(0.02)
    soon("the bridge still answers", lambda: b.api("GET", "devices")["devices"], 15)
    k = -1
    while k != len(m.messages):     # the next part doesn't start behind all that
        k = len(m.messages)
        time.sleep(1.5)
    n = len([1 for x in m.messages[since:] if x[1] == "stat/gw/RESULT"])
    check(n > sent * 0.3, "and has answered commands", n, sent)
    check("no mem" not in b.console() and "Out of memory" not in b.console(), "without running out of memory")
    for (key, node), was in zip(keys, before):
        if powers(b, node) != was:
            b.ask("flip " + key)
    time.sleep(1)


def in_two_parts(b, m):
    """A command whose second half comes late, as when Wi-Fi loses a packet."""
    lost = b.console().count("mqtt: Disconnected")
    since = len(m.messages)
    for at, late in ((1, 0.3), (2, 0.3), (30, 0.3), (30, 1.5)):
        m.cut = (at, late)
        m.publish("cmnd/gw/Event", "half=1")
    m.cut = None
    soon("commands that come in two parts are carried out",
         lambda: len([x for x in m.messages[since:] if x[2] == '{"Event":"Done"}']) == 4, 5)
    check(b.console().count("mqtt: Disconnected") == lost, "and the connection stays")
    soon("connected", lambda: b.api("GET", "mqtt")["state"] == "connected", 20)


def new_settings(b, m):
    """MQTT set up anew while the devices talk: one task takes the client down
    that another one is about to use."""
    keys = ("1a02 1", "1a03 1", "1a06 1")
    conf = {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"}
    end, starts = time.monotonic() + 14, b.console().count("Calling app_main")
    changes = 0
    while time.monotonic() < end:
        b.api("PUT", "mqtt", conf)
        changes += 1
        for _ in range(12):
            for key in keys:
                b.ask("flip " + key)
            time.sleep(0.05)
    check(b.console().count("Calling app_main") == starts, "new MQTT settings while devices talk", changes)
    soon("connected again", lambda: b.api("GET", "mqtt")["state"] == "connected", 20)
    time.sleep(1.5)


def all_at_once(b, m):
    """Every key there is, over and over, without waiting for anything."""
    keys = [(d["node"], e["id"]) for d in b.devices().values() for e in d["eps"] if 6 in e.get("in", []) and "Power" in e.get("values", {})]
    was = {n: powers(b, n) for n, _ in keys}
    since = len(m.messages)
    for v in (1, 0, 1, 0, 1):
        for n, e in keys * 2:
            m.publish("cmnd/gw/ZbSend", json.dumps({"Device": f"0x{n:04X}", "Endpoint": e, "Send": {"Power": v}}))
    soon("all are on in the end", lambda: all(all(powers(b, n)) for n in was), 20)
    answers = lambda: [x[2] for x in m.messages[since:] if x[1] == "stat/gw/RESULT"]
    soon("every command is answered", lambda: len(answers()) == 10 * len(keys), 15)
    check(set(answers()) == {'{"ZbSend":"Done"}'}, "and none refused", set(answers()))
    soon("and the page knows", lambda: all(e["values"]["Power"] == 1 for d in b.devices().values() for e in d["eps"] if (d["node"], e["id"]) in keys), 15)
    # As they were. A command that is tried again, on a busy computer, may come after somebody's hand.
    off = [(n, e) for n, e in keys if not was[n][[k for k in keys if k[0] == n].index((n, e))]]
    for i in range(3):
        for n, e in off:
            if powers(b, n)[[k for k in keys if k[0] == n].index((n, e))]:
                b.ask(f"flip {n:x} {e}")
        time.sleep(1.5)
        if {n: powers(b, n) for n in was} == was:
            break
    check({n: powers(b, n) for n in was} == was, "and all is as it was")


def all_asked(b, m):
    """Homebridge starts and reads everything, over a mesh where a message and
    its answer take a second and a half: a few at a time, each until it is
    answered, and a key somebody presses meanwhile doesn't wait for them."""
    keys = [(d, e["id"]) for d in b.devices().values() for e in d["eps"] if 6 in e.get("in", []) and "Power" in e.get("values", {}) and not d.get("ble")]
    b.ask("mesh 5 1500")
    since = len(m.messages)
    names = ["Power", "StartUpOnOff", "OnOff", "OnTime", "OffWaitTime"]
    asked = 0
    for name in names:
        for d, e in keys:
            m.publish("cmnd/gw/ZbSend", json.dumps({"Device": f"0x{d['node']:04X}", "Endpoint": e, "Read": {name: True}}))
            asked += 1
    time.sleep(2)
    n, e = keys[0][0]["node"], keys[0][1]
    want = 1 - powers(b, n)[0]
    start = time.monotonic()
    m.publish("cmnd/gw/ZbSend", json.dumps({"Device": f"0x{n:04X}", "Endpoint": e, "Send": {"Power": want}}))
    soon("a key goes on or off in between", lambda: powers(b, n)[0] == want, 3)
    print(f"  {asked} questions, and a command among them after {time.monotonic() - start:.1f} s")
    heard = lambda: {(x["Device"], x.get("Endpoint")) for _, t, p, _ in m.messages[since:] if t.endswith("/SENSOR") and "ZbReceived" in p
                     for x in json.loads(p)["ZbReceived"].values() if "Power" in x}
    soon("each key has answered", lambda: len(heard()) >= len(keys), 60)
    check(b.ask("mesh 0 0").split()[0] == "0", "and none got lost for being too many")
    check(not any(b.devices()[d["ieee"]]["failed"] for d, _ in keys), "nobody is at fault")
    b.ask(f"flip {n:x} {e}") # as it was
    soon("and all is as before", lambda: powers(b, n)[0] != want)
    time.sleep(1.5)


def slider(b, m):
    """An app's slider for a Zigbee lamp: only the newest goes on, and all of
    it is known in the end."""
    got = lambda: [int(x) for x in b.ask("obeyed 1a04").split()]
    before, since = got()[0], len(m.messages)
    for i in range(1, 41):
        for name, v in (("Dimmer", 5 * i), ("CT", 200 + i)):
            m.publish("cmnd/gw/ZbSend", json.dumps({"Device": "0x1A04", "Send": {name: v}}))
        time.sleep(0.025)
    soon("the last of a slider counts", lambda: got()[1:] == [200, 240], 2)
    n = got()[0] - before
    check(4 <= n <= 14, "and only some of the others were sent", n)
    soon("which it then says", lambda: (value(b, 0x1A04, "Dimmer"), value(b, 0x1A04, "CT")) == (200, 240), 4)
    m.publish("cmnd/gw/ZbSend", json.dumps({"Device": "0x1A04", "Send": {"Dimmer": 90}}))
    m.publish("cmnd/gw/ZbSend", json.dumps({"Device": "0x1A04", "Send": {"Dimmer": 80}}))
    m.publish("cmnd/gw/ZbSend", json.dumps({"Device": "0x1A04", "Send": {"Power": 0}}))
    soon("off isn't held up", lambda: powers(b, 0x1A04) == [0], 1)
    time.sleep(1.5)
    check(powers(b, 0x1A04) == [0] and got()[1] == 80, "nor undone by what was on its way", got())


def triggers(b, m):
    a, z = ieee(0x1A01), ieee(0x1A07)
    doc = {
        "rules": [
            {"id": "r1", "name": "Remote", "on": True, "when": [{"t": "press", "dev": ieee(0x2B01), "ep": 1, "press": "single"}],
             "if": [], "do": [{"a": "set", "dev": ieee(0x1A08), "ep": 1, "cmd": "Power", "v": [2]}]},
            {"id": "r2", "name": "Door", "on": True, "when": [{"t": "value", "dev": ieee(0x2B05), "ep": 1, "attr": "Contact", "op": "=", "v": 1}],
             "if": [], "do": [{"a": "mqtt", "topic": "home/door", "payload": "open {name}", "retain": False}]},
            {"id": "r3", "name": "Event", "on": True, "when": [{"t": "event", "name": "bell"}], "if": [],
             "do": [{"a": "web", "url": f"http://{HOST}:{web.port}/hook?v={{value}}"}]},
        ],
        "links": [{"id": "l1", "name": "Stairs", "on": True, "members": [{"dev": a, "ep": 1}, {"dev": z, "ep": 2}]}],
        "future": {"kept": True},
    }
    b.api("PUT", "rules", doc)
    old = b.api("GET", "rules")
    check(rules(b) == doc, "the document comes back as it was")
    b.api("PUT", "rules", old)
    check(rules(b) == doc, "and can be stored again")
    refused(b, "PUT", "rules", dict(old, rules=[]), "changed")
    check(rules(b) == doc, "but not over what somebody else has stored since")
    check((powers(b, 0x1A01)[0], powers(b, 0x1A07)[1]) == (0, 0), "both are off before", powers(b, 0x1A01), powers(b, 0x1A07))
    b.ask("flip 1a01 1")
    soon("a linked switch follows", lambda: powers(b, 0x1A07)[1] == 1)
    b.ask("flip 1a07 2")
    soon("and the other way round", lambda: powers(b, 0x1A01)[0] == 0)
    time.sleep(1.5)
    check(powers(b, 0x1A01)[0] == 0 and powers(b, 0x1A07)[1] == 0, "and it stays so")
    for _ in range(9):
        b.ask("flip 1a01 1")
        time.sleep(0.05)
    soon("pressed fast, both end the same", lambda: powers(b, 0x1A01)[0] == 1 and powers(b, 0x1A07)[1] == 1)
    time.sleep(1.5)
    check(powers(b, 0x1A01)[0] == 1 and powers(b, 0x1A07)[1] == 1, "without going round")
    b.ask("flip 1a07 2")
    soon("and off again", lambda: powers(b, 0x1A01)[0] == 0)
    b.ask("press 2b01 1 single")
    soon("a remote switches the lamp", lambda: powers(b, 0x1A08) == [1])
    n = len(m.messages)
    b.ask("set 2b05 zone 1")
    check(m.wait("home/door", lambda p: p == "open Door", n), "a contact sends a message")
    m.publish("cmnd/gw/Event", "bell=7")
    soon("an event calls an address", lambda: "/hook?v=7" in web.paths)
    # Nested deeper than any stack: refused, by the page's server and by MQTT's.
    for deep in ("[" * 900, '{"a":' * 700):
        refused(b, "PUT", "lang", deep, "bad_request")
        m.publish("cmnd/gw/ZbSend", deep)
    m.publish("cmnd/gw/Event", "bell=endless")
    m.publish("cmnd/gw/Event", "bell=8")
    soon("one that never comes to its end is left, and the next is called", lambda: "closed" in web.paths and "/hook?v=8" in web.paths, 30)
    status = b.api("GET", "rules/status")
    check(status["r1"]["count"] == 1 and "loop" not in status["r1"], "the status counts", status)
    bad = json.loads(json.dumps(doc))
    bad["rules"][0]["do"][0]["cmd"] = ""
    refused(b, "PUT", "rules", bad, refusal(b, bad))
    check(rules(b) == doc, "a refused document changes nothing")
    return doc


def rules(b):
    """The triggers, without the number that says which they are."""
    doc = b.api("GET", "rules")
    check(isinstance(doc.pop("rev", None), int), "the triggers say which they are")
    return doc


def refusal(b, doc):
    try:
        b.api("PUT", "rules", doc)
    except ApiError as e:
        check(e.body.get("where"), "it says where", e.body)
        return e.body["error"]
    return None


def groups(b):
    doc = {"groups": [{"id": 7, "name": "Upstairs", "members": [{"dev": ieee(0x1A04), "ep": 1}, {"dev": ieee(0x1A0A), "ep": 3}]}]}
    b.api("PUT", "groups", doc)
    time.sleep(1.0)
    before = powers(b, 0x1A08)
    m.publish("cmnd/gw/ZbSend", '{"Group":7,"Send":{"Power":1}}')
    soon("the group's members are on", lambda: powers(b, 0x1A04) == [1] and powers(b, 0x1A0A) == [0, 0, 1, 0])
    check(powers(b, 0x1A08) == before, "a lamp outside the group is not")
    b.api("POST", "groups/command", {"id": 7, "cmd": "Power", "v": [0]})
    soon("the page switches the whole group", lambda: powers(b, 0x1A04) == [0] and powers(b, 0x1A0A) == [0, 0, 0, 0])
    refused(b, "POST", "groups/command", {"id": 8, "cmd": "Power", "v": [0]}, "group")
    refused(b, "POST", "groups/command", {"id": 7, "cmd": "Fly"}, "unknown_command")
    refused(b, "PUT", "groups", {"groups": [{"id": 0}]}, "group")


def the_map(b):
    b.api("POST", "map/scan", {})
    got, some = {}, []
    # What the page draws meanwhile: only ever more.
    end = time.monotonic() + 30
    while time.monotonic() < end:
        now = b.api("GET", "map?live=1")
        if not now["running"]:
            break
        some.append({(x[0], x[1]) for x in now["links"]} if now["live"] else set())
        time.sleep(0.05)
    check(len({len(s) for s in some}) > 3 and all(a <= z for a, z in zip(some, some[1:])), "link by link while it asks", [len(s) for s in some])

    def ready():
        nonlocal got
        got = b.api("GET", "map")
        return got["at"] and not got["running"]
    soon("the map is done", ready, 30)
    links = {(x[0], x[1]) for x in got["links"]}
    check(some and some[-1] <= links, "and all of them are there in the end", some and some[-1] - links)
    check((0x1A03, 0x1A05) in links and (0x1A05, 0x2B03) in links and len(links) > 30, "links", len(links))
    check(not got["silent"] and got["asked"] == 10, "every router answered", got["asked"], got["silent"])


def settings(b, m):
    """What can be set on Tuya's devices: asked of the device, and shown as it says it."""
    hall, plug = "devices/" + ieee(0x1A01), "devices/" + ieee(0x1A03)
    d = b.devices()
    check(d[ieee(0x1A01)].get("settings") and "settings" not in d[ieee(0x2B03)] and "settings" not in d[ieee(0x1A09)],
          "worth asking are Tuya's that are awake")
    check("tuya" in b.api("GET", "info")["features"], "the page is told")
    check(b.api("GET", hall + "/settings") == {"items": [], "state": "none"}, "nothing before it is asked")
    refused(b, "PUT", hall + "/settings", {"key": "backlight", "value": 0}, "no_setting")
    refused(b, "POST", "devices/" + ieee(0x2B03) + "/settings", None, "not_supported")
    refused(b, "POST", "devices/0000000000000001/settings", None, "no_device")

    def now(dev):
        o = b.api("GET", dev + "/settings")
        return o["state"], {(x["key"], x.get("ep", 0)): (x.get("value"), x.get("busy", False), x.get("refused", False)) for x in o["items"]}

    b.api("POST", hall + "/settings")
    want = {("backlight", 0): (1, False, False), ("led", 0): (0, False, False), ("start", 0): (2, False, False)}
    soon("it says what it has", lambda: now(hall) == ("ready", want), 15)
    first = int(b.ask("asked 1A01"))
    # What there is is kept for all of its kind: only the three are asked for.
    like = "devices/" + ieee(0x1A07)
    time.sleep(2)
    b.ask("asked 1A07")
    b.api("POST", like + "/settings")
    check(now(like)[0] == "ready" and set(now(like)[1]) == set(want), "one like it has them at once", now(like))
    soon("and says how each is", lambda: now(like) == ("ready", want), 15)
    time.sleep(1)
    second = int(b.ask("asked 1A07"))
    check(first > 3 and second == 3, "it was asked for nothing else", first, second)
    b.api("POST", like + "/settings", {"anew": True})
    check(now(like)[0] == "asking", "asked anew, it is asked for all")
    soon("and has them again", lambda: now(like) == ("ready", want), 15)
    check(int(b.ask("asked 1A07")) == first, "as the first was")
    b.api("POST", hall + "/settings")
    soon("the first again", lambda: now(hall) == ("ready", want), 15)
    refused(b, "PUT", hall + "/settings", {"key": "backlight", "value": 2}, "value")
    refused(b, "PUT", hall + "/settings", {"key": "backlight"}, "bad_request")
    b.api("PUT", hall + "/settings", {"key": "backlight", "value": 0})
    b.api("PUT", hall + "/settings", {"key": "led", "value": 2})
    want[("backlight", 0)], want[("led", 0)] = (0, False, False), (2, False, False)
    soon("both are set and confirmed", lambda: now(hall) == ("ready", want), 15)
    check(b.ask("own 1A01").split() == ["5000=0", "8001=2", "8002=2"], "and so in the switch", b.ask("own 1A01"))
    b.api("POST", plug + "/settings")
    soon("a plug has a lock", lambda: now(plug) == ("ready", {("lock", 0): (0, False, False)}), 15)
    check(now(hall)[0] == "none", "one device at a time")
    power = value(b, 0x1A03, "Power")
    b.api("PUT", plug + "/settings", {"key": "lock", "value": 1})
    soon("it takes no other value, and that is said", lambda: now(plug) == ("ready", {("lock", 0): (0, False, True)}), 15)
    check(value(b, 0x1A03, "Power") == power, "the lock isn't its switch")


def beside_nothing(was, now, file):
    """The file waits behind the running image, and nothing of either slot has changed for it."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    from emulator import read_table
    slots = [(offset, size) for _, kind, _, offset, size in read_table(now) if kind == 0]
    at = now.find(file)
    slot = [(o, n) for o, n in slots if o <= at and at + len(file) <= o + n]
    check(at > 0 and at % 4096 == 0 and slot, "the file is in a slot", hex(at))
    end = at + (len(file) + 4095) // 4096 * 4096
    check(all(was[o:o + n][:max(0, at - o)] == now[o:o + n][:max(0, at - o)] and was[max(end, o):o + n] == now[max(end, o):o + n]
              if (o, n) in slot else was[o:o + n] == now[o:o + n] for o, n in slots), "and nothing beside it has changed")
    check(set(was[at:at + 65536]) == {0xFF}, "nor was anything there", was[at:at + 16].hex())


def device_firmware(b):
    """A device fetches new firmware from the bridge, block by block."""
    dev, body = "devices/" + ieee(0x1A09) + "/firmware", os.urandom(4300) # more than one sector of the flash

    def image(kind=0x0205, version=0x1006):
        part = struct.pack("<HI", 0, len(body)) + body
        return struct.pack("<IHHHHHIH32sI", 0x0BEEF11E, 0x0100, 56, 0, 0x1286, kind, version, 2, b"made up", 56 + len(part)) + part

    state = lambda: b.api("GET", dev)["state"]
    d = b.devices()
    check(d[ieee(0x1A09)].get("firmware") and "firmware" not in d[ieee(0x1A02)], "one of them can fetch new firmware")
    check("device_updates" in b.api("GET", "info")["features"], "the page is told so")
    was = b.flash.read_bytes()
    refused(b, "PUT", dev, image(), "ask_first")
    refused(b, "POST", "devices/" + ieee(0x1A02) + "/firmware", None, "not_supported")
    b.api("POST", dev)
    soon("it says what it runs", lambda: state() == "known", 10)
    check(b.api("GET", dev)["version"] == 0x1005, "by its number", b.api("GET", dev))
    refused(b, "PUT", dev, image(kind=0x0206), "other_device")
    refused(b, "PUT", dev, image(version=0x1005), "not_newer_device")
    refused(b, "PUT", dev, image()[:-1], "not_ota_file")
    refused(b, "PUT", dev, b"", "bad_request")
    refused(b, "PUT", dev, bytes(4 << 20), "too_large") # more than a slot of any board
    refused(b, "DELETE", dev, None, "not_running")
    b.api("PUT", dev, image())
    soon("it fetches it", lambda: state() == "sending", 10)
    if not b.api("GET", "bridge")["psram"]:
        beside_nothing(was, b.flash.read_bytes(), image())
    refused(b, "PUT", dev, image(), "busy")
    power = value(b, 0x1A06, "Power")
    b.ask("flip 1a06 1")
    soon("while the others go on as ever", lambda: value(b, 0x1A06, "Power") == 1 - power, 5)
    b.ask("flip 1a06 1")
    b.api("DELETE", dev)
    soon("it can be stopped", lambda: b.api("GET", dev) .get("why") == "stopped", 10)
    check(b.ask("fw 1A09").split()[0] == str(0x1005), "and stays as it was", b.ask("fw 1A09"))
    b.api("POST", dev)
    soon("asked once more", lambda: state() == "known", 10)
    b.api("PUT", dev, image())
    soon("it has all of it and runs it", lambda: state() == "done", 60)
    total = 0
    for x in image():
        total = (total * 31 + x) & 0xFFFFFFFF
    got = b.ask("fw 1A09").split()
    check(got[:3] == [str(0x1006), str(len(image())), str(total)], "byte for byte", got)
    check(b.api("GET", dev)["version"] == 0x1006, "and says so")
    # Last, since a file as large as it says fills all of that space.
    room = b.api("GET", dev)["room"]
    check(room > 300 << 10, "it says how large a file may be", room)
    if not b.api("GET", "bridge")["psram"]: # there it changes all the while
        soon("the device has been read again after it", lambda: b.devices()[ieee(0x1A09)].get("firmware"), 30)
        b.api("POST", dev)
        soon("asked for the last time", lambda: state() == "known", 10)
        refused(b, "PUT", dev, bytes(room + 1), "too_large")
        refused(b, "PUT", dev, bytes(room), "not_ota_file")
        check(b.api("GET", dev)["room"] == room, "and there is as much room after it")


def drivers(b):
    text = "#Z2Tv1\n:TS0001,_TZ3000_madeup07\n0006/4001,LampState\n"
    b.api("PUT", "drivers/made_up.zb", text)
    d = b.api("GET", "drivers")["drivers"]
    check(d == [{"name": "made_up.zb", "rules": 1, "devices": 1}], "a driver and the device it is for", d)
    refused(b, "PUT", "drivers/..%2Fx.zb", text, "file_name")
    own = b.api("GET", "drivers")["builtin"]
    check(len(own) == 5 and {"model": "ZBMicro", "manuf": "SONOFF", "devices": 0} in own, "those the firmware brings", own)
    b.api("PUT", "drivers/same.zb", "#Z2Tv1\r\n# one that is built in\r\n:ZBMicro,SONOFF\r\nFC11/0012%int16,RFTurboValue,manuf:1286\r\n")
    d = [x for x in b.api("GET", "drivers")["drivers"] if x["name"] == "same.zb"]
    check(d and d[0].get("builtin") == "same", "and a file that says the same", d)
    b.api("PUT", "drivers/same.zb", "#Z2Tv1\n:ZBMicro,\nFC11/0012,Turbo\n")
    d = [x for x in b.api("GET", "drivers")["drivers"] if x["name"] == "same.zb"]
    check(d and d[0].get("builtin") == "other", "or something else", d)
    b.api("DELETE", "drivers/same.zb")
    try:
        b.api("PUT", "drivers/bad.zb", "not a driver")
        check(False, "a bad driver is refused")
    except ApiError as e:
        check(e.body.get("line") is not None and e.status == 400, "it says in which line", e.body)


def capitals(b):
    """The bridge's name stays as it was typed."""
    was = b.api("GET", "network")["hostname"]
    b.api("PUT", "network", {"hostname": "Nami-Hall"})
    now = b.api("GET", "network")["hostname"], b.api("GET", "info")["hostname"]
    check(now == ("Nami-Hall", "Nami-Hall.local"), "a name with capitals", now)
    b.api("PUT", "network", {"hostname": "nami-hall"})
    check(b.api("GET", "info")["hostname"] == "nami-hall.local", "and only those changed")
    r = b.api("GET", "reach")
    check(r == {"via": "home", "product": "NamiBridge32", "name": "nami-hall", "version": b.api("GET", "info")["version"]},
          "a page that looks for bridges is told this one's name, and nothing else", r)
    refused(b, "PUT", "network", {"hostname": "nami_hall"}, "bad_hostname")
    b.api("PUT", "network", {"hostname": None})
    check(b.api("GET", "network")["hostname"] == was, "the default one again")


class Tasmota:
    """The old bridge, as far as its names are read."""

    def __init__(self):
        import http.server
        import threading
        import urllib.parse
        asked = self.asked = []
        old = [("0x5A01", ieee(0x1A01), "Old hall", {"1": "Old hall lamp", "2": "Old porch lamp"}), ("0x5A02", ieee(0x1A02), "#舊客廳", {"2": "舊壁燈"}),
               ("0x5A03", "FADEC000A55AFFFF", "Not here", {})]

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                q = urllib.parse.parse_qs(self.path.partition("?")[2])
                cmd = q["cmnd"][0]
                asked.append(cmd)
                if q.get("password") != ["p&w"]:
                    status, out = 401, {"WARNING": "Need user=<username>&password=<password>"}
                elif cmd == "ZbStatus1":
                    status, out = 200, {"ZbStatus1": [{"Device": o[0], "Name": o[2]} for o in old]}
                else:
                    o = next(o for o in old if "ZbStatus3 " + o[0] == cmd)
                    status, out = 200, {"ZbStatus3": [{"Device": o[0], "Name": o[2], "Names": o[3], "IEEEAddr": "0x" + o[1], "Power": 1}]}
                    if not o[3]:
                        del out["ZbStatus3"][0]["Names"]
                body = json.dumps(out, ensure_ascii=False).encode()
                self.send_response(status)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *a):
                pass
        s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = s.server_port
        threading.Thread(target=s.serve_forever, daemon=True).start()


def old_names(b):
    t = Tasmota()

    def read(pw):
        b.api("POST", "zigbee/names", {"host": f"{HOST}:{t.port}", "password": pw})
        soon("the names are read", lambda: not b.api("GET", "zigbee/names")["running"], 20)
        return b.api("GET", "zigbee/names")

    refused(b, "POST", "zigbee/names", {"host": "a b/c"}, "host")
    check(read("no")["error"] == "password", "a wrong password is said")
    b.api("PATCH", "devices/" + ieee(0x1A01), {"name": "Mine", "eps": {}})
    r = read("p&w")
    check(r["error"] is None and r["waiting"] == 1 and r["total"] == 3, "one name waits for a device that isn't here", r)
    check(b.api("GET", "zigbee/names?list=1")["names"] == ["Not here"], "and which one is listed")
    check(set(t.asked) == {"ZbStatus1", "ZbStatus3 0x5A01", "ZbStatus3 0x5A02", "ZbStatus3 0x5A03"}, "nothing else was asked", t.asked)
    d = b.devices()
    one, two = d[ieee(0x1A01)], d[ieee(0x1A02)]
    check(one["name"] == "Mine" and [e.get("name") for e in one["eps"]] == ["Old hall lamp", "Old porch lamp"], "a name given here stays", one["name"])
    check(two["name"] == "#舊客廳" and two["eps"][1].get("name") == "舊壁燈", "names arrive as they were", two["name"])
    # One removed here and read again waits until it is back.
    b.api("DELETE", "devices/" + ieee(0x1A02))
    check(read("p&w")["waiting"] == 2, "its name waits")
    b.api("POST", "zigbee/permit", {"seconds": 60})
    soon("the radio takes devices", lambda: b.ask("permit") != "0", 5)
    b.ask("join 1a02")
    soon("it is paired again", lambda: b.devices().get(ieee(0x1A02), {}).get("ready"), 20)
    check(b.devices()[ieee(0x1A02)]["name"] == "#舊客廳" and b.api("GET", "zigbee/names")["waiting"] == 1, "and has its name at once")
    check(not any("paired_again" in x for x in b.devices().values()), "which is as new")
    # One that was never removed joins again, as after a new battery: the page is told, and nothing of it is lost.
    b.ask("join 1a01")
    soon("one that was here is paired again", lambda: b.devices()[ieee(0x1A01)].get("paired_again") == 1, 5)
    soon("and read again", lambda: b.devices()[ieee(0x1A01)]["ready"], 20)
    now = b.devices()[ieee(0x1A01)]
    check((now["name"], [e.get("name") for e in now["eps"]]) == (one["name"], [e.get("name") for e in one["eps"]]) and now["paired_again"] == 1, "with its names", now)
    b.api("DELETE", "zigbee/names")
    check(b.api("GET", "zigbee/names?list=1") == {"running": False, "done": 3, "total": 3, "waiting": 0, "error": None, "names": []}, "names can be forgotten")


class OldBridge:
    """A Tasmota bridge with its radio, as far as it is read to take its place."""
    KEY, SEED = bytes(range(0x40, 0x50)), bytes(range(0xA0, 0xB0))
    EXT, IEEE = bytes.fromhex("0102030405060708"), "00124BFADE000001"
    PAN, CHANNEL, COUNTER = 0x5A12, 20, 0x00123456

    def __init__(self):
        import http.server
        import threading
        import urllib.parse
        old = self
        self.asked, self.log, self.at = [], [], 41
        self.levels = {"WebLog": 2, "MqttLog": 3, "SysLog": 0}
        self.leaked = False                         # a reply went to another log
        self.option66, self.zigbee, self.lost, self.mute = "OFF", True, 0, False
        self.unheard, self.late = 0, 0              # commands it obeys without an answer; replies after a second
        self.devices = [
            {"Device": "0x1A01", "Name": "Old hall", "Names": {"2": "Old porch"}, "IEEEAddr": "0x" + ieee(0x1A01), "ModelId": "TS0002",
             "Manufacturer": "_TZ3000_madeup02", "Endpoints": [1, 2, 242], "Power": 1, "LastSeenEpoch": 1790000000, "LinkQuality": 90},
            {"Device": "0x1A02", "Name": "舊客廳", "IEEEAddr": "0x" + ieee(0x1A02), "Endpoints": [1, 2, 3]},
            {"Device": "0x2B01", "Name": "Old remote", "IEEEAddr": "0x" + ieee(0x2B01), "Endpoints": [1, 2, 3, 4], "BatteryPercentage": 77},
            {"Device": "0x5A09", "Name": "0x5A09", "IEEEAddr": "0x" + ieee(0x5A09), "Endpoints": [1]}]

        def link(node, shift, state=2):
            return bytes([9, 1, 0, 0, 3, 0, 0, 0]) + bytes.fromhex(ieee(node))[::-1] + bytes([state, 0, shift, 0])
        free = bytes(8) + b"\xff" * 8 + bytes([0xFF, 0, 0, 0])
        links = [link(0x1A01, 0), free, link(0x2B01, 5), link(0x7777, 6, 0)] + [free] * 6
        nib = bytearray(116)
        nib[24], nib[36:38], nib[57:65], nib[114] = self.CHANNEL, self.PAN.to_bytes(2, "little"), self.EXT[::-1], 4
        items = {0x21: bytes(nib), 0x3A: bytes([2]) + self.KEY, 0x101: self.SEED}
        counters = [bytes(4) + bytes(8), self.COUNTER.to_bytes(4, "little") + self.EXT[::-1]]

        def reply(q):
            if q[:4] == "211C":
                d = items.get(int.from_bytes(bytes.fromhex(q[4:8]), "little"), b"")
                return "611C" + bytes([0 if d else 2, len(d)]).hex().upper() + d.hex().upper()
            table, entry = (int.from_bytes(bytes.fromhex(q[i:i + 4]), "little") for i in (6, 10))
            rows = {4: links, 7: counters}[table]
            d = rows[entry] if entry < len(rows) else b""
            return "6133" + bytes([0 if d else 10, len(d)]).hex().upper() + d.hex().upper()

        def command(cmd):
            name, _, arg = cmd.partition(" ")
            if name == "ZbConfig" and self.zigbee:
                hexed = lambda b: "0x" + b[::-1].hex().upper()
                return {"ZbConfig": {"Channel": self.CHANNEL, "PanID": f"0x{self.PAN:04X}", "ExtPanID": "0x" + self.EXT.hex().upper(),
                                     "KeyL": hexed(self.KEY[:8]), "KeyH": hexed(self.KEY[8:]), "TxRadio": 20}}
            if name == "ZbStatus0":
                return {"ZbStatus0": {"Device": "0x0000", "IEEEAddr": "0x" + self.IEEE, "TotalDevices": len(self.devices)}}
            if name == "ZbStatus1":
                return {"ZbStatus1": [{"Device": d["Device"], "Name": d["Name"]} for d in self.devices]}
            if name == "ZbStatus3":
                return {"ZbStatus3": [next(d for d in self.devices if d["Device"] == arg)]}
            if name == "SetOption66":
                return {"SetOption66": self.option66}
            if cmd == "Status 3":
                return {"StatusLOG": {"SerialLog": 2, **self.levels, "LogHost": ""}}
            if name in self.levels:
                self.levels[name] = int(arg or self.levels[name])
                return {name: self.levels[name]}
            if name == "ZbZNPSend":
                self.write("ZIG: ZbZNPSent " + arg)
                self.lost += 1
                self.leaked |= max(self.levels["MqttLog"], self.levels["SysLog"]) >= 3
                line = 'ZIG: {"ZbZNPReceived":"%s"}' % reply(arg)
                if self.late and self.lost % 5 == 4:
                    self.late -= 1
                    threading.Timer(1.1, self.write, [line]).start()
                elif self.lost % 7 and not self.mute:   # a line is lost now and then
                    self.write('ZIG: {"ZbZNPReceived":"4481000006000000010100"}')
                    self.write(line)
                return {"ZbZNPSend": "Done"}
            return {"Command": "Unknown"}

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                path, _, query = self.path.partition("?")
                q = {k: v[0] for k, v in urllib.parse.parse_qs(query).items()}
                status, body = 200, ""
                if path == "/cs":
                    if self.headers["Authorization"] != "Basic " + base64.b64encode(b"admin:p&w").decode():
                        status = 401
                    else:
                        body = f"{old.at}}}1{old.levels['WebLog']}}}1" + "\n".join(t for i, t in old.log if i > int(q["c2"])) + "}1"
                else:
                    old.asked.append(q["cmnd"])
                    if q.get("password") != "p&w":
                        status, body = 401, '{"WARNING":"Need user=<username>&password=<password>"}'
                    else:
                        body = json.dumps(command(q["cmnd"]), ensure_ascii=False)
                        if q["cmnd"].startswith("ZbZNPSend") and old.unheard and old.lost % 5 == 2:
                            old.unheard -= 1              # it did what it was told, and nobody hears
                            self.close_connection = True
                            return
                self.send_response(status)
                self.send_header("Content-Length", str(len(body.encode())))
                self.end_headers()
                self.wfile.write(body.encode())

            def log_message(self, *a):
                pass
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def write(self, text):
        if self.levels["WebLog"] >= 3:
            self.at += 1
            self.log = self.log[-20:] + [(self.at, "15:57:21.085 " + text)]

    def off(self):
        self.server.shutdown()
        self.server.server_close()


def move(b):
    """In place of a Tasmota bridge, without pairing anything again."""
    t = OldBridge()

    def read(pw="p&w"):
        b.api("POST", "zigbee/move", {"host": f"{HOST}:{t.port}", "password": pw})
        soon("the old bridge is read", lambda: b.api("GET", "zigbee/move")["state"] != "reading", 60)
        return b.api("GET", "zigbee/move")

    check("move" in b.api("GET", "info")["features"], "the page is told that it can")
    refused(b, "POST", "zigbee/move", {"host": "a b/c"}, "host")
    refused(b, "PUT", "zigbee/move", {"replace": True}, "not_read")
    r = read("no")
    check(r["error"] == "password" and r["state"] == "none", "a wrong password is said", r)
    t.zigbee = False
    check(read()["error"] == "no_zigbee", "a Tasmota without Zigbee")
    t.zigbee, t.option66 = True, "ON"
    r = read()
    check(r["error"] == "option66" and not any(a.startswith("ZbZNPSend") for a in t.asked), "its keys aren't sent to its MQTT server", r)
    t.option66, t.mute = "OFF", True
    r = read()
    check(r["error"] == "no_reply" and r["state"] == "none" and t.levels == {"WebLog": 2, "MqttLog": 3, "SysLog": 0}, "a radio whose replies don't come isn't one without keys", r)
    t.mute, t.unheard, t.late, t.leaked = False, 3, 2, False
    t.asked.clear()
    r = read()
    check(r["error"] is None and r["state"] == "ready" and (r["devices"], r["links"], r["channel"], r["own"]) == (4, 2, 20, 16), "what waits", r)
    check(t.levels == {"WebLog": 2, "MqttLog": 3, "SysLog": 0} and not t.leaked, "its logs are as they were, and only one had keys", t.levels)
    check(t.unheard == t.late == 0, "with answers that were lost and replies that came late", (t.unheard, t.late))
    time.sleep(1)
    links = set(re.findall(rb'\{"ieee":"([0-9A-F]{16})","rx":\d+,"tx":\d+,"key":"([0-9A-F]{32})"\}', b.flash.read_bytes()))
    check({i.decode() for i, _ in links} == {ieee(0x1A01), ieee(0x2B01)} and len(links) == 2, "each key is its own device's", links)
    allowed = re.compile(r"(ZbConfig|ZbStatus[013]( 0x[0-9A-F]{4})?|SetOption66|Status 3|WebLog [23]|MqttLog [23]|ZbZNPSend 21(1C|33)[0-9A-F]+)$")
    check(all(allowed.match(a) for a in t.asked), "it was only read", [a for a in t.asked if not allowed.match(a)])

    # It waits through a restart.
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    check(b.api("GET", "zigbee/move")["state"] == "ready", "what was read waits")
    b.api("PATCH", "devices/" + ieee(0x1A03), {"name": "Ours", "eps": {}})
    refused(b, "PUT", "zigbee/move", {}, "has_devices")
    check(len(b.devices()) == 16, "nothing has changed yet")
    # Whether the old one is unplugged the page asks the person: nobody asks it.
    t.asked.clear()
    start = time.monotonic()
    b.restarted(lambda: b.api("PUT", "zigbee/move", {"replace": True}))
    b.online()
    check(t.asked == [] and "after" not in b.api("GET", "zigbee"), "the old bridge isn't asked whether it is off", (t.asked, time.monotonic() - start))
    t.off()
    net = {}

    def told():
        try:
            net.update(b.api("GET", "zigbee/network"))
        except ApiError:
            pass
        return net.get("pan") == t.PAN
    soon("the old network runs here", told, 15)
    check((net["channel"], net["key"], net["ext_pan"], net["key_seq"], net["update"]) ==
          (t.CHANNEL, t.KEY.hex().upper(), t.EXT[::-1].hex().upper(), 2, 4), "with its key", {k: v for k, v in net.items()})
    counter = json.loads(b.ask("net"))["counter"]
    check(t.COUNTER + 1000000 <= counter < t.COUNTER + 3000000, "its counter goes on", counter)
    d = b.devices()
    came = {ieee(n) for n in (0x1A01, 0x1A02, 0x2B01, 0x5A09)}
    # One that happens to say something is asked who it is, and is new then.
    check(came <= set(d) and not any(x.get("name") for i, x in d.items() if i not in came), "its devices are here, and none of before", list(d))
    hall = d[ieee(0x1A01)]
    check(hall["name"] == "Old hall" and [e.get("name") for e in hall["eps"]][:2] == [None, "Old porch"], "with their names", hall)
    check(d[ieee(0x1A02)]["name"] == "舊客廳" and d[ieee(0x2B01)]["battery"] == 77, "and what was known of them")
    soon("those that are awake tell the rest", lambda: all(b.devices()[ieee(n)]["ready"] for n in (0x1A01, 0x1A02)), 60)
    check(b.ask("permit") == "0", "nothing was paired")
    b.api("POST", "devices/" + ieee(0x1A01) + "/command", {"ep": 2, "cmd": "Power", "v": [1]})
    soon("a command works", lambda: powers(b, 0x1A01)[1] == 1)
    b.ask("flip 1a02 3")
    soon("a switch on the wall as well", lambda: value(b, 0x1A02, "Power", 3) == 1)
    check(b.api("GET", "zigbee/move")["state"] == "none", "nothing waits any more")
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    now = b.devices()
    check(set(d) <= set(now) and now[ieee(0x1A01)]["name"] == "Old hall" and b.api("GET", "zigbee/network")["pan"] == t.PAN, "all of it stays", list(now))
    log = b.console()
    check(not any(k.hex().upper() in log.upper() for k in (t.KEY, t.KEY[:8], t.KEY[:8][::-1], t.SEED)), "no key is in the log")


OLD_SCRIPTS = {"autoexec.be": "load('rules.be')\n# load('left_out.be')\n",
               "left_out.be": "tasmota.add_rule('ZbReceived#Old hall#Power', def () zbsend_switch('Old porch', 0) end)\n",
               "rules.be": '''import webclient
def zbsend_switch(name, value)
  tasmota.cmd(string.format('ZbSend {"Device":"%s","Send":{"Power":%i}}', name, value))
end
tasmota.add_rule("ZbReceived#Old hall#Power", def (value) zbsend_switch("Old porch", value) end)
tasmota.add_rule("Odd#Thing", def () zbsend_switch("Old porch", 0) end)
'''}


def ahead(b):
    """Everything in its place while the old bridge still runs the home."""
    t = OldBridge()
    t.devices.append({"Device": "0x2B05", "Name": "Old door", "IEEEAddr": "0x" + ieee(0x2B05), "Endpoints": [1], "Config": ["~01.1", "A01.2"],
                      "ZoneStatus": 0, "BatteryPercentage": 31})
    host = f"{HOST}:{t.port}"
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": False}))
    b.api("POST", "zigbee/move", {"host": host, "password": "p&w"})
    soon("the old bridge is read", lambda: b.api("GET", "zigbee/move")["state"] != "reading", 60)
    r = b.api("GET", "zigbee/move")
    check(r["state"] == "ready" and (r["devices"], r["links"], r["own"]) == (5, 2, 16), "what waits", r)
    refused(b, "PUT", "zigbee/move", {}, "has_devices")

    def take():
        r = b.api("PUT", "zigbee/move", {"replace": True})
        refused(b, "PUT", "zigbee", {"on": True}, "changed")     # before the restart, too
        return r
    b.restarted(take)
    z, d = b.api("GET", "zigbee"), b.devices()
    check((z["on"], z["state"], z["devices"], z["after"]) == (False, "disabled", 5, host), "taken over, and still off", z)
    check({ieee(n) for n in (0x1A01, 0x1A02, 0x2B01, 0x2B05, 0x5A09)} == set(d) and d[ieee(0x2B05)]["zone"] == 21 and d[ieee(0x1A02)]["name"] == "舊客廳", "its devices are listed", list(d))
    check(b.api("GET", "zigbee/move")["state"] == "none", "nothing waits any more")
    # Only who says which old bridge is unplugged can switch it on.
    refused(b, "PUT", "zigbee", {"on": True}, "changed")
    refused(b, "PUT", "zigbee", {"on": True, "after": "192.0.2.99"}, "changed")
    # Read anew later, since a name has changed there: nothing to pair again.
    t.devices[0]["Name"] = "Old hall, new name"
    b.api("POST", "zigbee/move", {"host": host, "password": "p&w"})
    soon("the old bridge is read again", lambda: b.api("GET", "zigbee/move")["state"] != "reading", 60)
    r = b.api("GET", "zigbee/move")
    check(r["state"] == "ready" and r["same"] and r["own"] == 5, "it is known to be the same network", r)
    b.restarted(lambda: b.api("PUT", "zigbee/move", {"replace": True}))
    z, d = b.api("GET", "zigbee"), b.devices()
    check(not z["on"] and z["after"] == host and len(d) == 5 and d[ieee(0x1A01)]["name"] == "Old hall, new name", "the new list is here, and it is still off", (z, d))
    b.restarted(lambda: b.api("POST", "restart", {}))
    z = b.api("GET", "zigbee")
    check(not z["on"] and z["after"] == host and len(b.devices()) == 5, "nor after a restart", z)
    t.off()
    # Which groups its devices are in, only they know. They come without
    # endpoints and are asked for those first.
    b.ask("group 1a01 1 44")
    for n in ("2b01", "2b05"):
        b.ask(f"deaf {n} 1")
    check(not any(e.get("in") for d in b.devices().values() for e in d["eps"]) and b.api("GET", "groups")["groups"] == [], "nothing is known of that yet")
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": True, "after": host}))
    b.online()
    soon("the old network runs here", lambda: b.api("GET", "zigbee/network")["key"] == t.KEY.hex().upper(), 30)
    z = b.api("GET", "zigbee")
    check(z["on"] and z["state"] == "online" and "after" not in z, "and nobody is waited for", z)
    soon("its devices answer", lambda: b.devices()[ieee(0x1A01)]["ready"], 60)
    b.api("POST", "devices/" + ieee(0x1A01) + "/command", {"ep": 1, "cmd": "Power", "v": [1]})
    soon("and do what they are told", lambda: powers(b, 0x1A01)[0] == 1, 15)
    soon("and tell their groups", lambda: [(g["id"], g["members"]) for g in b.api("GET", "groups")["groups"]] == [(44, [{"dev": ieee(0x1A01), "ep": 1}])], 120)
    # Some with a battery never tell what they are. What they send counts all the same.
    does = lambda ep: [{"a": "set", "dev": ieee(0x1A02), "ep": ep, "cmd": "Power", "v": [1]}]
    b.api("PUT", "rules", {"rules": [{"id": "a1", "name": "Remote", "on": True, "when": [{"t": "press", "dev": ieee(0x2B01), "ep": 2, "press": "single"}], "do": does(1)},
                                     {"id": "a2", "name": "Door", "on": True, "when": [{"t": "value", "dev": ieee(0x2B05), "attr": "Contact", "op": "=", "v": 1}], "do": does(2)}]})
    b.ask("press 2b01 2 single")
    soon("a remote that never answers still does its work", lambda: powers(b, 0x1A02)[0] == 1, 15)
    b.ask("set 2b05 zone 1")
    soon("so does a door", lambda: powers(b, 0x1A02)[1] == 1, 15)
    d = b.devices()
    check(value(b, 0x2B05, "Contact") == 1 and not any(d[ieee(n)]["ready"] or d[ieee(n)]["eps"][0].get("in") for n in (0x2B01, 0x2B05)), "though neither has told what it is", [d[ieee(n)] for n in (0x2B01, 0x2B05)])
    soon("they aren't asked for ever", lambda: all(b.devices()[ieee(n)]["asleep"] for n in (0x2B01, 0x2B05)), 60)
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": False}))
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": True}))
    b.online()
    check(b.api("GET", "zigbee/network")["key"] == t.KEY.hex().upper(), "off and on as always")


def backup(b):
    """The same from the files of tools/tasmota_backup.py, for a board that was
    the old bridge itself: its address is ours, and nobody else is there."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    import tasmota_backup
    import tasmota_convert
    tasmota_backup.say = lambda text: None
    t = OldBridge()
    t.unheard, t.late = 2, 1
    zigbee, devices, links = tasmota_backup.read_zigbee(tasmota_backup.Tasmota(f"127.0.0.1:{t.port}", "p&w"))
    check((devices, links) == (4, 2) and t.levels == {"WebLog": 2, "MqttLog": 3, "SysLog": 0} and not t.leaked, "the tool reads what the bridge would", (devices, links, t.levels))
    t.off()
    out = b.work / "old"
    (out / "files").mkdir(parents=True)
    for name, text in OLD_SCRIPTS.items():
        (out / "files" / name).write_text(text)
    (out / "files" / "made_up.zb").write_text("#Z2Tv1\n# made up\n:TS0002*\n")
    (out / "config.dmp").write_bytes(bytes(4096))
    (out / "zigbee.jsonl").write_text("".join(json.dumps(x, ensure_ascii=False) + "\n" for x in zigbee))
    own = "10.0.2.15"
    (out / "commands.json").write_text(json.dumps({"Status 0": {"StatusNET": {"IPAddress": own, "Hostname": "old-bridge"}, "StatusFWR": {"Version": "13.0.0.1"}}}))
    lines, _ = tasmota_convert.convert(out)
    rules = next(x["body"] for x in lines if x.get("put") == "rules")
    check([r["when"][0]["dev"] for r in rules["rules"]] == [ieee(0x1A01)] and [x["text"][:29] for x in lines if "note" in x] == ['tasmota.add_rule("Odd#Thing",'],
          "its rule is a trigger, and what isn't is told", (rules, [x for x in lines if "note" in x]))
    rules["rules"][0]["do"][0]["ep"] == 2 or check(False, "for the endpoint of that name", rules)
    text = [json.dumps(x, ensure_ascii=False) for x in lines if "cmd" in x or "namibridge32" in x]

    def send(some):
        b.api("POST", "zigbee/move/file", ("\n".join(some) + "\n").encode())
        soon("the file is read", lambda: b.api("GET", "zigbee/move")["state"] != "reading", 60)
        return b.api("GET", "zigbee/move")
    refused(b, "POST", "zigbee/move/file", b"something else\n", "bad_file")
    refused(b, "POST", "zigbee/move/file", b'{"type":"namibridge32-zigbee"}\n', "bad_file")
    r = send([x for x in text if "0x1A02" not in x or "ZbStatus3" not in x])
    check(r["error"] == "bad_file" and r["state"] == "none", "a file that lacks a device", r)

    # Made ready with Zigbee off, beside an old bridge that still runs: read,
    # but never taken over before Zigbee is on. Here without its radio's part.
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": False}))
    r = send([x for x in text if "ZbZNPSend" not in x])
    check(r["state"] == "ready" and (r["devices"], r["links"], r["channel"]) == (4, 0, 20), "a file without keys, while Zigbee is off", r)
    check(b.api("GET", "zigbee")["state"] == "disabled" and len(b.devices()) == 16 and r["own"] == 16, "nothing has changed yet", r)
    # Neither has it to be heard: its place is taken, and it is named before
    # Zigbee is switched on.
    r = send([x.replace(own, f"{HOST}:{t.port}") for x in text])
    check(r["host"] == f"{HOST}:{t.port}" and not r["here"], "the file of a bridge that is off", r)
    check("after" not in b.api("GET", "zigbee") and len(b.devices()) == 16, "and nothing has changed")
    send([x for x in text if "ZbZNPSend" not in x])
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": True}))
    b.online()
    r = b.api("GET", "zigbee/move")
    check(r["state"] == "ready" and not r["same"] and b.api("GET", "zigbee/network")["key"] != t.KEY.hex().upper(), "it waits, and our own network is back", r)

    r = send(text)
    check(r["state"] == "ready" and (r["devices"], r["links"], r["channel"], r["file"], r["here"], r["same"]) == (4, 2, 20, True, True, False), "what waits", r)
    keys = set(re.findall(rb'\{"ieee":"([0-9A-F]{16})","rx":\d+,"tx":\d+,"key":"([0-9A-F]{32})"\}', b.flash.read_bytes()))
    check({i.decode() for i, _ in keys} == {ieee(0x1A01), ieee(0x2B01)}, "with each device's own key", keys)
    b.api("PUT", "rules", rules)
    refused(b, "PUT", "zigbee/move", {}, "has_devices")
    start = time.monotonic()
    b.restarted(lambda: b.api("PUT", "zigbee/move", {"replace": True}))
    check(time.monotonic() - start < 25, "it doesn't ask itself whether the old one is off", time.monotonic() - start)
    b.online()
    soon("the old network runs here", lambda: b.api("GET", "zigbee/network")["key"] == t.KEY.hex().upper(), 15)
    d = b.devices()
    check({ieee(n) for n in (0x1A01, 0x1A02, 0x2B01, 0x5A09)} <= set(d) and d[ieee(0x1A02)]["name"] == "舊客廳", "its devices are here", list(d))
    soon("those that are awake tell the rest", lambda: b.devices()[ieee(0x1A01)]["ready"], 60)
    b.ask("flip 1a01 1")
    soon("and the old rule works", lambda: powers(b, 0x1A01)[1] == powers(b, 0x1A01)[0] == 1, 15)
    n = b.api("GET", "rules/status")
    b.ask("flip 1a01 2")
    soon("the second key is on its own", lambda: powers(b, 0x1A01)[1] == 0)
    time.sleep(1)
    check(b.api("GET", "rules/status") == n and powers(b, 0x1A01)[:2] == [1, 0], "and doesn't set off what listens to the first", (n, b.api("GET", "rules/status"), powers(b, 0x1A01)))
    r = send(text)
    check(r["state"] == "ready" and r["same"] and r["own"] >= 4, "once more, it is the network it has", r)
    b.api("DELETE", "zigbee/move")
    # What was read and never used goes with everything else: it has a key.
    check(send(text)["state"] == "ready", "read again")
    b.restarted(lambda: b.api("POST", "factory-reset", {"bridge_id": b.api("GET", "info")["bridge_id"]}))
    b.set_up()
    check(b.api("GET", "zigbee/move")["state"] == "none", "nothing of it after a factory reset", b.api("GET", "zigbee/move"))
    log = b.console()
    check(not any(k.hex().upper() in log.upper() for k in (t.KEY, t.KEY[:8], t.KEY[:8][::-1], t.SEED)), "no key is in the log")


def sensors(b):
    """Bluetooth: what is heard, kept, sent on, and acted upon."""
    THERMO, DOOR, BUTTON, LOCKED = "A4C138005A01", "A4C138005A02", "A4C138005A03", "A4C138005A04"
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw", "user": "u", "password": "p"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")
    b.api("PATCH", "devices/" + ieee(0x1A01), {"name": "Hall switch", "eps": {}})
    r = b.api("GET", "bluetooth")
    check(r == {"on": True, "state": "on", "one_radio": False, "lamp_left": 0, "around": 0, "heard": []}, "it listens", r)
    c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=10)
    c.request("GET", "/api/info", headers={"Host": GUEST})
    a = c.getresponse()
    check(a.getheader("X-Nami-Version") == json.load(a)["version"], "each answer says the version", a.getheaders())
    c.close()

    def heard():
        return {x["id"][4:]: x for x in b.api("GET", "bluetooth")["heard"]}
    # Heard before that, a sensor has no time it was seen at.
    soon("the clock is set", lambda: "Clock set by SNTP" in b.console(), 30)
    b.advertise(THERMO, "D2FC40000102C40903BF13", -50)      # packet 1: 25.00 °C, 50.55 %
    b.advertise(LOCKED, "95FE58585B0510045A0038C1A41122334455667788", -70)
    b.advertise("A4C138005A09", "0F180102")                 # not a sensor
    soon("both are heard", lambda: len(heard()) == 2)
    t = heard()[THERMO]
    check(t["values"] == {"Temperature": 25, "Humidity": 50.55}, "with their readings", t)
    check(list(heard()) == [THERMO, LOCKED] and heard()[LOCKED]["encrypted"], "the closest first")
    refused(b, "POST", "bluetooth/keep", {"id": "0000" + LOCKED}, "encrypted")
    refused(b, "POST", "bluetooth/keep", {"id": "0000A4C138005A77"}, "no_device")

    b.api("POST", "bluetooth/keep", {"id": "0000" + THERMO})
    d = b.devices()["0000" + THERMO]
    check(d["ble"] and d["ready"] and d["name"] == "BTHome 5A01" and "node" not in d and d["eps"][0]["in"] == [1026, 1029], "kept as a device", d)
    check(d["eps"][0]["values"]["Temperature"] == 25 and THERMO not in heard(), "with what it said")
    check(d["rssi"] == -50 and d["lqi"] == 183 and d["seen"] > 1.7e9 and d["type"] == "end" and d["model"] == "BTHome",
          "with what the page shows of a sensor", d)
    # What else is there, from when somebody asks. Sensors are not in it,
    # those kept, those that aren't, and what they say beside their readings.
    TV, PHONE, SCALE = "C05A00000001", "5A5A00000002", "C05A00000003"

    def around():
        return {x["mac"].replace(":", ""): x for x in b.api("GET", "bluetooth/around")["devices"]}
    b.advertise(TV, "75000102", kind=0xFF)
    check(around() == {}, "nothing is gathered before somebody asks")
    b.advertise(TV, "75000102", -58, kind=0xFF)
    b.advertise(TV, "4465" + "6E", -58, kind=0x09)          # its name comes apart from the rest
    b.advertise(PHONE, "4C001005", -48, kind=0xFF)
    b.advertise(SCALE, "1D1822", -80)
    b.advertise(LOCKED, "95FE30585B050101", -70)            # an encrypted sensor that only says it is there
    b.advertise(THERMO, "4142", kind=0x09)
    soon("the others are listed", lambda: len(around()) == 3)
    l = around()
    check(l[TV] == {"mac": "C0:5A:00:00:00:01", "fixed": True, "name": "Den", "model": "", "company": 0x75, "service": 0, "product": 0, "rssi": -58},
          "by name and maker", l)
    check(l[PHONE]["company"] == 0x4C and not l[PHONE]["fixed"] and l[SCALE]["service"] == 0x181D and l[SCALE]["rssi"] == -80, "and what else they say", l)
    b.advertise("A4C138005A44", "95FE30585B050101", -66)
    soon("a silent sensor by its model", lambda: around().get("A4C138005A44", {}).get("model") == "LYWSD03MMC")
    for i in range(60):
        b.advertise("C05A000001%02X" % i, "4C0010", -90, kind=0xFF, gap=0.004)
    b.advertise("C05A000002FF", "4C0010", -40, kind=0xFF)
    soon("the closest have room in a crowd", lambda: "C05A000002FF" in around())
    l = around()
    # Of 48 places two are the sensors', which aren't shown.
    check(len(l) == 46 and {TV, PHONE, SCALE, "A4C138005A44"} <= set(l), "and stay in it", len(l))

    refused(b, "PATCH", "devices/0000" + THERMO, {"name": "hall SWITCH"}, "name_taken")
    b.api("PATCH", "devices/0000" + THERMO, {"name": "Wine shelf"})
    refused(b, "PATCH", "devices/" + ieee(0x1A02), {"name": "Wine shelf"}, "name_taken")
    refused(b, "POST", "devices/0000" + THERMO + "/command", {"ep": 1, "cmd": "Power", "v": [1]}, "receive_only")
    refused(b, "POST", "devices/0000" + THERMO + "/interview", {}, "receive_only")

    # A door opens, and the hall light goes on. Its state counts at once.
    b.advertise(DOOR, "D2FC4400011A00")
    b.advertise(BUTTON, "D2FC4400013A003A01")
    soon("the others are heard", lambda: {DOOR, BUTTON} <= set(heard()))
    for x in (DOOR, BUTTON):
        b.api("POST", "bluetooth/keep", {"id": "0000" + x})
    b.api("PATCH", "devices/0000" + DOOR, {"name": "Shed door"})
    b.api("PATCH", "devices/0000" + BUTTON, {"name": "Shed button"})
    check([e["out"] for e in b.devices()["0000" + BUTTON]["eps"]] == [[6], [6]], "two buttons, two endpoints")
    b.api("PUT", "rules", {"links": [], "rules": [
        {"id": "d", "name": "Shed", "on": True, "when": [{"t": "value", "dev": "0000" + DOOR, "ep": 1, "attr": "Contact", "op": "=", "v": 1}],
         "do": [{"a": "set", "dev": ieee(0x1A01), "ep": 1, "cmd": "Power", "v": [1]}]},
        {"id": "b", "name": "Button", "on": True, "when": [{"t": "press", "dev": "0000" + BUTTON, "ep": 2, "press": "double"}],
         "do": [{"a": "set", "dev": ieee(0x1A01), "ep": 1, "cmd": "Power", "v": [2]}]}]})
    was = powers(b, 0x1A01)
    b.ask("flip 1a01 1") if was[0] else None
    n = len(m.messages)
    b.advertise(DOOR, "D2FC4400021A01", times=4)
    soon("the door's trigger turns the light on", lambda: powers(b, 0x1A01)[0] == 1)
    got = m.wait("tele/gw/Shed_door/SENSOR", since=n)
    check(got and got[1] == '{"BLEReceived":{"Shed door":{"Device":"%s","Name":"Shed door","Contact":1,"Endpoint":1,"RSSI":-60}}}' % DOOR, "its message", got)
    # The one from before may still come first, under its new name.
    got = m.wait("tele/gw/Shed_door/Contact", lambda p: p == "1", n)
    check(got and got[2], "and the value alone", got)
    # One press is sent many times, and is one press.
    b.advertise(BUTTON, "D2FC4400023A003A02", times=5)
    soon("the button's trigger turns it off", lambda: powers(b, 0x1A01)[0] == 0)
    time.sleep(0.5)
    b.advertise(BUTTON, "D2FC4400033A003A01")
    time.sleep(0.5)
    ran = b.api("GET", "rules/status")
    check(powers(b, 0x1A01)[0] == 0 and '"count": 1' in json.dumps(ran).replace('"count":1', '"count": 1'), "once", ran)

    # A reading that drifts isn't told each time.
    n = len(m.messages)
    for i in range(20):
        b.advertise(THERMO, "D2FC4000%02X02%s0903BF13" % (10 + i, "%02X" % (0xC4 + i)))
    time.sleep(0.5)
    told = [x for x in m.messages[n:] if x[1] == "tele/gw/Wine_shelf/SENSOR"]
    check(len(told) <= 1, "a drifting reading is told now and then", len(told))

    # Kept across a restart; the switch off stops it.
    b.restarted(lambda: b.api("POST", "restart", {}))
    d = b.devices()
    check(d["0000" + THERMO]["name"] == "Wine shelf" and len([x for x in d.values() if x.get("ble")]) == 3, "still there after a restart")
    b.advertise(DOOR, "D2FC4400091A00", times=2, gap=0.3)
    soon("and still heard", lambda: value_of(b, DOOR, "Contact") == 0)
    b.api("DELETE", "devices/0000" + BUTTON)
    check("0000" + BUTTON not in b.devices(), "one can be removed")
    b.advertise(BUTTON, "D2FC44000B3A003A02")
    soon("and is then a stranger again", lambda: BUTTON in heard())
    b.api("PUT", "bluetooth", {"on": False})
    r = b.api("GET", "bluetooth")
    check(r == {"on": False, "state": "off", "one_radio": False, "lamp_left": 0, "around": 0, "heard": []}, "it can be turned off", r)


def clock(b):
    """Time zones, daylight saving, the bridge's place and its sun."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    from mock_server import sun
    BERLIN = "<+01>-1<+02>,M3.5.0,M10.5.0/3"
    ZONES = {"Asia/Taipei": "<+08>-8", "Europe/Berlin": BERLIN, "America/New_York": "<-05>5<-04>,M3.2.0,M11.1.0",
             "Australia/Lord_Howe": "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", "Asia/Kathmandu": "<+0545>-5:45",
             "America/St_Johns": "<-0330>3:30<-0230>,M3.2.0,M11.1.0"}
    z = b.api("GET", "timezone")
    check(z["auto"] and "place" not in z and "sunrise" not in z, "at first it follows the browser, and has no place", z)
    b.api("PUT", "time", {"now": int(time.time()), "tz_offset_min": 60, "tz_name": "Europe/Berlin", "tz_rule": BERLIN})
    z = b.api("GET", "timezone")
    check(z["name"] == "Europe/Berlin" and z["rule"] == BERLIN and abs(z["now"] - time.time()) < 5, "a browser's zone is taken", z)
    for name, rule in ZONES.items():
        z = b.api("PUT", "timezone", {"auto": False, "name": name, "rule": rule})

        def off(at, name=name):
            return int(datetime.datetime.fromtimestamp(at, ZoneInfo(name)).utcoffset().total_seconds() // 60)
        at = z["now"]
        check(z["offset_min"] == off(at) and not z["auto"], name + ": its offset", z)
        change = next((h for h in range(at - at % 3600, at + 366 * 86400, 1800) if h > at and off(h) != off(at)), None)
        check(z.get("change") == (change and {"at": change, "offset_min": off(change)}), name + ": when that changes next", z, change)
    b.api("PUT", "time", {"now": int(time.time()), "tz_offset_min": 60, "tz_name": "Europe/Berlin", "tz_rule": BERLIN})
    check(b.api("GET", "timezone")["name"] == "America/St_Johns", "one that was chosen stays")
    # The place alone, the zone alone, and what is wrong with either.
    b.api("PUT", "rules", {"links": [], "rules": [{"id": "s", "name": "Dusk", "on": True, "when": [{"t": "sun", "at": "sunset", "offset": 0}],
                                                    "do": [{"a": "event", "name": "dusk"}]}]})
    for bad, why in (({}, "bad_request"), ({"auto": 1}, "bad_request"), ({"auto": False, "rule": "x y"}, "bad_request"),
                     ({"place": {"lat": 91, "lon": 0}}, "place"), ({"place": {"lat": 1}}, "place"), ({"place": 5}, "place")):
        refused(b, "PUT", "timezone", bad, why)
    z = b.api("PUT", "timezone", {"auto": False, "name": "Asia/Taipei", "rule": "<+08>-8", "place": {"lat": 25.03, "lon": 121.56}})
    want = sun(25.03, 121.56, z["now"], 480)
    check(abs(z["sunrise"] - want[0]) <= 1 and abs(z["sunset"] - want[1]) <= 1, "sunrise and sunset", z, want)
    doc = b.api("GET", "rules")
    check(doc["place"] == {"lat": 25.03, "lon": 121.56} and len(doc["rules"]) == 1, "beside the triggers, which stay", doc)
    z = b.api("PUT", "timezone", {"place": {"lat": -89.5, "lon": 0}})
    check(z["name"] == "Asia/Taipei" and "sunrise" not in z and z["place"]["lat"] == -89.5, "no sunrise at the pole", z)
    b.api("PUT", "timezone", {"auto": False, "name": "Europe/Berlin", "rule": BERLIN, "place": {"lat": 52.5, "lon": 13.4}})
    was = b.api("GET", "timezone")
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.api("PUT", "time", {"now": int(time.time()), "tz_offset_min": 480})
    z = b.api("GET", "timezone")
    check({k: v for k, v in z.items() if k != "now"} == {k: v for k, v in was.items() if k != "now"}, "all of it is kept over a restart", was, z)


def mi(b):
    """Xiaomi's Bluetooth devices that need no key, one of each kind."""
    MOTION, SCALE, LOCK, WALL, AIR, PLANT = ("A4C138005B%02X" % i for i in range(1, 7))
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw", "user": "u", "password": "p"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")

    def heard():
        return {x["id"][4:]: x for x in b.api("GET", "bluetooth")["heard"]}
    b.advertise(MOTION, "95FE4030DD032403000101")
    b.advertise(SCALE, "1D18821400E507040B101708")          # somebody steps on it
    b.advertise(LOCK, "95FE40449E064C0B000921020001807C442F61")
    b.advertise(WALL, "95FE4040FD0D01011003060000")          # all three keys at once
    b.advertise(AIR, "CDFD880E015B0038C1A401040301160212040200020013022502")
    b.advertise(PLANT, "50FD0E006E0134A428005B")
    soon("all are heard", lambda: len(heard()) == 6)
    h = heard()
    check({k: h[k]["model"] for k in h} == {MOTION: "MUE4094RT", SCALE: "XMTZC04HM", LOCK: "ZNMS16LM", WALL: "K9B-3BTN", AIR: "CGDN1", PLANT: "HHCCJCY10"}, "by their models", h)
    check(h[SCALE]["values"] == {} and h[WALL]["buttons"] == 3 and h[LOCK]["values"] == {"LockState": 1}, "with what they say", h)
    check(h[AIR]["values"] == {"Temperature": 25.9, "Humidity": 53.4, "PM25": 2, "PM10": 2, "CO2": 549}, "all of the air", h[AIR])
    for x in h:
        b.api("POST", "bluetooth/keep", {"id": "0000" + x})
    b.api("PATCH", "devices/0000" + SCALE, {"name": "Scale"})
    start = time.monotonic()
    b.advertise(MOTION, "95FE4030DD032503000101")
    d = b.devices()
    check([e["out"] for e in d["0000" + WALL]["eps"]] == [[6]] * 3 and d["0000" + LOCK]["zone"] == 0x8001, "keys and kinds", d["0000" + LOCK])
    # Weighed: told at once, and not again while the scale repeats it.
    b.advertise(PLANT, "50FD0F006E0134A428005B")
    n = len(m.messages)
    b.advertise(SCALE, "1D18229E43E507040B101301", times=8)
    weighed = lambda p: '"Weight":86.55' in p  # noqa: E731
    check(m.wait("tele/gw/Scale/SENSOR", weighed, since=n), "the weight is told", m.messages[n:])
    b.advertise(SCALE, "1D18A29E43E507040B101301", times=3)  # steps off
    time.sleep(0.5)
    check(len([x for x in m.messages[n:] if x[1] == "tele/gw/Scale/SENSOR"]) == 1 and value_of(b, SCALE, "Weight") == 86.55, "once, and it stays", m.messages[n:])
    n = len(m.messages)
    b.advertise(LOCK, "95FE40449E064D0B000920020001807C442F61")
    soon("the lock opens", lambda: value_of(b, LOCK, "LockState") == 2)
    check(m.wait("tele/gw/+/SENSOR", lambda p: '"LockState":2' in p, since=n), "and is told", m.messages[n:])
    check(not re.search(r"0001807C|7C442F61|80010002", json.dumps(m.messages[n:], default=str) + json.dumps(b.devices()), re.I), "whose finger it was is told to nobody")
    n = len(m.messages)
    b.advertise(WALL, "95FE4040FD0D02011003050002", times=3)  # the left and the right one, twice
    time.sleep(0.7)
    keys = [x for x in m.messages[n:] if x[1].endswith("/SENSOR")]
    check(len(keys) == 2 and all('"Click":"double"' in str(x) for x in keys), "two keys, pressed twice, once each", keys)
    # One that never says that nobody is there.
    check(value_of(b, MOTION, "Occupancy") == 1, "somebody is there")
    time.sleep(max(0, 80 - (time.monotonic() - start)))
    check(value_of(b, MOTION, "Occupancy") == 1, "still, after 80 seconds")
    b.advertise(SCALE, "1D18229E43E507050B101301")            # the same weight on another day
    check(m.wait("tele/gw/Scale/SENSOR", weighed, since=n), "the same weight again is another weighing", m.messages[n:])
    soon("and nobody after 90", lambda: value_of(b, MOTION, "Occupancy") == 0, 20)
    # A restart in between doesn't leave them there for good.
    b.advertise(MOTION, "95FE4030DD032503000101")
    soon("somebody again", lambda: value_of(b, MOTION, "Occupancy") == 1)
    b.restarted(lambda: b.api("POST", "restart", {}))
    check(value_of(b, MOTION, "Occupancy") == 1, "still there after a restart")
    soon("and nobody 90 seconds later", lambda: value_of(b, MOTION, "Occupancy") == 0, 110)


def sealed(mac, key, n, content, product=0x055B):
    """What an encrypted sensor of Xiaomi's sends: n counts its packets."""
    m, head, more = bytes.fromhex(mac)[::-1], product.to_bytes(2, "little") + bytes([n & 255]), (n >> 8).to_bytes(3, "little")
    c = AESCCM(bytes.fromhex(key), tag_length=4).encrypt(m + head + more, bytes.fromhex(content), b"\x11")
    return "95FE" + (b"\x58\x58" + head + m + c[:-4] + more + c[-4:]).hex()


def keys(b):
    """Encrypted sensors: a key typed in, and those of a Xiaomi account."""
    THERMO, DOOR, SHARED, OLD, OTHER = ("A4C138005C%02X" % i for i in range(1, 6))
    K = {x: os.urandom(16).hex() for x in (THERMO, DOOR, SHARED, OLD, OTHER)}
    cloud = Cloud()
    VIEW, path = "a-page-of-its-own-1", "bluetooth/keys"

    def heard():
        return {x["id"][4:]: x for x in b.api("GET", "bluetooth")["heard"]}

    def state(view=VIEW):
        return b.api("GET", path + "?view=" + view)

    def start(**more):
        b.api("POST", path, {"view": VIEW, "locale": "zh_TW", "cloud": f"http://{HOST}:{cloud.port}", **more})

    def ends(want, timeout=30):
        soon(want, lambda: state()["state"] in ("done", "failed", "off"), timeout)
        return state()
    check(state() == {"state": "off", "region": 0, "regions": 8, "found": 0, "devices": []}, "nothing yet", state())

    # Typed in.
    refused(b, "PUT", path, {"id": "0000" + OLD, "key": K[OLD]}, "no_device")
    b.advertise(OLD, sealed(OLD, K[OLD], 1, "19100100", 0x098B))      # a door, open
    soon("it is heard", lambda: OLD in heard())
    check(heard()[OLD]["encrypted"] and heard()[OLD]["key"] == "none" and heard()[OLD]["values"] == {}, "but can't be read", heard())
    refused(b, "POST", "bluetooth/keep", {"id": "0000" + OLD}, "encrypted")
    refused(b, "PUT", path, {"id": "0000" + OLD, "key": K[OLD][1:]}, "bad_key")
    refused(b, "PUT", path, {"id": "0000" + OLD, "key": K[DOOR]}, "wrong_key")
    check(heard()[OLD]["key"] == "none" and state()["devices"] == [], "a wrong key isn't kept", heard())
    b.api("PUT", path, {"id": "0000" + OLD, "key": K[OLD].upper()})
    check(heard()[OLD]["values"] == {"Contact": 1} and "key" not in heard()[OLD], "the right one reads it at once", heard())
    b.api("POST", "bluetooth/keep", {"id": "0000" + OLD})
    b.advertise(OLD, sealed(OLD, K[OLD], 2, "19100101", 0x098B))
    soon("and from then on", lambda: value_of(b, OLD, "Contact") == 0)

    # Out of an account, with a home of its own and one shared by somebody.
    cloud.add("cn", 111, "Study thermometer", "A4:C1:38:00:5C:01", K[THERMO])
    cloud.add("cn", 111, "A lamp on Wi-Fi", "A4:C1:38:00:5C:99", "", did="123456")
    cloud.add("de", 222, "玄關的門感測器放在鞋櫃上面靠近大門左邊那一個", "A4:C1:38:00:5C:02", K[DOOR])
    cloud.add("de", 333, "Theirs", "A4:C1:38:00:5C:03", K[SHARED], shared=987654321)
    cloud.add("de", 222, "Without a key", "A4:C1:38:00:5C:05", "")
    b.advertise(THERMO, sealed(THERMO, K[THERMO], 1, "0410020401"))
    refused(b, "POST", path, {"view": "short", "locale": "en"}, "bad_request")
    start()
    soon("the code", lambda: state()["state"] == "wait")
    r = state()
    check("ticket=lp_" in r["qr"] and "ticket=lp_" in r["link"] and 290 <= r["left"] <= 300, "is for the page that asked", r)
    check("lp_" not in json.dumps([state("another-page-that-looks"), b.api("GET", path)]), "and for no other", state("x"))
    refused(b, "POST", path, {"view": VIEW, "locale": "en"}, "busy")
    time.sleep(3)
    check(state()["state"] == "wait" and cloud.tickets == 1, "it waits")
    cloud.scanned.set()
    r = ends("the keys")
    check(r["state"] == "done" and r["found"] == 3 and {x["id"][4:]: x["name"] for x in r["devices"]} ==
          {THERMO: "Study thermometer", DOOR: "玄關的門感測器放在鞋", SHARED: "Theirs"}, "come with their names", r)
    check(not cloud.wrong and {x[0] for x in cloud.asked} == {"cn", "de", "us", "ru", "tw", "sg", "in", "i2"}, "from all regions", cloud.wrong)
    h = heard()[THERMO]
    check(h["name"] == "Study thermometer" and h["values"] == {"Temperature": 26} and not h["encrypted"], "one heard before can be read", h)
    b.api("POST", "bluetooth/keep", {"id": "0000" + THERMO})
    b.advertise(DOOR, sealed(DOOR, K[DOOR], 5, "19100100", 0x098B))
    soon("one that is used later as well", lambda: heard().get(DOOR, {}).get("values") == {"Contact": 1})
    b.api("POST", "bluetooth/keep", {"id": "0000" + DOOR})
    check(b.devices()["0000" + DOOR]["name"] == "玄關的門感測器放在鞋", "with its name", b.devices()["0000" + DOOR])
    b.api("DELETE", path)
    check(state()["devices"] == [] and state()["state"] == "off", "the rest is forgotten", state())
    b.advertise(SHARED, sealed(SHARED, K[SHARED], 1, "0410020401"))
    soon("it can't be read then", lambda: heard().get(SHARED, {}).get("key") == "none")

    # The keys of those kept are still there after a restart.
    time.sleep(6)
    b.restarted(lambda: b.api("POST", "restart", {}))
    # Unless the internet has told it the time by now, or does so this moment.
    try:
        b.api("POST", path, {"view": VIEW, "locale": "en"})
        b.api("DELETE", path)
        soon("a clock set meanwhile", lambda: "Clock set by SNTP" in b.console().split("Calling app_main")[-1])
        soon("and nothing goes on", lambda: b.api("GET", path)["state"] == "off", 12)
    except ApiError as e:
        check(e.body.get("error") == "no_clock", "without the time it can't be done", e.body)
    b.advertise(THERMO, sealed(THERMO, K[THERMO], 2, "0410020501"))
    b.advertise(DOOR, sealed(DOOR, K[OTHER], 6, "19100101", 0x098B))     # added to its app anew
    soon("read after a restart", lambda: value_of(b, THERMO, "Temperature") == 26.1)
    soon("one with another key says so", lambda: b.devices()["0000" + DOOR].get("key") == "wrong")
    check("key" not in b.devices()["0000" + THERMO], "the other one doesn't")
    refused(b, "PUT", path, {"id": "0000" + DOOR, "key": K[OLD]}, "wrong_key")
    b.api("PUT", path, {"id": "0000" + DOOR, "key": K[OTHER]})
    check("key" not in b.devices()["0000" + DOOR] and value_of(b, DOOR, "Contact") == 0, "until it has it", b.devices()["0000" + DOOR])
    # A removed one takes its key along.
    b.api("DELETE", "devices/0000" + OLD)
    b.advertise(OLD, sealed(OLD, K[OLD], 9, "19100100", 0x098B))
    soon("a key goes with its device", lambda: heard().get(OLD, {}).get("key") == "none")

    b.api("PUT", "time", {"now": int(time.time()), "tz_offset_min": 0, "tz_name": "UTC", "tz_rule": "UTC0"})
    # What else may happen: nobody scans, somebody thinks better of it, no answer, another one than expected.
    cloud.scanned.clear()
    cloud.patience, cloud.timeout, cloud.onward = 1, 3, True
    start()
    r = ends("time runs out", 12)
    check(r["state"] == "failed" and r["error"] == "expired", "nobody scanned it", r)
    cloud.timeout = 300
    start()
    # Soon after a start with files to write the whole emulator may crawl for
    # seconds when others run beside it.
    soon("the next code", lambda: state()["state"] == "wait", 15)
    b.api("DELETE", path)
    soon("called off", lambda: state()["state"] == "off", 15)
    start()
    soon("another code", lambda: state()["state"] == "wait", 15)
    time.sleep(2.5)                                             # it has asked more than once by now
    cloud.scanned.set()
    r = ends("the keys again")
    check(r["state"] == "done" and r["found"] == 3, "asked anew, and sent on", r)
    for broken, error in (("code", "changed"), ("token", "changed"), ("refuse", "refused")):
        cloud.broken = broken
        start()
        r = ends(broken)
        check(r["state"] == "failed" and r["error"] == error, f"{broken}: {error}", r)
    start(cloud=f"http://{HOST}:9")
    check(ends("no cloud").get("error") == "offline", "nobody there", state())
    # None of it is told anywhere.
    log = b.console()
    told = log + json.dumps([b.devices(), b.api("GET", "bluetooth"), state(), b.api("GET", "info")])
    for what in [*K.values(), cloud.secret, cloud.token[:24], "pass-token", str(cloud.USER), "lp_0"]:
        check(what.lower() not in told.lower(), "nothing secret is told", what)


def value_of(b, mac, attr):
    return b.devices()["0000" + mac]["eps"][0].get("values", {}).get(attr)


def lamps(b):
    """Bluetooth lamps: paired, told, followed. The emulator logs what it
    sends; the test is the lamp."""
    def sent(since=0):
        return [lamp_codec.decode(bytes.fromhex(x)) for x in re.findall(r"bluetooth: Sent ([0-9A-F]{62})", b.console())[since:]]

    def tells(what, want, do, timeout=6):
        """do() makes the bridge send just these: [(op, cold, warm)…]"""
        n = len(sent())
        do()
        short = lambda: [x[3:] if x[3] == "levels" else x[3] for x in sent(n)]
        try:
            Bench.until(lambda: len(short()) >= len(want), timeout, what, 0.05)
        except TimeoutError:
            pass
        time.sleep(1.4)  # nothing comes after it
        check(short() == want, what, short(), want)

    def says(adv, rssi=-40, times=3):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
            for _ in range(times):
                u.sendto(bytes.fromhex("C0FFEE000001") + bytes([rssi & 255]) + adv, ("127.0.0.1", b.port))
                time.sleep(0.05)

    lamp = lambda **o: b.api("POST", "bluetooth/lamp", o)
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")
    refused(b, "POST", "bluetooth/lamp", {"do": "blink", "way": 0}, "no_pairing")
    refused(b, "POST", "bluetooth/lamp", {"do": "dance"}, "bad_request")
    lamp(do="pair")
    left = b.api("GET", "bluetooth")["lamp_left"]
    check(38 <= left <= 40, "pairing runs for 40 seconds", left)
    soon("it calls in all four ways", lambda: {x[0] for x in sent()} == {0, 1, 2, 3} and {x[3] for x in sent()} == {"pair"})
    who = {x[:3] for x in sent()}
    refused(b, "POST", "bluetooth/lamp", {"do": "blink", "way": 4}, "bad_request")
    n = len(sent())
    lamp(do="blink", way=1)
    soon("then only blinks", lambda: [x[3] for x in sent(n)][-2:] == ["off", "on"], 6)
    check({x[:3] for x in sent(n)[-2:]} <= who and sent(n)[-1][0] == 1, "in the way asked for, as the same sender", sent(n))
    check(b.api("GET", "bluetooth")["lamp_left"] == 0, "and pairs no more")
    time.sleep(1.2)
    n = len(sent())
    LAMP = lamp(do="keep", way=1)["id"]
    d = b.devices()[LAMP]
    me = sent(n - 1)[0][:3]
    check(d["ble"] and d["ready"] and not d["sleepy"] and d["lamp"] == 0 and d["eps"][0]["in"] == [6, 8, 768] and d["model"] == "LampSmart Pro", "kept as a lamp", d)
    check(d["eps"][0]["values"] == {"Power": 1, "Dimmer": 254, "CT": 217} and "rssi" not in d and "node" not in d, "with its values", d)
    check(str(me[1]) not in json.dumps(d) and "%X" % me[1] not in LAMP, "and without what controls it")
    refused(b, "POST", "bluetooth/lamp", {"do": "blink", "way": 1}, "no_pairing")
    b.api("PATCH", "devices/" + LAMP, {"name": "Dining lamp"})

    tell = lambda cmd, *v: b.api("POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": cmd, "v": list(v)})
    now = lambda: b.devices()[LAMP]["eps"][0]["values"]
    k = len(m.messages)
    tells("off", ["off"], lambda: tell("Power", 0))
    check(now()["Power"] == 0, "is then known")
    got = m.wait("tele/gw/Dining_lamp/SENSOR", lambda p: '"Power":0' in p, since=k)
    check(got and got[1] == '{"BLEReceived":{"Dining lamp":{"Device":"%s","Name":"Dining lamp","Power":0,"Dimmer":254,"CT":217,"Endpoint":1}}}' % LAMP[4:], "and told", got)
    tells("steps and warmth leave a lamp off", [], lambda: (tell("DimmerStepUp", 25), tell("CT", 370)))
    tells("which has its warmth once it is on", ["on", ("levels", 0, 255)], lambda: tell("Power", 2))
    n, t = len(sent()), time.monotonic()
    for x in (100, 90, 80, 50):
        tell("Dimmer", x)
        time.sleep(0.15)
    soon("the last of many brightnesses counts", lambda: sent(n) and sent(n)[-1][3:] == ("levels", 0, 50))
    # A lamp takes one every 1.15 seconds; the emulator is slow while it writes files.
    check(len(sent(n)) <= 2 + (time.monotonic() - t) // 1.15, "and not each is sent", sent(n))
    # Somebody passes on what the bridge sends, most likely the lamp. By then
    # a newer brightness may be waiting.
    time.sleep(1.4)
    n, k = len(sent()), len(m.messages)
    tell("Dimmer", 200)
    soon("the first of two is on the air", lambda: len(sent(n)) == 1)
    tell("Dimmer", 100)
    kind, who_, index, op, cold, warm = sent(n)[0]
    says(lamp_codec.encode(kind, who_, 77, op, cold, warm, index))
    soon("heard again, it doesn't take the newer one's place", lambda: sent(n)[-1][3:] == ("levels", 0, 100) and now()["Dimmer"] == 100, 4)
    says(lamp_codec.encode(kind, who_, 78, op, cold, warm, index))
    time.sleep(0.5)
    got = [json.loads(p)["BLEReceived"]["Dining lamp"]["Dimmer"] for _, t, p, _ in m.messages[k:] if t == "tele/gw/Dining_lamp/SENSOR"]
    check(got == [200, 100], "nor is it told as news", got)
    lamp(do="follow", id=LAMP)
    says(lamp_codec.encode(kind, who_, 79, op, cold, warm, index))
    time.sleep(0.5)
    check(b.devices()[LAMP]["lamp"] == 0 and b.api("GET", "bluetooth")["lamp_left"] > 20 and now()["Dimmer"] == 100, "nor taken for an app to follow")
    lamp(do="stop")
    tells("no brightness is off", ["off"], lambda: tell("Dimmer", 0))
    tells("brightness turns it on", ["on", ("levels", 0, 128)], lambda: tell("Dimmer", 127))
    refused(b, "POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": "HueSat", "v": [1, 2]}, "unknown_command")
    refused(b, "POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": "Power", "v": [7]}, "value")
    refused(b, "POST", f"devices/{LAMP}/command", {}, "bad_request")

    def ask(command, payload, want):
        k = len(m.messages)
        m.publish(f"cmnd/gw/{command}", payload)
        r = m.wait("stat/gw/RESULT", since=k)
        check(r and want(r[1]), f"{command} {payload}", r)
    tells("by MQTT, as the old bridge's lamps", ["off"], lambda: ask("ZbSend", '{"Device":"Dining lamp","Send":{"Power":"off"}}', lambda p: p == '{"ZbSend":"Done"}'))
    ask("ZbSwitch", '{"Dining lamp":0}', lambda p: "already synced" in p)
    # Homebridge asks when it starts.
    n, k = len(sent()), len(m.messages)
    ask("ZbSend", '{ "device":"Dining lamp", "cluster":6, "read":0}', lambda p: p == '{"ZbSend":"Done"}')
    got = m.wait("tele/gw/Dining_lamp/SENSOR", since=k)
    check(got and got[1].startswith('{"BLEReceived":{"Dining lamp":{') and '"Power":0,"Dimmer":' in got[1], "asked how it is, it says so", got)
    check(sent(n) == [], "and nothing is sent to it", sent(n))

    # Two-way switching with a key on the wall.
    b.ask("flip 1a01 1") if powers(b, 0x1A01)[0] else None
    b.api("PUT", "rules", {"rules": [], "links": [{"id": "l", "name": "Dining", "on": True, "members": [{"dev": LAMP, "ep": 1}, {"dev": ieee(0x1A01), "ep": 1}]}]})
    time.sleep(0.5)
    tells("the key turns the lamp on, once", ["on"], lambda: b.ask("flip 1a01 1"))
    tells("the lamp takes the key along", ["off"], lambda: tell("Power", 0))
    soon("both are off", lambda: powers(b, 0x1A01)[0] == 0)

    # The phone app: someone else until it is followed.
    app = lambda op, tx, cold=0, warm=0, **o: says(lamp_codec.encode(0, 0xB7405727, tx, op, cold, warm), **o)
    app("on", 1)
    time.sleep(0.3)
    check(now()["Power"] == 0, "a stranger's command isn't for it")
    lamp(do="follow", id=LAMP)
    app("on", 2, rssi=-88)
    time.sleep(0.3)
    check(b.devices()[LAMP]["lamp"] == 0 and b.api("GET", "bluetooth")["lamp_left"] > 25, "nor one from far away")
    n = len(sent())
    app("levels", 3, 255, 0)
    soon("the one nearby is followed", lambda: b.devices()[LAMP]["lamp"] == 1)
    check(now() == {"Power": 1, "Dimmer": 254, "CT": 154}, "with what it said", now())
    soon("and the key comes along", lambda: powers(b, 0x1A01)[0] == 1)
    app("off", 4)
    soon("off too", lambda: now()["Power"] == 0 and powers(b, 0x1A01)[0] == 0)
    check(sent(n) == [], "while the bridge sends nothing itself", sent(n))

    # It hangs on a key of the wall. It never answers, so that key and the time tell.
    b.api("PUT", "rules", {"rules": [], "links": []})
    HALL, power = ieee(0x1A01), lambda: b.devices()[LAMP].get("power")
    if not powers(b, 0x1A01)[1]:
        b.ask("flip 1a01 2")
    soon("the key is on", lambda: powers(b, 0x1A01)[1] == 1)
    tells("on, to begin with", ["on", ("levels", 0, 128)], lambda: (tell("CT", 370), tell("Dimmer", 127)))
    refused(b, "PATCH", "devices/" + LAMP, {"fed": {"dev": HALL, "ep": 9}}, "fed")
    refused(b, "PATCH", "devices/" + ieee(0x1A02), {"fed": {"dev": LAMP, "ep": 1}}, "fed")
    b.api("PATCH", "devices/" + LAMP, {"fed": {"dev": HALL, "ep": 2}})
    time.sleep(3)
    n, k = len(sent()), len(m.messages)
    b.ask("flip 1a01 2")
    soon("without power with its key", lambda: power() == "off" and now()["Power"] == 0)
    check(m.wait("tele/gw/Dining_lamp/SENSOR", lambda p: '"Power":0' in p, since=k), "which the broker hears")
    tell("Dimmer", 64)
    app("on", 6)
    time.sleep(1.5)
    check(sent(n) == [] and power() == "off" and now()["Power"] == 0 and b.devices()[LAMP]["held"] == {"Dimmer": 64}, "nothing is sent into the dark, nor is an app believed", sent(n), b.devices()[LAMP])
    tells("it gets power, and then all it is to be", ["on", ("levels", 0, 64)], lambda: tell("Power", 1), 5)
    check(powers(b, 0x1A01)[1] == 1 and power() is None and now()["Power"] == 1 and now()["Dimmer"] == 64 and "held" not in b.devices()[LAMP], "by its key", b.devices()[LAMP])
    soon("and once more", lambda: [x[3] for x in sent(n)] == ["on", "levels", "on", "levels"], 8)
    b.ask("flip 1a01 2")
    soon("off again", lambda: power() == "off" and now()["Power"] == 0)
    # Over MQTT, as the Home app does it: off is told again, and on switches its key.
    time.sleep(1)
    n, k = len(sent()), len(m.messages)
    ask("ZbSwitch", '{"Dining lamp":0}', lambda p: "already synced" not in p)
    check(m.wait("tele/gw/Dining_lamp/SENSOR", lambda p: '"Power":0' in p, since=k), "off is told again")
    check(powers(b, 0x1A01)[1] == 0 and sent(n) == [], "and nothing else happens", sent(n))
    k = len(m.messages)
    tells("on lights it by its key", ["on", ("levels", 0, 64)], lambda: ask("ZbSend", '{"Device":"Dining lamp","Send":{"Power":1}}', lambda p: p == '{"ZbSend":"Done"}'), 5)
    check(powers(b, 0x1A01)[1] == 1 and m.wait("tele/gw/Dining_lamp/SENSOR", lambda p: '"Power":1' in p, since=k), "which the broker hears")
    b.ask("flip 1a01 2")
    soon("dark once more", lambda: power() == "off")

    # A sleeping bridge forgets neither.
    b.restarted(lambda: b.api("POST", "restart", {}))
    check(b.devices()[LAMP]["name"] == "Dining lamp" and b.devices()[LAMP]["lamp"] == 1, "still there after a restart")
    check(b.devices()[LAMP]["fed"] == {"dev": HALL, "ep": 2}, "with its key", b.devices()[LAMP])
    soon("which is known to be off", lambda: power() == "off", 25)
    b.api("PATCH", "devices/" + LAMP, {"fed": None})
    check("fed" not in b.devices()[LAMP] and not power(), "taken off the key")
    soon("Bluetooth runs", lambda: b.api("GET", "bluetooth")["state"] == "on")
    tells("and told as before", ["on"], lambda: tell("Power", 1))
    check(sent(-1)[0][:3] == me, "by the same sender", sent(-1), me)
    lamp(do="unfollow", id=LAMP)
    app("off", 5)
    time.sleep(0.3)
    check(now()["Power"] == 1 and b.devices()[LAMP]["lamp"] == 0, "the app is a stranger again")
    refused(b, "POST", "bluetooth/lamp", {"do": "follow", "id": ieee(0x1A01)}, "no_device")
    b.api("PUT", "bluetooth", {"on": False})
    refused(b, "POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": "Power", "v": [0]}, "bluetooth_off")
    check(now()["Power"] == 1, "what wasn't sent isn't believed")
    b.api("DELETE", "devices/" + LAMP)
    check(LAMP not in b.devices(), "it can be removed")
    # It has three or four digits, so the time of a line or a piece of a longer number may be the same by chance.
    said = [l for l in re.sub(r"Sent [0-9A-F]+|(?m:^[A-Z] \(\d+\))", "", b.console()).splitlines()
            if re.search(r"(?i)(?<![0-9a-z])(0x0*)?(%X|%d)(?![0-9a-z])" % (me[1], me[1]), l)]
    check(not said, "the log doesn't tell who controls it", said[:3])


def choice(b):
    """Zigbee switched off and on: nothing may get lost."""
    THERMO = "A4C138005A01"

    def switch(on):
        r = b.restarted(lambda: b.api("PUT", "zigbee", {"on": on}))
        check(r == {"restart": True}, "the switch restarts the bridge", r)

    ble = "bluetooth" in b.api("GET", "info")["features"]    # the switch is there without it, too
    if ble:
        b.advertise(THERMO, "D2FC40000102C40903BF13", -50)
        soon("the sensor is heard", lambda: b.api("GET", "bluetooth")["heard"])
        b.api("POST", "bluetooth/keep", {"id": "0000" + THERMO})
    b.api("PUT", "groups", {"groups": [{"id": 100, "name": "Down", "members": [{"dev": ieee(0x1A01), "ep": 1}]}]})
    b.api("PUT", "rules", {"links": [], "rules": [
        {"id": "s", "name": "Start", "on": True, "when": [{"t": "start"}], "do": [{"a": "set", "dev": ieee(0x1A02), "ep": 1, "cmd": "Power", "v": [1]}]}]})
    check(b.api("PUT", "zigbee", {"on": True}) == {"restart": False}, "on already")
    b.api("PATCH", "devices/" + ieee(0x1A01), {"name": "Hall switch", "eps": {"1": "Hall light"}})
    before, z = strip(b.devices()), b.api("GET", "zigbee")
    check(z["on"] and len(before) == z["devices"], "all of them are here", z)
    b.ask("group 1a02 2 44")
    saved = b.api("GET", "zigbee/network")
    switch(False)       # at once: the name isn't stored by itself yet

    y = b.api("GET", "zigbee")
    check((y["on"], y["state"], y["devices"]) == (False, "disabled", z["devices"]) and "pan" not in y, "Zigbee is off", y)
    check(strip(b.devices()) == before, "the devices are listed as they were")
    check(b.api("GET", "bluetooth")["state"] == ("on" if ble else "none"), "Bluetooth runs where there is any")
    dev = "devices/" + ieee(0x1A01)
    refused(b, "PATCH", dev, {"name": "x"}, "zigbee_off")
    refused(b, "DELETE", dev, None, "zigbee_off")
    refused(b, "POST", dev + "/command", {"ep": 1, "cmd": "Power", "v": [1]}, "zigbee_off")
    refused(b, "PUT", "groups", {"groups": []}, "zigbee_off")
    # A name needs no device, nor does a group nobody is in yet.
    g = b.api("GET", "groups")
    g["groups"][0]["name"] = "Downstairs"
    g["groups"].append({"id": 44, "name": "Old one", "members": []})
    b.api("PUT", "groups", g)
    check([x["name"] for x in b.api("GET", "groups")["groups"]] == ["Downstairs", "Old one"], "groups are named while it is off")
    refused(b, "POST", "groups/command", {"id": 100, "cmd": "Power", "v": [1]}, "zigbee_off")
    refused(b, "POST", "zigbee/new-network", {}, "zigbee_off")
    refused(b, "POST", "zigbee/permit", {"seconds": 60}, "offline")
    refused(b, "GET", "zigbee/network", None, "offline")    # so the page says to save it first
    refused(b, "PUT", "zigbee/network", saved, "zigbee_off")
    if ble:
        refused(b, "PATCH", "devices/0000" + THERMO, {"name": "hall LIGHT"}, "name_taken")
    soon("the start trigger ran all the same", lambda: b.api("GET", "rules/status").get("s", {}).get("count"))

    # What is stored meanwhile must not cost the others their place.
    if ble:
        b.api("PATCH", "devices/0000" + THERMO, {"name": "Cellar"})
        time.sleep(6.5)
        b.advertise(THERMO, "D2FC40000202D00703BF13", -50)      # 20.00 °C
        soon("the sensor's readings go on", lambda: b.devices()["0000" + THERMO]["eps"][0]["values"]["Temperature"] == 20)
    b.restarted(lambda: b.api("POST", "restart", {}))
    named = lambda d: d["0000" + THERMO]["name"] == "Cellar" if ble else "0000" + THERMO not in d
    d = b.devices()
    check(strip(d) == before and named(d), "the same after another start")

    # The radio can be updated, and goes back to sleep.
    b.ask("boot")
    b.api("POST", "zigbee/firmware", bytes.fromhex("eb17a60308000000000000030001000000")[:16] + bytes(i * 7 & 255 for i in range(20000)))
    soon("Zigbee is still off after the radio's update", lambda: b.api("GET", "zigbee")["state"] == "disabled")

    switch(True)
    b.online()
    d, y = b.devices(), b.api("GET", "zigbee")
    check(strip(d) == before and named(d), "everything is back", strip(d))
    check((z["pan"], z["channel"]) == (y["pan"], y["channel"]) and y["on"], "in the same network", z, y)
    g = {x["name"]: x for x in b.api("GET", "groups")["groups"]}
    check(set(g) == {"Downstairs", "Old one"} and len(g["Downstairs"]["members"]) == 1, "with its groups", g)
    soon("who was in the other one all along is found",
         lambda: [x["members"] for x in b.api("GET", "groups")["groups"] if x["id"] == 44] == [[{"dev": ieee(0x1A02), "ep": 2}]], 120)
    b.ask("flip 1a02 2")
    soon("and they are heard", lambda: value(b, 0x1A02, "Power", 2) is not None)

    # Its backup goes into a bridge with another network, which goes on as this
    # one: the counter ahead of all that was sent since, or nobody listens.
    b.api("POST", "zigbee/new-network", {})
    soon("another network", lambda: b.api("GET", "zigbee").get("pan", z["pan"]) != z["pan"], 40)
    b.online()
    b.api("PUT", "zigbee/network", saved)
    soon("the network of the backup", lambda: b.api("GET", "zigbee").get("pan") == z["pan"] and b.api("GET", "zigbee")["state"] == "online", 40)
    n, now = json.loads(b.ask("net")), {}

    def told():
        try:
            now.update(b.api("GET", "zigbee/network"))
        except ApiError:
            pass
        return now
    soon("it can be saved again", told)
    other = [k for k in ("pan", "ext_pan", "channel", "key", "tc_key", "key_seq") if now.get(k) != saved[k]]
    check(not other, "with its keys", other)
    check(n["counter"] >= saved["counter"] + 100000 and n["bits"] & 0x1000 and n["bad"] == 0, "and a counter ahead of the backup's", n, saved["counter"])
    b.ask("flip 1a02 2")
    soon("its devices are heard without pairing", lambda: ieee(0x1A02) in b.devices() and value(b, 0x1A02, "Power", 2) is not None, 60)

    # Erased while it is off: the radio leaves the old network once it runs.
    switch(False)
    who = {"bridge_id": b.api("GET", "info")["bridge_id"]}
    b.restarted(lambda: b.api("POST", "factory-reset", who))
    b.set_up()
    soon("a new network", lambda: b.api("GET", "zigbee").get("pan", z["pan"]) != z["pan"], 40)
    check(b.devices() == {}, "without the old devices")

    # Another one, while the radio refuses to leave: told again until it does,
    # or the wish would stand until the network goes for some other reason.
    soon("online", lambda: b.api("GET", "zigbee")["state"] == "online", 20)
    was, n = b.api("GET", "zigbee")["pan"], json.loads(b.ask("net"))
    b.ask("stay 1")
    b.api("POST", "zigbee/new-network", {})
    soon("another network, at the second try", lambda: b.api("GET", "zigbee").get("pan", was) != was and
         b.api("GET", "zigbee")["state"] == "online", 40)
    time.sleep(3)
    now = json.loads(b.ask("net"))
    check((now["leaves"], now["forms"]) == (n["leaves"] + 2, n["forms"] + 1) and now["joined"], "and only one", n, now)


def strip(devices):
    return {k: (v.get("name"), v["model"], [e.get("name") for e in v["eps"]]) for k, v in devices.items() if not v.get("ble")}


def RP(b):
    zb = lambda: b.api("GET", "zigbee")
    return zb, lambda: json.loads(b.ask("net")), lambda want: lambda: zb()["state"] == want


def role(b, repeater):
    r = b.restarted(lambda: b.api("PUT", "zigbee", {"repeater": repeater}))
    check(r == {"restart": True}, "the role changes with a restart", r)


class Coordinators:
    """The home as a repeater finds it by mDNS: who has a web page, and what each of them says."""

    def __init__(self):
        import http.server
        import socket
        import threading
        import urllib.parse
        self.asked, self.http, me = [], [], self

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                one = self.server.one
                me.asked.append((one["name"], urllib.parse.unquote(self.path)))
                if self.path == "/api/reach":
                    return self.say({"via": "home", **one["reach"]} if "reach" in one else None)
                if not self.path.startswith("/cm?") or "list" not in one:
                    return self.say(None)
                if one.get("password") and "password=" + one["password"] not in self.path:
                    return self.say({"WARNING": "Need user=<username>&password=<password>"}, 401)
                cmd = urllib.parse.parse_qs(self.path[4:])["cmnd"][0]
                if cmd == "ZbStatus1":
                    return self.say({"ZbStatus1": [{"Device": "0x%04X" % n, **({"Name": x} if x else {})} for n, x in one["list"].items()]})
                who = one["knows"].get(cmd.split()[-1].lower())
                self.say({"ZbStatus2": [{"Device": cmd.split()[-1], "IEEEAddr": "0x" + who}] if who else "Unknown device"})

            def say(self, o, status=None):
                t = json.dumps(o).encode() if o is not None else b"no"
                self.send_response(status or (200 if o is not None else 404))
                self.send_header("Content-Length", str(len(t)))
                self.end_headers()
                self.wfile.write(t)

            def log_message(self, *a):
                pass
        self.H, self.thread, self.server = H, threading.Thread, http.server.ThreadingHTTPServer
        self.mdns = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.mdns.bind(("127.0.0.1", 64673))
        self.quiet = False
        threading.Thread(target=self.answer, daemon=True).start()

    def add(self, **one):
        import socket
        s = self.server(("127.0.0.1", 0), self.H)
        s.one, s.udp = one, socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.udp.bind(("127.0.0.1", s.server_port))
        self.http.append(s)
        self.thread(target=s.serve_forever, daemon=True).start()
        return "10.0.2.2:%d" % s.server_port

    def answer(self):
        while True:
            q, at = self.mdns.recvfrom(1500)
            self.asked.append(("mdns", q[12:].decode("latin-1")))
            for s in [] if self.quiet else self.http:
                s.udp.sendto(q[:2] + b"\x84\0" + q[4:6] + b"\0\1\0\0\0\0" + q[12:], at)


def called(b, home):
    """What the devices of the other network are called, from its coordinator."""
    zb = lambda: b.api("GET", "zigbee")
    names = lambda: zb()["names"]
    near = lambda: {x["node"]: x.get("name") for x in b.api("GET", "zigbee/near")["devices"]}
    read = lambda **o: (b.api("POST", "zigbee/near/names", o), soon("the names are read", lambda: not names()["running"], 40), names())[2]
    y, heard = zb(), sorted(near())
    first = int(heard[0] if heard[0] != "0x0000" else heard[1], 16)
    check(y["names"] == {"running": False, "due": True, "locked": False, "error": None}, "nothing is known yet", y["names"])
    refused(b, "POST", "zigbee/near/names", {"host": ""}, "host")
    refused(b, "POST", "zigbee/near/names", {"host": "a/b"}, "host")
    refused(b, "POST", "zigbee/near/names", b"[", "bad_request")
    check(not home.asked, "and nobody was asked by itself", home.asked)

    # Alone in the home, and with bridges that aren't it.
    check(read()["error"] == "not_found" and not names()["due"], "no coordinator", names())
    home.add(name="printer")
    home.add(name="kaze", reach={"product": "KazeBridge32"}, list={first: "never asked"}, knows={})
    home.add(name="other", reach={"product": "NamiBridge32"}, list={first: "wrong home"}, knows={y["node"].lower(): "00124B00C0FFEE00"})
    check(read()["error"] == "not_found" and not any(near().values()), "none of these is it", home.asked)
    check(not any(n == "kaze" and "/cm" in p for n, p in home.asked) and not any("ZbStatus1" in p for n, p in home.asked), "and only one was asked for its devices", home.asked)

    # By itself the whole home is asked three times, then only when somebody taps.
    del home.asked[:]
    check(read(auto=True)["error"] == "not_found" and any(n == "mdns" for n, p in home.asked), "by itself it asks once more", home.asked)
    del home.asked[:]
    check(read(auto=True)["error"] == "not_found" and not home.asked, "and then nobody", home.asked)

    # The one that knows this repeater.
    home.add(name="nami", reach={"product": "NamiBridge32"}, knows={y["node"].lower(): y["ieee"]},
             list={first: "走廊的燈", 0xB222: 'Landing "repeater"', 0x7777: None, **{0x3000 + i: "Device number %d" % i for i in range(60)}})
    n = read()
    check((n["error"], n["count"], n["named"], n["due"]) == (None, 63, 62, False) and n["age"] < 5, "it is found", n)
    check(near()["0x%04X" % first] == "走廊的燈" and near()["0xB222"] == 'Landing "repeater"' and zb()["via_name"] == 'Landing "repeater"', "and tells them", near())
    del home.asked[:]
    check(read()["error"] is None and not any(n == "mdns" for n, p in home.asked) and {n for n, p in home.asked} == {"nami"}, "it is asked at once the next time", home.asked)

    # One that is locked, and one of another network, at an address somebody typed.
    lock = home.add(name="locked", password="secret", list={first: "Behind a lock"}, knows={y["node"].lower(): y["ieee"]})
    n = read(host=lock, password="wrong")
    check(n["error"] == "password" and not n["locked"] and n["count"] == 63 and near()["0xB222"], "a wrong password changes nothing", n)
    far = home.add(name="far", list={0x0F0F: "Far away"}, knows={})
    check(read(host=far)["error"] == "other" and names()["count"] == 63, "nor does another network", names())
    check(read(host="10.0.2.2:1")["error"] == "no_answer", "nor one that isn't there", names())
    old = home.add(name="old", list={first: "By its list"}, knows={})
    check(read(host=old)["error"] is None and near()["0x%04X" % first] == "By its list", "one that doesn't know it yet is known by its devices", names())
    del home.asked[:]
    check(read(auto=True)["error"] is None and near()["0x%04X" % first] == "By its list" and {n for n, p in home.asked} == {"old"}, "the next time as well", home.asked)
    n = read(host=lock, password="secret")
    check(n["error"] is None and n["locked"] and not n["due"] and near()["0x%04X" % first] == "Behind a lock", "with its password it tells them", n)
    check("secret" not in json.dumps([zb(), b.api("GET", "logs")]) and "Behind" not in b.console(), "and neither is written down")
    n = read()
    check(n["error"] == "password" and n["locked"], "which it is asked for again", n)
    check(read(host=far)["error"] == "other" and names()["locked"], "whatever another one says", names())
    return first


def others_map(b, first):
    """The network it strengthens, drawn by asking everybody in it."""
    zb, _, _ = RP(b)
    get = lambda live=False: b.api("GET", "map?live=1" if live else "map")
    m = get()
    check((m["at"], m["running"], m.get("nodes"), m["links"]) == (0, False, [], []), "no map of it yet", m)
    near = {int(x["node"], 16): x for x in b.api("GET", "zigbee/near")["devices"]}
    b.api("POST", "map/scan")
    check(get()["running"] and get(True)["running"], "it is being drawn at once")
    soon("what was found so far is shown", lambda: get(True)["live"] and len(get(True)["nodes"]) > len(near) + 1, 9)
    check(not get()["nodes"], "but not as the last one")
    b.api("POST", "map/scan")   # nothing more than the one that runs
    soon("it ends", lambda: not get()["running"], 60)
    m = get()
    me = int(zb()["node"], 16)
    kinds, names = {n[0]: n[1] for n in m["nodes"]}, {n[0]: n[2] for n in m["nodes"] if len(n) > 2}
    links, ways = {(x[0], x[1]): x[2:] for x in m["links"]}, {x[0]: x[2] for x in m["routes"]}
    check(m["self"] == me and set(kinds) == {me, 0, 0xB222, 0xC301, 0xC302, 0xD401} | set(near), "everybody who is there", m["nodes"])
    check([kinds[x] for x in (0, me, 0xB222, 0xD401)] == ["coordinator", "router", "router", "end"], "as what they are", kinds)
    check(names.get(first) == "Behind a lock" and near[first]["name"] == names[first], "under the names there are", names)
    check(links[0, 0xC301] == [60, 2] and links[0xC301, 0] == [60, 2] and links[0xC301, 0xD401] == [110, 1] and (0xD401, 0xC301) not in links, "who hears whom", links)
    check(all((me, x) in links for x in near) and (0xC302, 0xC301) not in links and len(links) == len(m["links"]), "and whom it hears itself", links)
    check(ways[me] == 0xB222 and ways[0xB222] == 0 and ways[0xC301] == 0xB222 and all(x[1] == 0 for x in m["routes"]), "and by whom they get there", m["routes"])
    check(m["silent"] == [0xC302] and m["asked"] == m["total"] == sum(k != "end" for k in kinds.values()) - 1 and m["at"] >= 0, "one says nothing", m)
    check(get(True)["live"] is False and get(True)["nodes"] == m["nodes"], "the same to whoever looks while none runs")


def repeater(b):
    """The radio strengthens another network and comes back to its own."""
    THERMO = "A4C138005A01"
    zb, net, state = RP(b)
    b.name_all()
    ble = "bluetooth" in b.api("GET", "info")["features"]    # a ZB-GW03 has none
    if ble:
        b.advertise(THERMO, "D2FC40000102C40903BF13", -50)
        soon("the sensor is heard", lambda: b.api("GET", "bluetooth")["heard"])
        b.api("POST", "bluetooth/keep", {"id": "0000" + THERMO})
    else:
        check(b.api("GET", "bluetooth")["state"] == "none", "no Bluetooth")
    before, z, n = strip(b.devices()), zb(), net()
    check(z["repeater"] is False and z["role"] == b.api("GET", "info")["role"] == "coordinator" and n["type"] == 1, "a network of its own", z, n)
    refused(b, "POST", "zigbee/repeater", {"do": "search"}, "offline")
    refused(b, "GET", "zigbee/near", None, "offline")
    refused(b, "PUT", "zigbee", {"repeater": 1}, "bad_request")
    check(b.api("PUT", "zigbee", {"repeater": False}) == {"restart": False}, "no change, no restart")
    keys = b.api("GET", "zigbee/network")
    role(b, True)

    soon("out of its own network", state("no_network"), 20)
    y, n = zb(), net()
    check((y["on"], y["repeater"], y["devices"], y["error"]) == (True, True, z["devices"], "") and "pan" not in y, "a repeater without a network", y)
    check(y["role"] == b.api("GET", "info")["role"] == "repeater", "and says so to the page", y)
    refused(b, "GET", "zigbee/near", None, "offline")
    refused(b, "POST", "zigbee/repeater", {"do": "test"}, "offline")
    check(y["firmware"] == z["firmware"] and n["leaves"] == 1 and not n["joined"], "it left once", y, n)
    check(strip(b.devices()) == before and b.api("GET", "devices")["state"] == "repeater", "its devices are listed as they were")
    dev = "devices/" + ieee(0x1A01)
    refused(b, "PATCH", dev, {"name": "x"}, "repeater")
    refused(b, "POST", dev + "/command", {"ep": 1, "cmd": "Power", "v": [1]}, "repeater")
    refused(b, "PUT", "groups", {"groups": [{"id": 9, "members": [{"dev": ieee(0x1A01), "ep": 1}]}]}, "repeater")
    refused(b, "POST", "zigbee/new-network", {}, "repeater")
    refused(b, "PUT", "zigbee/network", keys, "repeater")
    refused(b, "GET", "zigbee/network", None, "offline")
    refused(b, "POST", "zigbee/permit", {"seconds": 60}, "offline")
    refused(b, "POST", "zigbee/repeater", {"do": "leave"}, "offline")
    refused(b, "POST", "map/scan", {}, "offline")
    refused(b, "POST", "zigbee/repeater", {"do": "x"}, "bad_request")

    # Two are open: which one is for the person to say.
    b.ask("air 0 5511 15 open")
    b.ask("air 1 5522 25 open")
    b.api("POST", "zigbee/repeater", {"do": "search"})
    soon("it searches", lambda: zb()["state"] == "searching" and 20 < zb()["left"] <= 30)
    soon("and asks which", state("choosing"), 9)
    check([(x["pan"], x["channel"]) for x in zb()["networks"]] == [("0x5511", 15), ("0x5522", 25)], "both", zb())
    b.api("POST", "zigbee/repeater", {"do": "join", "pan": "0x5522"})
    soon("in the one that was chosen", state("online"), 9)
    b.ask("way b222 90")
    soon("how it hears its way", lambda: zb()["lqi"] == 90 and not zb()["direct"], 20)
    y, n = zb(), net()
    check((y["pan"], y["channel"], n["type"], n["joins"]) == ("0x5522", 25, 2, 1), "as a router", y, n)
    check(y["via"] == "0xB222" and y["power"] == 20 and y["silent_s"] is None and "test" not in y, "where it is there", y)
    check(len(y["node"]) == 6 and len(y["ieee"]) == 16, "and who", y)
    near = b.api("GET", "zigbee/near")["devices"]
    check(len(near) == y["near"] and sum(x["type"] == "end" for x in near) == y["children"], "whom it hears", near, y)
    check([x["lqi"] for x in near if x["node"] == "0xB222"] == [90] and all(len(x["ieee"]) == 16 for x in near), "and how well", near)
    b.ask("way 0 111")
    soon("straight to the coordinator", lambda: zb()["direct"] and zb()["lqi"] == 111, 20)
    check([x["type"] for x in b.api("GET", "zigbee/near")["devices"] if x["node"] == "0x0000"] == ["coordinator"], "which is called that", near)
    b.ask("way b222 90")
    soon("and not any more", lambda: not zb()["direct"] and zb()["lqi"] == 90, 20)
    b.api("POST", "zigbee/repeater", {"do": "test"})
    check(zb()["test"]["running"], "the way there is tried")
    soon("which takes some seconds", lambda: not zb()["test"]["running"], 12)
    y = zb()
    check((y["test"]["sent"], y["test"]["answered"]) == (4, 4) and 0 < y["test"]["min"] <= y["test"]["avg"] <= y["test"]["max"] < 3000 and y["rssi"] == -60, "four questions, four answers", y)
    refused(b, "GET", "zigbee/network", None, "offline")
    home = Coordinators()
    first = "0x%04X" % called(b, home)
    others_map(b, int(first, 16))

    # Bluetooth goes on, and nothing of that network is stored but those names.
    if ble:
        b.advertise(THERMO, "D2FC40000202D00703BF13", -50)
        soon("the sensor's readings go on", lambda: b.devices()["0000" + THERMO]["eps"][0]["values"]["Temperature"] == 20)
    b.restarted(lambda: b.api("POST", "restart", {}))
    soon("still in it after a restart", state("online"), 20)
    m = net()
    check(m["exports"] == n["exports"] and m["leaves"] == 1 and m["joins"] == 1 and m["forms"] == 1, "its key was never asked for", m)
    soon("the names are there again", lambda: {x["node"]: x.get("name") for x in b.api("GET", "zigbee/near")["devices"]}.get(first) == "Behind a lock", 20)
    check(zb()["names"]["count"] == 1 and zb()["online_s"] < 60, "with where they are from", zb())

    # Zigbee off and on: a repeater still.
    check(b.restarted(lambda: b.api("PUT", "zigbee", {"on": False})) == {"restart": True} and zb()["state"] == "disabled", "switched off")
    check(zb()["role"] == b.api("GET", "info")["role"] == "repeater" and zb()["repeater"] is False, "a repeater that rests", zb())
    check(b.api("PUT", "zigbee", {"repeater": False}) == {"restart": False} and zb()["role"] == "coordinator", "no restart for a role that does nothing")
    check(b.api("PUT", "zigbee", {"repeater": True}) == {"restart": False} and zb()["role"] == "repeater", "nor back")
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": True}))
    soon("and on again", state("online"), 20)

    # The radio's update, then the server throws it out. For a moment after
    # the update the bridge still says what it was before.
    b.ask("boot")
    ups = b.console().count("On the network")
    b.api("POST", "zigbee/firmware", bytes.fromhex("eb17a60308000000000000030001000000")[:16] + bytes(i * 7 & 255 for i in range(20000)))
    soon("in it after the radio's update", lambda: b.console().count("On the network") > ups and state("online")(), 30)
    b.ask("kick")
    soon("thrown out", lambda: (zb()["state"], zb()["error"]) == ("no_network", "removed"))
    refused(b, "POST", "zigbee/near/names", {}, "offline")
    refused(b, "POST", "map/scan", {}, "offline")
    soon("the map is gone with the network", lambda: (lambda m: not m["at"] and not m["nodes"] and not m["links"])(b.api("GET", "map")), 5)
    time.sleep(3)
    check(net()["joins"] == 1 and zb()["state"] == "no_network", "and it stays out")

    b.ask("half on")    # what the radio leaves out is as the settings have it
    role(b, False)
    b.online()
    soon("on a network", lambda: "pan" in zb())
    y, n = zb(), net()
    check(strip(b.devices()) == before and y["repeater"] is False and "names" not in y, "everything is back")
    check((y["pan"], y["channel"]) == (z["pan"], z["channel"]) and n["type"] == 1, "in its own network", y, n)
    check(not {"self", "nodes"} & set(b.api("GET", "map")), "whose map has the bridge's own devices")
    again = b.api("GET", "zigbee/network")
    other = [k for k in ("pan", "ext_pan", "channel", "key", "tc_key", "key_seq") if again.get(k) != keys[k]]
    check(not other, "with its keys, half told as they are", other, again, keys)    # made up ones, all of them
    check(not re.search("E{16}", json.dumps(again)), "and nothing of the other network's", again)
    b.ask("half")
    check(n["counter"] >= keys["counter"] + 100000 and n["bits"] & 0x1000 and n["bad"] == 0, "and a counter ahead of the old one", n)
    b.ask("flip 1a02 2")
    soon("and its devices are heard", lambda: value(b, 0x1A02, "Power", 2) is not None)


def roles(b):
    """From another network straight to the bridge's own, and a factory reset."""
    zb, net, state = RP(b)
    b.api("PATCH", "devices/" + ieee(0x1A01), {"name": "Hall switch"})
    before, z, n = strip(b.devices()), zb(), net()
    b.ask("air 0 5511 15 open")
    role(b, True)
    soon("out again", state("no_network"), 20)
    kept(b, "as a repeater without a network")
    b.ask("air 1 5522 25 closed")
    b.api("POST", "zigbee/repeater", {"do": "search"})
    soon("the only open one needs no question", state("online"), 12)
    check(net()["pan"] == 0x5511, "it is that one")
    time.sleep(1)
    kept(b, "as a repeater")
    role(b, False)
    # It is online for a moment in the other network, until it has left that.
    soon("back in its own", lambda: zb().get("pan") == z["pan"] and zb()["state"] == "online", 40)
    check((zb().get("pan"), net()["key"]) == (z["pan"], n["key"]) and strip(b.devices()) == before, "its own network once more")
    role(b, True)
    soon("out once more", state("no_network"), 20)
    b.api("POST", "zigbee/repeater", {"do": "search"})
    soon("in the other", state("online"), 12)
    b.restarted(lambda: b.api("POST", "factory-reset", {"bridge_id": b.api("GET", "info")["bridge_id"]}))
    b.set_up()
    soon("a new network of its own after a factory reset", lambda: zb().get("pan") not in (None, z["pan"], "0x5511"), 40)
    check(b.devices() == {} and zb()["repeater"] is False and net()["type"] == 1, "without the old devices")


def radio(b):
    old_names(b)
    radio_firmware(b)


def radio_firmware(b):
    head = bytes.fromhex("eb17a60308000000000000030001000000")[:16]
    image = head + bytes(i * 7 & 255 for i in range(40000))
    refused(b, "POST", "zigbee/firmware", b"\xe9" + image[1:], "not_radio_firmware")
    refused(b, "POST", "zigbee/firmware", image[:13] + b"\0" + image[14:], "unsigned")
    # The emulator has no reset pin, so the home is told.
    b.ask("boot refuse")
    refused(b, "POST", "zigbee/firmware", image, "radio_refused")
    time.sleep(1)
    check(b.ask("booted").split()[1] == "0", "a refused image leaves the radio in its bootloader")
    b.ask("boot")
    b.api("POST", "zigbee/firmware", image)
    check(b.ask("booted").split()[0] == "313", "the bootloader got every block", b.ask("booted"))
    check(b.ask("installed").strip() == "1", "the bridge waited until the radio had installed them")
    b.online()
    b.ask("flip 1a02 2")
    soon("the devices are back after the update", lambda: value(b, 0x1A02, "Power", 2) == 1)


def found(b, m, n):
    """Groups the devices know from before: each is asked, one after the other."""
    old = b.api("GET", "groups")
    of = lambda: {g["id"]: g for g in b.api("GET", "groups")["groups"]}
    # The one that is in it is off at the wall when its turn comes.
    soon("one that is off can't tell", lambda: b.devices()[ieee(0x1A02)].get("failed"), 90)
    check(44 not in of(), "nobody is in it yet")
    b.ask("mute 1a01 0")
    b.ask("mute 1a02 0")
    b.ask("flip 1a02 2")
    soon("the group from before is found once it is back", lambda: 44 in of(), 200)
    g = of()
    check(g[44] == {"id": 44, "members": [{"dev": ieee(0x1A02), "ep": 2}]} and g[7]["name"] == "Upstairs" and len(g) == 2, "with who is in it, without a name", g)
    refused(b, "PUT", "groups", old, "changed")
    check(44 in of(), "a list from before doesn't take it away")
    doc = b.api("GET", "groups")
    next(x for x in doc["groups"] if x["id"] == 44)["name"] = "Old one"
    b.api("PUT", "groups", doc)
    check(of()[44]["name"] == "Old one" and len(of()[44]["members"]) == 1, "it can be named", of())
    b.api("POST", "groups/command", {"id": 44, "cmd": "Power", "v": [1]})
    soon("and switched", lambda: powers(b, 0x1A02)[1] == 1)
    b.api("POST", "groups/command", {"id": 44, "cmd": "Power", "v": [0]})
    soon("and off", lambda: powers(b, 0x1A02)[1] == 0)
    # What the bridge asked for itself is no news for the broker.
    said = [(t, p) for _, t, p, _ in m.messages[n:] if "GetGroup" in p or "GroupId" in p]
    check(not said, "nothing of it on MQTT", said[:3])
    doc = b.api("GET", "groups")
    doc["groups"] = [x for x in doc["groups"] if x["id"] != 44]
    b.api("PUT", "groups", doc)
    soon("removed, the device forgets it", lambda: "44" not in b.ask("groups 1a02"))


def out_of_reach(b):
    """A lamp without power when its group changes is told once it is back."""
    groups = lambda: re.findall(r"\d+", b.ask("groups 1a08"))
    def back():
        b.ask("mute 1a08 0")
        b.ask("flip 1a08 1")
    b.ask("mute 1a08 1")
    doc = b.api("GET", "groups")
    doc["groups"].append({"id": 45, "name": "Late", "members": [{"dev": ieee(0x1A08), "ep": 1}]})
    b.api("PUT", "groups", doc)
    soon("it can't be told", lambda: b.devices()[ieee(0x1A08)].get("failed"), 60)
    check("45" not in groups(), "it isn't in the group")
    back()
    soon("and is once it is heard", lambda: "45" in groups(), 30)
    time.sleep(26)      # or it might be told of the first change once more
    b.ask("mute 1a08 1")
    doc = b.api("GET", "groups")
    doc["groups"] = [g for g in doc["groups"] if g["id"] != 45]
    b.api("PUT", "groups", doc)
    soon("nor of its removal", lambda: b.devices()[ieee(0x1A08)].get("failed"), 60)
    back()
    soon("until it is back", lambda: "45" not in groups(), 30)


def restart(b, m, doc):
    before, z = b.devices(), b.api("GET", "zigbee")
    time.sleep(5.5)     # what changed last is stored by now
    n = len(m.messages)
    # One key is in a group that the bridge before made. It has no power for a
    # while, nor has one before it in the list.
    b.ask("group 1a02 2 44")
    b.ask("mute 1a01 1")
    b.ask("mute 1a02 1")
    b.restarted(lambda: b.api("POST", "restart", {}))
    # A group changed before the network is there: its device is told later.
    g = b.api("GET", "groups")
    g["groups"][0]["members"].append({"dev": ieee(0x1A08), "ep": 1})
    b.api("PUT", "groups", g)
    print("  the group was changed while Zigbee was", b.api("GET", "zigbee")["state"])
    b.online()
    soon("a device is told of its group once it can be", lambda: "7" in re.findall(r"\d+", b.ask("groups 1a08")), 20)
    g = b.api("GET", "groups")
    g["groups"][0]["members"].pop()
    b.api("PUT", "groups", g)
    soon("and that it isn't in it any more", lambda: "7" not in re.findall(r"\d+", b.ask("groups 1a08")), 20)
    after, y = b.devices(), b.api("GET", "zigbee")
    strip = lambda d: {k: (v["name"], v["model"], [e.get("name") for e in v["eps"]]) for k, v in d.items()}
    check(strip(before) == strip(after), "devices and names after a restart")
    check((z["pan"], z["channel"]) == (y["pan"], y["channel"]), "the same network", z, y)
    check(rules(b) == doc and len(b.api("GET", "groups")["groups"]) == 1 and
          len(b.api("GET", "drivers")["drivers"]) == 1, "triggers, groups and drivers after a restart")
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", n, 15), "MQTT is back")
    # What a model can be set to is known from before.
    like = "devices/" + ieee(0x1A07) + "/settings"
    b.api("POST", like)
    o = b.api("GET", like)
    check(o["state"] == "ready" and [x["key"] for x in o["items"]] == ["backlight", "led", "start"], "what a model has is kept", o)
    found(b, m, n)

    # A radio that knows nothing: the network comes back from the settings.
    key = b.api("GET", "zigbee/network")
    b.stop_home()
    b.start_home()
    # The bridge can't reset this one, so it starts anew itself.
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    new = {}

    def told():
        try:
            new.update(b.api("GET", "zigbee/network"))
        except ApiError:
            pass
        return new
    soon("the network can be saved again", told)
    same = ("pan", "ext_pan", "channel", "key")
    check(all(key[k] == new[k] for k in same) and new["counter"] >= key["counter"], "the network is restored")
    b.ask("flip 1a02 1")
    soon("and its devices are heard", lambda: value(b, 0x1A02, "Power", 1) == 1)


class Lamp:
    """A Yeelight lamp, as Xiaomi's desk lamp was seen to be: it answers each
    line, takes only on and off while it is off, and says how it is to a search."""

    def __init__(self):
        import threading
        self.on, self.bright, self.ct = True, 60, 4000
        self.told = []      # by connection
        self.deaf = 0       # so many connections get no answer
        self.slow = 0       # seconds before each answer
        self.gone = False
        self.open = self.asked = self.got = 0
        self.server = socket.create_server(("127.0.0.1", 55443))
        self.search = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.search.bind(("127.0.0.1", 1982))
        for f in (self.listen, self.found):
            threading.Thread(target=f, daemon=True).start()

    def listen(self):
        import threading
        while True:
            threading.Thread(target=self.serve, args=(self.server.accept()[0],), daemon=True).start()

    def serve(self, c):
        self.open += 1
        deaf, self.deaf = self.deaf > 0 or self.gone, max(0, self.deaf - 1)
        c.settimeout(8)
        mine, data = [], b""
        try:
            while (x := c.recv(1024)):
                data += x
                *lines, data = data.split(b"\r\n")
                for o in map(json.loads, lines):
                    none = deaf or self.gone
                    self.got += 1
                    time.sleep(self.slow)
                    if not none:
                        mine.append((o["method"], o["params"][:1]))
                        c.sendall(json.dumps({"id": o["id"], **self.does(o["method"], o["params"])}).encode() + b"\r\n")
        except OSError:
            pass
        c.close()
        self.open -= 1
        if mine:
            self.told.append(mine)

    def does(self, what, v):
        if what == "get_prop":
            return {"result": ["on" if self.on else "off"]}
        if what == "set_power":
            self.on = v[0] == "on"
        elif not self.on:
            return {"error": {"code": -1, "message": "general error"}}
        elif what == "set_bright":
            self.bright = v[0]
        else:
            self.ct = v[0]
        return {"result": ["ok"]}

    def found(self):
        while True:
            _, who = self.search.recvfrom(1024)
            self.asked += 1
            if not self.gone:
                self.search.sendto(("HTTP/1.1 200 OK\r\nCache-Control: max-age=3600\r\nDate: \r\nExt: \r\nLocation: yeelight://127.0.0.1:55443\r\nServer: POSIX UPnP/1.0 YGLC/1\r\n"
                                    "id: 0x00001a2b3c4d5e6f\r\nmodel: desklamp\r\nfw_ver: 58\r\nsupport: get_prop set_default set_power toggle set_ct_abx set_bright start_cf stop_cf set_scene\r\n"
                                    f"power: {'on' if self.on else 'off'}\r\nbright: {self.bright}\r\ncolor_mode: 2\r\nct: {self.ct}\r\nrgb: 0\r\nhue: 0\r\nsat: 0\r\nname: \r\n").encode(), who)


def wifi(b):
    """A Yeelight lamp as a device: found, told, asked again, and looked after."""
    lamp, LAMP = Lamp(), "00021A2B3C4D5E6F"
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")
    found = lambda: b.api("GET", "yeelight")
    check(found() == {"found": [], "searching": False}, "nobody searches by itself")
    b.api("POST", "yeelight", {})
    check(found()["searching"], "it searches")
    # QEMU lets the call out into the network the test runs in: a real lamp may
    # be among what it finds, and is left alone.
    soon("and ends", lambda: not found()["searching"], 15)
    check(not lamp.asked and not any(x["id"] == LAMP for x in found()["found"]), "which hasn't heard it", found())
    for bad in ("300.1.1.1", "lamp.local", "10.0.2", "1.2.3.4.5"):
        refused(b, "POST", "yeelight", {"host": bad}, "bad_address")
    refused(b, "PUT", "yeelight", {"id": LAMP}, "no_device")
    refused(b, "PUT", "yeelight", {"id": 7}, "bad_request")
    b.api("POST", "yeelight", {"host": HOST})
    soon("by its address it is there", lambda: found()["found"] == [{"id": LAMP, "model": "desklamp", "host": HOST, "known": False}])
    b.api("PUT", "yeelight", {"id": LAMP})
    d = b.devices()[LAMP]
    check(d["lan"] == HOST and "ble" not in d and "node" not in d and "rssi" not in d and d["ready"] and not d["sleepy"] and d["model"] == "Yeelight desklamp", "a device", d)
    check(d["eps"][0]["in"] == [6, 8, 768] and d["eps"][0]["values"] == {"Power": 1, "Dimmer": 152, "CT": 250}, "with what it can do, and how it is", d["eps"])
    check(found()["found"][0]["known"], "and known from then on")
    b.api("PUT", "yeelight", {"id": LAMP})
    check(sum("lan" in x for x in b.devices().values()) == 1, "taken twice it is one")
    b.api("PATCH", "devices/" + LAMP, {"name": "Desk lamp"})

    tell = lambda cmd, *v: b.api("POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": cmd, "v": list(v)})
    now = lambda: b.devices()[LAMP]["eps"][0]["values"]
    n, k = len(lamp.told), len(m.messages)
    tell("Power", 0)
    soon("off", lambda: now()["Power"] == 0 and not lamp.on)
    got = m.wait("tele/gw/Desk_lamp/SENSOR", lambda p: '"Power":0' in p, k)
    check(got and got[1] == '{"ZbReceived":{"Desk lamp":{"Device":"%s","Name":"Desk lamp","Power":0,"Dimmer":152,"CT":250,"Endpoint":1}}}' % LAMP[4:], "and told", got)
    ended = lambda: soon("and no connection stays", lambda: lamp.open == 0)
    ended()
    check(lamp.told[n:] == [[("set_power", ["off"])]], "for the one command", lamp.told[n:])
    # After a rest the real one hears nothing on the first connection.
    lamp.deaf, n = 1, len(lamp.told)
    tell("Power", 1)
    soon("said again when nothing comes back", lambda: lamp.on and now()["Power"] == 1)
    ended()
    lamp.deaf = 2
    tell("Power", 2)
    soon("the other way", lambda: not lamp.on and now()["Power"] == 0, 8)
    lamp.on = True  # at its knob, a moment before
    tell("Power", 2)
    soon("which goes by the lamp, not by what was known", lambda: not lamp.on and now()["Power"] == 0)
    tell("Power", 2)
    tell("Power", 2)
    time.sleep(1.5)
    check(not lamp.on and now()["Power"] == 0, "twice is none")
    tell("CT", 200)
    time.sleep(1)
    check(lamp.ct == 4000 and now()["CT"] == 200, "warmth waits until it is on", (lamp.ct, now()))
    tell("Dimmer", 127)
    soon("which brightness does", lambda: (lamp.on, lamp.bright, lamp.ct) == (True, 50, 5000) and now() == {"Power": 1, "Dimmer": 127, "CT": 200})
    ended()
    n = len(lamp.told)
    for x in range(20, 240, 20):
        tell("Dimmer", x)
        time.sleep(0.08)
    soon("the last of many counts", lambda: lamp.bright == 87 and now()["Dimmer"] == 221)
    ended()
    check(len(lamp.told) - n == 1 and len(lamp.told[n]) <= 4, "not each is sent, and those on one connection", lamp.told[n:])
    lamp.on = False
    tell("Dimmer", 254)
    soon("one that was switched off at its knob goes on", lambda: lamp.on and lamp.bright == 100 and now()["Power"] == 1)
    # A slider moved on a lamp that is off: the last of it comes while the lamp
    # is told the first.
    tell("Power", 0)
    soon("off again", lambda: not lamp.on and now()["Power"] == 0)
    time.sleep(1)
    lamp.slow, k = 0.4, len(m.messages)
    tell("Dimmer", 50)
    time.sleep(0.5)
    tell("Dimmer", 150)
    soon("the last counts on one that was off as well", lambda: lamp.on and lamp.bright == 59 and now()["Dimmer"] == 150)
    time.sleep(0.5)
    got = [json.loads(p)["ZbReceived"]["Desk lamp"] for _, t, p, _ in m.messages[k:] if t == "tele/gw/Desk_lamp/SENSOR"]
    check([(x["Power"], x["Dimmer"]) for x in got] == [(1, 150)], "and the first isn't told, or the app's slider would jump back", got)
    tell("Power", 0)
    soon("off once more", lambda: not lamp.on and now()["Power"] == 0)
    # The other way, and the other way again while it is asked which that is.
    k = len(m.messages)
    tell("Power", 2)
    time.sleep(0.3)
    tell("Power", 2)
    time.sleep(3)
    check(not lamp.on and now()["Power"] == 0 and not any('"Power":1' in p for _, _, p, _ in m.messages[k:]), "twice is none, and none is told", m.messages[k:])
    lamp.slow = 0
    # Warmth for one that is off goes along when somebody turns its knob, and
    # the knob is still seen after it.
    tell("CT", 250)
    time.sleep(0.5)
    lamp.on, lamp.ct = True, 3000
    soon("warmth from before reaches one switched on by hand", lambda: lamp.ct == 4000 and now() == {"Power": 1, "Dimmer": 150, "CT": 250}, 8)
    lamp.on = False
    soon("and its knob counts after that", lambda: now()["Power"] == 0, 6)
    lamp.on = True
    soon("both ways", lambda: now()["Power"] == 1, 6)
    refused(b, "POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": "HueSat", "v": [1, 2]}, "unknown_command")
    refused(b, "POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": "Power", "v": [7]}, "value")
    lamp.on, lamp.bright, lamp.ct = False, 30, 3000
    soon("what is done at the lamp shows while somebody looks", lambda: now() == {"Power": 0, "Dimmer": 76, "CT": 333}, 6)
    time.sleep(6)
    asked = lamp.asked
    time.sleep(9)
    check(lamp.asked - asked <= 1, "and it is left alone when nobody does", lamp.asked - asked)
    r = b.api("GET", "devices")
    time.sleep(5.5)
    waits, asked = Waiter(b), lamp.asked
    for since in (0, r["rev"] + 1000) * 2:
        waits.ask(since, 25).told()
        time.sleep(2)
    check(lamp.asked - asked <= 1, "or somebody only waits for news", lamp.asked - asked)
    waits.close()

    # Triggers and commands of before, by its address or name.
    b.api("PUT", "rules", {"rules": [
        {"id": "a", "when": [{"t": "event", "name": "desk"}], "do": [{"a": "yeelight", "host": HOST, "v": "$", "bright": 40}]},
        {"id": "b", "when": [{"t": "value", "dev": LAMP, "ep": 1, "attr": "Power", "op": "=", "v": 1}], "do": [{"a": "mqtt", "topic": "say", "payload": "lit"}]},
        {"id": "c", "when": [{"t": "value", "dev": LAMP, "ep": 1, "attr": "Dimmer", "op": "=", "v": 51}], "do": [{"a": "mqtt", "topic": "say", "payload": "low"}]}]})
    k = len(m.messages)
    m.publish("cmnd/gw/Event", "desk=1")
    soon("a trigger's Yeelight is that device", lambda: lamp.on and lamp.bright == 40 and now()["Power"] == 1)
    check(m.wait("say", lambda p: p == "lit", k), "and one that waits for it is told")
    # It does the first of two and then has no power: the first counts.
    time.sleep(1)
    lamp.slow, k, g = 0.6, len(m.messages), lamp.got
    tell("Dimmer", 51)
    soon("it is told the first", lambda: lamp.got > g, 2)
    lamp.gone = True
    tell("Dimmer", 150)
    soon("it gave up on the second", lambda: b.devices()[LAMP]["failed"], 25)
    check(now()["Dimmer"] == 51 and m.wait("say", lambda p: p == "low", k), "and what it did is known, to a trigger as well", now())
    check([p for _, t, p, _ in m.messages[k:] if t == "say"] == ["low"], "once")
    lamp.gone, lamp.slow = False, 0
    tell("Dimmer", 102)
    soon("and it is back", lambda: lamp.bright == 40 and now()["Dimmer"] == 102 and not b.devices()[LAMP]["failed"], 12)
    m.publish("cmnd/gw/YeeLight", '{"device":"Desk lamp","power":0}')
    soon("the script's command knows its name", lambda: not lamp.on and now()["Power"] == 0)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Desk lamp","Send":{"Power":1}}')
    soon("and so does ZbSend", lambda: lamp.on and now()["Power"] == 1)
    m.publish("cmnd/gw/ZbSend", '{"Device":"0x%s","Send":{"Power":0}}' % LAMP)
    soon("which finds it by its address as well", lambda: not lamp.on and now()["Power"] == 0)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Desk lamp","Send":{"Power":1}}')
    soon("on again", lambda: lamp.on and now()["Power"] == 1)
    # Homebridge asks when it starts: the lamp itself answers, not what was known.
    told = lambda k: [p for _, t, p, _ in m.messages[k:] if t == "tele/gw/Desk_lamp/SENSOR"]
    read = lambda: m.publish("cmnd/gw/ZbSend", '{ "device":"Desk lamp", "cluster":6, "read":0}')
    for what in ("as it is", "once more"):
        time.sleep(1)
        k = len(m.messages)
        read()
        soon("asked, it says how it is, " + what, lambda: told(k) == ['{"ZbReceived":{"Desk lamp":{"Device":"%s","Name":"Desk lamp","Power":1,"Dimmer":102,"CT":333,"Endpoint":1}}}' % LAMP[4:]], 3)
    lamp.bright, k = 60, len(m.messages)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Desk lamp","Read":{"Dimmer":true}}')
    soon("which may be news", lambda: len(told(k)) == 1 and '"Dimmer":152' in told(k)[0], 3)
    b.api("POST", f"devices/{LAMP}/command", {"read": ["Power"]})
    soon("the page can ask as well", lambda: len(told(k)) == 2, 3)

    lamp.gone = True
    start = time.monotonic()
    tell("Power", 0)
    soon("one without power is given up", lambda: b.devices()[LAMP]["failed"], 25)
    check(10 < time.monotonic() - start < 22 and now()["Power"] == 1, "after a while, and stays as it was", time.monotonic() - start)
    k = len(m.messages)
    read()
    time.sleep(4)
    check(told(k) == [], "asked how it is, it says nothing", told(k))
    lamp.gone = False
    soon("and found again by itself", lambda: not b.devices()[LAMP]["failed"], 40)
    soon("which it says then", lambda: len(told(k)) == 1 and '"Power":1' in told(k)[0], 3)
    time.sleep(1)
    check(lamp.on, "what was given up isn't done later")

    k = len(m.messages)
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": False}))
    soon("it is there after a restart, without Zigbee", lambda: b.devices().get(LAMP, {}).get("name") == "Desk lamp" and now()["Power"] == 1, 10)
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", k), "MQTT is back")
    k = len(m.messages)
    read()
    soon("which it doesn't need to say how it is", lambda: len(told(k)) == 1 and '"Power":1' in told(k)[0], 5)
    tell("Power", 0)
    soon("and answers", lambda: not lamp.on and now()["Power"] == 0, 8)
    b.api("DELETE", "devices/" + LAMP)
    check(LAMP not in b.devices(), "removed")


def scripts(b):
    """What the old bridge's Berry scripts did, by settings."""
    door, climate = ieee(0x2B05), ieee(0x2B03)
    b.name_all()
    check({"topics", "messages", "restarts"} <= set(b.api("GET", "info")["features"]), "this board can")
    first = b.api("GET", "restarts")
    check(len(first) == 1 and first[0]["boot"] >= 1 and first[0]["why"] and first[0]["version"], "the first start is noted", first)
    soon("with its time, once the clock is right", lambda: b.api("GET", "restarts")[0].get("at"), 20)
    time.sleep(1)       # until that is written, and the list only in the file
    again = b.api("GET", "restarts")
    check(len(again) == 1 and again[0].pop("at") > 1.7e9 and again == [{k: v for k, v in first[0].items() if k != "at"}], "and read from the file as it was", again)

    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT")
    kept = lambda: {t[8:]: p.decode() for t, p in m.retained.items() if t.startswith("tele/gw/") and t.count("/") == 3}
    own = lambda dev, mqtt: b.api("PATCH", "devices/" + dev, {"mqtt": mqtt})

    # As it always was: a door's status word and its state on one topic, the
    # state last.
    n = len(m.messages)
    b.ask("set 2b05 zone 1")
    check(m.wait("tele/gw/Front_door/SENSOR", lambda p: '"Contact":1' in p, n), "the whole message")
    time.sleep(0.5)
    check([p for _, t, p, r in m.messages[n:] if t == "tele/gw/Front_door/Contact"] == ["1", "1"] and kept()["Front_door/Contact"] == "1" and "Front_door/SENSOR" not in kept(),
          "without a wish nothing is different", m.messages[n:])

    # Under a name of its own, kept or not, and the old one is taken away.
    own(door, {"retain": True, "alone": {"ZoneStatusChange": False, "Contact": {"name": "State"}}})
    soon("the new name has the last value at once, the old one is gone", lambda: kept().get("Front_door/State") == "1" and "Front_door/Contact" not in kept())
    n = len(m.messages)
    b.ask("set 2b05 zone 0")
    check(m.wait("tele/gw/Front_door/State", lambda p: p == "0", n), "renamed")
    soon("and the whole message is kept, too", lambda: '"Contact":0' in kept().get("Front_door/SENSOR", ""))
    check(not [1 for _, t, p, r in m.messages[n:] if t == "tele/gw/Front_door/Contact"], "nothing under the old name")
    own(climate, {"alone": {"Humidity": {"retain": False}, "Temperature": {"name": "T"}, "LinkQuality": {}}})
    n = len(m.messages)
    b.ask("set 2b03 temperature 2310")
    b.ask("set 2b03 humidity 4870")
    # The empty message that took the kept one away may still be on its way.
    got = m.wait("tele/gw/Landing_climate/Humidity", lambda p: p, n)
    check(got and got[1] == "48.7" and not got[2], "sent without being kept", got)
    got = m.wait("tele/gw/Landing_climate/T", since=n)
    check(got and got[1] == "23.1" and got[2], "and kept under another name", got)
    for bad, code in (({"alone": {"Power": {"name": "a/b"}}}, "topic"), ({"alone": {"Power": {"name": "SENSOR"}}}, "topic"), ({"alone": []}, "bad_request"),
                      ({"alone": {f"A{i}": {} for i in range(25)}}, "too_many")):
        refused(b, "PATCH", "devices/" + door, {"mqtt": bad}, code)
    check(b.devices()[door]["mqtt"]["alone"]["Contact"] == {"name": "State"}, "a refused one changes nothing")

    # Rules on every message, on all of one message, and in turn.
    value = lambda attr, op, v, **more: {"t": "value", "dev": climate, "ep": 1, "attr": attr, "op": op, "v": v, **more}
    say = lambda what: [{"a": "mqtt", "topic": "say", "payload": what}]
    event = lambda name: [{"t": "event", "name": name}]
    b.api("PUT", "rules", {"yeelights": [{"name": "Desk", "host": HOST}], "rules": [
        {"id": "a", "when": [value("Temperature", ">", 26, each=True)], "do": say("each")},
        {"id": "b", "when": [value("Temperature", ">", 26)], "do": say("once")},
        {"id": "c", "all": True, "when": [value("Temperature", ">", 26), value("Humidity", "<", 50)], "do": say("both")},
        {"id": "d", "when": event("turn"), "do": [{"a": "mqtt", "topic": "say", "payload": "{alt}"}]},
        {"id": "e", "when": event("desk"), "do": [{"a": "yeelight", "host": HOST, "v": "$", "bright": 40}]},
        {"id": "f", "when": event("num"), "do": [{"a": "event", "name": "turned", "v": 7}]},
        {"id": "g", "when": event("turned"), "do": say("got {value}")}]})
    said = lambda n: [p for _, t, p, _ in m.messages[n:] if t == "say"]
    n = len(m.messages)
    b.ask("set 2b03 temperature 2700")
    soon("the first time both", lambda: sorted(said(n)) == ["each", "once"])
    time.sleep(0.6)
    b.ask("set 2b03 temperature 2710")
    soon("the second one is told, too", lambda: len(said(n)) > 2, 8)
    check(sorted(said(n)) == ["each", "each", "once"], "then only the one for every report", m.messages[n:])
    time.sleep(0.6)
    check("both" not in said(n), "one value isn't both", said(n))
    n = len(m.messages)
    b.ask("set 2b03 temperature 2720")
    b.ask("set 2b03 humidity 4100")
    soon("both in one message", lambda: "both" in said(n))
    n = len(m.messages)
    for _ in range(3):
        m.publish("cmnd/gw/Event", "turn")
    soon("in turn", lambda: said(n) == ["1", "0", "1"])
    m.publish("cmnd/gw/Event", "num")
    soon("a number as the page sends it", lambda: said(n)[3:] == ["got 7"])

    lamp = Lamp()
    m.publish("cmnd/gw/Event", "desk=1")
    soon("a lamp on, with its brightness", lambda: lamp.told == [[("set_power", ["on"]), ("set_bright", [40])]], 6)
    lamp.deaf = 1
    n = len(m.messages)
    m.publish("cmnd/gw/YeeLight", '{"device":"Desk","power":1}')
    got = m.wait("stat/gw/RESULT", since=n)
    check(got and json.loads(got[1]) == {"YeeLight": {"name": "Desk", "ip": HOST, "method": "setPower", "power": 1}}, "the script's command", got)
    soon("which is full brightness, said again when it goes unheard", lambda: lamp.told[1:] == [[("set_power", ["on"]), ("set_bright", [100])]], 6)
    m.publish("cmnd/gw/YeeLight", '{"device":"Desk","power":0}')
    soon("and off", lambda: lamp.told[2:] == [[("set_power", ["off"])]], 6)

    # Two that undo each other stop by themselves, and say so.
    stored, plug = rules(b), ieee(0x1A03)
    flip = lambda i, at, to: {"id": i, "when": [{"t": "value", "dev": plug, "ep": 1, "attr": "Power", "op": "=", "v": at}],
                              "do": [{"a": "set", "dev": plug, "ep": 1, "cmd": "Power", "v": [to]}]}
    b.api("PUT", "rules", {"rules": [flip("on", 0, 1), flip("off", 1, 0)]})
    n = len(m.messages)
    b.api("POST", f"devices/{plug}/command", {"ep": 1, "cmd": "Power", "v": [2]})
    soon("they give up", lambda: any(x.get("loop") for x in b.api("GET", "rules/status").values()), 30)
    time.sleep(1)
    went = lambda: sum(t == "tele/gw/Desk_plug/SENSOR" for _, t, _, _ in m.messages[n:])
    at = went()
    time.sleep(4)
    check(5 < at < 40 and went() == at, "and the plug is left alone", (at, went()))
    b.api("PUT", "rules", stored)

    # Without PSRAM there is an end to it; with it 64 of them are nothing. What goes in can be changed again.
    before, many = rules(b), lambda n: {"rules": [{"id": f"m{i}", "name": f"Rule {i}", "when": event(f"m{i}"), "do": say("x" * 180)} for i in range(n)]}
    if b.api("GET", "bridge")["psram"]:
        b.api("PUT", "rules", many(64))
        check(len(b.api("GET", "rules")["rules"]) == 64, "with PSRAM there is room")
    else:
        refused(b, "PUT", "rules", many(64), "memory")
        check(rules(b) == before, "too many change nothing")
        took = 0
        for n in range(12, 64, 4):
            try:
                b.api("PUT", "rules", many(n))
            except ApiError as e:
                check(e.body["error"] == "memory", "it says why", e.body)
                break
            took = n
        check(took >= 12, "some fit", took)
        for name in ("One", "Two"):
            # At the very limit what else is going on counts: MQTT, an answer that
            # is still on its way. A moment later there is room.
            for again in range(4):
                try:
                    b.api("PUT", "rules", {"rules": [{**r, "name": name} for r in many(took)["rules"]]})
                    break
                except ApiError as e:
                    check(e.body["error"] == "memory" and again < 3, "changing as many as fit", e.body)
                    print(f"  no room to change {took} triggers, try {again + 1}")
                    time.sleep(1)
        b.api("PUT", "timezone", {"place": {"lat": 10, "lon": 20}})
        check(b.api("GET", "rules")["rules"][-1]["name"] == "Two", "as many as fit can be changed")
    b.api("PUT", "rules", before)

    # All of it after a restart, which is noted.
    time.sleep(5.5)
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    check(b.devices()[door]["mqtt"] == {"retain": True, "alone": {"ZoneStatusChange": False, "Contact": {"name": "State"}}}, "the names are still there")
    last = b.api("GET", "restarts")
    check(len(last) == 2 and last[0]["boot"] == first[0]["boot"] and last[1]["boot"] == first[0]["boot"] + 1 and last[1]["why"] != first[0]["why"], "the restart is noted", last)
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", n, 15), "MQTT is back")
    own(door, None)
    soon("back to how it always was", lambda: kept().get("Front_door/Contact") == "0" and "Front_door/State" not in kept() and "Front_door/SENSOR" not in kept())
    check("mqtt" not in b.devices()[door], "with nothing left of it")
    given_up(b, own, kept)


def given_up(b, own, kept):
    """What the server keeps goes with a device's name, and with the device."""
    climate, other, switch = ieee(0x2B03), ieee(0x2B04), ieee(0x1A01)
    call = lambda dev, **what: b.api("PATCH", "devices/" + dev, what)
    of = lambda name: {t.split("/")[1]: v for t, v in kept().items() if t.split("/")[0] == name}
    own(climate, None)
    b.ask("set 2b03 temperature 2150")
    b.ask("set 2b03 humidity 4400")
    b.ask("set 2b04 temperature 1980")
    soon("kept as ever", lambda: of("Landing_climate").get("Temperature") == "21.5" and of("Landing_climate").get("Humidity") == "44" and "Temperature" in of("Bedroom_climate"))
    was = of("Landing_climate")
    call(climate, name="Upstairs")
    soon("renamed: all of it is under the new name at once, and nothing under the old one", lambda: of("Upstairs").keys() == was.keys() and not of("Landing_climate"))
    m.publish("cmnd/gw/ZbName", "Upstairs,Landing climate")
    soon("by command as well", lambda: of("Landing_climate").keys() == was.keys() and not of("Upstairs"))
    n = len(m.messages)
    call(climate, name="Landing+climate")
    time.sleep(0.6)
    check(of("Landing_climate").keys() == was.keys() and not [t for _, t, p, r in m.messages[n:] if r and not p], "names that make the same topic change nothing", m.messages[n:])

    # Two of one name, which only the command allows.
    m.publish("cmnd/gw/ZbName", "Bedroom climate,Landing climate")
    soon("the second one has the topic now", lambda: of("Landing_climate").get("Temperature", "").startswith("19") and not of("Bedroom_climate"))
    call(other, name="Bedroom climate")
    soon("it goes back", lambda: "Temperature" in of("Bedroom_climate"))
    check(of("Landing_climate").keys() == was.keys(), "and what the other one uses isn't emptied", kept())

    # Without a name it is its address, as when it was new.
    call(climate, name="")
    soon("under its address", lambda: "Humidity" in of("2B03") and not of("Landing_climate"))
    call(climate, name="Landing climate")
    soon("named: nothing stays there", lambda: "Humidity" in of("Landing_climate") and not of("2B03"))

    # Whole messages go by the names of the keys.
    own(switch, {"retain": True})
    b.ask("flip 1a01 1")
    b.ask("flip 1a01 2")
    soon("a switch's messages, kept for each key", lambda: "SENSOR" in of("Hall_light") and "SENSOR" in of("Porch_light"))
    call(switch, eps={"2": "Garden light"})
    soon("one key renamed", lambda: not of("Porch_light"))
    check("SENSOR" in of("Hall_light"), "the other one stays", kept())
    own(switch, None)
    soon("not kept any more", lambda: not of("Hall_light"))

    # While the server is away it waits; what is newest counts.
    b.api("PUT", "mqtt", {"enabled": False})
    call(climate, name="Attic")
    call(climate, name="Cellar")
    call(other, name="Attic")
    before = kept()
    check(of("Landing_climate") and not of("Attic") and not of("Cellar"), "nothing is told without it", before)
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    soon("told once it is there", lambda: of("Cellar").get("Temperature", "").startswith("21") and of("Attic").get("Temperature", "").startswith("19") and not of("Landing_climate") and not of("Bedroom_climate"), 15)

    # And with the device.
    b.api("DELETE", "devices/" + climate)
    soon("removed: nothing of it stays", lambda: not of("Cellar"))
    check("Temperature" in of("Attic"), "the others are left alone", kept())


class Web:
    """Takes the calls of triggers."""

    def __init__(self):
        import http.server
        import threading
        paths = self.paths = []

        class H(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                paths.append(self.path)
                if self.path.endswith("endless"): # as a camera's picture
                    try:
                        self.wfile.write(b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n")
                        while True:
                            self.wfile.write(b"4\r\nmore\r\n")
                            time.sleep(0.3)
                    except OSError:
                        paths.append("closed")
                    return
                self.send_response(200)
                self.send_header("Content-Length", "0")
                self.end_headers()

            def log_message(self, *a):
                pass
        s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.port = s.server_port
        threading.Thread(target=s.serve_forever, daemon=True).start()


def tuya(b):
    """Devices with Tuya's own data points, TS0601: known by their maker."""
    m = Broker()
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", timeout=8), "MQTT")
    check("tuya_devices" in b.api("GET", "info")["features"], "the page is told")
    b.api("POST", "zigbee/permit", {"seconds": 200})
    dimmer, shade, valve, remote, other = 0x1B01, 0x1B02, 0x1B03, 0x1B04, 0x1B05
    b.ask("tuya 1b01 _TZE200_fjjbhx9d 1:1:0,2:2:500,7:1:1,8:2:1000")
    b.ask("tuya 1b02 _TZE200_wmcdj3aq 1:4:1,2:2:0,3:2:30")
    b.ask("tuya 1b03 _TZE200_ckud7u2l 2:2:200,3:2:185,7:1:0")
    b.ask("tuya 1b04 _TZE200_dhke3p9w 1:4:0,3:4:0")
    b.ask("tuya 1b05 _TZE200_madeup00 1:1:0,2:2:0")
    five = [ieee(n) for n in (dimmer, shade, valve, remote, other)]
    Bench.until(lambda: all(b.devices().get(i, {}).get("ready") for i in five), 40, "all five to be paired", 0.5)
    d = b.devices()
    eps = d[five[0]]["eps"]
    check([e["id"] for e in eps] == [1, 2] and all(6 in e["in"] and 8 in e["in"] and 4 not in e["in"] for e in eps), "two keys that dim", eps)
    soon("and how they are", lambda: [value(b, dimmer, "Dimmer", e) for e in (1, 2)] == [127, 254] and value(b, dimmer, "Power", 2) == 1)
    check(len(d[five[3]]["eps"]) == 8 and len(d[five[4]]["eps"]) == 1, "a remote with eight keys, and one nobody knows")

    b.api("PATCH", "devices/" + five[0], {"name": "Dining lamps"})
    b.api("PATCH", "devices/" + five[0], {"eps": {"2": "Table"}})

    def send(node, ep, cmd, *v):
        b.api("POST", f"devices/{ieee(node)}/command", {"ep": ep, "cmd": cmd, "v": list(v)})

    send(dimmer, 2, "Power", 0)
    soon("the second is off", lambda: b.ask("points 1b01") == "1=0 2=500 7=0 8=1000" and value(b, dimmer, "Power", 2) == 0)
    n = len(m.messages)
    send(dimmer, 1, "Dimmer", 254)
    soon("the first is on and bright", lambda: b.ask("points 1b01") == "1=1 2=1000 7=0 8=1000" and value(b, dimmer, "Dimmer") == 254)
    check(m.wait("tele/gw/Dining_lamps/SENSOR", lambda p: '"Dimmer":254' in p and '"Endpoint":1' in p, n), "said as Tasmota says it", m.messages[n:])
    n = len(m.messages)
    b.ask("point 1b01 7 1")
    check(m.wait("tele/gw/Table/SENSOR", lambda p: '"Power":1' in p and '"Endpoint":2' in p, n), "by hand, under the key's name", m.messages[n:])

    send(shade, 1, "ShutterLift", 80)
    soon("the shade is told where to go", lambda: b.ask("points 1b02") == "1=1 2=80 3=30")
    soon("which counts as where it is", lambda: value(b, shade, "CurrentPositionLiftPercentage") == 80)
    b.ask("point 1b02 3 80")
    send(shade, 1, "ShutterOpen")
    soon("and opened", lambda: b.ask("points 1b02").startswith("1=2"))
    soon("a radiator", lambda: value(b, valve, "OccupiedHeatingSetpoint") == 20 and value(b, valve, "LocalTemperature") == 18.5)
    b.ask("point 1b05 2 7")
    soon("numbers stay where nothing is known", lambda: value(b, other, "EF00/0202") == 7)

    # A key of the remote switches a switch, and two switches of both kinds are linked.
    doc = b.api("GET", "rules")
    doc["rules"] = [{"id": "r1", "name": "Key 3", "on": True, "when": [{"t": "press", "dev": five[3], "ep": 3, "press": "double"}],
                     "if": [], "do": [{"a": "set", "dev": ieee(0x1A06), "ep": 1, "cmd": "Power", "v": [2]}]}]
    doc["links"] = [{"id": "l1", "name": "Dining", "on": True, "members": [{"dev": five[0], "ep": 2}, {"dev": ieee(0x1A01), "ep": 1}]}]
    b.api("PUT", "rules", doc)
    was = powers(b, 0x1A06)[0]
    b.ask("point 1b04 3 1")
    soon("a double press", lambda: powers(b, 0x1A06)[0] == 1 - was)
    b.ask("point 1b01 7 0")
    time.sleep(1)
    b.ask("point 1b01 7 1")
    soon("one switch follows the other", lambda: powers(b, 0x1A01)[0] == 1)
    time.sleep(1)
    b.ask("flip 1a01 1")
    soon("and the other way", lambda: "7=0" in b.ask("points 1b01"))

    # A remote with one endpoint for eight keys: each has a name, a trigger and messages of its own.
    pad = 0x1B06
    b.api("POST", "zigbee/permit", {"seconds": 100})
    b.ask("pad 1b06")
    Bench.until(lambda: b.devices().get(ieee(pad), {}).get("ready"), 40, "the remote to be paired", 0.5)
    eps = b.devices()[ieee(pad)]["eps"]
    check([e["id"] for e in eps] == list(range(1, 9)) and all(6 in e["out"] for e in eps) and all(not e["in"] for e in eps[1:]), "eight keys", eps)
    b.api("PATCH", "devices/" + ieee(pad), {"name": "Desk remote", "eps": {"5": "Reading"}})
    doc = b.api("GET", "rules")
    doc["rules"].append({"id": "r2", "name": "Key 5", "on": True, "when": [{"t": "press", "dev": ieee(pad), "ep": 5, "press": "single"}],
                         "if": [], "do": [{"a": "set", "dev": ieee(0x1A06), "ep": 1, "cmd": "Power", "v": [2]}]})
    b.api("PUT", "rules", doc)
    was, n, rev = powers(b, 0x1A06)[0], len(m.messages), b.api("GET", "devices")["rev"]
    for key in (1, 2, 3, 4, 6, 7, 8):
        b.ask(f"scene 1b06 {key}")
        check(m.wait("tele/gw/Desk_remote/SENSOR", lambda p: f'"0006!FD":"00000{key}","LidlPower":0' in p and f'"Endpoint":{key},' in p, n), "told as the key it is", key, m.messages[n:])
    check(powers(b, 0x1A06)[0] == was, "the other seven leave the lamp alone")
    b.ask("scene 1b06 5")
    check(m.wait("tele/gw/Reading/SENSOR", lambda p: '"0006!FD":"000005","LidlPower":0' in p and '"Endpoint":5,' in p, n), "the fifth under its own name", m.messages[n:])
    soon("and it alone switches it", lambda: powers(b, 0x1A06)[0] == 1 - was)

    # Keys of two remotes may have one name, and are still two. Nothing else may.
    called = lambda node, ep: next(e.get("name") for e in b.devices()[ieee(node)]["eps"] if e["id"] == ep)
    b.api("PATCH", "devices/" + ieee(0x1A04), {"name": "Ceiling lamp"})
    b.api("PATCH", "devices/" + ieee(0x2B01), {"eps": {"2": "reading"}})
    check(called(0x2B01, 2) == "reading" and called(pad, 5) == "Reading", "one name for keys of two remotes")
    b.api("PATCH", "devices/" + ieee(pad), {"eps": {"5": "Reading"}}) # which stays as it is
    for dev, body in ((pad, {"eps": {"6": "Reading"}}), (0x2B01, {"eps": {"3": "READING"}}), (pad, {"name": "Reading"}), (0x1A01, {"eps": {"1": "Reading"}}), (0x1A04, {"name": "Reading"}),
                      (pad, {"eps": {"1": "ceiling LAMP"}}), (pad, {"eps": {"1": "0x1A04"}}), (pad, {"eps": {"1": "desk REMOTE"}})):
        refused(b, "PATCH", "devices/" + ieee(dev), body, "name_taken")
    check(not called(pad, 6) and not called(pad, 1) and not called(0x1A01, 1), "what was refused has changed nothing")
    # It says which of them, and who has each.
    def wrong(dev, body):
        try:
            b.api("PATCH", "devices/" + ieee(dev), body)
            return None
        except ApiError as e:
            return e.status, e.body["error"], [(x["ep"], x.get("dev", "")[-4:], x.get("at")) for x in e.body["names"]]
    check(wrong(pad, {"name": "Desk remote", "eps": {"1": "", "2": "ceiling lamp", "3": "Lunch", "5": "Reading", "6": "reading", "7": "lunch", "8": "Desk remote"}}) ==
          (400, "name_taken", [(2, "1A04", 0), (6, "1B06", 5), (7, "1B06", 3), (8, "1B06", 0)]), "each that is in use, with who has it", wrong(pad, {"eps": {"6": "reading"}}))
    check(wrong(0x1A01, {"eps": {"1": "x" * 65, "2": "Reading"}}) == (400, "name", [(1, "", None)]), "one that is too long comes first")
    refused(b, "PATCH", "devices/" + ieee(0x1A01), {"eps": {"9": "Nowhere"}}, "no_endpoint")
    refused(b, "PATCH", "devices/" + ieee(pad), {"eps": {"8": ieee(pad)}}, "name_taken")
    b.api("PATCH", "devices/" + ieee(pad), {"eps": {"5": "Lunch", "6": "Reading"}})
    b.api("PATCH", "devices/" + ieee(pad), {"eps": {"5": "Reading", "6": "Lunch"}})
    check((called(pad, 5), called(pad, 6)) == ("Reading", "Lunch"), "two keys can change theirs")
    b.api("PATCH", "devices/" + ieee(pad), {"eps": {"6": ""}})
    was, n = powers(b, 0x1A06)[0], len(m.messages)
    b.ask("press 2b01 2 single")
    check(m.wait("tele/gw/reading/SENSOR", lambda p: '"Device":"0x2B01"' in p and '"Endpoint":2,' in p, n), "the other one is told by that name", m.messages[n:])
    time.sleep(1)
    check(powers(b, 0x1A06)[0] == was, "and does not set off what goes by the first")
    b.ask("scene 1b06 5")
    check(m.wait("tele/gw/Reading/SENSOR", lambda p: '"Device":"0x1B06"' in p and '"Endpoint":5,' in p, n), "the first as before", m.messages[n:])
    soon("with what goes by it", lambda: powers(b, 0x1A06)[0] == 1 - was)
    check(sorted({(p["ep"], p["press"]) for p in b.api("GET", f"devices?since={rev}")["presses"] if p["dev"] == ieee(pad)}) == [(k, "single") for k in range(1, 9)], "the page hears each")

    # Kept as they are, names and all.
    b.restarted(lambda: b.api("POST", "restart"))
    b.online()
    d = b.devices()
    check(len(d) == 22 and d[five[0]]["eps"][1]["name"] == "Table" and 8 in d[five[0]]["eps"][1]["in"], "all of it after a restart", d.get(five[0]))
    eps = d[ieee(pad)]["eps"]
    check(len(eps) == 8 and eps[4]["name"] == "Reading" and all(6 in e["out"] for e in eps), "the remote with one endpoint too", eps)
    was = powers(b, 0x1A06)[0]
    b.ask("scene 1b06 5")
    soon("whose key still does its work", lambda: powers(b, 0x1A06)[0] == 1 - was, 8)
    send(dimmer, 2, "Dimmer", 127)
    soon("and it works", lambda: "8=500" in b.ask("points 1b01"), 8)


def circuits(b):
    """Two lamps on a key of the wall switch in the hall: their power really
    goes with it, and what the broker hears of it."""
    A, B, HALL = ieee(0x1A04), ieee(0x1A08), ieee(0x1A01)
    names(b)
    m = Broker()
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "the broker is there")
    power = lambda node: b.devices()[ieee(node)].get("power")
    state = lambda node: tuple(int(x) for x in b.ask(f"state {node:x}").split()[0].split(":")[1:])
    said = lambda n, topic: [json.loads(p)["ZbReceived"] for _, t, p, _ in m.messages[n:] if t == f"tele/gw/{topic}/SENSOR"]
    send = lambda dev, ep, cmd, v: b.api("POST", f"devices/{dev}/command", {"ep": ep, "cmd": cmd, "v": [v]})

    # Both are on, and somebody says where they hang.
    if not powers(b, 0x1A01)[1]:
        b.ask("flip 1a01 2")
    soon("the key is on", lambda: value(b, 0x1A01, "Power", 2) == 1)
    for lamp, ms in ((0x1A04, 900), (0x1A08, 1800)):
        send(ieee(lamp), 1, "Power", 1)
        b.ask(f"fed {lamp:x} 1a01 2 {ms}")
        b.api("PATCH", "devices/" + ieee(lamp), {"fed": {"dev": HALL, "ep": 2}})
        soon("a lamp is on", lambda: value(b, lamp, "Power") == 1)
    b.api("PATCH", "devices/" + HALL, {"others": [2]})
    d = b.devices()
    check(d[A]["fed"] == {"dev": HALL, "ep": 2} and d[HALL]["others"] == [2] and not d[A].get("power"), "it is kept", d[A], d[HALL])
    for one, fed in ((A, {"dev": A, "ep": 1}), (A, {"dev": HALL, "ep": 9}), (A, {"dev": "0000000000000001", "ep": 1}), (HALL, {"dev": ieee(0x1A02), "ep": 1}), (ieee(0x1A02), {"dev": A, "ep": 1}),
                     (A, {"dev": HALL}), (A, 7), (ieee(0x2B03), {"dev": HALL, "ep": 1})):
        refused(b, "PATCH", "devices/" + one, {"fed": fed}, "fed")
    check("circuits" in b.api("GET", "info")["features"], "the page is told that it can")

    # Somebody switches the wall off: they are without power, not broken.
    n = len(m.messages)
    b.ask("flip 1a01 2")
    soon("both without power", lambda: (power(0x1A04), power(0x1A08)) == ("off", "off"))
    check(m.wait("tele/gw/Bedroom_lamp/SENSOR", lambda p: '"Power":0' in p, n), "which the broker hears")
    check(m.wait("tele/gw/Reading_lamp/SENSOR", lambda p: '"Power":0' in p, n), "of each")
    order = [t.split("/")[2] for _, t, p, _ in m.messages[n:] if t.endswith("/SENSOR") and '"Power":0' in p]
    check(order[0] == "Porch_light" and sorted(order[1:]) == ["Bedroom_lamp", "Reading_lamp"], "after the key, once each", order)
    check(not any(b.devices()[x]["failed"] for x in (A, B)), "neither is at fault")

    # The Home app starts, and asks everything how it is, all at once. For those
    # without power the bridge answers.
    n = len(m.messages)
    start = time.monotonic()
    for i in range(40):
        name = ("Bedroom lamp", "Reading lamp", "Porch light", "0x1A02")[i % 4]
        m.publish("cmnd/gw/ZbSend", json.dumps({"device": name, "cluster": 6, "read": 0}))
    done = lambda: sum(t == "stat/gw/RESULT" and p == '{"ZbSend":"Done"}' for _, t, p, _ in m.messages[n:])
    soon("each is taken", lambda: done() == 40, 8)
    print(f"  40 questions taken in {time.monotonic() - start:.1f} s")
    for lamp in ("Bedroom_lamp", "Reading_lamp"):
        soon("and answered", lambda: sum('"Power":0' in p for _, t, p, _ in m.messages[n:] if t == f"tele/gw/{lamp}/SENSOR") == 10)
    check(m.wait("tele/gw/Porch_light/SENSOR", lambda p: '"Power":0' in p, n), "by the key itself, too")
    time.sleep(6)
    check(not any(b.devices()[x]["failed"] for x in (A, B)) and power(0x1A04) == "off", "nothing went into the dark")
    d = b.api("GET", "mqtt")
    check(d["unsent"] == 0 and 0 < d["queued_max"] <= 16384 and d["free_min"] > 24576, "none was lost", d)

    # Brightness and white wait. They light nothing.
    send(A, 1, "Dimmer", 77)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Bedroom lamp","Send":{"CT":251}}')
    soon("both are held", lambda: b.devices()[A].get("held") == {"Dimmer": 77, "CT": 251})
    time.sleep(1)
    check(powers(b, 0x1A01)[1] == 0 and power(0x1A04) == "off", "and nothing is lit")

    # One of them is switched on over MQTT, as the Home app does.
    n = len(m.messages)
    start = time.monotonic()
    m.publish("cmnd/gw/ZbSend", '{"Device":"Bedroom lamp","Send":{"Power":1}}')
    soon("its key goes on", lambda: powers(b, 0x1A01)[1] == 1, 2)
    soon("and the lamp, as it was to be", lambda: state(0x1A04) == (1, 77, 251), 6)
    check(m.wait("tele/gw/Bedroom_lamp/SENSOR", lambda p: '"Power":1' in p, n), "which it says itself")
    print(f"  on {time.monotonic() - start:.1f} s after the command, with a lamp that takes 0.9 s to start")
    soon("all have power", lambda: (power(0x1A04), power(0x1A08)) == (None, None))
    check(not b.devices()[A].get("held"), "nothing is held any more")

    # One off by itself, its key stays on. Then the key's name for all of them.
    send(A, 1, "Power", 0)
    soon("one off", lambda: state(0x1A04)[0] == 0 and value(b, 0x1A04, "Power") == 0)
    time.sleep(1)
    check(powers(b, 0x1A01)[1] == 1 and state(0x1A08)[0] == 1, "by itself")
    n = len(m.messages)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Porch light","Send":{"Dimmer":140}}')
    soon("every lamp of the key", lambda: state(0x1A04)[:2] == (1, 140) and state(0x1A08)[:2] == (1, 140))
    check(m.wait("tele/gw/Porch_light/SENSOR", lambda p: '"Dimmer":140' in p, n), "and the key's name says so")
    time.sleep(1)
    # The other one, alone on for a second, may have told its own just before.
    dims = [list(x.values())[0]["Dimmer"] for x in said(n, "Porch_light") if "Dimmer" in list(x.values())[0]]
    check(dims.count(140) == 1 and dims[-1] == 140, "once", said(n, "Porch_light"))

    # Off while it starts: it is off when it has started.
    b.ask("flip 1a01 2")
    soon("dark again", lambda: power(0x1A08) == "off")
    b.ask("flip 1a01 2")
    soon("starting", lambda: power(0x1A08) == "waking", 1.5)
    send(B, 1, "Power", 0)
    soon("off as soon as it could be told", lambda: power(0x1A08) is None and state(0x1A08)[0] == 0, 6)
    soon("the other is on", lambda: state(0x1A04)[0] == 1)

    # The link of two switches takes the lamp's key with it: one press is enough.
    b.api("PUT", "rules", {"links": [{"id": "l1", "name": "Porch", "on": True, "members": [{"dev": ieee(0x1A06), "ep": 1}, {"dev": A, "ep": 1}]}], "rules": []})
    if not powers(b, 0x1A06)[0]:
        b.ask("flip 1a06 1")
    soon("linked", lambda: powers(b, 0x1A06)[0] == 1 and state(0x1A04)[0] == 1)
    time.sleep(2.5)
    b.ask("flip 1a01 2")
    soon("the other switch goes off with the lamp", lambda: powers(b, 0x1A06)[0] == 0)
    time.sleep(5)
    check(powers(b, 0x1A01)[1] == 0 and powers(b, 0x1A06)[0] == 0, "and no light goes on by itself", powers(b, 0x1A01), powers(b, 0x1A06))
    b.ask("flip 1a06 1")
    soon("one press there lights it", lambda: powers(b, 0x1A01)[1] == 1 and state(0x1A04)[0] == 1, 8)
    b.api("PUT", "rules", {"links": [], "rules": []})

    # A restart while the key is off: the bridge asks it, and tells nobody "on".
    b.ask("flip 1a01 2")
    soon("off", lambda: power(0x1A04) == "off")
    time.sleep(5.5)
    n = len(m.messages)
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    d = b.devices()
    check(d[A]["fed"] == {"dev": HALL, "ep": 2} and d[B]["fed"] == d[A]["fed"] and d[HALL]["others"] == [2], "kept through a restart", d[A])
    soon("and known to be off again", lambda: (power(0x1A04), power(0x1A08)) == ("off", "off"), 25)
    check(not any(b.devices()[x]["failed"] for x in (A, B)), "without a fault")
    send(B, 1, "Power", 1)
    soon("it still works", lambda: state(0x1A08)[0] == 1 and power(0x1A08) is None, 8)
    check(not [x for x in said(n, "Bedroom_lamp") if list(x.values())[0].get("Power") == 1 and power(0x1A04) == "off"], "no lamp was said to be on that wasn't")

    # A device that is removed takes its circuit's power with it, not the lamp.
    b.api("PATCH", "devices/" + B, {"fed": None})
    check("fed" not in b.devices()[B], "taken off the key")
    print("  the task's longest turn:", b.api("GET", "bridge")["longest_ms"], "ms")


class HomeAssistant:
    """What Home Assistant would have made of the broker's messages."""

    def __init__(self, broker):
        self.m, self.home, self.at, self.wrong = broker, ha_entities.Home(), 0, []
        self.longest = 0

    def look(self):
        with self.m.lock:
            new, self.at = self.m.messages[self.at:], len(self.m.messages)
        for _, topic, payload, retained in new:
            self.longest = max(self.longest, len(payload.encode()))
            try:
                self.home.message(topic, payload, retained)
            except (ha_entities.Wrong, ValueError, KeyError, TypeError) as e:
                self.wrong.append((type(e).__name__, str(e), topic, payload[:300]))
        return self.home

    def of(self, node, key):
        return self.look().of(node if isinstance(node, str) else ieee(node), key)

    def state(self, node, key):
        e = self.of(node, key)
        return e and self.home.available(e) and e.state

    def do(self, node, key, payload, channel="cmd_t"):
        e = self.of(node, key)
        self.m.publish(e.c[channel], payload if isinstance(payload, str) else json.dumps(payload))

    def quiet(self, seconds=1.2):
        """Until nothing about it has come for a while."""
        n, since = self.at, time.monotonic()
        while time.monotonic() - since < seconds:
            time.sleep(0.1)
            self.look()
            if any(t.startswith("homeassistant/") for _, t, _, _ in self.m.messages[n:self.at]):
                since = time.monotonic()
            n = self.at


def free(b):
    """Of the internal memory, now and at the lowest."""
    d = b.api("GET", "bridge")
    return d.get("internal_free", d["heap_free"]), d.get("internal_min", d["heap_min"])


def ha(b):
    """Home Assistant finds the devices, sees how they are and switches them."""
    names(b)
    told = "CONFIG_NB_HA_DISCOVERY_ON=y" in (BUILD / "sdkconfig").read_text()
    check("ha" in b.api("GET", "info")["features"] and b.api("GET", "mqtt")["ha_discovery"] is told, "it can, and does from the start or not, as it was built")
    refused(b, "PUT", "mqtt", {"ha_discovery": "yes"}, "bad_request")
    m = Broker()
    h = HomeAssistant(m)
    begin = time.monotonic()
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")
    if not told:
        time.sleep(4)
        check(not [t for _, t, _, _ in m.messages if t.startswith("homeassistant/")], "nothing of it goes out until somebody switches it on")
        print("  free without it:", free(b), flush=True)
        begin = time.monotonic()
        b.api("PUT", "mqtt", {"ha_discovery": True})
    soon("the devices come", lambda: len(h.look().devices) >= 16, 20)
    h.quiet()
    took = time.monotonic() - begin - 1.2
    d = b.devices()
    of = lambda x: [e for e in h.home.entities.values() if e.device.endswith("_" + x)]
    print("  free with it:", free(b), flush=True)
    print(f"  {len(h.home.devices)} devices and {len(h.home.entities)} entities in {took:.1f} s, the longest message {h.longest} bytes", flush=True)
    check(len(h.home.devices) == 16, "the bridge and every device but the repeater", list(h.home.devices))
    check(not of(ieee(0x1A05)), "which has nothing to say")
    check(all(h.home.available(e) for e in h.home.entities.values()), "all can be reached")
    check(h.longest > 1536, "a message larger than MQTT's buffer comes whole", h.longest)
    first = [t for _, t, p, _ in m.messages if t.startswith("homeassistant/") and t.endswith("/config")][0]
    check(first.count("_") == 1, "the bridge comes before its devices", first)

    # Each by its name, and as it is.
    def same():
        for x in b.devices().values():
            for e in x["eps"]:
                it = h.of(x["ieee"], str(e["id"]))
                if it and it.platform in ("switch", "light") and it.state != (e["values"]["Power"] == 1 if "Power" in e["values"] else None):
                    return False
        return True
    soon("each is as the page has it", same)
    check(h.of(0x1A0A, "3").name == "Fan" and h.of(0x1A04, "1").name is None, "keys have their names", h.of(0x1A0A, "3").name)
    b.ask("set 2b03 temperature 2150")
    soon("a thermometer", lambda: h.state(0x2B03, "1_Temperature") == 21.5)
    soon("a key pressed by hand", lambda: (b.ask("flip 1a02 2"), time.sleep(0.4), h.state(0x1A02, "2") == bool(powers(b, 0x1A02)[1]))[2])

    # Home Assistant's own hands.
    for v in ("ON", "OFF", "ON"):
        h.do(0x1A02, "3", v)
        soon(f"a key is switched {v}", lambda: powers(b, 0x1A02)[2] == (v == "ON") and h.state(0x1A02, "3") is (v == "ON"))
    lamp = lambda: [int(x) for x in b.ask("state 1a04").split()[0].split(":")[1:]]
    h.do(0x1A04, "1", {"state": "ON", "brightness": 100, "color_temp": 300})
    soon("a lamp is dimmed and white", lambda: lamp()[:2] == [1, 100] and h.state(0x1A04, "1") is True and
         (h.of(0x1A04, "1").attributes.get("brightness"), h.of(0x1A04, "1").attributes.get("mireds")) == (100, 300))
    h.do(0x1A04, "1", {"state": "OFF"})
    soon("and off", lambda: lamp()[0] == 0 and h.state(0x1A04, "1") is False)
    n = len(m.messages)
    m.publish("cmnd/gw/" + ieee(0x1A04) + "_1", "nonsense")
    r = m.wait("stat/gw/RESULT", since=n)
    check(r and json.loads(r[1]) == {ieee(0x1A04) + "_1": "value"}, "nonsense is refused", r)
    m.publish("cmnd/gw/ZbSend", '{"Device":"Porch light","Send":{"Power":2}}')
    soon("Tasmota's commands work beside it", lambda: any(p == '{"ZbSend":"Done"}' for _, _, p, _ in m.messages[n:]))

    # Presses are events, and aren't kept.
    b.ask("press 2b01 3 double")
    soon("a remote", lambda: h.of(0x2B01, "3").fired and h.of(0x2B01, "3").fired[-1]["event_type"] == "double")
    check(not [t for t in m.retained if t.endswith("/event")], "which nobody hears of later")

    # One without power is away, and comes back.
    b.ask("mute 1a06 1")
    h.do(0x1A06, "1", "ON")
    soon("one that doesn't answer can't be reached", lambda: not h.look().available(h.of(0x1A06, "1")), 30)
    b.ask("mute 1a06 0")
    b.ask("flip 1a06 1")
    soon("until it does", lambda: h.look().available(h.of(0x1A06, "1")), 10)

    # A name goes along; what Home Assistant knows it by stays.
    was = set(h.home.entities)
    b.api("PATCH", "devices/" + ieee(0x1A06), {"name": "Büro \"eins\" 書房"})
    soon("a new name", lambda: h.look().devices[of(ieee(0x1A06))[0].device]["dev"]["name"] == "Büro \"eins\" 書房")
    check(set(h.home.entities) == was, "is the same device")

    # The server goes away while a device is removed.
    gone = ieee(0x1A07)
    m.away(True)
    time.sleep(0.5)
    b.api("DELETE", "devices/" + gone)
    soon("a device is removed", lambda: gone not in b.devices(), 15)
    check([t for t in m.retained if gone in t], "of which the broker doesn't hear yet")
    n = len(m.messages)
    m.away(False)
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", n, 25), "the broker is back")
    h2 = HomeAssistant(m)
    h2.at = n
    h2.quiet(2)
    check(not [t for t in m.retained if gone in t], "and what it kept of the device goes", [t for t in m.retained if gone in t])
    check(len(h2.home.devices) == 15 and not h2.wrong, "everything is told once more", len(h2.home.devices), h2.wrong)

    # Off and on.
    n = len(m.messages)
    b.api("PUT", "mqtt", {"ha_discovery": False})
    soon("switched off, all of it goes", lambda: not [t for t in m.retained if t.startswith("homeassistant/")], 15)
    check(m.retained.get("tele/gw/LWT") == b"Online", "but nothing else")
    b.ask("set 2b03 temperature 2250")
    got = m.wait("tele/gw/+/SENSOR", lambda p: "22.5" in p, n)
    check(got and not [t for t in m.retained if t.startswith("homeassistant/")], "Tasmota's messages go on, and only those", got)
    b.api("PUT", "mqtt", {"ha_discovery": True})
    soon("and on again", lambda: len([t for t in m.retained if t.endswith("/config")]) == 15, 15)

    # After a restart the broker had everything all the time.
    h3 = HomeAssistant(m)
    h3.at = 0
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    h3.quiet(2)
    check(len(h3.home.devices) == 15 and all(h3.home.available(e) for e in h3.home.entities.values()), "a restart", len(h3.home.devices))
    b.ask("set 2b03 temperature 2350")
    soon("and it goes on", lambda: h3.state(0x2B03, "1_Temperature") == 23.5)

    # The power goes. The file has the 22.5 of the restart, the broker 23.5.
    b.stop_qemu()
    n = len(m.messages)
    b.start()
    b.online()
    check(m.wait("tele/gw/LWT", lambda p: p == "Online", n, 25), "without a word it starts anew")
    h4 = HomeAssistant(m)
    h4.at = n
    soon("everything is told again", lambda: len(h4.look().devices) == 15, 20)
    h4.quiet()
    check(b.devices()[ieee(0x2B03)]["eps"][0]["values"]["Temperature"] == 22.5, "with older values", b.devices()[ieee(0x2B03)]["eps"][0]["values"])
    check(h3.state(0x2B03, "1_Temperature") == 23.5, "which don't take the place of newer ones", h3.state(0x2B03, "1_Temperature"))
    check(h3.state(0x1A02, "3") is bool(powers(b, 0x1A02)[2]) and h4.state(0x1A02, "3") is None, "nor does a switch's", h3.state(0x1A02, "3"), h4.state(0x1A02, "3"))
    b.ask("flip 1a02 3")
    soon("until somebody presses it", lambda: h4.state(0x1A02, "3") is bool(powers(b, 0x1A02)[2]))
    b.ask("set 2b03 temperature 2450")
    soon("and what is said from then on counts", lambda: h3.state(0x2B03, "1_Temperature") == 24.5)
    if "circuits" in b.api("GET", "info")["features"]:
        h = h3
        if not powers(b, 0x1A01)[1]:
            b.ask("flip 1a01 2")
        b.ask("fed 1a04 1a01 2 900")
        b.api("PATCH", "devices/" + ieee(0x1A04), {"fed": {"dev": ieee(0x1A01), "ep": 2}})
        h.do(0x1A04, "1", {"state": "ON"})
        soon("a lamp behind a wall switch is on", lambda: h.state(0x1A04, "1") is True)
        b.ask("flip 1a01 2")
        soon("cut off it is off, not away", lambda: h.state(0x1A04, "1") is False and h.home.available(h.of(0x1A04, "1")))
        h.do(0x1A04, "1", {"state": "ON", "brightness": 60})
        soon("and is given its power, then its brightness", lambda: powers(b, 0x1A01)[1] == 1 and h.state(0x1A04, "1") is True and lamp()[:2] == [1, 60], 12)
    if "bluetooth" in b.api("GET", "info")["features"]:
        mac = "A4C138005A01"
        b.advertise(mac, "D2FC40000102C40903BF13", -50)
        soon("Bluetooth is heard", lambda: b.api("GET", "bluetooth")["heard"])
        b.api("POST", "bluetooth/keep", {"id": "0000" + mac})
        soon("a Bluetooth sensor", lambda: h3.state("0000" + mac, "1_Temperature") == 25 and h3.state("0000" + mac, "1_Humidity") == 50.55)
        b.api("DELETE", "devices/0000" + mac)
        soon("which goes as well", lambda: not [t for t in m.retained if mac in t])
    check(not h.wrong and not h3.wrong, "Home Assistant takes every message", h.wrong[:3], h3.wrong[:3])
    i = b.api("GET", "bridge")
    print("  memory", {k: i[k] for k in i if k.startswith("heap") or k.startswith("internal")}, "unsent", b.api("GET", "mqtt")["unsent"], flush=True)

    # All settings are erased, and nothing of it stays behind.
    check([t for t in m.retained if t.startswith("homeassistant/")], "the broker has it")
    b.restarted(lambda: b.api("POST", "factory-reset", {"bridge_id": b.api("GET", "info")["bridge_id"]}))
    left = [t for t in m.retained if t.startswith("homeassistant/")]
    check(not left, "a bridge that is erased takes it all back", len(left), left[:3])


class Waiter:
    """Somebody who shows the devices elsewhere: one connection, which asks for news and waits for it."""
    def __init__(self, b):
        self.b = b
        self.c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=40)
        self.c.connect()
        self.sock = self.c.sock

    def ask(self, since, wait):
        self.at = time.monotonic()
        self.c.request("GET", f"/api/devices?since={since}&wait={wait}", headers={"Host": GUEST, **({"Cookie": self.b.cookie} if self.b.cookie else {})})
        return self

    def told(self):
        """The answer; `took` seconds, `status`, and `update`, the header."""
        r = self.c.getresponse()
        got = json.loads(r.read())
        self.took, self.status, self.update = time.monotonic() - self.at, r.status, r.getheader("X-Nami-Update")
        return got

    def meanwhile(self, do, after=0.4):
        """What the answer is, and how long it took from what was done on."""
        time.sleep(after)
        at = time.monotonic()
        do()
        got = self.told()
        self.since = time.monotonic() - at
        return got

    def close(self):
        self.c.close()


def kept(b, what):
    """Whatever the radio does, nobody is left waiting: their places would be gone for good."""
    rev = b.api("GET", "devices")["rev"]
    two = [Waiter(b).ask(rev, 2) for _ in range(2)]
    got = [("waited" not in x.told(), round(x.took, 1)) for x in two]
    check(all(ok and 1.9 < t < 3.5 for ok, t in got), "two who wait are answered in time " + what, got)
    for x in two:
        x.close()


def news(b):
    """Requests for the devices that wait until there is something to tell."""
    check("devices_wait" in b.api("GET", "info")["features"], "whoever asks is told that it can")
    ble = "bluetooth" in b.api("GET", "info")["features"]
    b.name_all()
    b.ask("quiet 1")
    rev = lambda: b.api("GET", "devices")["rev"]
    w = Waiter(b)

    def calm():
        """The state once nothing more comes: a remote that woke up may tell its battery late, too."""
        for _ in range(20):
            r = w.ask(rev(), 1).told()
            if w.took >= 1:
                break
        return r["rev"]

    def told(r, *who):
        """Of what was told, those a step is about: who was only heard comes along, and wakes nobody."""
        return [d for d in r["devices"] if d["ieee"] in who]
    # Everything, or something from before: at once.
    for since in (0, 1, rev() + 1000):
        r = w.ask(since, 20).told()
        check(w.took < 1 and r["all"] and len(r["devices"]) == 16 and "waited" not in r, f"all of them, for somebody who has {since}", w.took, len(r["devices"]))
    # Nothing happens.
    plain = set(b.api("GET", f"devices?since={rev()}"))
    r = w.ask(rev(), 3).told()
    check(2.9 < w.took < 4 and not r["all"] and set(r) == plain, "without news, when the time is up", w.took, r)
    check(w.update == "", "with the headers of any other answer", w.update)
    # A key, and what somebody does to a lamp.
    r = w.ask(calm(), 20).meanwhile(lambda: b.ask("press 2b01 1 double"))
    check(r["presses"] == [{"dev": ieee(0x2B01), "ep": 1, "press": "double"}] and w.since < 0.8, "a press", w.since, r["presses"])
    r = w.ask(calm(), 20).meanwhile(lambda: b.ask("flip 1a03"))
    check([d for d in told(r, ieee(0x1A03)) if "Power" in d["eps"][0]["values"]] and w.since < 0.8, "a plug switched by hand", w.since, r["devices"])
    # Several at once come together.
    r = w.ask(calm(), 20).meanwhile(lambda: [b.ask("flip " + n) for n in ("1a06", "1a01 1", "1a01 2")])
    check(len(told(r, ieee(0x1A06), ieee(0x1A01))) == 2, "what comes together is told together", [d["name"] for d in r["devices"]])
    r = w.ask(calm(), 20).meanwhile(lambda: b.api("POST", "devices/" + ieee(0x1A04) + "/command", {"ep": 1, "cmd": "Power", "v": [2]}))
    check(told(r, ieee(0x1A04)) and w.since < 2, "a lamp says that it did what it was told", w.since, r["devices"])
    time.sleep(1.5)
    r = w.ask(calm(), 20).meanwhile(lambda: b.api("PATCH", "devices/" + ieee(0x1A04), {"name": "Bed lamp"}))
    check([d["name"] for d in told(r, ieee(0x1A04))] == ["Bed lamp"] and w.since < 0.8, "a new name", w.since)
    # The network opens and closes; the seconds that are left are no news.
    r = w.ask(rev(), 20).meanwhile(lambda: b.api("POST", "zigbee/permit", {"seconds": 60}))
    check(r["permit"] > 55 and w.since < 0.8, "it looks for devices", w.since, r["permit"])
    time.sleep(1)
    r = w.ask(rev(), 3).told()
    check(w.took > 2.9 and 40 < r["permit"] < 57, "and goes on", w.took, r["permit"])
    r = w.ask(rev(), 20).meanwhile(lambda: b.api("POST", "zigbee/permit", {"seconds": 0}))
    check(r["permit"] == 0 and w.since < 2, "and stops", w.since, r["permit"])
    # One that doesn't answer any more, and does again.
    time.sleep(1)
    tell = lambda: b.api("POST", "devices/" + ieee(0x1A03) + "/command", {"ep": 1, "cmd": "Power", "v": [2]})
    b.ask("mute 1a03 1")
    r = w.ask(calm(), 25).meanwhile(tell)
    check([d["failed"] for d in r["devices"] if d["ieee"] == ieee(0x1A03)] == [True], "a plug without power", w.since, r["devices"])
    b.ask("mute 1a03 0")
    r = w.ask(calm(), 25).meanwhile(tell)
    check([d["failed"] for d in r["devices"] if d["ieee"] == ieee(0x1A03)] == [False], "which is back", w.since, r["devices"])
    check(w.c.sock is w.sock, "all of it on one connection")
    if ble:
        soon("the clock is set", lambda: "Clock set by SNTP" in b.console(), 30)
        b.advertise("A4C138005A01", "D2FC4400011A00")
        soon("a door is heard", lambda: b.api("GET", "bluetooth")["heard"])
        b.api("POST", "bluetooth/keep", {"id": "0000A4C138005A01"})
        time.sleep(1)
        r = w.ask(calm(), 20).meanwhile(lambda: b.advertise("A4C138005A01", "D2FC4400F11A01", times=2))
        check(w.since < 0.8 and [d["eps"][0]["values"]["Contact"] for d in told(r, "0000A4C138005A01")] == [1], "it opens", w.since, r["devices"])
        r = w.ask(calm(), 20).meanwhile(lambda: b.api("DELETE", "devices/0000A4C138005A01"))
        check(r["all"] and w.since < 0.5 and len(r["devices"]) == 16, "one is gone: all the others", w.since, len(r["devices"]))
    # The radio goes away.
    r = w.ask(calm(), 25).meanwhile(b.stop_home)
    check(r["state"] != "online" and w.took < 24, "the radio is gone", w.since, r["state"])
    time.sleep(1)
    kept(b, "without a radio")
    w.close()


def waits(b):
    """Those who wait for news cost the others nothing, and leave nothing behind."""
    ble = "bluetooth" in b.api("GET", "info")["features"]
    b.name_all()
    b.ask("quiet 1")
    rev = lambda: b.api("GET", "devices")["rev"]
    w = Waiter(b)
    plain = set(b.api("GET", f"devices?since={rev()}"))
    # Two wait, and everybody else is served as before. A third is told that there is no room.
    memory = lambda: b.api("GET", "bridge")["heap_free"]
    free = min(memory() for _ in range(5))
    two = [Waiter(b).ask(rev(), 20) for _ in range(2)]
    time.sleep(0.3)
    held = free - max(memory() for _ in range(5))
    print(f"  two that wait take {held} bytes")
    check(held < 12000, "they take little memory", held)
    at = time.monotonic()
    for _ in range(20):
        b.api("GET", "info")
    check(time.monotonic() - at < 4, "the page is served meanwhile", time.monotonic() - at)
    r = w.ask(rev(), 20).told()
    check(w.took < 1 and r["waited"] is False and not r["all"] and set(r) - {"waited"} == plain, "a third gets its answer at once", w.took, r)
    # Far more connections than there is room for, each of which stays open: one that wasn't used for long goes, never the
    # new one nor those who wait, also while the server has other things to do between its own steps. The last twelve only:
    # a hundred closed in the same moment are more than the emulated network card takes, again at each new try.
    many, lost = [], 0
    for i in range(120):
        c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=10)
        many.append(c)
        if len(many) > 12:
            many.pop(0).close()
        if i % 8 == 4:
            b.ask("flip 1a06")
        try:
            c.request("GET", "/api/reach", headers={"Host": GUEST})
            lost += c.getresponse().status != 200
        except OSError:
            lost += 1
        if i % 8 == 4:
            got = [x.told() for x in two]
            check(all([d["ieee"] for d in r["devices"]] == [ieee(0x1A06)] for r in got) and all(x.c.sock is x.sock for x in two), "those who wait keep their connection", got)
            for x, r in zip(two, got):
                x.ask(r["rev"], 20)
    check(not lost, "every new connection gets its answer", lost)
    for c in many + two:
        c.close()
    # Whoever went away without a word makes room for the next.
    for _ in range(3):
        two = [Waiter(b).ask(rev(), 25) for _ in range(2)]
        time.sleep(0.2)
        for x in two:
            x.close()
        time.sleep(1.5)
    w = Waiter(b)
    r = w.ask(rev(), 2).told()
    check("waited" not in r and 1.9 < w.took < 3.5, "places are free again", w.took, r)
    # Not for somebody who couldn't ask any more.
    now = rev()
    w.ask(now, 25)
    time.sleep(0.2)
    b.api("POST", "admin/password", {"password": "made-up p&w"})
    b.ask("flip 1a06")
    r = w.told()
    check(w.status == 401 and r == {"error": "login_required"}, "a password was set meanwhile", w.status, r)
    r = w.ask(now, 25).told()
    check(r["devices"] and w.c.sock is w.sock, "with it, news again", r)
    b.api("DELETE", "admin/password", {"password": "made-up p&w"})
    b.cookie = None
    # Over and over, for hours: nothing is left behind.
    time.sleep(1)
    r = w.ask(rev(), 1).told()
    free = min(memory() for _ in range(5))
    for i in range(60):
        b.ask("press 2b01 1 single" if i % 2 else "flip 1a06")
        r = w.ask(r["rev"], 20).told()
        check(w.took < 1 and "waited" not in r and r["devices"] + r["presses"], "one of sixty", w.took, r)
    time.sleep(1.5)
    left = free - max(memory() for _ in range(5))
    check(left < 1500, "no memory is lost", left)

    # Never longer than 25 seconds. That a device was heard, and said nothing new, wakes nobody.
    heard, was = [], rev()
    if ble:
        b.advertise("A4C138005A01", "D2FC40000102C40903BF13")
        soon("a sensor is heard", lambda: b.api("GET", "bluetooth")["heard"])
        b.api("POST", "bluetooth/keep", {"id": "0000A4C138005A01"})
        time.sleep(9)       # half a minute after it was told, it is again
        was = rev()
    w.ask(was, 999)
    while time.monotonic() < w.at + 24:
        if ble:
            b.advertise("A4C138005A01", "D2FC4000%02X02C40903BF13" % (2 + len(heard)))
        heard.append(b.api("GET", f"devices?since={was}"))
        time.sleep(2)
    r = w.told()
    check(24.5 < w.took < 27 and "waited" not in r, "not longer than 25 seconds", w.took)
    if ble:
        check(any(d["ieee"] == "0000A4C138005A01" for x in heard for d in x["devices"]), "though a sensor was heard", [len(x["devices"]) for x in heard])
        check(any(d["ieee"] == "0000A4C138005A01" for d in r["devices"]), "which is told then", r["devices"])
    w.close()
    # The bridge starts anew while two wait. What they knew counts for nothing after that.
    was = rev()
    two = [Waiter(b).ask(was, 25) for _ in range(2)]
    time.sleep(0.3)
    b.restarted(lambda: b.api("POST", "restart", {}))
    for x in two:
        x.close()
    w = Waiter(b)
    r = w.ask(was, 25).told()
    check(w.took < 3 and r["all"] and "waited" not in r and len(r["devices"]) == 16 + ble, "all of them after a restart", w.took, r["all"], len(r["devices"]))
    w.close()
    b.restarted(lambda: b.api("PUT", "zigbee", {"on": False}))
    kept(b, "with Zigbee off")


def usage(b):
    """Usage statistics: nothing before somebody chose to share, then what the
    page shows, through the relay as it is, and nothing after."""
    relay = subprocess.Popen(["node", str(Path(__file__).resolve().parents[1] / "relay/serve.mjs")], stdout=subprocess.PIPE, text=True)
    try:
        at = int(relay.stdout.readline())

        def ask(path):
            c = http.client.HTTPConnection("127.0.0.1", at, timeout=5)
            c.request("GET", path)
            return json.loads(c.getresponse().read())

        def got():
            return ask("/got")
        choice = b.until(lambda: "share" in b.api("GET", "info").get("usage", {}) and b.api("GET", "info")["usage"], 30, "whose version it runs")
        check(choice == {"share": None, "seen": False}, "nobody has answered yet", choice)
        b.api("PUT", "firmware/source", {"url": f"http://{HOST}:{at}/release.json"})
        # The report, as the page shows it before the question.
        b.name_all()
        u = b.api("GET", "usage")
        r = u["report"]
        check(u["host"] == HOST and u["last_sent"] is None and r["id"] is None, "what it would send, and to whom", u)
        devices = b.devices()
        check(r["devices"] == len(devices) == sum(m["devices"] for m in r["models"]), "every device is counted", r["devices"], len(devices))
        for m in r["models"]:
            same = [d for d in devices.values() if (d.get("manuf") or "unknown", d.get("model") or "unknown") == (m["maker"], m["model"])]
            check(m["via"] == "zigbee" and len(same) >= m["devices"], "by maker and model", m)
        text = json.dumps(u, ensure_ascii=False)
        private = [d["ieee"] for d in devices.values()] + [d["name"] for d in devices.values() if d.get("name")] + [e["name"] for d in devices.values() for e in d["eps"] if e.get("name")]
        said = [x for x in private if x in text]
        check(private and not said, "no address and no name is in it", said)
        check(r["board"] == "other" or r["board"] in ("zbgw03", "zbbpro", "mr5u"), "a board's name of somebody's own stays with them", r["board"])
        for bad in ({}, {"share": 1}, {"share": None}, {"seen": False}, {"share": "yes"}, {"seen": 1}):
            refused(b, "PUT", "usage", bad, "bad_request")
        b.api("PUT", "usage", {"seen": True})
        time.sleep(6)
        check(got() == [], "nothing is sent before the answer", got())
        check(b.api("GET", "info")["usage"] == {"share": None, "seen": True}, "seen is no answer", b.api("GET", "info")["usage"])

        # The relay knows the three boards only; a build of somebody's own is 'other'.
        on = b.api("PUT", "usage", {"share": True})
        number = on["report"]["id"]
        check(on["share"] is True and re.fullmatch(r"[1-9]\d{0,9}\.[1-9]\d{0,9}", number), "a number of its own", on)
        first = b.until(lambda: got() and got()[0], 20, "the first report")
        sent = json.loads(first["body"])
        check(first["status"] == 204, "the relay takes it", first["status"], first["said"], first["body"])
        check((first["method"], first["path"], sent["report"], sent["id"]) == ("POST", "/usage/v1", "first", number), "it is the first one", first)
        steady = ("schema", "id", "firmware", "official", "board", "channel", "layout", "psram", "network", "zigbee", "radio", "bluetooth", "mqtt", "triggers", "links",
                  "zigbee_groups", "circuits", "devices", "models")
        check({k: sent[k] for k in steady} == {k: on["report"][k] for k in steady} and set(sent) == set(on["report"]), "what was shown is what is sent", sent)
        extra = set(first["headers"]) - {"host", "user-agent", "content-type", "content-length", "accept"}
        check(not extra and first["headers"]["user-agent"] == "NamiBridge32", "and nothing beside it", first["headers"])
        names = [e["name"] for x in first["sent"] for e in x["events"]]
        check(names.count("bridge_report") == names.count("bridge_health") == 1 and names.count("device_group") == len(sent["models"]), "what Analytics gets", names)
        b.until(lambda: "Usage statistics sent" in b.console(), 5, "the line in the log")
        left = int(re.search(r"Usage statistics sent .*; (\d+) bytes of stack left", b.console())[1])
        check(left > 1500, "the task's stack", left)
        time.sleep(6)
        check(len(got()) == 1, "one a day", len(got()))
        check(b.api("GET", "usage")["last_sent"] or "clock" not in b.console(), "when it was sent", b.api("GET", "usage")["last_sent"])

        # A restart: the same number, no other report that day, and one start to tell of.
        b.restarted(lambda: b.api("POST", "restart", {}))
        b.until(lambda: "share" in b.api("GET", "info")["usage"], 30, "whose version it runs")
        b.online()
        u = b.api("GET", "usage")
        check(u["share"] is True and u["report"]["id"] == number and u["report"]["restarts"]["planned"] == 1 and sum(u["report"]["restarts"].values()) == 1, "a restart is counted", u)
        time.sleep(8)
        check(len(got()) == 1, "and tells nothing by itself", len(got()))

        # Off: at once, and nothing is left of it.
        off = b.api("PUT", "usage", {"share": False})
        check(off["share"] is False and off["report"]["id"] is None and off["last_sent"] is None and sum(off["report"]["restarts"].values()) == 0, "off", off)
        time.sleep(5)
        check(len(got()) == 1, "nothing is sent any more", len(got()))
        # A relay that is ill: three tries in a day. One that refuses the report: one.
        ask("/answer?code=503")
        again = b.api("PUT", "usage", {"share": True})
        check(again["report"]["id"] not in (None, number), "another yes has another number", again["report"]["id"])
        b.until(lambda: len(got()) == 4, 30, "three tries")
        time.sleep(6)
        check(len(got()) == 4, "and no more that day", len(got()))
        b.api("PUT", "usage", {"share": False})
        ask("/answer?code=400")
        b.api("PUT", "usage", {"share": True})
        b.until(lambda: len(got()) == 5, 20, "one that is refused")
        time.sleep(6)
        check(len(got()) == 5, "isn't sent again", len(got()))
        ask("/answer?code=0")
        # Another address than the one agreed to: sharing is off there, and on again back here.
        b.api("PUT", "usage", {"share": False})
        b.api("PUT", "usage", {"share": True})
        b.until(lambda: len(got()) == 6, 20, "a last one")
        check(json.loads(got()[5]["body"])["report"] == "first" and got()[5]["status"] == 204, "a new beginning", got()[5]["body"])
    finally:
        relay.terminate()
        relay.wait()


def the_page(b):
    """The page is sent once: a browser that has it is told so."""
    def get(**more):
        c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=10)
        c.request("GET", "/", headers={"Host": GUEST, **more})
        a = c.getresponse()
        r = a.status, a.getheader("ETag"), a.getheader("Cache-Control"), len(a.read())
        c.close()
        return r
    r = get()
    check(r[0] == 200 and r[1] and len(r[1]) > 8 and r[2] == "no-cache" and r[3] > 50000, "the page, with a mark", r)
    check(get(**{"If-None-Match": r[1]}) == (304, r[1], "no-cache", 0), "not again to who has it")
    check(get(**{"If-None-Match": '"another"'})[::3] == (200, r[3]), "but to who has an older one")


def talk(b):
    the_page(b)
    for part in (names, asked, commands):
        part(b)
    mqtt(b, m)
    if "mqtt_log" in b.api("GET", "info")["features"]:
        noted(b, m)
    else:       # as on a ZB-GW03
        check("mqtt" not in b.api("GET", "logs"), "the page isn't told of a log of the messages")
    at_once(b, m)
    in_two_parts(b, m)
    new_settings(b, m)
    all_at_once(b, m)
    all_asked(b, m)
    slider(b, m)
    busy(b, m)
    doc = triggers(b, m)
    groups(b)
    the_map(b)
    settings(b, m)
    device_firmware(b)
    drivers(b)
    capitals(b)
    out_of_reach(b)
    restart(b, m, doc)


# Each on a bridge of its own, side by side; but not "scripts" beside "wifi",
# since Yeelight lamps have ports of their own.
def carried(b):
    """What the ZigRouter has sent since the last time: node, cluster, the kind of frame, command, the rest."""
    hellos, pings, links, *did = b.ask("carried").split()
    did = [x.split(":") for x in did]
    return (int(hellos), int(pings), int(links)), [(int(n, 16), int(c, 16), int(f[1], 16) & 3, f[2:4], f[4:]) for n, c, f in did]


def relay(b):
    """A lamp that Zigbee doesn't reach any more, and a ZigRouter beside it, which the bridge has a link to over Wi-Fi."""
    LAMP, OTHER, NODE = ieee(0x1A04), ieee(0x1A08), 0x1A0B
    ZR = f"{NODE:X}"
    b.name_all()
    b.api("PUT", "mqtt", {"enabled": True, "host": HOST, "port": m.port, "topic": "gw"})
    check(m.wait("tele/gw/LWT", lambda p: p == "Online"), "MQTT connects")
    check("relay" in b.api("GET", "info")["features"], "this build has it")
    check(b.api("GET", "relays") == [], "no ZigRouter")
    b.api("POST", "zigbee/permit", {"seconds": 200})
    soon("the radio takes devices", lambda: b.ask("permit") != "0")
    is_ = b.ask(f"router {ZR} ZigRouter-test 10 0 2 2")
    check(is_ == "ok", "its port is free", is_)
    soon("a ZigRouter joins", lambda: b.devices().get(ieee(NODE), {}).get("ready"), 20)
    b.api("POST", "zigbee/permit", {"seconds": 0})
    check(b.api("GET", "relays") == [{"ieee": ieee(NODE)}], "it is there, and nobody uses it", b.api("GET", "relays"))
    time.sleep(3)
    check(b.ask(f"handed {ZR}").startswith("0") and carried(b) == ((0, 0, 0), []), "so it is left alone")

    # Chosen for a lamp.
    refused(b, "PATCH", "devices/" + LAMP, {"relay": {"by": OTHER}}, "relay")
    refused(b, "PATCH", "devices/" + LAMP, {"relay": {"by": 5}}, "bad_request")
    refused(b, "POST", f"devices/{LAMP}/relay", {}, "relay")
    way = lambda: b.devices()[LAMP].get("relay")
    b.api("PATCH", "devices/" + LAMP, {"relay": {"by": ieee(NODE), "reports": False}})
    soon("it is ready", lambda: way() == {"by": ieee(NODE), "reports": False, "state": "ready", "now": False}, 15)
    time.sleep(7)
    check(b.ask("tied 1A04") == "0", "and nothing is written into the lamp when that isn't wanted", b.ask("tied 1A04"))
    b.api("PATCH", "devices/" + LAMP, {"relay": {"by": ieee(NODE)}})
    check(way() == {"by": ieee(NODE), "state": "ready", "now": False}, "now it is", way())
    key = b.ask(f"handed {ZR}").split()[1]
    check(len(key) == 32 and b.ask(f"handed {ZR}").startswith("1 "), "with a key, given once", b.ask(f"handed {ZR}"))
    is_ = b.api("GET", "relays")
    where = {"ieee": ieee(NODE), "state": "ready", "host": "ZigRouter-test", "ip": HOST, "rssi": -61}
    check(len(is_) == 1 and {k: is_[0].get(k) for k in where} == where, "and it is known where", is_)
    n = is_[0]
    check(n.get("hellos", 0) >= 1 and n.get("welcomes", 0) >= 1 and n.get("unsent") == 0 and 0 <= n.get("welcome_ago", -1) <= n.get("hello_ago", -1) + 1 and "used" not in n,
          "with what it took to begin the link", n)
    soon("the lamp reports there as well", lambda: b.ask("tied 1A04") == "3", 15)
    test = lambda: b.api("GET", f"devices/{LAMP}/relay")
    b.api("POST", f"devices/{LAMP}/relay", {})
    soon("it doesn't have the lamp near it", lambda: test() == {"state": "done", "result": "not_near"}, 8)
    b.ask("near 1A04 1")
    b.api("POST", f"devices/{LAMP}/relay", {})
    soon("now it has", lambda: test() == {"state": "done", "result": "delivered"}, 8)
    links, did = carried(b)
    check(links == (1, 1, 1) and did == [(0x1A04, 6, 0, "00", "0000")], "one link, and nothing was switched", links, did)
    check(b.api("GET", f"devices/{OTHER}/relay") == {"state": "none"}, "nor was another one asked for")

    tell = lambda cmd, *v: b.api("POST", f"devices/{LAMP}/command", {"ep": 1, "cmd": cmd, "v": list(v)})
    now = lambda: b.devices()[LAMP]["eps"][0]["values"]
    lamp = lambda i: b.ask("state 1A04").split(":")[i]
    done = int(b.ask("obeyed 1A04").split()[0])
    k = len(m.messages)
    tell("Power", 1)
    soon("Zigbee works", lambda: now().get("Power") == 1)
    time.sleep(3)
    check(not carried(b)[1] and int(b.ask("obeyed 1A04").split()[0]) == done + 1, "so nobody else sends it")
    told = [x for x in m.messages[k:] if x[1] == "tele/gw/Bedroom_lamp/SENSOR" and '"Power":1' in x[2]]
    check(len(told) == 1, "and what comes by both ways is told once", told)

    # Somebody closes the door.
    b.ask("door 1A04 1")
    k, t = len(m.messages), time.monotonic()
    tell("Power", 0)
    soon("the lamp goes off all the same", lambda: lamp(1) == "0", 12)
    first = time.monotonic() - t
    soon("which it is told to have done", lambda: now()["Power"] == 0 and way()["now"] and not b.devices()[LAMP]["failed"])
    got = m.wait("tele/gw/Bedroom_lamp/SENSOR", lambda p: '"Power":0' in p, k)
    check(got, "on MQTT, too", got)
    did = carried(b)[1]
    check([x[2:4] for x in did if x[1] == 6][:2] == [(0, "00"), (1, "00")] and sum(x[1:3] == (6, 1) for x in did) == 1, "asked first, and told once", did)
    t = time.monotonic()
    tell("Power", 1)
    tell("Dimmer", 77)
    tell("CT", 300)
    soon("what follows goes that way at once", lambda: b.ask("state 1A04") == "1:1:77:300", 5)
    second = time.monotonic() - t
    check(second < 2, "without waiting for Zigbee", first, second)
    soon("and is told", lambda: now() == {**now(), "Power": 1, "Dimmer": 77, "CT": 300})
    carried(b)
    for v in range(20, 220, 8):
        tell("Dimmer", v)
        time.sleep(0.05)
    soon("a slider ends where it was left", lambda: lamp(2) == "212" and now()["Dimmer"] == 212, 8)
    did = [x for x in carried(b)[1] if x[2] == 1]
    check(1 < len(did) < 14, "without each step on the way", len(did))
    lines = [x["msg"] for x in b.api("GET", "logs?since=0")["lines"] if " by way of " in x["msg"]]
    said = [re.fullmatch(r"Bedroom lamp: (0x[0-9A-F]{4}) by way of ZigRouter-test, since Zigbee (didn't deliver it|doesn't get there now): (\w+) after (\d+) ms", x) for x in lines]
    check(all(said) and {x[2] for x in said} == {"didn't deliver it", "doesn't get there now"} and {x[1] for x in said} >= {"0x0006", "0x0008", "0x0300"}
          and {x[3] for x in said} == {"delivered"} and max(int(x[4]) for x in said) < 5000, "the log says of each why, by whom, what came of it and when", lines)
    done = int(b.ask("obeyed 1A04").split()[0])
    tell("Power", 2)
    soon("the other way is off", lambda: lamp(1) == "0" and now()["Power"] == 0, 5)
    time.sleep(2)
    check(int(b.ask("obeyed 1A04").split()[0]) == done + 1 and lamp(1) == "0", "and stays off")
    k = len(m.messages)
    b.ask("flip 1A04 1")
    soon("what is done to it there is seen here", lambda: now()["Power"] == 1, 5)
    time.sleep(2)
    told = [x for x in m.messages[k:] if x[1] == "tele/gw/Bedroom_lamp/SENSOR" and '"Power":1' in x[2]]
    check(len(told) == 1, "and told once", told)
    is_ = b.api("GET", "relays")[0]
    check(is_["used"] < 10, "the page can say that it is in use", is_)

    # The ZigRouter starts anew, which nobody says until it is asked something.
    links = carried(b)[0]
    b.ask(f"restart {ZR}")
    done = int(b.ask("obeyed 1A04").split()[0])
    tell("Power", 0)
    soon("a new link, and the command", lambda: lamp(1) == "0", 5)
    time.sleep(1)
    check(carried(b)[0][2] == links[2] + 1 and int(b.ask("obeyed 1A04").split()[0]) == done + 1, "once")

    # A restart: the key and the address are kept.
    time.sleep(6)
    b.restarted(lambda: b.api("POST", "restart", {}))
    b.online()
    soon("it is ready again", lambda: way()["state"] == "ready", 15)
    check(b.ask(f"handed {ZR}").split() == ["1", key], "with the same key", b.ask(f"handed {ZR}"))
    tell("Power", 1)
    soon("and it works", lambda: lamp(1) == "1" and now()["Power"] == 1, 12)
    check(b.ask("tied 1A04") == "3", "with the same bindings")

    # Its Wi-Fi is gone as well.
    b.ask(f"wifi {ZR} 0")
    carried(b)
    t = time.monotonic()
    tell("Power", 0)
    soon("nobody reaches it", lambda: b.devices()[LAMP]["failed"], 25)
    soon("and the page can say so", lambda: way()["state"] == "away" and not way()["now"], 8)
    done = b.ask("obeyed 1A04")
    check(lamp(1) == "1" and not carried(b)[1], "nothing went out", done)
    # The lamp may be marked for a question that got lost, with the command still
    # waiting behind it, and that is wanted for 10 seconds.
    time.sleep(max(0, t + 11 - time.monotonic()))
    b.ask(f"wifi {ZR} 1")
    b.api("POST", f"devices/{LAMP}/relay", {})
    soon("somebody tries it, and it is back", lambda: test() == {"state": "done", "result": "delivered"} and way()["state"] == "ready", 12)
    time.sleep(3)
    check(lamp(1) == "1", "what failed isn't sent later", carried(b), b.ask("obeyed 1A04"), now())
    b.ask(f"zr {ZR} version 0")
    b.ask(f"restart {ZR}")
    b.api("POST", f"devices/{LAMP}/relay", {})
    soon("switched off there", lambda: way()["state"] == "off", 80)
    b.ask(f"zr {ZR} version 1")
    b.api("POST", f"devices/{LAMP}/relay", {})
    soon("and on", lambda: way()["state"] == "ready", 15)

    # The door is open again, which is known once the lamp is heard.
    b.ask("door 1A04 0")
    b.ask("flip 1A04 1")
    soon("Zigbee is back", lambda: now()["Power"] == 0 and not way()["now"] and not b.devices()[LAMP]["failed"], 15)
    carried(b)
    tell("Power", 1)
    soon("and is what it goes by", lambda: lamp(1) == "1" and now()["Power"] == 1, 5)
    check(not carried(b)[1], "alone")

    # Its key is nowhere to be read.
    log = b.console()
    page = json.dumps([b.api("GET", "devices"), b.api("GET", "relays"), b.api("GET", "logs"), b.api("GET", "zigbee/network")]) + log
    page += "".join(f"{x[1]} {x[2]}" for x in m.messages)
    check(key.lower() not in page.lower(), "its key is in no answer, message or log")
    check("FCA0/0009" not in page and "FCA0/000A" not in page, "nor its address on MQTT")

    # And it goes: first from the lamp, then itself.
    b.api("PATCH", "devices/" + LAMP, {"relay": None})
    check(way() is None, "none is chosen")
    soon("the lamp reports here alone", lambda: b.ask("tied 1A04") == "0", 15)
    soon("and the key is taken back", lambda: b.ask(f"handed {ZR}").split() == ["2"], 5)
    b.api("PATCH", "devices/" + LAMP, {"relay": {"by": ieee(NODE)}})
    soon("chosen again", lambda: way()["state"] == "ready", 15)
    check(b.ask(f"handed {ZR}").split()[1:] not in ([], [key]), "it gets another key")
    b.api("DELETE", "devices/" + ieee(NODE))
    soon("without it there is none", lambda: way() is None and b.api("GET", "relays") == [])


class Bridge:
    """The other end of a repeater that carries messages: the bridge of its network (docs/wifi-backup.md)."""
    def __init__(self, port, key):
        self.to, self.key, self.session, self.counter, self.back = ("127.0.0.1", port), key, bytes(8), 0, b""
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)

    def packet(self, type, body=b"", counter=None):
        if counter is None:
            self.counter += 1
            counter = self.counter
        p = b"ZR\x01" + bytes([type]) + self.session + struct.pack("<I", counter) + body
        return p + hmac.new(self.key, p, "sha256").digest()[:16]

    def ask(self, p, want=None, seconds=3):
        """Sends it until there is an answer of that type; that one's body. None: nothing came."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if p:
                self.s.sendto(p, self.to)
            self.s.settimeout(0.6)
            try:
                while True:
                    q = self.s.recv(300)
                    if q[3] == 0x8E or hmac.new(self.key, q[:-16], "sha256").digest()[:16] == q[-16:]:
                        if want is None or q[3] == want:
                            return q[16:] if q[3] == 0x8E else q[16:-16]
            except (TimeoutError, ConnectionError):
                pass
        return None

    def hello(self, want=0x81):
        self.back, self.session = os.urandom(8), bytes(8)
        w = self.ask(self.packet(1, self.back, 0), want)
        if w and want == 0x81:
            self.session, self.counter = w[:8], 0
            self.ask(self.packet(2), 0x82)
        return w

    def send(self, dev, frame, cluster=6, ep=3, ms=3000):
        return self.packet(3, struct.pack("<H", ms) + dev + struct.pack("<HHB", 0x0104, cluster, ep) + bytes.fromhex(frame))


def carry(b):
    """As a repeater it carries for the bridge of the network it is in, which is played here."""
    KEY, OTHER, BESIDE = os.urandom(16), os.urandom(16), b"\x22" + b"\xb2" * 7
    zb, net, state = RP(b)
    is_ = lambda: zb()["carrier"]
    wrote = lambda: b.ask("wrote").split()
    given = lambda key, seq="50": f"01{seq}00{key.hex()}"
    br = Bridge(b.port + 1, KEY)
    check({"relay", "repeater"} <= set(b.api("GET", "info")["features"]) and "carrier" not in zb(), "a bridge of its own has nothing of it", zb())
    check(br.ask(br.packet(1, b"12345678", 0), seconds=1) is None, "and answers nobody there")
    role(b, True)
    soon("out of its own network", state("no_network"), 20)
    check(is_() == {"on": True, "key": False, "linked": False}, "nobody has set it up", is_())
    b.ask("air 0 5511 15 open")
    b.api("POST", "zigbee/repeater", {"do": "search"})
    soon("in the other network", state("online"), 40)
    b.ask("way b222 200")

    # What the coordinator may ask, and the key that it alone may give.
    wrote()
    b.ask("say 0000 FCA0 1 004200080009000A00")
    got = []
    soon("it says who it is", lambda: got.extend(wrote()) or got)
    text = bytes.fromhex(got[0].split(":")[3])
    host = text[8:8 + text[7]].decode()
    check(got[0].startswith("0000:FCA0:1:") and host and text[8 + text[7]:] == b"\x09\0\0\x23" + bytes([15, 2, 0, 10]) + b"\x0a\0\0\x20\x01", "its name, address and version", got)
    check(br.hello(0x8E)[:1] == b"\x02", "no link yet: it has no key")
    b.ask("say B222 FCA0 1 " + given(KEY))
    soon("a key from somebody else is refused", lambda: "B222:FCA0:1:18500B007E" in wrote())
    b.ask("say 0000 FCA0 1 01510011")
    soon("and half of one", lambda: "0000:FCA0:1:18510B0085" in wrote())
    check(not is_()["key"], "still none")
    b.ask("say 0000 FCA0 1 " + given(KEY, "52"))
    got = []
    soon("the coordinator's is taken", lambda: got.extend(wrote()) or "0000:FCA0:1:18520B0000" in got)
    soon("and now it tells where it is", lambda: got.extend(wrote()) or [x for x in got if x.startswith("0000:FCA0:1:18") and f"0A080042{len(host):02X}{host.encode().hex().upper()}0900230F02000A" in x])
    check(is_() == {"on": True, "key": True, "linked": False}, "so the page is told", is_())
    br.key = OTHER
    check(br.hello(0x8E)[:1] == b"\x03", "not with another key")
    br.key = KEY

    # The link.
    w = br.hello()
    check(w and len(w) == 22 and w[16:18] == b"\x7c\x3a" and w[18] == 1 and w[19] == 0, "a link; it is on a cable", w)
    soon("the page says so", lambda: is_() == {"on": True, "key": True, "linked": True, "bridge": HOST})

    # A command, once, however often it is asked for. Who is near isn't read anew within two seconds.
    time.sleep(2.2)
    wrote()
    p = br.send(BESIDE, "014202")
    r = br.ask(p, 0x83)
    while r and r[4] == 0:
        time.sleep(0.1)
        r = br.ask(p, 0x83)
    check(r and r[4] == 1 and r[5] == 200, "delivered", r)
    check(br.ask(p, 0x83)[4] == 1 and wrote() == ["B222:0006:3:014202"], "and sent once")
    n = br.ask(br.packet(5, b"\0"), 0x85) # it looked for that device just now
    check(n and n[4] >= 1 and n[6:18] == b"\x22\xb2" + BESIDE + bytes([200, 2]), "who is beside it", n)
    check(br.ask(br.send(b"\x77" * 8, "014302"), 0x83)[4] == 3, "somebody it doesn't hear")
    check(br.ask(br.send(BESIDE, "014402", cluster=0x0101), 0x83)[4] == 6 and not wrote(), "and no door lock")
    soon("the page counts them", lambda: is_().get("sent") == 1 and is_()["failed"] == 1 and is_()["used"] < 10)

    # What the device says.
    b.ask("say B222 0006 3 08070A00001001")
    h = br.ask(None, 0x84)
    check(h and h[4:6] == b"\x22\xb2" and h[6:14] == BESIDE and h[14:19] == b"\x04\x01\x06\0\x03" and h[20:] == bytes.fromhex("08070A00001001"), "a report", h)
    soon("the device is told that it arrived", lambda: "B222:0006:3:10070B0A00" in wrote())
    # Its number is in the packet's head: the next that comes again is the same.
    br.s.settimeout(3)
    q = br.s.recv(300)
    check(q[3] == 0x84 and q[16 + 20:-16] == bytes.fromhex("08070A00001001"), "it comes until it was confirmed", q)
    br.s.sendto(br.packet(4, q[12:16]), br.to)
    soon("which counts", lambda: is_().get("heard") == 1)

    # From somebody who isn't on its list, which it reads anew while that message is still in its hands.
    time.sleep(2.2)
    b.ask("say 7777 0006 1 08080A00001000")
    h = br.ask(None, 0x84)
    check(h and h[4:14] == b"\x77\x77" + bytes(8) and h[20:] == bytes.fromhex("08080A00001000"), "handed on whole, without an address", h)
    soon("and that one is answered, too", lambda: "7777:0006:1:10080B0A00" in wrote())
    check(state("online")() and br.ask(br.packet(2), 0x82), "the radio and the link go on")

    # The switch, a restart, and whom the key belongs to.
    refused(b, "POST", "zigbee/repeater", {"do": "carry", "on": 1}, "bad_request")
    refused(b, "POST", "zigbee/repeater", {"do": "carry"}, "bad_request")
    b.api("POST", "zigbee/repeater", {"do": "carry", "on": False})
    soon("switched off", lambda: br.hello(0x8E)[:1] == b"\x01")
    check(is_()["on"] is False and is_()["key"] and not is_()["linked"], "and the key is kept", is_())
    b.ask("say 0000 FCA0 1 0053000A00")
    soon("which it says", lambda: "0000:FCA0:1:1853010A00002000" in wrote())
    time.sleep(2)   # it is stored a moment later
    b.restarted(lambda: b.api("POST", "restart", {}))
    soon("in it after a restart", state("online"), 20)
    check(is_()["on"] is False and is_()["key"], "off still, with its key", is_())
    b.api("POST", "zigbee/repeater", {"do": "carry", "on": True})
    soon("on again, with the same key", lambda: br.hello(), 8)
    check(KEY.hex() not in (b.console() + json.dumps(zb())).lower(), "nobody is told the key")
    b.api("POST", "zigbee/repeater", {"do": "leave"})
    soon("it leaves", state("no_network"), 20)
    check(not is_()["key"] and br.hello(0x8E)[:1] == b"\x02", "and forgets the key", is_())

    # Back in its own network, and out again: the key is gone as well.
    b.api("POST", "zigbee/repeater", {"do": "search"})
    soon("in it once more", state("online"), 40)
    b.ask("say 0000 FCA0 1 " + given(KEY, "54"))
    soon("with a key", lambda: is_()["key"])
    time.sleep(2)
    role(b, False)
    soon("its own network", state("online"), 40)
    check("carrier" not in zb(), "nothing of it there")
    time.sleep(2)
    role(b, True)
    soon("a repeater again", state("no_network"), 20)
    check(is_() == {"on": True, "key": False, "linked": False}, "without that key", is_())


def reads(b):
    """Reading one that sleeps: it is asked when it says something, and the bridge tells who fell silent."""
    if "read_later" not in b.api("GET", "info")["features"]:    # as on a ZB-GW03
        refused(b, "POST", "devices/" + ieee(0x2B03) + "/reads", {"read": ["Temperature"]}, "not_found")
        refused(b, "GET", "devices/" + ieee(0x2B03) + "/reads", None, "not_found")
        return check(all("reads" not in d for d in b.devices().values()), "and the list has nothing of it")
    b.name_all()
    b.ask("quiet 1")
    air, path = ieee(0x2B03), "devices/" + ieee(0x2B03) + "/reads"
    now = lambda: b.api("GET", path)
    listed = lambda: b.devices()[air].get("reads")
    logged = lambda: [x["what"] for x in now()["log"]]

    def until(want, what, seconds=12):
        end = time.monotonic() + seconds
        while not want(now()) and time.monotonic() < end:
            time.sleep(0.2)
        check(want(now()), what, now())
    check(now() == {"state": "none"} and listed() is None, "nobody has asked", now())
    # What can't be asked.
    refused(b, "POST", path, {"read": ["Nonsense"]}, "unknown_attribute")
    refused(b, "POST", path, {"read": []}, "bad_request")
    refused(b, "POST", path, {"read": ["Temperature"] * 9}, "bad_request")
    refused(b, "POST", "devices/0011223344556677/reads", {"read": ["Power"]}, "no_device")
    refused(b, "PATCH", path, {"often": True}, "not_running")

    # Who follows the list hears of its beginning and of its end.
    def follows(do, what):
        rev = b.api("GET", "devices")["rev"]
        do()
        end = time.monotonic() + 10
        while time.monotonic() < end:
            told = [d.get("reads") for d in b.api("GET", f"devices?since={rev}")["devices"] if d["ieee"] == air]
            if told and told[0] == what:
                break
            time.sleep(0.2)
        check(told and told[0] == what, f"the list tells it anew: {what}", told)

    # It sleeps: the question gets lost, and that is no fault of the device's.
    b.ask("mute 2b03 1")
    follows(lambda: b.api("POST", path, {"read": ["Humidity"]}), "waiting")
    follows(lambda: b.api("DELETE", path), None)
    b.api("POST", path, {"read": ["Temperature", {"name": "0405/0000", "ep": 1}]})
    until(lambda o: "lost" in [x["what"] for x in o["log"]], "it never fetched the question")
    o = now()
    check(o["state"] == "waiting" and o["asked"] >= 1 and not o["got"] and not o["woke"] and {i["state"] for i in o["items"]} == {"waiting"}, "it waits", o)
    check(listed() == "waiting" and not b.devices()[air].get("failed"), "the list says so, and marks nobody", b.devices()[air])
    asked = o["asked"]
    time.sleep(3)
    check(now()["asked"] == asked, "one that sleeps isn't asked again by itself", now())
    # Every six seconds, if somebody wants that.
    b.api("PATCH", path, {"often": True})
    until(lambda o: o["asked"] >= asked + 2, "asked again and again", 20)
    left = now().get("often")
    check(left is not None and 250 < left <= 300, "it says for how long", left)
    b.api("PATCH", path, {"often": False})
    check("often" not in now(), "until somebody stops it", now())

    # It wakes by saying something of its own, and is asked then.
    b.ask("mute 2b03 0")
    b.ask("set 2b03 temperature 2222")
    until(lambda o: o["state"] == "done", "it is asked when it wakes, and answers")
    o = now()
    got = {i["name"]: i for i in o["items"]}
    check(got["Temperature"]["state"] == "value" and abs(got["Temperature"]["value"] - 22.22) < 0.01, "its temperature", o)
    check(got["0405/0000"]["state"] == "value" and got["0405/0000"].get("value") is not None, "what was asked for by its numbers", o)
    check("woke" in logged() and "value" in logged() and listed() == "done", "what happened is told", logged())
    # Something it doesn't have.
    b.api("POST", path, {"read": ["Temperature", "SWBuildID"]})
    follows(lambda: b.ask("set 2b03 temperature 2230"), "done")
    until(lambda o: o["state"] == "done", "an answer to both")
    check(any(i["state"] == "none" and i.get("status") for i in now()["items"]), "it says that it doesn't have one", now())

    # It has the question and says nothing.
    b.ask("deaf 2b03 1")
    b.api("POST", path, {"read": ["Humidity"], "often": True})
    until(lambda o: o["items"][0]["state"] == "silent", "awake, without an answer", 60)
    until(lambda o: o["got"] >= 3, "asked again, and it always had the question", 30)
    check(now()["state"] == "waiting" and not b.devices()[air].get("failed") and "silent" in logged(), "it goes on, and marks nobody", now())
    b.ask("deaf 2b03 0")
    b.ask("set 2b03 temperature 2240")
    until(lambda o: o["state"] == "done" and o["items"][0]["state"] == "value", "it is asked again once it wakes")
    b.api("DELETE", path)
    check(now() == {"state": "none"} and listed() is None, "forgotten when somebody says so", now())
    # The others were never kept waiting.
    check(b.api("GET", "bridge")["longest_ms"] < 3000, "the bridge went on meanwhile")


def room_of(d):
    """How much of its room is taken, from `GET home/devices`, as web/src/home.js counts."""
    out, n = set(d["out"]), 0
    for i in d["items"]:
        if "/" in i["id"] or "no" in i or i["id"] in out:
            continue
        keys = [k for k in d["items"] if k["id"].startswith(i["id"] + "/")]
        there = [k for k in keys if k["id"] not in out]
        n += i["n"] + sum(k["n"] for k in there) if there or not keys else 0
    return n


def in_app(b, platform, fresh=True):
    """The devices in the app of a smart home, by HomeKit or Matter. fresh: nobody has
    chosen on this bridge before."""
    names(b)
    key = lambda node, ep: f"{ieee(node)}/{ep}"
    home = lambda: b.api("GET", "home")
    shown = lambda node: app.look().get(ieee(node), [])
    if platform not in b.api("GET", "info")["features"]:
        check(False, f"build it with NB_OPTIONS=CONFIG_NB_{platform.upper()}=y")
        return
    print("  free without it:", free(b), flush=True)

    # Off until somebody wants it, and chosen before it is switched on.
    check(home() == {"platform": "off", "state": "off"}, "it is off at first", home())
    refused(b, "GET", "home/pairing", None, "not_running")
    refused(b, "PUT", "home", {"platform": "siri"}, "bad_request")
    d = b.api("GET", f"home/devices?for={platform}")
    items = {i["id"]: i for i in d["items"]}
    check(d.get("first", False) == fresh and d["auto"] and not d["out"], "nobody has chosen", d)
    check(items[ieee(0x1A05)] == {"id": ieee(0x1A05), "no": "none"} and key(0x1A02, 2) in items and key(0x1A06, 1) not in items,
          "what can be chosen: the keys of a switch with several, and not a repeater")
    out = [key(0x1A02, 2), ieee(0x2B04)]
    refused(b, "PUT", "home/devices", {"for": platform, "rev": d["rev"] ^ 1, "out": out}, "changed")
    b.api("PUT", "home/devices", {"for": platform, "rev": d["rev"], "out": out})
    d = b.api("GET", f"home/devices?for={platform}")
    check(not d.get("first") and sorted(d["out"]) == sorted(out), "what somebody took out", d["out"])
    b.restarted(lambda: b.api("PUT", "home", {"platform": platform}))
    Bench.until(lambda: home()["state"] == "on", 60, platform)
    print("  free with it:", free(b), home(), flush=True)
    check(home()["platform"] == platform and home()["paired"] == 0 and home()["shown"] > 10, "it runs", home())
    d = b.api("GET", "home/devices")
    check(room_of(d) == home()["shown"], "the page counts as the bridge does", room_of(d), home())

    app = {"homekit": HomeKit, "matter": Matter}[platform](b.port + 3)
    try:
        code = b.api("GET", "home/pairing")
        qr, wide = code["qr"], (code["qr"]["size"] + 7) // 8
        rows = [base64.b64decode(qr["modules"])[y * wide:(y + 1) * wide] for y in range(qr["size"])]
        eye = [r[0] & 0xFE for r in rows[:7]]
        check(qr["size"] % 4 == 1 and len(rows[-1]) == wide and eye == [0xFE, 0x82, 0xBA, 0xBA, 0xBA, 0x82, 0xFE], "a QR code, with its corner", qr)
        check(code["uri"].startswith({"homekit": "X-HM://", "matter": "MT:"}[platform]), "which says what an app looks for")
        t = time.monotonic()
        app.pair(code)
        print(f"  paired in {time.monotonic() - t:.1f} s:", free(b), flush=True)
        check(home()["paired"] == 1, "the bridge knows that somebody is paired", home())
        devices = app.look()
        check(len(devices) == 15 * b.copies - 1 and ieee(0x1A05) not in devices and ieee(0x2B04) not in devices, "the devices that were chosen", sorted(devices))
        check([p["name"] for p in devices[ieee(0x1A02)]] == ["Ceiling light", "Corner lamp"], "and the keys", devices[ieee(0x1A02)])
        part = app.of(ieee(0x1A03), app.OUTLET)
        check((part["name"], part["maker"], part["model"]) == ("Desk plug", "_TZ3000_madeup04", "TS011F"), "who made it", part)
        def numbers():
            out = {}
            for x, d in app.look().items():
                for p in d:
                    k = (x, p["name"], p["kind"])
                    out[(*k, len([1 for q in out if q[:3] == k]))] = p["number"]
            return out
        first = numbers()

        # From the app, and by hand.
        porch = app.of(ieee(0x1A01), "switch", 1)
        # An app that has just been paired is told everything first, and news after that.
        for on in (True, False):
            app.set(porch, on=on)
            soon(f"the first command, {on}", lambda: powers(b, 0x1A01)[1] == on)
        b.ask("flip 1a01 2")
        t = time.monotonic()
        soon("the app has the whole home, and hears what changes", lambda: app.value(porch, "on") is True, 40)
        print(f"  after the pairing the app has everything within {time.monotonic() - t:.1f} s", flush=True)
        for on in (False, True):
            check(app.set(porch, on=on), "a key is switched in the app", app.wrong)
            soon(f"and is {on}", lambda: powers(b, 0x1A01)[1] == on and app.value(porch, "on") == on)
        t = time.monotonic()
        b.ask("flip 1a01 2")
        soon("by hand", lambda: app.value(porch, "on") is False)
        print(f"  by hand, and in the app after {time.monotonic() - t:.2f} s", flush=True)
        lamp, light = app.of(ieee(0x1A04), "lamp"), lambda: [int(x) for x in b.ask("state 1a04").split()[0].split(":")[1:]]
        check(app.set(lamp, on=True, dim=40, ct=300), "a lamp is set", app.wrong)
        soon("on, its brightness and its white", lambda: light()[0] == 1 and abs(light()[1] - 102) <= 1 and light()[2] == 300)
        soon("and the app has it so", lambda: (app.value(lamp, "on"), app.value(lamp, "dim"), app.value(lamp, "ct")) == (True, 40, 300))
        for on in (False, True):
            app.set(lamp, on=on)
            soon(f"switched {on}", lambda: light()[0] == on)
            time.sleep(1.5)
            check(light() == [int(on), light()[1], 300] and abs(light()[1] - 102) <= 1 and app.value(lamp, "on") is on,
                  "it is as bright as before, and stays so", light())
        every = [p for d in app.parts.values() for p in d if p["kind"] in ("switch", "outlet", "lamp")]
        for on in (False, True):
            t = time.monotonic()
            check(app.set_all(every, on), f"all {len(every)} at once", app.wrong)
            soon(f"and all are {on}", lambda: all(v == on for n in (0x1A01, 0x1A03, 0x1A04, 0x1A06, 0x1A07, 0x1A08, 0x1A0A) for v in powers(b, n)), 10)
            print(f"  {len(every)} at once in {time.monotonic() - t:.1f} s", flush=True)

        # Somebody in the home's network who sends many at once, and nothing that means anything.
        if platform == "matter":
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as many:
                for _ in range(600):
                    many.sendto(b"\x00" * 60, (app.host, app.port))
            check(app.set(porch, on=False) and app.set(porch, on=True), "it goes on beside many packets at once", app.wrong)
        else:
            # A home with several hubs and phones: each keeps a connection open, all of them
            # read everything at the same moment, and each hears what changes.
            t = time.monotonic()
            wrong = app.crowd(7)
            check(not wrong, "seven more connections read everything and listen", wrong)
            print(f"  seven more connections have everything in {time.monotonic() - t:.1f} s, free with them:", free(b), flush=True)
            heard = [set() for _ in range(7)]
            def all_hear(parts):
                for was, new in zip(heard, app.ask("crowd_heard")):
                    was.update(tuple(i) for i in new)
                return all({tuple(p["ids"]["on"]) for p in parts} <= h for h in heard)
            app.ask("crowd_heard")
            b.ask("flip 1a01 2")
            soon("each of them hears what changes", lambda: all_hear([porch]), 15)
            b.ask("flip 1a01 2")
            soon("and the first as well", lambda: app.value(porch, "on") is True)
            for on in (False, True):
                time.sleep(2)
                app.ask("crowd_heard")
                heard[:] = [set() for _ in heard]
                check(app.set_all(every, on), "a scene", app.wrong)
                soon(f"each of them hears of all {len(every)}", lambda: all_hear(every), 15)
                print("  of a scene the others heard:", [len([p for p in every if tuple(p["ids"]["on"]) in h]) for h in heard], "of", len(every), flush=True)
            app.ask("crowd_leaves")

        # What sensors say.
        b.ask("set 2b03 temperature 2150")
        b.ask("set 2b03 humidity 4800")
        soon("a thermometer", lambda: app.value(app.of(ieee(0x2B03), "temperature"), "temperature") == 21.5)
        soon("and how damp it is", lambda: app.value(app.of(ieee(0x2B03), "humidity"), "humidity") == 48)
        b.ask("set 2b03 temperature -550")
        soon("below zero", lambda: app.value(app.of(ieee(0x2B03), "temperature"), "temperature") == -5.5)
        b.ask("set 2b03 battery 62")
        soon("its battery", lambda: app.value(app.of(ieee(0x2B03), "battery"), "battery") == 31)
        for zone in (1, 0):
            b.ask(f"set 2b05 zone {zone}")
            soon("a door", lambda: app.value(app.of(ieee(0x2B05), "contact"), "open") == bool(zone))
            b.ask(f"set 2b06 zone {zone}")
            soon("somebody moves", lambda: app.value(app.of(ieee(0x2B06), "motion"), "motion") == bool(zone))

        # A remote.
        app.presses()
        for k, how in ((3, "single"), (1, "double"), (4, "hold"), (3, "single")):
            b.ask(f"press 2b01 {k} {how}")
            time.sleep(0.5)
        got = []
        soon("each press of a remote, once", lambda: got.extend(app.presses()) or len(got) >= 4)
        check(got == [(ieee(0x2B01), k - 1, how) for k, how in ((3, "single"), (1, "double"), (4, "hold"), (3, "single"))], "in their order", got)

        # One without power.
        b.ask("mute 1a06 1")
        bath = app.of(ieee(0x1A06), "switch")
        app.set(bath, on=False)
        soon("one that doesn't answer can't be reached", lambda: not app.reached(bath), 30)
        check(app.reached(porch), "but the others can")
        b.ask("mute 1a06 0")
        b.ask("flip 1a06 1")
        soon("until it does", lambda: app.reached(bath), 10)

        # A lamp behind the key of a wall switch that is off has no power, which isn't a fault.
        b.api("PATCH", "devices/" + ieee(0x1A04), {"fed": {"dev": ieee(0x1A01), "ep": 2}})
        b.ask("fed 1a04 1a01 2 900")
        if not powers(b, 0x1A01)[1]:
            b.ask("flip 1a01 2")
        soon("a lamp behind a wall switch", lambda: app.value(lamp, "on") is True)
        b.ask("flip 1a01 2")
        soon("goes off with its key", lambda: app.value(porch, "on") is False and app.value(lamp, "on") is False)
        time.sleep(3)
        check(app.reached(lamp), "and isn't called broken")
        check(app.set(lamp, on=True), "switched on in the app")
        soon("its key goes on, and then the lamp", lambda: powers(b, 0x1A01)[1] == 1 and light()[0] == 1 and app.value(porch, "on") is True and app.value(lamp, "on") is True, 10)
        b.ask("fed 1a04 0 0")
        b.api("PATCH", "devices/" + ieee(0x1A04), {"fed": None})

        # Another choice while it runs: what stays keeps its number.
        def choose(*ids):
            b.api("PUT", "home/devices", {"rev": b.api("GET", "home/devices")["rev"], "out": list(ids)})
        choose(key(0x1A02, 3), ieee(0x2B04))
        soon("another key is taken out", lambda: [p["name"] for p in shown(0x1A02)] == ["Ceiling light", "Wall lights"])
        check(all(first[k] == n for k, n in numbers().items() if k in first), "the others are who they were")
        app.set(app.of(ieee(0x1A02), "switch", 1), on=False)
        soon("and it is the right one", lambda: powers(b, 0x1A02)[1] == 0)
        choose(ieee(0x1A04))
        soon("a lamp goes", lambda: not shown(0x1A04))
        choose(ieee(0x2B04))
        soon("and comes back", lambda: len(shown(0x1A04)) == 1 and len(shown(0x1A02)) == 3)
        check(all(numbers().get(k) == n for k, n in first.items()), "with the numbers they had", first, numbers())

        # Names, and devices that come and go.
        b.api("PATCH", "devices/" + ieee(0x1A06), {"name": "Büro 書房"})
        soon("another name", lambda: [p["name"] for p in shown(0x1A06)] == ["Büro 書房"])
        b.api("DELETE", "devices/" + ieee(0x1A07))
        soon("a device that is removed goes", lambda: not shown(0x1A07), 15)
        b.api("POST", "zigbee/permit", {"seconds": 60})
        b.until(lambda: b.ask("permit") != "0", 5, "the radio to take devices")
        b.ask("join 1a07")
        soon("it is paired again", lambda: b.devices().get(ieee(0x1A07), {}).get("ready"), 20)
        b.api("POST", "zigbee/permit", {"seconds": 0})
        b.api("PATCH", "devices/" + ieee(0x1A07), {"name": "Stairs switch", "eps": {"1": "Stairs down", "2": "Stairs up"}})
        soon("a new one is shown once it has a name", lambda: [p["name"] for p in shown(0x1A07)] == ["Stairs down", "Stairs up"], 20)
        now = numbers()
        own = [n for k, n in now.items() if k[2] != "battery"]      # which Matter has beside the first of a device
        check(len(set(own)) == len(own) and not set(p["number"] for p in shown(0x1A07)) & set(first.values()), "under a number nobody had", now)

        # Starts: one that was meant, and the power gone.
        taken = []
        for what in ("a restart", "the power was gone"):
            if what == "a restart":
                b.restarted(lambda: b.api("POST", "restart", {}))
            else:
                b.stop_qemu()
                b.start()
            b.online()
            Bench.until(lambda: home()["state"] == "on", 60, platform)
            check(home()["paired"] == 1, what + ": it is still paired", home())

            def found_again():
                try:
                    app.again()
                except AppError:      # its connection from before, which is gone
                    return False
                return numbers() == now
            t = time.monotonic()
            soon("the app finds it again", found_again, 60)
            print(f"  after {what} the app finds it within {time.monotonic() - t:.1f} s", flush=True)
            # After the power cut the bridge has it as it was at the restart, which is wrong
            # since then. What is asked for has to be done all the same.
            was, t = powers(b, 0x1A01)[1], time.monotonic()
            soon("and switches", lambda: app.set(app.of(ieee(0x1A01), "switch", 1), on=not was) and powers(b, 0x1A01)[1] != was, 60)
            print(f"  after {what} the app switches within {time.monotonic() - t:.1f} s", flush=True)
            taken += [int(x) for x in re.findall(r"Settings: (\d+) of", b.console())[-1:]]
        print("  free after it:", free(b), home(), flush=True)
        # How much of the settings' room is taken, at each start. Values that change, and
        # starts, must not add to it, or a large home fills it one day.
        print("  entries of the settings' room, at each start:", taken, flush=True)
        check(not any(taken) or abs(taken[-1] - taken[0]) <= 4 and max(taken) < 150, "neither a start nor a device takes room in the settings", taken)
        check(not any(x in b.console() for x in (code["code"], code["code"].replace("-", ""), code["uri"])), "the code is in no line of the log")

        # Somebody else has the bridge.
        putting = lambda: b.api("DELETE", "home/pairing")
        r = b.restarted(putting) if platform == "homekit" else putting()
        check(r == {"removed": 1, "restart": platform == "homekit"}, "all are put out", r)
        Bench.until(lambda: home()["state"] == "on", 60, platform)
        check(home()["paired"] == 0, "nobody is paired", home())
        app.close()
        app = type(app)(b.port + 3)
        app.pair(b.api("GET", "home/pairing"))
        check(numbers() == now, "and somebody new finds the same")
        app.leave()
        soon("who leaves is forgotten", lambda: home()["paired"] == 0, 10)
        b.restarted(lambda: b.api("PUT", "home", {"platform": "off"}))
        check(home() == {"platform": "off", "state": "off"}, "it is switched off", home())
        check(b.api("GET", "home/devices")["out"] == [ieee(0x2B04)], "and the choice is kept")
    finally:
        app.close()


def forgets(b, platform):
    """A factory reset forgets who was paired, and the next owner has another code."""
    home = lambda: b.api("GET", "home")
    def switched_on():
        b.restarted(lambda: b.api("PUT", "home", {"platform": platform}))
        Bench.until(lambda: home()["state"] == "on", 60, platform)
    switched_on()
    was = b.api("GET", "home/pairing")
    app = {"homekit": HomeKit, "matter": Matter}[platform](b.port + 3)
    try:
        app.pair(was)
        check(home()["paired"] == 1, "somebody is paired again", home())
        b.restarted(lambda: b.api("POST", "factory-reset", {"bridge_id": b.api("GET", "info")["bridge_id"]}))
    finally:
        app.close()
    b.set_up()
    check(home() == {"platform": "off", "state": "off"}, "nothing is left of it", home())
    d = b.api("GET", f"home/devices?for={platform}")
    check(d["first"] and not d["out"] and not d["items"], "nor of what was chosen", d)
    switched_on()
    now = b.api("GET", "home/pairing")
    check(home()["paired"] == 0 and now["code"] != was["code"] and now["uri"] != was["uri"], "nor of who was paired, and the code is another", home())


def homekit(b):
    in_app(b, "homekit")
    forgets(b, "homekit")


def matter(b):
    in_app(b, "matter")
    forgets(b, "matter")


def maker(b):
    """The radio came with a network and told only half of it at first (came_with())."""
    had = b.api("GET", "zigbee/network")
    b.stop_qemu()
    b.start()
    b.online()
    now = b.api("GET", "zigbee/network")
    check((now["key"], now["ext_pan"], now["pan"]) == (had["key"], had["ext_pan"], had["pan"]), "the same network after a restart", had["pan"], now["pan"])


HOME = ("homekit", "matter")    # only in a build that has them (docs/smart-home.md)
PARTS = {"homekit": (homekit, 8300), "matter": (matter, 8310), "talk": (talk, 8052), "radio": (radio, 8056), "sensors": (sensors, 8060), "clock": (clock, 8088), "scripts": (scripts, 8100), "mi": (mi, 8092), "keys": (keys, 8096), "choice": (choice, 8064),
         "lamps": (lamps, 8068), "repeater": (repeater, 8072), "roles": (roles, 8076), "move": (move, 8080), "backup": (backup, 8084), "ahead": (ahead, 8104), "wifi": (wifi, 8108), "tuya": (tuya, 8112), "circuits": (circuits, 8116), "usage": (usage, 8120), "ha": (ha, 8128), "news": (news, 8146), "waits": (waits, 8156), "relay": (relay, 8160), "carry": (carry, 8164), "reads": (reads, 8168), "maker": (maker, 8172)}


S3 = BUILD.name.endswith("s3")


def came_with(b):
    """The radio may have come with a network whose key is public (Bench.tested)."""
    if not b.tested:
        return
    own = lambda: (lambda z: z["state"] == "online" and z.get("pan") != "0x5A17")(b.api("GET", "zigbee"))
    if b.half:                     # the radio hasn't told whether it was a test or somebody's home
        time.sleep(5)
        check(not own() and "everybody knows" not in b.console(), "what it doesn't know it doesn't decide", b.api("GET", "zigbee"))
        b.ask("half")
        time.sleep(0 if S3 else 3)
    if S3 and b.tested < 0x3000:   # a maker's test, on a board that never ran Tasmota
        soon("a network of its own instead of the maker's", own, 100 if b.half else 40)
        n = b.api("GET", "zigbee/network")
        check(n["key"].upper() != "01030507090B0D0F00020406080A0C0D" and n["ext_pan"].upper() != "DD" * 8, "with a key of its own", n)
        check(b.console().count("came with a network whose key everybody knows") == 1, "and it says so, once")
    else:                          # somebody's home, or Tasmota's default
        time.sleep(3)
        check(not own() and "everybody knows" not in b.console(), "it goes on with the network the radio has", b.api("GET", "zigbee"))


def run(name):
    part, port = PARTS[name]
    start = time.monotonic()
    with tempfile.TemporaryDirectory() as work:
        # NB_COPIES=3: three such homes in one, for what only a large one shows.
        b = Bench(work, port=port, radio=port + 1, control=port + 2, copies=int(os.environ.get("NB_COPIES", 1)) if name in HOME else 1)
        b.tested = {"radio": 8192, "roles": 50000, "maker": 8192}.get(name, 0)
        b.half = name == "maker"
        try:
            b.start()
            b.set_up()
            b.online()
            came_with(b)
            b.pair_all()
            part(b)
            log = b.console()
            crash = re.search(r"assert failed|Guru Meditation|Stack canary|Out of memory|Backtrace", log)
            check(not crash, "no crash", crash and log[max(0, crash.start() - 1500):crash.start() + 1500])
            # Writing the devices took 4 seconds once. Forming a network may wait for the radio, so does whatever is asked of one
            # that is gone, and taking over ends in a restart.
            # What says so may come before or after it: another task writes that line.
            stood = [x for x in re.findall(r"(.*\n.*Nothing went on for (\d+) ms.*\n(?!(?:.*\n){0,3}?.*(?: move: |Forming a new|Zigbee: (?:forming|online|no_network|leaving))).*)", log)
                     if int(x[1]) >= 3000 and " move: This bridge takes the place of" not in x[0].split("\n")[0] and "Link lost: no answer" not in x[0]]
            check(not stood, "it goes on while files are written", stood)
            held = sorted(set(re.findall(r"(\S+) was opened with the lock held", log)))
            check(not held, "nobody waits for a file with the bridge's lock", held)
            raised = re.findall(r"went on at priority \d+", log)
            check(not raised, "files are written behind the bridge's task, never beside it", len(raised), raised[:1])
        except Exception as e:  # noqa: BLE001
            check(False, "the test ran to its end:", "".join(traceback.format_exception(e)))
        finally:
            b.stop()
            if failed or "-v" in sys.argv:
                print("\n".join(b.console().splitlines()[-60:]))
            free = re.findall(r"(\d+) bytes free, largest block (\d+)", b.console())
    print(f"test_home {name}: {done} checks, {failed} failed, {time.monotonic() - start:.0f} s; free at the start {free}", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    chosen = [a for a in sys.argv[1:] if a in PARTS] or [p for p in PARTS if p not in HOME or f"CONFIG_NB_{p.upper()}=y" in (BUILD / "sdkconfig").read_text()]
    if len(chosen) == 1:
        web, m = Web(), Broker()
        sys.exit(run(chosen[0]))
    flags = [a for a in sys.argv[1:] if a not in PARTS]
    sys.exit(max(p.wait() for p in [subprocess.Popen([sys.executable, __file__, n, *flags]) for n in chosen]))
