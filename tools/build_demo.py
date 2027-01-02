#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The website's demo: the bridge's own page with a made-up bridge behind it,
which runs in the visitor's browser (site/assets/demo.js).

    python3 tools/build_demo.py --out _site [--version 1.2.3]

Writes _site/demo/index.html. tools/build_site.py --out does it for the whole
site. The page is the one of tools/build_web.py and the home that of
tools/mock_home.py, so neither can fall behind; only what the bridge does when
somebody taps something is written a second time, in demo.js. The home's names
are those of the site's pictures (pic_names in i18n/site.json).
"""
import argparse
import json
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from types import SimpleNamespace

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import mock_server  # noqa: E402
from mock_home import Home, own_settings, settable  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
IP = "192.0.2.57"
TESTS = ("Coat rack spot", "Shed lamp")     # lamps that don't answer, for the page's tests
SOURCE = re.search(r'default "(https://[^"]+/release\.json)"', (ROOT / "components/nb_ota/Kconfig").read_text("utf8"))[1]
WITHOUT = ("keys",                          # switched off in the releases, too
           "updates",                       # a demo has no device to update
           "relay",                         # nor a ZigRouter beside one
           "repeater",                      # and is a Bridge Pro, whose radio can't do that
           "home",                          # and which hasn't the memory for HomeKit or Matter
           "usage")                         # a demo has nothing to report


def views(bridge):
    """What the mock answers for the bridge itself, without its web server."""
    said = {}
    h = mock_server.Handler.__new__(mock_server.Handler)
    h.server = SimpleNamespace(bridge=bridge)
    h.send = lambda code, data=None, *a, **k: said.update(data=data)
    out = {}
    for name in ("mqtt", "firmware"):
        getattr(h, "get_" + name)({})
        out[name] = said["data"]
    return dict(out, info=bridge.info("home", True), bridge=bridge.bridge_view(), network=bridge.network_view())


def home(t, version):
    """Everything one language's demo begins with."""
    names, ssid = t["pic_names"], t["demo_ssid"]
    h = Home(None, True, "zbbpro")
    h.circuits("set")
    h.lamp_on_lan("00021A2B3C4D5E6F", "Desk lamp", "desklamp", "192.0.2.31")
    h.devices = {i: x for i, x in h.devices.items() if x["name"] not in TESTS}
    for x in h.devices.values():
        x["name"] = names[x["name"]]
        for e in x["eps"]:
            if e.get("name"):
                e["name"] = names[e["name"]]
    for x in (*h.rules["links"], *h.rules["rules"], *h.groups["groups"]):
        x["name"] = names[x["name"]]
    out = {k: h.request("GET", k, {}, b"")[1] for k in ("devices", "map", "rules", "rules/status", "groups", "drivers", "restarts", "zigbee", "bluetooth", "bluetooth/around")}
    there = {x.get("node") for x in h.devices.values()} | {0}
    out["map"]["links"] = [x for x in out["map"]["links"] if x[0] in there and x[1] in there]
    out["map"]["routes"] = [x for x in out["map"]["routes"] if x[0] in there]
    out["settings"] = {i: own_settings(x) for i, x in h.devices.items() if settable(x)}

    b = mock_server.Bridge(mock_server.parse_scenario("mode=normal,admin=declined,board=zbbpro,flash=new,updates=off,relay=off"), 80)
    b.version = version
    out.update(views(b))
    net = out["bridge"]["network"]
    net.update(ssid=ssid, ip=IP, wifi_ip=IP)
    out["network"]["current"]["ip"] = IP
    out["bridge"].update(board="Zigbee Bridge Pro", psram=True, build_time=time.strftime("%b %d %Y %H:%M:%S"))
    out["firmware"].update(source=re.sub(r"^https://|/[^/]*$", "", SOURCE), source_url=SOURCE, source_default=SOURCE, channel="beta" if "-" in version else "stable", build="zbbpro", rescue=False)
    out["info"].pop("usage")
    out["info"]["features"].remove("tasmota")   # its rescue system, which isn't in a browser
    return out


def build(out, version=None):
    site = json.loads((ROOT / "i18n/site.json").read_text("utf8"))
    langs = json.loads((ROOT / "i18n/languages.json").read_text("utf8"))
    version = version or (ROOT / "version.txt").read_text("utf8").strip()
    with tempfile.TemporaryDirectory() as tmp:
        # What the demo leaves out it answers with an error of its own, which
        # the page needs words for.
        data = Path(tmp, "i18n")
        shutil.copytree(ROOT / "i18n", data)
        for x in langs["languages"]:
            f = data / f"ui/{x['code']}.json"
            f.write_text(json.dumps({**json.loads(f.read_text("utf8")), "e.demo": site[x["code"]]["demo_no"]}, ensure_ascii=False), "utf8")
        r = subprocess.run([sys.executable, "-B", str(ROOT / "tools/build_web.py"), "--i18n", str(data), "--out", tmp, "--warn-size", "--quick", *(x for p in WITHOUT for x in ("--without", p))],
                           capture_output=True, text=True)
        if r.returncode:
            raise RuntimeError("build_web.py: " + r.stdout + r.stderr)
        page = (Path(tmp) / "index.html").read_text("utf8")
    if page.count("</head>") != 1:
        raise RuntimeError("the page has no single </head>")
    from build_site import LANGS, stamp
    d = {"at": int(time.time()), "fallback": langs["default"], "match": [[m, x["code"]] for x in langs["languages"] for m in x.get("match", [])],
         "words": {code: {k: site[code]["demo_" + k] for k in ("bar", "back", "reset")} | {"home": "../" + folder, "html": html} for code, folder, html, *_ in LANGS},
         "homes": {x["code"]: home(site[x["code"]], version) for x in langs["languages"]}}
    head = ('<meta name="robots" content="noindex"><script>window.NB_DEMO=' + json.dumps(d, ensure_ascii=False, separators=(",", ":")).replace("</", "<\\/") +
            f'</script><script src="../{stamp("demo.js")}"></script></head>')
    (Path(out) / "demo").mkdir(parents=True, exist_ok=True)
    (Path(out) / "demo/index.html").write_text(page.replace("</head>", head), "utf8")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--version", help="the version it says it runs; else that of version.txt")
    a = p.parse_args()
    build(a.out, a.version)
