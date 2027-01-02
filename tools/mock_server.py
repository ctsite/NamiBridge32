#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A fake NamiBridge32 for working on the web UI without hardware.

    python3 tools/mock_server.py [--port 8090] [--scenario key=value,...] [--home URL]

Builds the page with tools/build_web.py, serves it, and answers the
firmware's HTTP API (the ROUTES table in components/nb_web/src/
nb_web_api.c) with made-up data. Standard library only.

Every value here is fake: the network names, the 192.0.2.x (TEST-NET-1)
addresses, the 02:00:00 MAC addresses, the release source and the versions.

Hotspot or home network: a request to http://localhost:<port> counts as
coming from the setup hotspot, and one to http://127.0.0.1:<port> as coming
from the home network. The bridge reports 127.0.0.1:<port> as its home
address, so the "joined" screen's automatic move can be acted out in one
desktop browser. Override with via=hotspot or via=home.

The Zigbee side is a small made-up home (tools/mock_home.py), or, with
--home, a bridge that runs somewhere: the emulator's (test/emulator/bench.py)
or a real one without a password. Only the devices, map, triggers, groups,
drivers and Zigbee requests go there.

Scenarios pick the outcome of each action. Set them with --scenario, or
while running with GET /api/mock?key=value (from the address bar) or POST
/api/mock {"key": "value"}. GET /api/mock/reset starts over.
"""

import argparse
import atexit
import datetime
import json
import math
import os
import random
import re
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, unquote, urlsplit
from zoneinfo import ZoneInfo

# The shared language module; no bytecode cache in the source tree.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import i18n  # noqa: E402
from mock_home import Home  # noqa: E402
from mock_smart import Smart  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
# Each server has its own: several run at once in the page test, and a network
# share refuses to replace a file that another one is reading.
DIST = Path(tempfile.mkdtemp(prefix="namibridge32-page-"))
atexit.register(shutil.rmtree, DIST, ignore_errors=True)
I18N_SRC = i18n.I18N_DIR

SCENARIOS = {
    "mode": (["setup", "normal"], "start in setup mode or after setup"),
    "admin": (["unset", "set", "declined"], "admin password not decided yet, set (password: nami123), or declined"),
    "via": (["auto", "hotspot", "home"], "where requests come from; auto: by host name"),
    "wifi": (["ok", "wrong_password", "not_found", "no_ip"], "outcome of joining Wi-Fi"),
    "mqtt": (["ok", "error"], "MQTT connection result"),
    "upload": (["auto", "ok", "not_firmware", "wrong_chip", "wrong_build", "unsigned", "bad_signature",
                "upload_failed", "busy", "rollback"],
               "firmware upload; auto: by content (no 0xE9 first byte: not_firmware; the text CHIP-S3, BROKEN, "
               "UNSIGNED or ROLLBACK picks wrong_chip, upload_failed, unsigned or a rollback after the restart)"),
    "release": (["newer", "same", "failed", "offline", "none"],
                "what a check for a release finds: a newer one, none newer, a source that can't be read, or no Wi-Fi; "
                "none: a build without a source of its own (upload only until one is typed in)"),
    "looked": (["no", "yes"], "whether the bridge has looked for a release by itself, as it does once a day"),
    "install": (["ok", "download_failed", "bad_signature", "not_newer", "rollback", "nosize"],
                "what installing the newer release comes to; nosize: a download without a percentage"),
    "sessions": (["drop", "keep"], "whether a restart ends login sessions"),
    "keys": (["off", "on"], "a zbbpro built with USE_BLUETOOTH_KEYS: encrypted Xiaomi sensors"),
    "lamp": (["none", "on", "gone", "blocked"], "a Yeelight lamp among the devices; one that doesn't answer; a router that keeps the search from the lamps"),
    "updates": (["on", "off"], "off: a build without USE_DEVICE_UPDATES, no new firmware for Zigbee devices"),
    "board": (["cable", "zbgw03", "zbbpro", "mr5u"], "which board's features and radio it has; cable: a ZB-GW03 with Bluetooth, one of each"),
    "bluetooth": (["yes", "no"], "no: a zbbpro built without it"),
    "thread": (["on", "off", "failed", "no_firmware", "old_firmware", "new_firmware"], "on an mr5u: what its second radio does"),
    "smart": (["off", "homekit", "matter", "failed", "none"], "on an mr5u: HomeKit or Matter, on and paired; or a build without them"),
    "home": (["usual", "large"], "19 devices, or 55 with every kind of reading"),
    "circuits": (["none", "set", "many"], "lamps on the keys of wall switches, of every kind; or eight on one key as well"),
    "relay": (["none", "near", "door", "away", "off"],
              "ZigRouters that carry over Wi-Fi: none in the network; two that nobody chose; one that reaches a lamp Zigbee "
              "doesn't, just now; the same, but not there any more; off: a build without USE_WIFI_BACKUP"),
    "usage": (["off", "ask", "unanswered", "on", "checking", "none"],
              "usage statistics: turned off, never asked, asked but not answered, on, the bridge still finding out "
              "whose version it runs (15 s), or a build without them"),
    "waits": (["yes", "full", "no"], "requests for the devices that wait for news; full: there is never room for one; no: a version from before 0.13.0"),
    "flash": (["tasmota", "stuck", "new", "finishing"], "what is in the flash: one slot beside Tasmota's rescue system; one that can't be changed to two after all; two, and never Tasmota; or one that is about to become two"),
    "usage_save": (["ok", "fail"], "saving the choice about usage statistics"),
    "groups": (["named", "old", "many"], "one group with a name; those of a bridge before as well: 20 found on its devices, 10 only in a trigger; or more, with devices in several of them"),
}
DEFAULTS = {k: v[0][0] for k, v in SCENARIOS.items()}

ADMIN_PASSWORD = "nami123"
BRIDGE_ID = "7F3A"  # the firmware's "%02X%02X" of the MAC's last two bytes
HOSTNAME = "namibridge32-%s" % BRIDGE_ID.lower()
TOPIC_DEFAULT = "nami_%s" % BRIDGE_ID  # mqr_topic: the ID as it is, upper case
MAC = "02:00:00:12:7f:3a"
VERSION = "0.1.0"
UPLOADED = "0.1.1-dev"
RELEASE = "0.2.0"
BETA = "0.3.0-beta.1"
RELEASE_NOTES = "0.2.0\n\n- Updates from the internet: check and install from the Firmware tab.\n- A second line of notes.\n"
OTA_SOURCE = "https://updates.example.com/namibridge32/firmware/release.json"
OTA_BETA = "https://updates.example.com/namibridge32/firmware/beta.json"

NETWORKS = [
    {"ssid": "Home Network", "rssi": -48, "level": 3, "secure": True, "channel": 6},
    {"ssid": "Home Network IoT", "rssi": -55, "level": 3, "secure": True, "channel": 6},
    {"ssid": "我家的網路", "rssi": -63, "level": 2, "secure": True, "channel": 1},
    {"ssid": "客廳的無線網路", "rssi": -69, "level": 2, "secure": True, "channel": 11},
    {"ssid": "A Very Long Network Name That Does Not Fit On One Line", "rssi": -74, "level": 1, "secure": True,
     "channel": 3},
    {"ssid": "Open Network", "rssi": -80, "level": 1, "secure": False, "channel": 9},
]


def now():
    return time.time()


def later(s, fn):
    t = threading.Timer(s, fn)
    t.daemon = True
    t.start()


# The boards that get everything, and what that is.
WHOLE = ("zbbpro", "mr5u")
FULL = ["circuits", "bluetooth", "lamps", "around", "topics", "tuya", "tuya_devices", "yeelight", "messages", "restarts", "mqtt_log", "groups_found", "read_later"]


class Bridge:
    """The fake bridge's whole state. One lock guards it."""

    def __init__(self, scenario, port):
        self.sc = dict(scenario)
        self.usage_reset()
        self.port = port
        self.lock = threading.RLock()
        self.down_until = 0
        self.reset()

    # ---- state -----------------------------------------------------------

    def reset(self):
        sc = self.sc
        normal = sc["mode"] == "normal"
        self.mode = sc["mode"]
        self.admin = sc["admin"]
        self.admin_password = ADMIN_PASSWORD if self.admin == "set" else None
        self.sessions = {}
        self.failed_logins = 0
        self.lang = None
        self.started = now()
        self.reset_reason = "power_on"
        self.version, self.slot = VERSION, "ota_0"
        self.slots = 2 if sc["flash"] == "new" else 1
        self.finishing = 0              # when somebody was first told of it
        self.ota = {"phase": "idle", "pct": None, "error": None, "version": None}
        self.signed_only = True
        self.source_url = ""            # typed in, else the build's own
        self.channel = "stable"
        self.known, self.source_at = False, 0     # of a newer version, and since when it looks there
        self.hostname = HOSTNAME
        self.scan = {"scanning": False, "networks": []}
        self.wifi = {"phase": "idle", "error": None, "ssid": None, "ip": None, "hostname": HOSTNAME}
        self.joined_at = 0
        self.net_ssid = None
        self.clock_set = False
        # A page on the home network means the bridge already joined it.
        if normal or sc["via"] == "home":
            self.wifi.update(phase="joined", ssid="Home Network", ip=self.home_ip())
            self.net_ssid = "Home Network"
            self.joined_at = now() - (3600 if normal else 60)
        self.mqtt = {"enabled": normal, "host": "192.0.2.10", "port": 1883, "user": "mock", "password_set": True,
                     "topic": None, "telemetry_s": 300, "ha_discovery": self.sc["board"] != "zbbpro",
                     "state": "connected" if normal else "off", "error": None}
        self.ipv4 = {"mode": "dhcp", "ip": "", "netmask": "", "gateway": "", "dns": ""}
        self.tz = {"auto": True, "name": "", "rule": "", "offset_min": 480}
        self.seq = 0
        self.logs = []
        self.mseq, self.messages = 0, []
        self.log("I", "boot", "NamiBridge32 %s (mock), ESP32, restart reason: power_on" % self.version)
        if normal:
            self.log("I", "wifi", "got IP %s, RSSI -58 dBm" % self.home_ip())
            self.log("I", "mqtt", "connected to 192.0.2.10:1883")
            self.some_messages()
        else:
            self.log("I", "wifi", "setup hotspot up, its name ends in %s" % BRIDGE_ID)

    def home_ip(self):
        return "127.0.0.1:%d" % self.port

    def topic(self):
        return self.mqtt["topic"] or TOPIC_DEFAULT

    def log(self, lv, tag, msg):
        with self.lock:
            self.seq += 1
            line = {"seq": self.seq, "t": time.strftime("%H:%M:%S"), "lv": lv, "tag": tag, "msg": msg}
            self.logs.append(line)
            del self.logs[:-400]

    def message(self, came=False, topic="", msg="", retained=False, anew=False):
        """One that MQTT brought or took; or the bridge was started anew."""
        with self.lock:
            if anew:
                self.mseq, self.messages = 0, []
                return
            self.mseq += 1
            self.messages.append({"seq": self.mseq, "t": time.strftime("%H:%M:%S"), "in": came, "retained": retained, "topic": topic, "msg": msg})
            del self.messages[:-250]

    def some_messages(self):
        """What a connection begins with, and somebody who means no good."""
        dt = self.mqtt["topic"] or TOPIC_DEFAULT
        self.message(False, "tele/%s/LWT" % dt, "Online", True)
        self.message(False, "tele/%s/INFO1" % dt, '{"Info1":{"Module":"NamiBridge32","Version":"%s"}}' % self.version)
        self.message(True, "cmnd/%s/ZbSend" % dt, '{"Device":"日光室燈","Send":{"Power":1}}')
        self.message(False, "stat/%s/RESULT" % dt, '{"ZbSend":"Done"}')
        self.message(False, "tele/日光室燈/SENSOR", '{"ZbReceived":{"0x1A03":{"Device":"0x1A03","Name":"日光室燈","Power":1,"Endpoint":1,"LinkQuality":120}}}')
        self.message(False, "Door/Contact", "1", True)
        self.message(False, "Old Door/Contact", "", True)
        self.message(True, "cmnd/%s/<img src=x onerror=window.bad=1>" % dt, "<script>window.bad=1</script>\ufffd " + "ab " * 339 + "…", True)

    # ---- bridge ------------------------------------------------------------------

    # ---- usage statistics (docs/usage-statistics.md): nothing leaves this mock ----

    def usage_reset(self):
        pick = self.sc["usage"]
        self.usage = {"share": {"on": True, "off": False}.get(pick), "seen": pick in ("unanswered", "on", "off")}
        self.usage_id = "1804289383.846930886" if pick == "on" else None
        self.usage_sent = int(now()) - 7200 if pick == "on" else None
        self.usage_ready_at = now() + (15 if pick == "checking" else 0)

    def usage_info(self):
        if self.sc["usage"] == "none":
            return None
        return dict(self.usage) if now() >= self.usage_ready_at else {"ready": False}

    def usage_view(self, home):
        """What the bridge would send now, made from the home it has."""
        zigbee = self.sc["board"] != "zbgw03"
        count = {}
        for d in home.devices.values():
            has = lambda c: any(c in e.get("in", []) for e in d["eps"])  # noqa: E731
            kind = "lamp" if has(8) else "curtain" if has(258) else "switch" if has(6) else "climate" if has(1026) else "door" if has(1280) else "remote"
            via = "wifi" if d.get("lan") else "bluetooth" if d.get("ble") else "zigbee"
            key = (via, kind) + ((d.get("manuf") or "unknown", d.get("model") or "unknown") if via == "zigbee" else (None, None))
            count[key] = count.get(key, 0) + 1
        models = [{"via": k[0], "kind": k[1], "maker": k[2], "model": k[3], "devices": n}
                  for k, n in sorted(count.items(), key=lambda x: (-x[1], [y or "" for y in x[0]]))][:48]
        on = 1 if self.usage_id else 0
        report = {
            "schema": 1, "report": "daily", "id": self.usage_id, "firmware": self.version, "official": True,
            "board": self.sc["board"] if self.sc["board"] != "cable" else "zbgw03", "channel": "stable", "layout": "single", "psram": zigbee,
            "network": "wifi", "zigbee": "online", "radio": "Z-Stack 20250321" if zigbee else "EmberZNet 9.1.2.0", "bluetooth": zigbee, "mqtt": True,
            "uptime_h": 17, "restarts": {"power": 0, "planned": on, "rollback": 0, "low_voltage": 0, "crash": on, "watchdog": 0, "zigbee": 0, "other": 0},
            "crash_after_h": 30 if on else None, "crash_at": "400d8b2e 400d91c4 40085a10" if on else None,
            "triggers": 3, "links": 1, "zigbee_groups": 1, "circuits": 0, "devices": len(home.devices), "models": models,
        }
        return dict(self.usage, host="namibridge32.ctsite.cc", last_sent=self.usage_sent, report=report)

    def installing(self):
        """The end of an installation: it restarts by itself soon after it was asked."""
        if self.sc["flash"] != "finishing" or self.slots == 2:
            return False
        if not self.finishing:
            self.finishing = now()
            threading.Timer(3, lambda: self.restart("update", then=lambda: setattr(self, "slots", 2), down_s=6)).start()
        return True

    def info(self, via, session):
        usage = self.usage_info() if session and via == "home" else None
        return {
            **({"usage": usage} if usage else {}), **({"finishing": True} if self.installing() else {}),
            "product": "NamiBridge32", "version": self.version, "bridge_id": BRIDGE_ID, "hostname": self.hostname,
            "mode": self.mode, "admin": self.admin, "session": session, "via": via, "lang": self.lang,
            "features": ["devices_wait"] * (self.sc["waits"] != "no") + [x for x in {"zbbpro": FULL + ["move", "tasmota", "znp", "ha"], "mr5u": FULL + ["ethernet", "repeater", "mg24", "ezsp", "ha", "thread"] + ["homekit", "matter"] * (self.sc["smart"] != "none"),
                                     "zbgw03": [x for x in FULL if x not in ("bluetooth", "lamps", "around", "mqtt_log")] + ["ethernet", "repeater", "tasmota", "ezsp", "ha"],
                                     "cable": ["ethernet", "bluetooth", "lamps", "repeater", "tasmota", "ezsp"]}[self.sc["board"]]
                         + ["keys"] * (self.sc["keys"] == "on" and self.sc["board"] in WHOLE) + ["device_updates"] * (self.sc["updates"] == "on") + ["relay"] * (self.sc["relay"] != "off" and self.sc["board"] != "cable")
                         if self.sc["bluetooth"] == "yes" or x not in ("bluetooth", "lamps", "around")],
        }

    def wifi_info(self):
        """The station's side, as nb_net_info_json() reports it."""
        joined = self.net_ssid is not None
        rssi = -58 - random.randint(0, 3) if joined else None
        return {"ssid": self.net_ssid, "rssi": rssi, "rssi_level": ("good" if rssi >= -60 else "fair") if joined else None,
                "channel": 6 if joined else None, "bssid": "02:00:00:a1:b2:c3" if joined else None,
                "hostname": self.hostname, "ip": self.home_ip() if joined else None,
                "netmask": "255.255.255.0" if joined else None, "gateway": "192.0.2.1" if joined else None,
                "dns": "192.0.2.1" if joined else None, "hotspot": self.mode == "setup",
                "route": "wifi" if joined else None, "wifi_ip": self.home_ip() if joined else None,
                "ethernet": None if self.sc["board"] == "zbbpro" else {"link": False, "ip": None}}

    def bridge_view(self):
        m = self.mqtt
        on = m["enabled"] and m["host"]
        return {
            "version": self.version, "idf": "v6.1.1", "build_time": "Dec 18 2026 21:04:17", "chip": "ESP32-S3" if self.sc["board"] == "mr5u" else "ESP32", "cores": 2,
            "flash_mb": 16 if self.sc["board"] == "mr5u" else 4, "psram": self.sc["board"] == "mr5u", "heap_free": 151552 - random.randint(0, 4096), "heap_min": 118784,
            "heap_largest": 61440, "uptime_s": int(now() - self.started), "longest_ms": 64, "reset_reason": self.reset_reason,
            "board": "ZB-GW03", "network": dict(self.wifi_info(), mac=MAC),
            "mqtt": {"state": m["state"] if m["enabled"] else "off", "error": m["error"],
                     "client_id": self.topic() if on else None},
        }

    def network_view(self):
        """GET /api/network, as nb_net_network_json() builds it."""
        w = self.wifi_info()
        return {"hostname": self.hostname, "default_hostname": HOSTNAME, "ipv4": dict(self.ipv4),
                "current": {k: w[k] for k in ("ip", "netmask", "gateway", "dns")} if w["ip"] else None}

    def tz_view(self, place):
        """The clock's zone, its next change, and the day at the bridge's
        place, as the firmware works them out."""
        o, t = dict(self.tz), int(now())
        name = o["name"] if o["name"] else "Asia/Taipei"
        try:
            zone = ZoneInfo(name)
        except Exception:
            zone = datetime.timezone(datetime.timedelta(minutes=o["offset_min"]))
        off = lambda at: int(datetime.datetime.fromtimestamp(at, zone).utcoffset().total_seconds() // 60)
        o.update(offset_min=off(t), now=t)
        for day in range(1, 367):
            lo, hi = t + (day - 1) * 86400, t + day * 86400
            if off(hi) != off(t):
                while hi - lo > 1:
                    mid = (lo + hi) // 2
                    lo, hi = (mid, hi) if off(mid) == off(t) else (lo, mid)
                o["change"] = {"at": hi, "offset_min": off(hi)}
                break
        if place:
            o["place"] = place
            day = sun(place["lat"], place["lon"], t, off(t))
            if day:
                o["sunrise"], o["sunset"] = day
        return o

    def finish(self):
        self.mode = "normal"
        self.log("I", "http", "setup finished")
        self.log("I", "wifi", "setup hotspot turns off in 300 s")

    # ---- simulated restarts -------------------------------------------------

    def restart(self, reason, then=None, down_s=4):
        """Goes away for a few seconds like a real restart, then comes back.
        The log lives in RAM, so it starts over."""
        def run():
            time.sleep(0.5)
            with self.lock:
                self.down_until = now() + down_s
            time.sleep(down_s)
            with self.lock:
                if self.sc["sessions"] == "drop":
                    self.sessions = {}
                self.started = now()
                self.reset_reason = reason
                self.seq = 0
                self.logs = []
                self.mseq, self.messages = 0, []
                if then:
                    then()
                self.log("I", "boot", "NamiBridge32 %s (mock), ESP32, restart reason: %s" % (self.version, reason))
        threading.Thread(target=run, daemon=True).start()

    def is_down(self):
        return now() < self.down_until

    # ---- background activity ---------------------------------------------------

    def ticker(self):
        n = 0
        while True:
            time.sleep(0.5)
            n += 1
            if self.is_down():
                continue
            with self.lock:
                if n % 60 == 0:
                    self.log("I", "mqtt", "tele STATE sent") if self.mqtt["state"] == "connected" else None


HOST_RE = re.compile(r"^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$", re.I)
TOPIC_RE = re.compile(r"^[A-Za-z0-9_-]{1,32}$")
TZ_RULE_RE = re.compile(r"^[A-Za-z0-9<>+\-,.:/]{1,63}$")
TZ_NAME_RE = re.compile(r"^[A-Za-z0-9/_+\-]{1,47}$")


def is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def is_num(v):
    """A JSON number, as cJSON_IsNumber sees it: not true or false."""
    return isinstance(v, (int, float)) and not isinstance(v, bool)


def ipv4(s):
    """A dotted IPv4 address as a number, or None."""
    if not isinstance(s, str) or not re.fullmatch(r"\d{1,3}(\.\d{1,3}){3}", s):
        return None
    parts = [int(p) for p in s.split(".")]
    return None if max(parts) > 255 else parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3]


def static_ok(ip, mask, gw, dns):
    """netr_static_ok: a /8 to /30 mask, an address and a gateway inside
    it, none of them on the hotspot's 192.168.4.0/24."""
    inv = ~mask & 0xFFFFFFFF
    if inv & (inv + 1) or not 0xFF000000 <= mask <= 0xFFFFFFFC:
        return False
    net = ip & mask
    bcast = net | inv
    if ip in (net, bcast, 0) or gw & mask != net or gw in (net, bcast, ip):
        return False
    return not any(a is not None and a & 0xFFFFFF00 == 0xC0A80400 for a in (ip, gw, dns or None))


def sun(lat, lon, utc, off):
    """nb_sun.c in Python: minutes after midnight, or None at the poles."""
    r = math.pi / 180
    day = (utc + off * 60) // 86400 - 10957
    noon = day - lon / 360
    m = (357.5291 + 0.98560028 * noon) % 360
    c = 1.9148 * math.sin(m * r) + 0.02 * math.sin(2 * m * r)
    l = (m + c + 180 + 102.9372) % 360
    transit = noon + 0.0053 * math.sin(m * r) - 0.0069 * math.sin(2 * l * r)
    sin_d = math.sin(l * r) * math.sin(23.4397 * r)
    cos_w = (math.sin(-0.833 * r) - math.sin(lat * r) * sin_d) / (math.cos(lat * r) * math.sqrt(1 - sin_d ** 2))
    if not -1 < cos_w < 1:
        return None
    mid, w = (transit - day) * 1440 + 720 + off, math.acos(cos_w) / r * 4
    return round(mid - w) % 1440, round(mid + w) % 1440


def tz_offset(rule):
    """Minutes east of UTC from a POSIX rule's standard time ("CST-8" is
    480), ignoring daylight saving; None when it has no offset."""
    m = re.match(r"^(?:[A-Za-z]{3,}|<[^>]+>)([+-]?)(\d{1,2})(?::(\d{2}))?", rule)
    if not m:
        return None
    mins = int(m.group(2)) * 60 + int(m.group(3) or 0)
    return mins if m.group(1) == "-" else -mins


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    server_version = "NamiBridge32-mock"
    sys_version = ""

    def log_message(self, fmt, *args):
        if self.server.verbose:
            sys.stderr.write("%s %s\n" % (self.address_string(), fmt % args))

    @property
    def b(self):
        return self.server.bridge

    # ---- plumbing ----------------------------------------------------------

    def via(self):
        v = self.b.sc["via"]
        if v != "auto":
            return v
        host = (self.headers.get("Host") or "").split(":")[0]
        return "hotspot" if host == "localhost" else "home"

    def cookie(self):
        for part in (self.headers.get("Cookie") or "").split(";"):
            k, _, v = part.strip().partition("=")
            if k == "nb_session" and v in self.b.sessions:
                self.b.sessions[v] = now()
                return v
        return None

    def session(self):
        """Signed in: a session cookie, or, on a bridge whose password was
        declined, any request from the home network (web_signed_in)."""
        if self.b.admin == "declined":
            return self.via() != "hotspot"
        return self.cookie() is not None

    def json_body(self):
        try:
            d = json.loads(self._body or b"{}")
        except ValueError:
            return None
        return d if isinstance(d, dict) else None

    def send(self, code, data=None, ctype="application/json", headers=None):
        if isinstance(data, (dict, list)):
            raw = json.dumps(data, ensure_ascii=False).encode("utf-8")
        elif isinstance(data, str):
            raw = data.encode("utf-8")
        else:
            raw = data or b""
        self.send_response(code)
        self.send_header("Content-Type", ctype + ("; charset=utf-8" if ctype.startswith(("application/json", "text/")) else ""))
        self.send_header("Content-Length", str(len(raw)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Nami-Version", self.server.bridge.version)
        if self.session():
            self.send_header("X-Nami-Update", self._update())
        for k, v in (headers or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(raw)

    def err(self, code, error, **extra):
        d = {"error": error}
        d.update(extra)
        self.send(code, d)

    def page(self):
        self.server.rebuild_if_changed()
        raw = (DIST / "index.html.gz").read_bytes()
        self.send(200, raw, "text/html", {"Content-Encoding": "gzip"})

    # ---- dispatch ----------------------------------------------------------

    def do_HEAD(self):
        self.route("GET")

    def do_GET(self):
        self.route("GET")

    def do_POST(self):
        self.route("POST")

    def do_PUT(self):
        self.route("PUT")

    def do_PATCH(self):
        self.route("PATCH")

    def do_DELETE(self):
        self.route("DELETE")

    def do_OPTIONS(self):
        self.send(204, b"", headers={"Access-Control-Allow-Origin": "*"})

    # (method, path pattern, handler, access), as the firmware's ROUTES and
    # check_access (components/nb_web/src/nb_web_api.c) have them:
    #   open        anyone; some handlers refuse the hotspot themselves
    #   session     a session (401 login_required)
    #   setup_open  open in setup mode; a session after it
    #   setup_only  setup mode only (403 setup_finished): a hotspot client or a session
    #   wifi        hotspot clients during setup (403 hotspot_only from home); a session after it
    ROUTES = [
        ("GET", r"/api/info", "get_info", "open"),
        ("GET", r"/api/reach", "get_reach", "open"),
        ("GET", r"/api/lang", "get_lang", "open"),
        ("PUT", r"/api/lang", "put_lang", "setup_open"),
        ("PUT", r"/api/time", "put_time", "setup_open"),
        ("POST", r"/api/wifi/scan", "post_wifi_scan", "wifi"),
        ("GET", r"/api/wifi/scan", "get_wifi_scan", "wifi"),
        ("POST", r"/api/wifi/connect", "post_wifi_connect", "wifi"),
        ("GET", r"/api/wifi/status", "get_wifi_status", "wifi"),
        ("POST", r"/api/setup/finish", "post_setup_finish", "setup_only"),
        ("POST", r"/api/admin/password", "post_admin_password", "open"),
        ("POST", r"/api/admin/decline", "post_admin_decline", "open"),
        ("DELETE", r"/api/admin/password", "delete_admin_password", "session"),
        ("POST", r"/api/login", "post_login", "open"),
        ("POST", r"/api/logout", "post_logout", "open"),
        ("GET", r"/api/bridge", "get_bridge", "session"),
        ("POST", r"/api/restart", "post_restart", "session"),
        ("GET", r"/api/logs", "get_logs", "session"),
        ("GET", r"/api/mqtt", "get_mqtt", "session"),
        ("PUT", r"/api/mqtt", "put_mqtt", "session"),
        ("GET", r"/api/firmware", "get_firmware", "session"),
        ("PUT", r"/api/firmware/source", "put_firmware_source", "session"),
        ("PUT", r"/api/firmware/channel", "put_firmware_channel", "session"),
        ("POST", r"/api/firmware/rescue", "post_firmware_rescue", "session"),
        ("POST", r"/api/firmware/split", "post_firmware_split", "session"),
        ("POST", r"/api/firmware/check", "post_firmware_check", "session"),
        ("POST", r"/api/firmware/install", "post_firmware_install", "session"),
        ("POST", r"/api/firmware/upload", "post_firmware_upload", "session"),
        ("POST", r"/api/factory-reset", "post_factory_reset", "session"),
        ("GET", r"/api/network", "get_network", "session"),
        ("PUT", r"/api/network", "put_network", "session"),
        ("GET", r"/api/timezone", "get_timezone", "session"),
        ("PUT", r"/api/timezone", "put_timezone", "session"),
        ("GET", r"/api/usage", "get_usage", "session"),
        ("PUT", r"/api/usage", "put_usage", "session"),
    ]

    def route(self, method):
        url = urlsplit(self.path)
        path = url.path
        n = int(self.headers.get("Content-Length") or 0)
        # Read once here, so an early error answer never leaves the body in
        # the connection for the next request to trip over.
        self._body = self.rfile.read(n) if n > 0 else b""
        if self.b.is_down() and not path.startswith("/api/mock"):
            return self.vanish()
        if not path.startswith("/api/"):
            return self.page()
        if path.startswith("/api/mock"):
            return self.mock(method, path, url.query)
        if method != "GET" and self.headers.get("X-Nami") != "1":
            return self.err(403, "csrf")
        if re.match(r"/api/(zigbee|devices|map|rules|groups|drivers|bluetooth|yeelight|restarts|relays|thread|home)\b", path):
            with self.b.lock:
                if not self.allowed("session"):
                    return
            self.server.home.places = {"yes": 2, "full": 0, "no": None}[self.b.sc["waits"]]
            status, data = self.server.home.request(method, path[5:], parse_qs(url.query), self._body)
            if "wait=" in url.query:    # much may have happened meanwhile
                if self.b.is_down():
                    return self.vanish()
                with self.b.lock:
                    if not self.allowed("session"):
                        return
            self.send(status, data)
            if re.match(r"/api/(zigbee(/move)?|home(/pairing)?)$", path) and method != "GET" and data.get("restart"):
                self.b.restart("restart")
            return
        known = False
        for m, pattern, name, access in self.ROUTES:
            match = re.fullmatch(pattern, path)
            if not match:
                continue
            known = True
            if m != method:
                continue
            with self.b.lock:
                if self.allowed(access):
                    getattr(self, name)(*[unquote(g) for g in match.groups()], query=parse_qs(url.query))
            return
        self.err(405 if known else 404, "bad_method" if known else "not_found")

    def vanish(self):
        """Acts like a bridge that is restarting: no answer at all."""
        self.close_connection = True
        try:
            self.connection.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def allowed(self, access):
        setup, hotspot = self.b.mode == "setup", self.via() == "hotspot"
        if access == "open":
            return True
        if access == "setup_only" and not setup:
            self.err(403, "setup_finished")
            return False
        if access == "wifi" and setup and not hotspot:
            self.err(403, "hotspot_only")
            return False
        if (access in ("setup_open", "wifi") and setup) or (access == "setup_only" and hotspot):
            return True
        if not self.session():
            self.err(401, "login_required")
            return False
        return True

    # ---- mock control --------------------------------------------------------

    def mock(self, method, path, query):
        b = self.b
        if path == "/api/mock/message":
            b.message(**json.loads(self._body))
            return self.send(200, {})
        if path == "/api/mock/home":
            self.server.home.poke(json.loads(self._body))
            return self.send(200, {})
        if path == "/api/mock/reset":
            with b.lock:
                b.reset()
            return self.send(200, {"scenario": b.sc, "reset": True})
        changes = {}
        if method == "GET":
            changes = {k: v[-1] for k, v in parse_qs(query).items()}
        elif method == "POST":
            changes = self.json_body() or {}
        bad = {k: v for k, v in changes.items() if k not in SCENARIOS or v not in SCENARIOS[k][0]}
        if bad:
            return self.send(400, {"error": "bad_scenario", "bad": bad,
                                   "choices": {k: v[0] for k, v in SCENARIOS.items()}})
        with b.lock:
            b.sc.update(changes)
            if {"mode", "admin"} & set(changes):
                b.reset()
            if "usage" in changes:
                b.usage_reset()
            if "flash" in changes:
                b.slots, b.finishing = 2 if b.sc["flash"] == "new" else 1, 0
        print("mock: scenario %s" % fmt_scenario(b.sc))
        return self.send(200, {"scenario": b.sc, "choices": {k: v[0] for k, v in SCENARIOS.items()}})

    # ---- common ---------------------------------------------------------------

    def get_info(self, query):
        self.send(200, {**self.b.info(self.via(), self.session()), **({"update": self._update() or None, "role": self.server.home.role()} if self.session() else {})})

    def get_reach(self, query):
        b, via = self.b, self.via()
        # Pretend the phone needs a few seconds to switch networks.
        if via == "home" and b.mode == "setup" and now() - b.joined_at < 6:
            via = "hotspot"
        self.send(200, {"via": via, "product": "NamiBridge32", "name": b.hostname.removesuffix(".local"), "version": b.version},
                  headers={"Access-Control-Allow-Origin": "*"})

    def get_lang(self, query):
        self.send(200, {"lang": self.b.lang})

    def put_lang(self, query):
        d = self.json_body()
        # Any well-formed tag, as the firmware stores it.
        lang = d.get("lang", 0) if d is not None else 0
        if not (lang is None or (isinstance(lang, str) and i18n.CODE_RE.match(lang) and len(lang) <= i18n.CODE_MAX)):
            return self.err(400, "bad_request")
        self.b.lang = lang
        self.send(200, {})

    def put_time(self, query):
        """The browser's clock and time zone, sent by the page. The clock
        counts only until the bridge has its own from the internet; the
        zone only while it is set to follow the browser."""
        b, d = self.b, self.json_body()
        if d is None:
            return self.err(400, "bad_request")
        if is_num(d.get("now")) and d["now"] >= 1700000000 and b.net_ssid is None and not b.clock_set:
            b.clock_set = True
            b.log("I", "boot", "Clock set from the browser")
        off, rule = d.get("tz_offset_min"), d.get("tz_rule")
        if is_num(off) and b.tz["auto"]:
            name = d.get("tz_name") if isinstance(d.get("tz_name"), str) and TZ_NAME_RE.match(d["tz_name"]) else ""
            if isinstance(rule, str) and TZ_RULE_RE.match(rule):
                b.tz.update(name=name, rule=rule, offset_min=tz_offset(rule) if tz_offset(rule) is not None else int(off))
            elif -14 * 60 <= off <= 14 * 60:
                b.tz.update(name="", rule="", offset_min=int(off))
        self.send(200, {})

    # ---- Wi-Fi ---------------------------------------------------------------------

    def post_wifi_scan(self, query):
        b = self.b
        b.scan["scanning"] = True

        def done():
            with b.lock:
                b.scan = {"scanning": False, "networks": [dict(n, rssi=n["rssi"] - random.randint(0, 3)) for n in NETWORKS]}
        later(1.6, done)
        self.send(202, {})

    def get_wifi_scan(self, query):
        self.send(200, self.b.scan)

    def post_wifi_connect(self, query):
        d = self.json_body()
        if not d or not isinstance(d.get("ssid"), str) or not d["ssid"] or not isinstance(d.get("password", ""), str):
            return self.err(400, "bad_request")
        b, outcome = self.b, self.b.sc["wifi"]
        change = b.mode == "normal"
        if change:
            # Change Network: the bridge leaves its network for a few
            # seconds; the password "wrongpass" fails, anything else joins.
            outcome = "wrong_password" if d.get("password") == "wrongpass" else "ok"
            b.down_until = now() + 3
        b.wifi = {"phase": "joining", "error": None, "ssid": d["ssid"], "ip": None, "hostname": b.hostname}
        b.log("I", "wifi", "joining %s" % d["ssid"])

        def step1():
            with b.lock:
                if outcome in ("wrong_password", "not_found"):
                    b.wifi.update(phase="failed", error=outcome)
                    b.log("W", "wifi", "join failed: %s" % outcome)
                else:
                    later(1.4, step2)

        def step2():
            with b.lock:
                if outcome == "no_ip":
                    b.wifi.update(phase="failed", error="no_ip")
                    b.log("W", "wifi", "no DHCP lease after 30 s")
                else:
                    b.wifi.update(phase="joined", ip=b.home_ip())
                    b.joined_at = now()
                    b.net_ssid = b.wifi["ssid"]
                    b.log("I", "wifi", "got IP %s, RSSI -58 dBm" % b.home_ip())
        later(1.8, step1)
        self.send(202, {})

    def get_wifi_status(self, query):
        self.send(200, self.b.wifi)

    def post_setup_finish(self, query):
        b = self.b
        if b.admin == "unset":
            return self.err(409, "no_password")
        if b.mode == "setup":
            b.finish()
        self.send(200, {})

    # ---- admin -----------------------------------------------------------------

    def new_session(self):
        sid = os.urandom(16).hex()
        b = self.b
        b.sessions[sid] = now()
        while len(b.sessions) > 4:
            del b.sessions[min(b.sessions, key=b.sessions.get)]
        return {"Set-Cookie": "nb_session=%s; Path=/; HttpOnly; SameSite=Strict; Max-Age=604800" % sid}

    def post_admin_password(self, query):
        b, d = self.b, self.json_body() or {}
        if b.admin == "set":
            return self.err(409, "password_set")
        # During setup the hotspot is open to anyone in range: the password
        # is created on the home network. After setup, from either side.
        if b.mode == "setup" and self.via() == "hotspot":
            return self.err(403, "home_network_only")
        pw = d.get("password")
        if not isinstance(pw, str) or len(pw) < 8 or len(pw.encode("utf-8", "replace")) > 128:
            return self.err(400, "bad_request")
        b.admin, b.admin_password = "set", pw
        b.log("I", "http", "Admin password set")
        self.send(200, {}, headers=self.new_session())

    def post_admin_decline(self, query):
        b = self.b
        if b.admin == "set":
            return self.err(409, "password_set")
        if self.via() == "hotspot":
            return self.err(403, "home_network_only")
        b.admin = "declined"
        b.sessions.clear()
        b.log("W", "http", "Going without an admin password")
        self.send(200, {})

    def delete_admin_password(self, query):
        b = self.b
        if b.admin != "set":
            return self.err(409, "no_password")
        if self.via() == "hotspot":
            return self.err(403, "home_network_only")
        if not self.check_password(self.json_body() or {}):
            return
        b.admin, b.admin_password = "declined", None
        b.sessions.clear()
        b.log("W", "http", "admin password removed")
        self.send(200, {})

    def check_password(self, d):
        """The admin password, counted toward the sign-in limit."""
        b = self.b
        if b.failed_logins >= 5:
            self.err(429, "too_many_attempts", retry_s=30)
            return False
        if b.admin_password is None or d.get("password") != b.admin_password:
            b.failed_logins += 1
            if b.failed_logins >= 5:
                later(30, lambda: setattr(b, "failed_logins", 0))
            b.log("W", "http", "wrong admin password")
            self.err(403, "wrong_password")
            return False
        b.failed_logins = 0
        return True

    def post_login(self, query):
        if self.check_password(self.json_body() or {}):
            self.send(200, {}, headers=self.new_session())

    def post_logout(self, query):
        sid = self.cookie()
        if sid:
            self.b.sessions.pop(sid, None)
        self.send(200, {}, headers={"Set-Cookie": "nb_session=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0"})

    # ---- bridge ------------------------------------------------------------------------

    def get_bridge(self, query):
        view = self.b.bridge_view()
        if self.server.home.wired:
            view["network"].update(route="ethernet", ethernet={"link": True, "ip": view["network"]["ip"]})
        self.send(200, view)

    def get_network(self, query):
        self.send(200, self.b.network_view())

    def put_network(self, query):
        """The bridge's name and IPv4 settings, both optional; both are
        checked before either changes."""
        b, d = self.b, self.json_body()
        if d is None:
            return self.err(400, "bad_request")
        h, v4 = d.get("hostname"), d.get("ipv4")
        if h is not None and (not isinstance(h, str) or not HOST_RE.match(h)):
            return self.err(400, "bad_hostname")
        if "ipv4" in d and not isinstance(v4, dict):
            return self.err(400, "bad_request")
        if v4 is not None:
            mode = v4.get("mode")
            if mode == "static":
                ip, mask, gw = (ipv4(v4.get(k)) for k in ("ip", "netmask", "gateway"))
                dns = ipv4(v4.get("dns")) if v4.get("dns") else 0
                if None in (ip, mask, gw, dns) or not static_ok(ip, mask, gw, dns):
                    return self.err(400, "bad_address")
                b.ipv4 = {"mode": "static", "ip": v4["ip"], "netmask": v4["netmask"], "gateway": v4["gateway"],
                          "dns": v4.get("dns") or ""}
            elif mode == "dhcp":
                b.ipv4 = {"mode": "dhcp", "ip": "", "netmask": "", "gateway": "", "dns": ""}
            else:
                return self.err(400, "bad_address")
            b.log("I", "wifi", "IPv4: %s" % (b.ipv4["ip"] if mode == "static" else "automatic (DHCP)"))
        if "hostname" in d:
            b.hostname = h or HOSTNAME
            b.wifi["hostname"] = b.hostname
            b.log("I", "wifi", "Host name %s.local" % b.hostname)
        self.send(200, b.network_view())

    def get_timezone(self, query):
        self.send(200, self.b.tz_view(self.server.home.rules.get("place")))

    def put_timezone(self, query):
        """Follow the browser's zone (auto), or a POSIX rule of one's own;
        and the bridge's place."""
        b, d, rules = self.b, self.json_body() or {}, self.server.home.rules
        auto, place = d.get("auto"), d.get("place")
        if (auto is None and place is None) or not (auto is None or isinstance(auto, bool)):
            return self.err(400, "bad_request")
        if auto is False:
            name, rule = d.get("name"), d.get("rule")
            name = name if isinstance(name, str) else ""
            if not (isinstance(rule, str) and TZ_RULE_RE.match(rule)) or (name and not TZ_NAME_RE.match(name)):
                return self.err(400, "bad_request")
            off = tz_offset(rule)
            b.tz.update(name=name, rule=rule, offset_min=off if off is not None else 0)
            b.log("I", "wifi", "Time zone %s" % (name or rule))
        if auto is not None:
            b.tz["auto"] = auto
        if place is not None:
            if not (is_num(place.get("lat")) and is_num(place.get("lon")) and abs(place["lat"]) <= 90 and abs(place["lon"]) <= 180):
                return self.err(400, "place")
            rules["place"] = place
        self.send(200, b.tz_view(rules.get("place")))

    def get_usage(self, query):
        if not self.b.usage_info() or "ready" in self.b.usage_info():
            return self.err(404, "not_supported")
        self.send(200, self.b.usage_view(self.server.home))

    def put_usage(self, query):
        b, d = self.b, self.json_body() or {}
        share, seen = d.get("share"), d.get("seen")
        if not ("share" in d or "seen" in d) or not isinstance(share, (bool, type(None))) or ("seen" in d and seen is not True):
            return self.err(400, "bad_request")
        if share is not None and b.sc["usage_save"] == "fail":
            return self.err(500, "storage")
        b.usage["seen"] = True
        if share is not None and share is not b.usage["share"]:
            b.usage["share"] = share
            b.usage_id = "%d.%d" % (random.randint(1, 2**31 - 1), random.randint(1, 2**31 - 1)) if share else None
            b.usage_sent = None
        self.get_usage(query)

    def get_logs(self, query):
        try:
            since = int((query.get("since") or ["0"])[-1])
        except ValueError:
            return self.err(400, "bad_request")
        m = self.b.mqtt
        on = {"mqtt": m["state"]} if m["enabled"] and "mqtt_log" in self.b.info("home", True)["features"] else {}
        of = self.b.messages if on and (query.get("of") or [""])[-1] == "mqtt" else [] if query.get("of") else self.b.logs
        since = since if of and since <= of[-1]["seq"] else 0   # from before a restart
        self.send(200, {**on, "lines": [x for x in of if x["seq"] > since]})

    def post_restart(self, query):
        self.b.log("I", "boot", "restart requested from the settings page")
        self.b.restart("restart")
        self.send(202, {})

    def post_factory_reset(self, query):
        b, d = self.b, self.json_body() or {}
        if str(d.get("bridge_id") or "").upper() != BRIDGE_ID:
            return self.err(400, "bad_confirm")
        if b.admin == "set" and not self.check_password(d):
            return
        b.log("W", "http", "Every setting will be erased")
        b.sessions.clear()

        def erased():
            # As right after installing: setup mode, nothing saved.
            b.sc.update(mode="setup", admin="unset")
            b.reset()
            b.seq, b.logs = 0, []  # the restart logs its own boot line
        b.restart("power_on", erased)
        self.send(202, {})

    # ---- MQTT --------------------------------------------------------------------------

    def mqtt_view(self):
        m = self.b.mqtt
        return {"enabled": m["enabled"], "host": m["host"], "port": m["port"], "user": m["user"],
                "password": {"set": m["password_set"]}, "topic": self.b.topic(), "topic_default": TOPIC_DEFAULT,
                "telemetry_s": m["telemetry_s"], "unsent": 0, "queued_max": 1290, "free_min": 58312,
                "state": m["state"] if m["enabled"] else "off", "error": m["error"] if m["enabled"] else None,
                **({"ha_discovery": m["ha_discovery"]} if self.b.sc["board"] != "cable" else {})}

    def get_mqtt(self, query):
        self.send(200, self.mqtt_view())

    def put_mqtt(self, query):
        b, d = self.b, self.json_body()
        if d is None:
            return self.err(400, "bad_request")
        m = b.mqtt
        host = d.get("host", m["host"])
        if not isinstance(host, str) or len(host.encode()) >= 64 or "/" in host:
            return self.err(400, "bad_host")
        port = d.get("port", m["port"])
        if not is_int(port) or not 1 <= port <= 65535:
            return self.err(400, "bad_port")
        for k in ("user", "password"):
            if d.get(k) is not None and (not isinstance(d[k], str) or len(d[k].encode()) >= 64):
                return self.err(400, "bad_request")
        # Null, empty or the default: follow the default.
        topic = d.get("topic", m["topic"])
        if topic in ("", TOPIC_DEFAULT):
            topic = None
        if topic is not None and (not isinstance(topic, str) or not TOPIC_RE.match(topic)):
            return self.err(400, "bad_topic")
        tele = d.get("telemetry_s", m["telemetry_s"])
        if not is_int(tele) or not 10 <= tele <= 3600:
            return self.err(400, "bad_request")
        if "ha_discovery" in d and not isinstance(d["ha_discovery"], bool):
            return self.err(400, "bad_request")
        if d.get("enabled", m["enabled"]) and not host:
            return self.err(400, "bad_host")
        for k in ("enabled", "host", "port", "user", "telemetry_s", "ha_discovery"):
            if k in d:
                m[k] = d[k]
        if "topic" in d:
            m["topic"] = topic
        if "password" in d:
            m["password_set"] = d["password"] is not None
        if not m["enabled"]:
            m.update(state="off", error=None)
            b.messages.clear()
            b.log("I", "mqtt", "off")
            return self.send(202, {})
        m.update(state="connecting", error=None)

        def done():
            with b.lock:
                if b.sc["mqtt"] == "error" or m["host"] == "fail":
                    m.update(state="error", error="refused")
                    b.log("E", "mqtt", "connect to %s:%s failed: connection refused" % (m["host"], m["port"]))
                else:
                    m.update(state="connected", error=None)
                    b.log("I", "mqtt", "connected to %s:%s" % (m["host"], m["port"]))
                    b.some_messages()
        later(1.6, done)
        self.send(202, {})

    # ---- firmware ------------------------------------------------------------------------

    def get_firmware(self, query):
        b = self.b
        source = self._source()
        self.send(200, {"version": b.version, "slot": b.slot, "previous": None,
                        "source": re.sub(r"^https?://|/[^/]*\.[^/]*$", "", source) or None,
                        "source_url": source, "source_default": self._own_source(),
                        "channel": b.channel, "channels": ["stable", "beta"] if self._own_source() else [],
                        **({"chip": "ESP32-S3", "build": "mr5u", "layout": "two", "room": 4194304, "rescue": False} if b.sc["board"] == "mr5u" else
                           {"chip": "ESP32", "build": "zbbpro" if b.sc["board"] == "zbbpro" else "zbgw03", "layout": "two" if b.slots == 2 else "single", "room": 1900544, "rescue": b.slots == 1}),
                        "can_split": b.slots == 1 and b.sc["board"] != "mr5u", "tasmota": b.sc["flash"] != "new" and b.sc["board"] != "mr5u",
                        "signed_only": b.signed_only, "ota": dict(b.ota)})

    def _own_source(self):
        return "" if self.b.sc["release"] == "none" else OTA_BETA if self.b.channel == "beta" else OTA_SOURCE

    def _source(self):
        return self.b.source_url or self._own_source()

    def put_firmware_source(self, query):
        doc = self.json_body() or {}
        if isinstance(doc.get("signed_only"), bool):
            self.b.signed_only = doc["signed_only"]
            return self.send(200, {})
        url = doc.get("url")
        if not isinstance(url, str) or (url and not re.match(r"https?://[^/ ]+", url)) or len(url) > 199:
            return self.err(400, "url")
        self.b.source_url = "" if url == self._own_source() else url
        self.b.known, self.b.source_at = False, now()
        self.send(200, {})

    def put_firmware_channel(self, query):
        c = (self.json_body() or {}).get("channel")
        if c not in ("stable", "beta"):
            return self.err(400, "bad_channel")
        if self._ota_busy():
            return self.err(409, "busy")
        self.b.channel, self.b.known, self.b.source_at = c, False, now()
        self.get_firmware(query)

    def post_firmware_rescue(self, query):
        self.b.log("W", "ota", "Starting Tasmota's rescue system")
        self.b.restart("restart", down_s=20)
        self.send(202, {})

    def post_firmware_split(self, query):
        b = self.b
        if b.slots == 2:
            return self.err(409, "not_supported")
        b.log("W", "ota", "Restarting to change to two slots")
        b.restart("update", then=lambda: b.sc["flash"] == "stuck" or setattr(b, "slots", 2), down_s=6)
        self.send(200, {})

    def _ota_busy(self):
        return self.b.ota["phase"] in ("download", "upload", "verify", "restart")

    def _release_notes(self):
        return [l[2:].strip() for l in RELEASE_NOTES.splitlines() if l.startswith("- ")]

    def _release(self):
        return BETA if self.b.channel == "beta" and not self.b.source_url else RELEASE

    def _update(self):
        """A newer version the bridge knows of: from a check, or because it has looked."""
        b, release = self.b, self._release()
        known = b.known or b.sc["looked"] == "yes" and now() - b.source_at > 1 and b.sc["release"] in ("newer", "none") and self._source()
        return release if known and b.version != release else ""

    def post_firmware_check(self, query):
        b, outcome, release = self.b, self.b.sc["release"], self._release()
        if self._ota_busy():
            return self.err(409, "busy")
        if not self._source():
            return self.err(409, "no_source")  # no release source: upload only
        if outcome == "offline":
            return self.err(409, "offline")
        if outcome == "failed":
            b.log("W", "ota", "Release check failed: ESP_ERR_HTTP_CONNECT, HTTP 0")
            return self.err(502, "check_failed")
        if outcome in ("newer", "none") and b.version != release:
            b.log("I", "ota", "Latest release %s, newer than this version" % release)
            b.known = True
            return self.send(200, {"latest": release, "available": True, "notes": self._release_notes()})
        b.log("I", "ota", "Latest release %s" % b.version)
        self.send(200, {"latest": b.version, "available": False, "notes": []})

    def post_firmware_install(self, query):
        b, outcome, release = self.b, self.b.sc["install"], self._release()
        if self._ota_busy():
            return self.err(409, "busy")
        if b.sc["release"] == "offline":
            return self.err(409, "offline")
        if b.sc["release"] not in ("newer", "none") or not self._source() or b.version == release:
            return self.err(502, "check_failed")
        sized = outcome != "nosize"
        b.ota.update(phase="download", pct=0 if sized else None, error=None, version=release)
        b.log("I", "ota", "Downloading version %s" % release)

        def run():
            for pct in range(0, 101, 5):
                time.sleep(0.3)
                with b.lock:
                    if outcome == "download_failed" and pct >= 40:
                        b.ota.update(phase="rejected", pct=None, error="download_failed")
                        b.log("W", "ota", "Install failed: download_failed (ESP_ERR_HTTP_FETCH_HEADER)")
                        return
                    if outcome == "not_newer":
                        b.ota.update(phase="rejected", pct=None, error="not_newer")
                        b.log("W", "ota", "Downloaded image %s is not newer than %s" % (b.version, b.version))
                        return
                    if sized:
                        b.ota["pct"] = pct
            with b.lock:
                b.ota.update(phase="verify", pct=None)
            time.sleep(1.0)
            with b.lock:
                if outcome == "bad_signature":
                    b.ota.update(phase="rejected", pct=None, error="bad_signature")
                    b.log("W", "ota", "Install failed: bad_signature (ESP_ERR_OTA_VALIDATE_FAILED)")
                    return
                b.log("I", "ota", "Version %s downloaded and its signature checked; restarting" % RELEASE)
                b.ota.update(phase="restart", pct=None)

            def swap():
                if outcome == "rollback":
                    b.ota.update(phase="idle", pct=None, error=None, version=None)
                    b.reset_reason = "rollback"
                    b.log("E", "ota", "new firmware didn't start, rolled back")
                else:
                    b.version = RELEASE
                    b.slot = "ota_1" if b.slot == "ota_0" else "ota_0"
                    b.ota.update(phase="done", pct=None, error=None, version=RELEASE)
            b.restart("update", swap)
        threading.Thread(target=run, daemon=True).start()
        self.send(202, {})

    def post_firmware_upload(self, query):
        b, data = self.b, self._body
        outcome = b.sc["upload"]
        if outcome == "auto":
            if not data or data[0] != 0xE9:
                outcome = "not_firmware"
            elif b"CHIP-S3" in data:
                outcome = "wrong_chip"
            elif b"BROKEN" in data:
                outcome = "upload_failed"
            elif b"UNSIGNED" in data:
                outcome = "unsigned" if b.signed_only else "ok"
            elif b"ROLLBACK" in data:
                outcome = "rollback"
            else:
                outcome = "ok"
        if outcome == "busy":
            return self.err(409, "busy")
        b.ota.update(phase="verify", pct=None, error=None)
        if outcome in ("not_firmware", "wrong_chip", "wrong_build", "unsigned", "bad_signature", "upload_failed"):
            b.ota.update(phase="rejected", pct=None, error=outcome)
            b.log("W", "ota", "rejected upload (%d bytes): %s, boot slot unchanged" % (len(data), outcome))
            extra = {"wrong_chip": {"image_chip": "ESP32-S3", "chip": "ESP32"},
                     "wrong_build": {"image_build": "zbbpro", "build": "zbgw03"}}.get(outcome, {})
            return self.send(400, dict({"error": outcome}, **extra))
        b.log("I", "ota", "received %d bytes, restarting into the new firmware" % len(data))

        def swap():
            if outcome == "rollback":
                # The old image starts afresh: idle, with "rollback" as
                # the restart reason.
                b.ota.update(phase="idle", pct=None, error=None)
                b.reset_reason = "rollback"
                b.log("E", "ota", "new firmware didn't start, rolled back")
            else:
                b.version = UPLOADED
                b.slot = "ota_1" if b.slot == "ota_0" else "ota_0"
                b.ota.update(phase="done", pct=None, error=None)
        b.restart("update", swap)
        self.send(200, {})


class Server(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, bridge, verbose):
        super().__init__(addr, Handler)
        self.bridge = bridge
        self.verbose = verbose
        self.built_at = 0
        self.build_lock = threading.Lock()

    def sources_mtime(self):
        files = (list((ROOT / "web" / "src").glob("*")) + list(I18N_SRC.rglob("*.json"))
                 + [ROOT / "tools" / n for n in ("i18n.py", "build_web.py", "shrink_page.mjs")])
        return max((f.stat().st_mtime for f in files), default=0)

    def rebuild_if_changed(self):
        with self.build_lock:
            m = self.sources_mtime()
            if m <= self.built_at and (DIST / "index.html.gz").exists():
                return
            build()
            self.built_at = m


PAGE = []   # what the board's page leaves out


def build():
    r = subprocess.run([sys.executable, "-B", str(ROOT / "tools" / "build_web.py"), "--i18n", str(I18N_SRC),
                        "--out", str(DIST), "--warn-size", "--quick"] + PAGE)
    if r.returncode:
        if not (DIST / "index.html.gz").exists():
            raise SystemExit("mock: build_web.py failed")
        print("mock: build_web.py failed; serving the last good build", file=sys.stderr)


def fmt_scenario(sc):
    return ",".join("%s=%s" % (k, v) for k, v in sc.items() if v != DEFAULTS[k]) or "(defaults)"


def parse_scenario(text):
    sc = dict(DEFAULTS)
    for item in filter(None, (text or "").split(",")):
        k, _, v = item.partition("=")
        k, v = k.strip(), v.strip()
        if k not in SCENARIOS or v not in SCENARIOS[k][0]:
            raise SystemExit("unknown scenario %r; choices:\n%s" % (item, scenario_help()))
        sc[k] = v
    return sc


def scenario_help():
    return "\n".join("  %-9s %-58s %s" % (k, "|".join(v[0]), v[1]) for k, v in SCENARIOS.items())


def main():
    ap = argparse.ArgumentParser(description="A fake NamiBridge32 for web UI work.",
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="scenarios (first value is the default):\n" + scenario_help())
    ap.add_argument("--port", type=int, default=8090)
    ap.add_argument("--bind", default="127.0.0.1", help="address to listen on (default 127.0.0.1)")
    ap.add_argument("--scenario", default="", help="comma-separated key=value pairs, see below")
    ap.add_argument("--home", metavar="URL", help="take the Zigbee side from the bridge at this address")
    ap.add_argument("--still", action="store_true", help="nothing happens in the home by itself (tests)")
    ap.add_argument("-v", "--verbose", action="store_true", help="log every request")
    ap.add_argument("--i18n", default=str(i18n.I18N_DIR),
                    help="language data to build the page from (default: i18n); for example a copy "
                         "made by 'tools/i18n.py pseudo', to spot text that bypasses the string tables")
    args = ap.parse_args()
    global I18N_SRC
    I18N_SRC = Path(args.i18n).resolve()

    sc = parse_scenario(args.scenario)
    bridge = Bridge(sc, args.port)
    server = Server((args.bind, args.port), bridge, args.verbose)
    server.home = Home(args.home, args.still, sc["board"], sc["home"] == "large", sc["keys"] == "on", sc["groups"])
    server.home.with_updates = sc["updates"] == "on"
    server.home.thread_begin(sc["thread"]) if sc["board"] == "mr5u" else None
    server.home.smart = Smart(server.home, sc["smart"]) if sc["board"] == "mr5u" and sc["smart"] != "none" else None
    server.home.with_bluetooth = sc["board"] != "zbgw03" and sc["bluetooth"] == "yes"
    server.home.circuits(sc["circuits"])
    server.home.zigrouters(sc["relay"])
    server.home.lamps_answer = sc["lamp"] != "blocked"
    if sc["lamp"] in ("on", "gone"):
        server.home.lamp_on_lan("00021A2B3C4D5E6F", "Desk lamp", "desklamp", "192.168.1.31", failed=sc["lamp"] == "gone")
    PAGE[:] = ([] if sc["board"] == "mr5u" else ["--without", "thread"]) + ([] if sc["board"] == "mr5u" and sc["smart"] != "none" else ["--without", "home"]) + ([] if sc["board"] == "zbbpro" else ["--without", "move"] if sc["board"] == "mr5u" else ["--without", "move", "--without", "around", "--without", "mqttlog"] if sc["board"] == "zbgw03" else ["--without", "move", "--without", "around", "--without", "topics", "--without", "restarts", "--without", "mqttlog", "--without", "circuits"]) + ([] if sc["keys"] == "on" else ["--without", "keys"]) + ([] if sc["bluetooth"] == "yes" or sc["board"] not in WHOLE else ["--without", "around"]) + ([] if sc["updates"] == "on" else ["--without", "updates"]) + (["--without", "usage"] if sc["usage"] == "none" else [])
    if sc["relay"] == "off" or sc["board"] == "cable":
        PAGE.extend(["--without", "relay"])
    if sc["board"] == "mr5u":     # as its build has it (components/nb_web/CMakeLists.txt)
        PAGE.extend(["--limit", "256"])
    server.rebuild_if_changed()
    threading.Thread(target=bridge.ticker, daemon=True).start()
    sys.stdout.reconfigure(line_buffering=True)
    print("mock: serving on http://localhost:%d (as the setup hotspot) and http://127.0.0.1:%d (as the home network)"
          % (args.port, args.port))
    print("mock: scenario %s; admin password when set: %s" % (fmt_scenario(sc), ADMIN_PASSWORD))
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))  # so that the page's folder goes
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
