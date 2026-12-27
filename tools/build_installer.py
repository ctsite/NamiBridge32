#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make the web installer: a folder to put on an https website.

    tools/build_installer.py [--release DIR] [--out DIR] [--serve [PORT]]

It takes the release that tools/release.py made (default: release/ in the
build directory) and writes the page, every board's firmware, a kit with the
Tasmota backup tool, and Espressif's esptool-js to installer/ beside it.
tools/pages.py puts that on the project's site. --serve opens the folder to this computer only, at http://localhost:8033,
where browsers allow a serial port as well. docs/installer.md has the rest.
"""
import argparse
import base64
import functools
import hashlib
import http.server
import io
import json
import os
import shutil
import sys
import tarfile
import urllib.request
import zipfile
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_web  # noqa: E402
import i18n  # noqa: E402
import release as releases  # noqa: E402

BUILDS = Path(os.environ.get("NB_BUILD_ROOT", Path.home() / "esp/build/namibridge32"))
SRC, KEYS = ROOT / "installer", [ROOT / "keys" / n for n in ("signing_key_ecdsa.pem", "signing_key_rsa3072.pem")]
# The bridge's own building blocks, then what is the installer's.
SHARED, OWN = ("core.js", "views.js"), ("board.js", "install.js")
KIT = ("tasmota_backup.py", "tasmota_convert.py")
MARK = b"NamiBridge32"

TOOL = "0.7.1"
TOOL_URL = f"https://registry.npmjs.org/esptool-js/-/esptool-js-{TOOL}.tgz"
TOOL_SHA512 = "vw1isT5ROHgpRmMG3y6B81dceeZ7O1WhF1x05qFbAlH8N0N/pOQqODzJLA+36lCbOXCw06iA4CWctyrQQ7VeSA=="


def b64(data):
    return base64.b64encode(data).decode()


def must(ok, why):
    if not ok:
        sys.exit("build_installer: " + why)


def esptool_js():
    """Its one file and its license, from the pinned archive."""
    at = BUILDS / "downloads" / f"esptool-js-{TOOL}.tgz"
    if not at.exists():
        with urllib.request.urlopen(TOOL_URL, timeout=60) as r:
            data = r.read()
        must(b64(hashlib.sha512(data).digest()) == TOOL_SHA512, "the esptool-js archive isn't the pinned one")
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_bytes(data)
    data = at.read_bytes()
    must(b64(hashlib.sha512(data).digest()) == TOOL_SHA512, f"{at} isn't the pinned esptool-js; delete it")
    with tarfile.open(fileobj=io.BytesIO(data)) as z:
        return {n: z.extractfile("package/" + n).read() for n in ("bundle.js", "LICENSE")}


def page(facts):
    """One HTML file that allows nothing but its own script and files from
    its own folder, so nothing typed or read here has anywhere to go."""
    reg = i18n.load_registry()
    ui, own = i18n.load_ui(reg), i18n.load_ui(reg, which="install")
    shared = [(n, build_web.read(build_web.SRC / n)) for n in SHARED]
    sources = shared + [("installer/" + n, build_web.read(SRC / n)) for n in OWN]
    used, _ = build_web.used_keys(shared, ui[reg["default"]])
    both = used & set(own[reg["default"]])
    must(not both, "i18n/install has keys of i18n/ui: %s" % ", ".join(sorted(both)))
    strings = {c: {**{k: v for k, v in ui[c].items() if k in used}, **own[c]} for c in ui}
    errors = build_web.check_keys(sources, strings[reg["default"]]) + build_web.check_names(sources)
    must(not errors, "string keys and names:\n  " + "\n  ".join(errors))

    parts = ["var INSTALL=" + build_web.js_literal_ordered(facts) + ";"] + [build_web.minify_js(n, s) for n, s in sources]
    js = build_web.page_script(reg, strings, parts)
    build_web.check_script(js)
    css = build_web.minify_css((build_web.read(build_web.SRC / "style.css") + build_web.read(SRC / "style.css"))
                               .replace("/*@FONTS@*/", i18n.font_css(reg)))
    policy = "; ".join(["default-src 'none'", "script-src 'self' 'sha256-%s'" % b64(hashlib.sha256(js.encode()).digest()),
                        "style-src 'unsafe-inline'", "img-src data:", "connect-src 'self'", "base-uri 'none'", "form-action 'none'"])
    html = build_web.read(SRC / "index.html").strip()
    for marker, body in (("@LANG@", reg["by_code"][reg["default"]]["html"]), ("@POLICY@", policy),
                         ("@ICON@", build_web.icon(build_web.read(ROOT / "web/icon.svg"))), ("/*@CSS@*/", css), ("/*@JS@*/", js)):
        must(html.count(marker) == 1, f"installer/index.html must contain {marker} exactly once")
        html = html.replace(marker, body)
    return html.encode()


def kit(board, image, version):
    """The backup tool and the firmware it installs, in a folder of their own."""
    folder, out = f"namibridge32-{version}-{board}", io.BytesIO()
    files = {n: (ROOT / "tools" / n).read_bytes() for n in KIT}
    files[f"{folder}.bin"] = image
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            entry = zipfile.ZipInfo(f"{folder}/{name}", (2026, 1, 1, 0, 0, 0))    # the same files, the same zip
            entry.external_attr = (0o755 if name == KIT[0] else 0o644) << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(entry, data)
    return f"{folder}-kit.zip", out.getvalue(), files


def numbers(der):
    """All integers and octet strings in a key, in their order, those inside
    others included."""
    out, at = [], 0
    while at + 2 <= len(der):
        kind, size, at = der[at], der[at + 1], at + 2
        if size & 0x80:
            more = size & 0x7F
            size, at = int.from_bytes(der[at:at + more], "big"), at + more
        inside = der[at:at + size]
        if kind == 2:
            out.append(inside.lstrip(b"\0"))
        elif kind == 4:
            out += numbers(inside) if inside[:1] == b"\x30" else [inside]
        elif kind & 0x20:
            out += numbers(inside)
        at += size
    return out


def secrets():
    """What must not be in any file here: the signing keys, as text and raw.
    Where they aren't, as at GitHub, they can't get in."""
    never = []
    for key in KEYS:
        if not key.exists():
            continue
        lines = [x for x in key.read_bytes().splitlines() if x and not x.startswith(b"-----")]
        # The first long number of an RSA key is its public half, which every
        # signature has in it.
        found = [n for n in numbers(base64.b64decode(b"".join(lines))) if len(n) >= 32]
        must(found, f"{key} isn't a key")
        rsa = len(found) > 1
        # Chips store them the other way round as well.
        never += lines + [x for n in found[rsa:] for x in (n, n[::-1])]
    return never


def build(release, out):
    m = json.loads((release / "manifest.json").read_text())
    must(m["product"] == releases.PROJECT, f"{release} isn't a NamiBridge32 release")
    must("source" in m, f"{release} was made by an older tools/release.py: run it again")
    files, seen, boards = {}, {}, {}
    for board, told in m["boards"].items():
        data = {}
        for what in ("image", "factory"):
            d = data[what] = (release / told[what]["file"]).read_bytes()
            must(hashlib.sha256(d).hexdigest() == told[what]["sha256"] and len(d) == told[what]["size"], f"{told[what]['file']} isn't the one in the manifest")
            files["firmware/" + told[what]["file"]] = d
        why = releases.problem(data["image"], told["build"], m["version"])
        must(not why, f"{told['image']['file']} {why}")
        must(data["factory"].endswith(data["image"]), f"{told['factory']['file']} has another firmware in it")
        boards[board] = {k: told[k] for k in ("image", "factory", "chip", "min_rev", "min_flash")}
        # The chip of the ZB-GW03 and the Bridge Pro has no USB, and they may
        # run Tasmota. The other one has it, and never did.
        if told["chip"] != "ESP32":
            boards[board]["usb"] = True
            continue
        name, z, inside = kit(board, data["image"], m["version"])
        files["kit/" + name] = z
        seen.update({f"{name}: {n}": d for n, d in inside.items()})
        boards[board]["kit"] = {"file": name, "size": len(z)}
    tool = f"esptool-js-{TOOL}/"
    try:
        files["index.html"] = page({"version": m["version"], "tool": f"./{tool}bundle.js", "boards": boards})
    except (i18n.I18nError, build_web.BuildError) as e:
        must(False, str(e))
    files.update({tool + n: d for n, d in esptool_js().items()})
    files["THIRD_PARTY_NOTICES.md"] = (ROOT / "THIRD_PARTY_NOTICES.md").read_bytes()
    # Everything here is for anyone to download.
    never = secrets()
    for name, data in {**files, **seen}.items():
        must(not any(s in data for s in never), f"the signing key is in {name}")

    mark = out / "index.html"
    if out.exists() and any(out.iterdir()):
        must(mark.exists() and MARK in mark.read_bytes(), f"{out} isn't an installer folder; not replacing it")
        shutil.rmtree(out)
    for name, data in files.items():
        (out / name).parent.mkdir(parents=True, exist_ok=True)
        (out / name).write_bytes(data)
    return files


class Server(http.server.SimpleHTTPRequestHandler):
    def end_headers(self):
        self.send_header("Cache-Control", "no-store")
        super().end_headers()

    def log_message(self, *args):
        pass


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--release", type=Path, default=BUILDS / "release")
    p.add_argument("--out", type=Path, default=BUILDS / "installer")
    p.add_argument("--serve", nargs="?", type=int, const=8033, metavar="PORT")
    a = p.parse_args()
    must((a.release / "manifest.json").exists(), f"no release in {a.release}: run tools/release.py --out {a.release} first")
    files = build(a.release, a.out)
    print(a.out)
    for name, data in files.items():
        print(f"  {len(data):9} {name}")
    if a.serve is None:
        return
    print(f"http://localhost:{a.serve}  (Ctrl-C ends it)")
    try:
        http.server.ThreadingHTTPServer(("127.0.0.1", a.serve), functools.partial(Server, directory=str(a.out))).serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
