#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""tools/pages.py against a made-up gh, GitHub's command line tool, with
releases that tools/release.py's own rules take."""
import hashlib
import json
import os
import struct
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_installer  # noqa: E402
import pages  # noqa: E402
import release as releases  # noqa: E402

HOME = "https://pages.example/firmware/"
checks = failed = 0

GH = '''#!%s
import fnmatch, shutil, sys
from pathlib import Path
hub, a = Path(%r), sys.argv[1:]
if a[0] == "api":
    print((hub / "list.json").read_text())
elif a[:2] == ["release", "download"]:
    to = Path(a[a.index("--dir") + 1])
    to.mkdir(parents=True)
    for x in (hub / a[2]).iterdir():
        if any(fnmatch.fnmatch(x.name, a[i + 1]) for i, k in enumerate(a) if k == "--pattern"):
            shutil.copy(x, to)
else:
    sys.exit("gh: what?")
'''


def ok(c, what, more=None):
    global checks, failed
    checks += 1
    if not c:
        failed += 1
        print(f"FAILED: {what}" + (f": {more!r}" if more is not None else ""))


def fails(f, says):
    try:
        f()
    except pages.Failed as e:
        return ok(says in str(e), f"says {says!r}", str(e))
    ok(False, f"fails with {says!r}")


def image(board, version):
    """As little of an app image as tools/release.py asks for."""
    s3 = board == "mr5u"
    d = bytearray(os.urandom(4) * (2048 if s3 else 1024))
    d[0], d[12:14] = 0xE9, struct.pack("<H", 9 if s3 else 0)
    d[0x20:0x24], d[0x120:0x124] = struct.pack("<I", releases.APP_MAGIC), struct.pack("<I", releases.BUILD_MAGIC)
    for at, size, text in ((0x30, 32, version), (0x50, 32, releases.PROJECT), (0x124, 16, board)):
        d[at:at + size] = text.encode().ljust(size, b"\0")
    if s3:
        d[-4096:-4094] = b"\xe7\x02"
    return bytes(d) if s3 else bytes(d) + b"\0" * 4


def released(hub, version, base=HOME):
    at, boards = hub / version, {}
    at.mkdir()
    for b in releases.BOARDS:
        data = image(b, version)
        app, whole = at / f"namibridge32-{version}-{b}.bin", at / f"namibridge32-{version}-{b}-factory.bin"
        app.write_bytes(data)
        whole.write_bytes(b"\xff" * 64 + data)
        boards[b] = {"build": b, "image": releases.described(app), "factory": releases.described(whole), "chip": releases.chip(data).name, "min_rev": 0, "min_flash": 4 << 20}
    m = {"product": "namibridge32", "version": version, "source": HOME + "release.json", "notes": "- Grün\n", "boards": boards}
    (at / "manifest.json").write_text(json.dumps(m))
    (at / "release.json").write_bytes(releases.listing(m, base))
    (at / f"symbols-{version}-zbbpro.elf.gz").write_bytes(b"symbols")
    summed(at)


def summed(at):
    (at / "SHA256SUMS").write_text("".join(f"{hashlib.sha256(f.read_bytes()).hexdigest()}  {f.name}\n" for f in sorted(at.iterdir()) if f.name != "SHA256SUMS"))


def main():
    rising = ["0.9.8", "0.9.9-beta.1", "0.9.9-beta.2", "0.9.9-beta.10", "0.9.9", "0.10.0-beta.1", "0.10.0", "1.0.0"]
    ok(sorted(reversed(rising), key=pages.order) == rising, "versions in their order")
    for x in ("v0.9.8", "0.9", "0.9.8-rc1", "0.9.8-beta"):
        fails(lambda: pages.order(x), "isn't a version")

    build_installer.esptool_js = lambda: {"bundle.js": b"// flasher"}
    with tempfile.TemporaryDirectory() as d:
        d = Path(d).resolve()
        hub, n = d / "hub", 0
        hub.mkdir()
        (d / "gh").write_text(GH % (sys.executable, str(hub)))
        (d / "gh").chmod(0o755)
        os.environ["PATH"] = f"{d}:{os.environ['PATH']}"

        def site(*tags, draft=()):
            nonlocal n
            n += 1
            (hub / "list.json").write_text(json.dumps([{"tag_name": t, "prerelease": "-" in t, "draft": t in draft} for t in tags]))
            got = pages.lay_out("home/nami", d / f"site{n}", site=False)
            return got, d / f"site{n}"

        def feed(at, name):
            told = json.loads((at / "firmware" / name).read_text())
            for x in told["assets"]:
                f = at / "firmware" / x["name"]
                ok(x["browser_download_url"] == HOME + x["name"] and f.stat().st_size == x["size"], f"{name} names what is there", x)
            return told["tag_name"], len(told["assets"])

        for v in ("0.10.0-beta.9", "0.10.0-beta.10", "0.10.0", "0.10.1-beta.1"):
            released(hub, v)
        got, at = site()
        ok(got == (None, None) and not at.exists(), "nothing released, nothing there", got)
        got, at = site("0.10.0-beta.9", "0.10.0-beta.10")
        ok(got == (None, "0.10.0-beta.10") and feed(at, "beta.json") == ("0.10.0-beta.10", 3), "betas alone: the newest one", got)
        ok(not (at / "firmware/release.json").exists() and not (at / "install").exists(), "are nothing for Stable and the installer")
        got, at = site("0.10.0", "0.10.0-beta.10", "0.10.0-beta.9")
        ok(got == ("0.10.0", None) and feed(at, "release.json") == feed(at, "beta.json") == ("0.10.0", 3), "a release takes the place of its betas", got)
        page = (at / "install/index.html").read_bytes()
        ok(b"namibridge32-0.10.0-mr5u-factory.bin" in page and (at / "install/firmware/namibridge32-0.10.0-zbbpro-factory.bin").exists() and (at / "install/kit").is_dir(), "the installer has it")
        ok(not list((at / "firmware").glob("*factory*")) and not list(at.rglob("symbols*")), "bridges aren't offered what isn't for them")
        got, at = site("0.10.0", "0.10.1-beta.1", "0.10.0-beta.10")
        ok(got == ("0.10.0", "0.10.1-beta.1") and feed(at, "release.json")[0] == "0.10.0" and feed(at, "beta.json")[0] == "0.10.1-beta.1", "the next one's beta beside it", got)
        got, at = site("0.10.0", "0.10.1-beta.1", draft=("0.10.1-beta.1",))
        ok(got == ("0.10.0", None), "a draft isn't out", got)
        fails(lambda: pages.lay_out("home/nami", at, site=False), "isn't empty")

        f = hub / "0.10.0/namibridge32-0.10.0-zbbpro.bin"
        whole = f.read_bytes()
        f.write_bytes(whole[:-1] + b"\1")
        fails(lambda: site("0.10.0"), "isn't the one in SHA256SUMS")
        f.write_bytes(whole)
        (hub / "0.10.0/SHA256SUMS").write_text("")
        fails(lambda: site("0.10.0"), "isn't the one in SHA256SUMS")
        released(hub, "0.11.0", "https://elsewhere.example/firmware/")
        fails(lambda: site("0.11.0"), "release.json doesn't have")
        (hub / "0.10.0").rename(hub / "0.12.0")
        summed(hub / "0.12.0")
        fails(lambda: site("0.12.0"), "its files are those of 0.10.0")
    print(f"test_pages: {checks} checks, {failed} failed")
    sys.exit(failed > 0)


main()
