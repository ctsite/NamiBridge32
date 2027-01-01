#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Updates on both of Tasmota's flash layouts: uploads, a release from a
server, images that must be refused, a cut during the copy, a version that
keeps crashing, stands still or finds no network, erasing everything, and the
way back.

    test/emulator/test_update.py [--tasmota tasmota32.factory.bin] [test…]

With Tasmota's factory image, the single-slot tests run on Tasmota's own
bootloader, table and safeboot app, and the ones for the way back run too.
Needs keys/signing_key_ecdsa.pem, like a build.

With NB_EMULATOR=emulator-s3 on the ESP32-S3 with the SLZB-MR5U's flash, which
never had Tasmota: the tests of two slots, with keys/signing_key_rsa3072.pem.
"""
import argparse
import csv
import functools
import hashlib
import http.client
import http.server
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

from bench import BUILD, GUEST, HOST, ROOT, ApiError, Bench

S3 = os.environ.get("NB_EMULATOR") == "emulator-s3"
BOARD = "emulator-s3" if S3 else "emulator"
KEY = ROOT / ("keys/signing_key_rsa3072.pem" if S3 else "keys/signing_key_ecdsa.pem")
SCHEME = "2" if S3 else "1"
SIGNATURE = 4096 if S3 else 68
ROOM = 0x400000 if S3 else 0x1D0000
BASE = (ROOT / "version.txt").read_text().strip()
# Not from the build: a release that looks elsewhere has to be meant.
OWN = "https://namibridge32.ctsite.cc/firmware/release.json"
BETA = OWN.replace("release.json", "beta.json")
PAGES = 22              # tools/build.sh, "twice"
MOST = 28               # what a slot of 1856 KB takes from Tasmota
AT_ONCE = 3             # emulators; each keeps more than one core busy, and a slow one runs into time limits
lock = threading.Lock()
done = failed = 0


def check(ok, what, *more):
    global done, failed
    with lock:
        done += 1
        failed += not ok
        if not ok:
            print("FAILED:", what, *more, flush=True)


def place(image, symbol):
    """Where a function's code is in the image file."""
    names = subprocess.run(["xtensa-esp32s3-elf-nm" if S3 else "xtensa-esp32-elf-nm", str(BUILD / "namibridge32.elf")], check=True, capture_output=True, text=True)
    address = next(int(x.split()[0], 16) for x in names.stdout.splitlines() if x.split()[-1] == symbol)
    at = 24
    for _ in range(image[1]):
        start, size = struct.unpack("<II", image[at:at + 8])
        if start <= address < start + size:
            return at + 8 + address - start
        at += 8 + size
    raise KeyError(symbol)


# In place of a function that runs after the guard: an illegal instruction, a
# jump to itself.
CRASH, HANG = bytes(3), b"\x06\xff\xff"


def make_image(work, version, board=BOARD, fault=None, pages=0, finishes=False):
    """The emulator build under another version, signed as a build is. `pages`:
    of 64 KB, to make it as large as a board's, by its padding segment.
    `finishes`: it makes two slots of one by itself, as a board's build does."""
    image = bytearray((BUILD / "namibridge32-unsigned.bin").read_bytes())
    at = 24 + 8             # image header, segment header: the description
    old = bytes(image)
    image[at + 16:at + 48] = version.encode().ljust(32, b"\0")
    image[at + 260:at + 276] = board.encode().ljust(16, b"\0")
    if fault:
        code = place(image, "nb_net_init")
        image[code:code + 3] = fault
    if finishes:
        image[place(image, "nb_ota_finishes")] = 1
    # The checksum is the last byte before the hash, on a 16-byte boundary.
    end = 24
    for _ in range(image[1]):
        last = end
        end += 8 + struct.unpack("<I", image[end + 4:end + 8])[0]
    end = (end | 15) + 1
    for a, b in zip(old[:end - 1], image[:end - 1]):
        if a != b:
            image[end - 1] ^= a ^ b
    if pages:
        address, size = struct.unpack("<II", image[last:last + 8])
        more = pages * 0x10000 - 12 - 68 - len(image)
        assert address == 0 and more % 16 == 0 and more >= 0
        image[last + 4:last + 8] = struct.pack("<I", size + more)
        image[last + 8:last + 8] = bytes(more)
        end += more
    image[end:end + 32] = hashlib.sha256(image[:end]).digest()
    plain, signed = Path(work) / f"{version}.raw", Path(work) / f"namibridge32-{version}-{board}.bin"
    plain.write_bytes(image)
    subprocess.run(["espsecure", "sign-data", "--version", SCHEME, "--keyfile", str(KEY), "--output", str(signed), str(plain)],
                   check=True, stdout=subprocess.DEVNULL)
    return signed


def version(b):
    return b.api("GET", "info")["version"]


def slot(b):
    return b.api("GET", "firmware")["slot"]


def upload(b, data, other=False):
    status, body = b.raw("POST", "/api/firmware/upload" + ("?other=1" if other else ""), data, timeout=90)
    return status, json.loads(body)


def waiting(b):
    """Two who wait for news of the devices, as some always will while a bridge is updated."""
    rev, two = b.api("GET", "devices")["rev"], [http.client.HTTPConnection("127.0.0.1", b.port, timeout=90) for _ in range(2)]
    for c in two:
        c.request("GET", f"/api/devices?since={rev}&wait=25", headers={"Host": GUEST})
    return two


def came_back(b, want, what, timeout=60):
    try:
        b.until(lambda: version(b) == want, timeout, what, 0.4)
        check(True, what)
        return True
    except TimeoutError as e:
        check(False, what, e, b.console()[-1500:])
        return False


def refuse(b, good, work):
    raw = bytearray(good)
    raw[len(raw) // 2] ^= 1
    status, body = upload(b, bytes(raw))
    check(status == 400 and body["error"] in ("bad_signature", "unsigned"), "a damaged image", status, body)
    status, body = upload(b, good[:-SIGNATURE])
    check((status, body["error"]) == (400, "unsigned"), "an image without a signature", status, body)
    status, body = upload(b, b"\xe9" + b"no firmware at all" * 400)
    check((status, body["error"]) == (400, "not_firmware"), "something else", status, body)
    status, body = upload(b, good + bytes(4 << 20 if S3 else 3 << 20))
    check((status, body["error"]) == (400, "too_large"), "too large", status, body)
    status, body = upload(b, make_image(work, "9.0.1", board="zbbpro").read_bytes())
    check((status, body["error"], body.get("image_build")) == (400, "wrong_build", "zbbpro"), "another board's", status, body)
    check(version(b) == BASE, "and the bridge runs on")


def someones_own(work, version):
    """The same as somebody else builds it: without a signature, and signed
    with a key of their own."""
    key = Path(work) / "other.pem"
    if not key.exists():
        subprocess.run(["espsecure", "generate-signing-key", "--version", SCHEME, str(key)], check=True, stdout=subprocess.DEVNULL)
    plain, signed = Path(work) / f"{version}.raw", Path(work) / f"{version}-other.bin"
    subprocess.run(["espsecure", "sign-data", "--version", SCHEME, "--keyfile", str(key), "--output", str(signed), str(plain)],
                   check=True, stdout=subprocess.DEVNULL)
    return plain.read_bytes(), signed.read_bytes()


def any_version(b, work, first, second, back, proved):
    """Somebody's own versions are refused until the switch on the page is off,
    a damaged or wrong one even then; and one of the project's is taken again
    by a bridge that runs somebody's own."""
    check(b.api("GET", "firmware")["signed_only"] is True, "only official versions, unless somebody says otherwise")
    make_image(work, first), make_image(work, second)
    plain, signed = someones_own(work, first)
    for data, why, what in ((plain, "unsigned", "without a signature"), (signed, "bad_signature", "with another's")):
        status, body = upload(b, data)
        check((status, body["error"]) == (400, why), "one " + what + " is refused", status, body)
    b.api("PUT", "firmware/source", {"signed_only": False})
    fw = b.api("GET", "firmware")
    check(fw["signed_only"] is False, "switched off", fw)
    hurt = bytearray(plain)
    hurt[len(hurt) // 2] ^= 1
    status, body = upload(b, bytes(hurt))
    check((status, body["error"]) == (400, "damaged"), "a damaged one is still refused", status, body)
    status, body = upload(b, plain[:len(plain) // 2])
    check(status == 400, "and half of one", status, body)
    hurt = bytearray(plain)
    hurt[1] = 0xFF      # more segments than there is room for in ESP-IDF's list
    status, body = upload(b, bytes(hurt))
    check((status, body["error"]) == (400, "not_firmware"), "and one with 255 segments", status, body)
    status, body = upload(b, bytes(hurt), other=True)
    check(status == 400, "which isn't another firmware either", status, body)
    status, body = upload(b, make_image(work, "9.0.8", board="zbbpro").read_bytes()[:-SIGNATURE])
    check((status, body["error"]) == (400, "wrong_build"), "and another board's", status, body)
    status, body = upload(b, plain)
    check(status == 200, "one without a signature is taken", status, body)
    if not came_back(b, first, "and runs"):
        return
    proved()
    check(b.api("GET", "firmware")["signed_only"] is False, "the switch stays as it was")
    status, body = upload(b, someones_own(work, second)[1])
    check(status == 200, "one with somebody else's signature", status, body)
    if not came_back(b, second, "and that runs, too"):
        return
    proved()
    b.api("PUT", "firmware/source", {"signed_only": True})
    status, body = upload(b, plain)
    check((status, body["error"]) == (400, "unsigned"), "refused again once it is on", status, body)
    status, body = upload(b, make_image(work, back).read_bytes())
    check(status == 200, "and the project's own is taken there", status, body)
    came_back(b, back, "from somebody's own version back to an official one")


def own_two(work, tasmota):
    own(work, "two-slot", 8172)


def own_one(work, tasmota):
    own(work, "safeboot", 8182)


def own_small(work, tasmota):
    # Where a waiting image lies behind the end of the slot as the table has it.
    own(work, "small-slot", 8192)


def own(work, layout, port):
    b = Bench(work, port=port, radio=port + 1, control=port + 2, args=["--layout", layout], log="own.log")
    try:
        b.start()
        b.set_up()
        two = layout == "two-slot"      # with one there is no trial
        proved = lambda: two and b.until(lambda: b.api("GET", "firmware")["ota"]["phase"] == "done", 40, "the self-test", 0.5)
        any_version(b, work, "9.0.6", "9.0.7", "9.1.1", proved)
        if two:
            # One that doesn't start is on trial like any other.
            proved()
            b.api("PUT", "firmware/source", {"signed_only": False})
            make_image(work, "9.0.3", fault=CRASH)
            # And so is the next: the record of the first, which the bootloader
            # no longer uses, isn't taken for the one to keep.
            check(slot(b) == "app1", "the good one is in the second slot", slot(b))
            for again in ("", ", twice in a row"):
                before = b.console().count("Guru Meditation")
                status, body = upload(b, (Path(work) / "9.0.3.raw").read_bytes())
                check(status == 200, "somebody's own that crashes is taken" + again, status, body)
                time.sleep(3)
                if came_back(b, "9.1.1", "and the version before it runs again" + again):
                    n = b.console().count("Guru Meditation") - before
                    check(n == 1, "after the one start it had on trial" + again, n)
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "own versions: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def two_slots(work, tasmota):
    b = Bench(work, port=8072, radio=8073, control=8074, args=["--layout", "two-slot"], log="two.log")
    try:
        b.start()
        b.set_up()
        fw = b.api("GET", "firmware")
        check(fw["layout"] == "two" and fw["room"] == ROOM and not fw["rescue"], "two slots", fw)
        new = make_image(work, "9.0.1")
        refuse(b, new.read_bytes(), work)
        two = waiting(b)
        status, body = upload(b, new.read_bytes())
        check(status == 200, "an update by upload, though two wait for news", status, body)
        if came_back(b, "9.0.1", "the new version runs"):
            check(slot(b) == "app1", "from the other slot", slot(b))
            check(b.api("GET", "restarts")[-1]["why"] == "update", "and why it started", b.api("GET", "restarts"))
            b.until(lambda: b.api("GET", "firmware")["ota"]["phase"] == "done", 40, "the self-test", 0.5)

        # Where it looks for the next: the project's own address, until somebody
        # types another. That one is never asked here.
        def looks(url, at, what):
            if url is not None:
                b.api("PUT", "firmware/source", {"url": url})
            fw = b.api("GET", "firmware")
            check(fw["source_url"] == at, what, fw)
            return fw["source_default"]
        own = looks(None, OWN, "the build's own source")
        check(own == OWN and OWN.startswith("https://") and OWN.endswith("/release.json"), "and which it is", own)
        looks("http://192.0.2.9/release.json", "http://192.0.2.9/release.json", "another one")
        looks("", OWN, "none typed in is the build's own")
        looks("http://192.0.2.9/release.json", "http://192.0.2.9/release.json", "another one again")
        looks(OWN, OWN, "the build's own, typed in")
        # The other list of the project, by the channel.
        fw = b.api("PUT", "firmware/channel", {"channel": "beta"})
        check((fw["channel"], fw["source_url"], fw["source_default"], fw["channels"]) == ("beta", BETA, BETA, ["stable", "beta"]), "the beta channel", fw)
        looks("http://192.0.2.9/release.json", "http://192.0.2.9/release.json", "an address of one's own comes first")
        looks("", BETA, "and without it the channel counts again")
        looks(BETA, BETA, "its address, typed in")
        fw = b.api("PUT", "firmware/channel", {"channel": "stable"})
        check(fw["source_url"] == OWN, "and back", fw)
        for wrong in ({"channel": "nightly"}, {"channel": 1}, {}):
            try:
                b.api("PUT", "firmware/channel", wrong)
                check(False, "no other channel", wrong)
            except ApiError as e:
                check("bad_channel" in str(e), "no other channel", wrong, repr(e))
        b.api("PUT", "firmware/channel", {"channel": "beta"})   # kept through the updates below
        try:
            b.api("PUT", "firmware/source", {"url": "ftp://192.0.2.9/release.json"})
            check(False, "a wrong address is refused")
        except ApiError as e:
            check("url" in str(e), "a wrong address is refused", repr(e))

        # The next one from a server.
        make_image(work, "9.1.0")
        make_image(work, "0.0.9")
        handler = functools.partial(Quiet, directory=str(work))
        s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        threading.Thread(target=s.serve_forever, daemon=True).start()
        base = f"http://{HOST}:{s.server_port}"
        for v in ("0.0.9", "9.1.0"):
            name = f"namibridge32-{v}-{BOARD}.bin"
            Path(work, "release.json").write_text(json.dumps({
                "tag_name": "v" + v, "body": "- One change\n- Another\n",
                "assets": [{"name": name, "browser_download_url": f"{base}/moved/{name}", "size": Path(work, name).stat().st_size}]}))
            b.api("PUT", "firmware/source", {"url": base + "/release.json"})
            r = b.api("POST", "firmware/check", {})
            check(r["latest"] == v and r["available"] == (v == "9.1.0") and r["notes"] == ["One change", "Another"],
                  "a release check", r)
            check(b.api("GET", "info")["update"] == (v if v == "9.1.0" else None), "which every page is told", v)
        b.api("POST", "firmware/install", {})
        came_back(b, "9.1.0", "a release from a server, through a redirect", 120)
        check(slot(b) == "app0", "in the first slot again")
        check(b.api("GET", "firmware")["channel"] == "beta", "the channel is kept")
        check(b.api("GET", "info")["update"] is None, "nothing newer is told of once it runs")

        if tasmota:
            # Tasmota's safeboot app stands for any image of Tasmota's.
            other = tasmota_app(tasmota)
            status, body = upload(b, other)
            check((status, body["error"]) == (400, "not_firmware"), "Tasmota isn't taken by accident", status, body)
            hurt = bytearray(other)
            hurt[len(hurt) // 2] ^= 1
            status, body = upload(b, bytes(hurt), other=True)
            check((status, body["error"]) == (400, "not_firmware"), "a damaged one isn't taken at all", status, body)
            status, body = upload(b, other, other=True)
            check(status == 200, "but on request", status, body)
            runs_tasmota(b, "Tasmota runs after its upload")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "two slots: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


# The bridge looks by itself, here every second instead of every day, and says
# what it found with every answer.
def daily(work, tasmota):
    b = Bench(work, port=8232, radio=8233, control=8234, args=["--layout", "two-slot"], log="daily.log")
    said = {"status": 200}
    asked = []

    class Source(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            asked.append(dict(self.headers))
            out = json.dumps(said.get("body")).encode()
            self.send_response(said["status"])
            self.send_header("Content-Length", str(len(out)))
            self.end_headers()
            self.wfile.write(out)

        def log_message(self, *a):
            pass

    def offer(version, board=BOARD):
        name = f"namibridge32-{version}-{board}.bin"
        said["body"] = {"tag_name": version, "body": "- One change", "assets": [{"name": name, "browser_download_url": f"{base}/{name}", "size": 1000}]}

    def told(path="reach", cookie=None):
        c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=15)
        try:
            c.request("GET", "/api/" + path, headers={"Host": GUEST, **({"Cookie": cookie} if cookie else {})})
            r = c.getresponse()
            return json.loads(r.read()), r.getheader("X-Nami-Update")
        finally:
            c.close()

    def comes(want, what):
        try:
            b.until(lambda: told()[1] == (want or ""), 20, what)
            check(told("info")[0]["update"] == want, what + ", in the list of what it is", told("info"))
        except TimeoutError as e:
            check(False, what, repr(e))

    def looked(n=2):
        was = len(asked)
        b.until(lambda: len(asked) >= was + n, 20, "the next look")

    s = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Source)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    base = f"http://{HOST}:{s.server_port}"
    try:
        b.start()
        b.set_up()
        check(told()[1] == "" and told("info")[0]["update"] is None, "nothing is known at first", told("info"))
        offer("9.1.0")
        b.api("PUT", "firmware/source", {"url": base + "/release.json"})
        comes("9.1.0", "a newer version is found")
        check(not [k for h in asked for k in h if k.lower() not in ("host", "user-agent", "accept", "content-length")] and
              {h["User-Agent"] for h in asked} == {"NamiBridge32"}, "the source is told nothing about the bridge", asked[-1])
        offer(BASE)
        comes(None, "the version that runs is no news")
        offer("9.2.0", "another-board")
        looked()
        comes(None, "nor one without a file for this board")
        offer("9.2.0")
        comes("9.2.0", "one with it is")
        said["status"] = 500
        looked()
        check(told()[1] == "9.2.0", "a source that fails takes nothing back", told())
        said["status"] = 200
        offer("0.0.1")
        comes(None, "a version that was taken back is")

        # While somebody pairs a device it waits.
        offer("9.3.0")
        b.until(lambda: told()[1] == "9.3.0", 20, "it looks")
        b.api("POST", "zigbee/permit", {"seconds": 60})
        time.sleep(2)
        was = len(asked)
        time.sleep(4)
        check(len(asked) == was, "no look while a device may join", len(asked) - was)
        b.api("POST", "zigbee/permit", {"seconds": 0})
        looked(1)

        # Another channel has other versions, and what was known is forgotten at once.
        said["status"] = 500
        b.api("PUT", "firmware/channel", {"channel": "beta"})
        check(told()[1] == "", "another channel begins anew", told())
        said["status"] = 200
        comes("9.3.0", "and is looked at soon")

        # Over and over: the memory stays.
        looked(3)
        free = [b.api("GET", "bridge")["heap_free"]]
        for _ in range(3):
            looked(8)
            free.append(b.api("GET", "bridge")["heap_free"])
        check(free[0] - max(free[1:]) < 1024, "24 looks take no memory with them", free)

        # Only for whoever is signed in.
        c = http.client.HTTPConnection("127.0.0.1", b.port, timeout=15)
        c.request("POST", "/api/admin/password", json.dumps({"password": "a made-up one"}), {"Host": GUEST, "X-Nami": "1", "Content-Type": "application/json"})
        r = c.getresponse()
        r.read()
        cookie = (r.getheader("Set-Cookie") or "").split(";")[0]
        c.close()
        d, h = told("info")
        check(r.status < 300 and not d["session"] and "update" not in d and h is None, "a stranger isn't told", r.status, d, h)
        d, h = told("info", cookie)
        check(d["session"] and d["update"] == h == "9.3.0", "who is signed in is", d, h)
        raised = re.findall(r"went on at priority \d+", b.console())
        check(not raised, "it looks behind everything else", len(raised), raised[:1])
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "daily: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()
        s.shutdown()


class Quiet(http.server.SimpleHTTPRequestHandler):
    def do_GET(self):
        if self.path.startswith("/moved/"):
            self.send_response(302)
            self.send_header("Location", self.path[len("/moved"):])
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        super().do_GET()

    def log_message(self, *a):
        pass


def tasmota_app(factory):
    d = Path(factory).read_bytes()[0x10000:0x10000 + 0xD0000]
    return d.rstrip(b"\xff") + b"\xff" * 0  # the image ends with its hash


def runs_tasmota(b, what):
    # Tasmota's first line. It then crashes: QEMU has no Wi-Fi hardware.
    try:
        b.until(lambda: "HDW: ESP32" in b.console().split("rst:0x")[-1], 25, what)
        check(True, what)
    except TimeoutError as e:
        check(False, what, e, b.console()[-1500:])


def nvs_with_tasmota(work, **ours):
    """An nvs partition as Tasmota leaves it, with its settings, and records of
    ours from before."""
    t = bytearray(4096)
    t[2:4] = struct.pack("<H", 4096)
    texts = ["", "cmnd", "stat", "tele", "Made up network", "", "made-up-password", "", "", "", "", "",
             "192.0.2.5", "", "someone", "made-up-too", "%prefix%/%topic%/", "old-gateway"]
    pool = b"".join(x.encode() + b"\0" for x in texts)
    t[0x17:0x17 + len(pool)] = pool
    t[0xEFC:0xEFE] = struct.pack("<H", 1884)
    blob, table, out = Path(work, "settings.blob"), Path(work, "nvs.csv"), Path(work, "nvs.bin")
    blob.write_bytes(t)
    with table.open("w", newline="") as f:
        csv.writer(f).writerows([["key", "type", "encoding", "value"], ["main", "namespace", "", ""],
                                 ["Settings", "file", "binary", str(blob)], ["nb_sys", "namespace", "", ""],
                                 *([k, "data", "string", v] for k, v in ours.items())])
    tool = os.environ["IDF_PATH"] + "/components/nvs_flash/nvs_partition_generator/nvs_partition_gen.py"
    subprocess.run([sys.executable, tool, "generate", str(table), str(out), "0x5000"], check=True, stdout=subprocess.DEVNULL)
    return out.read_bytes()


def small_slot(work, tasmota):
    """Tasmota's layout for the Zigbee Bridge Pro: a file system so large that
    a second image fits only into the part of it that ours leaves alone."""
    single_slot(work, None, "small-slot", 8132)


def middle_slot(work, tasmota):
    """The same with 2048 KB for the app and 1152 KB of files, as a ZB-GW03 had it."""
    single_slot(work, None, "middle-slot", 8202)


def single_slot(work, tasmota, layout="safeboot", port=8082):
    args = ["--tasmota", tasmota] if tasmota else ["--layout", layout]
    b = Bench(work, port=port, radio=port + 1, control=port + 2, args=args, log="single.log")
    flash = Path(work) / f"flash-{port}.bin"
    try:
        # The first start after Tasmota: its settings are there.
        b.start()
        b.stop_qemu()
        image = bytearray(flash.read_bytes())
        image[0x9000:0xE000] = nvs_with_tasmota(work)
        flash.write_bytes(image)
        b.start()
        log = b.console()
        check("Wi-Fi network taken over from Tasmota: yes" in log, "Tasmota's Wi-Fi network is taken over")
        check("made-up-password" not in log, "without its password in the log")
        b.set_up()
        q = b.api("GET", "mqtt")
        check(q["host"] == "192.0.2.5" and q["port"] == 1884 and q["user"] == "someone" and
              q["topic"] == "old-gateway" and not q["enabled"], "its MQTT server is filled in, and off", q)
        fw = b.api("GET", "firmware")
        check(fw["layout"] == "single" and fw["rescue"] and fw["room"] > 1300000, "one slot and a rescue", fw)
        refuse(b, make_image(work, "9.0.1").read_bytes(), work)
        # As large as two of them can be. The boards' images come close.
        new = make_image(work, "9.0.1", pages=PAGES).read_bytes()
        status, body = upload(b, new, other=True)
        check((status, body["error"]) == (400, "no_slot"), "no room for another firmware beside ours", status, body)
        two = waiting(b)
        status, body = upload(b, new)
        check(status == 200, "an update by upload, though two wait for news", status, body)
        if came_back(b, "9.0.1", "the new version runs"):
            check(slot(b) == "app0" and flash.read_bytes()[0xE0000:0xE0000 + len(new)] == new, "copied whole")
            check(b.api("GET", "mqtt")["port"] == 1884, "the settings stay")
            check(b.api("GET", "restarts")[-1]["why"] == "update", "and why it started", b.api("GET", "restarts"))
            fw = b.api("GET", "firmware")
            check(fw["room"] == PAGES * 0x10000, "room for one as large", fw)
            status, body = upload(b, make_image(work, "9.0.4", pages=PAGES + 1).read_bytes())
            check((status, body["error"]) == (400, "too_large"), "not for a larger one", status, body)

        # The power goes while it is copied.
        newer = make_image(work, "9.0.2", pages=PAGES).read_bytes()
        status, body = upload(b, newer)
        check(status == 200, "another update", status, body)
        before = flash.read_bytes()[0xE0000:0xE0000 + 0x10000]
        b.until(lambda: flash.read_bytes()[0xE0000:0xE0000 + 0x10000] != before, 30, "the copy to begin", 0.002)
        b.stop_qemu()
        check(flash.read_bytes()[0xE000:0x10000] == b"\xff" * 0x2000, "the rescue is selected meanwhile")
        now = flash.read_bytes()[0xE0000:0xE0000 + len(newer)]
        check(now != newer and now != new.ljust(len(newer), b"\xff"), "cut off in the middle")
        if tasmota:
            b.qemu = None
            subprocess_start(b)
            runs_tasmota(b, "Tasmota's rescue system starts instead")
            b.stop_qemu()
            # Its upload page would write this.
            image = bytearray(flash.read_bytes())
            image[0xE0000:0xE0000 + len(newer)] = newer
            image[0xE000:0x10000] = before_otadata(1)
            flash.write_bytes(image)
            subprocess_start(b)
            came_back(b, "9.0.2", "and an upload there brings ours back")
            b.api("POST", "firmware/rescue", {})
            runs_tasmota(b, "the way to Tasmota's rescue system")
            b.stop_qemu()
            # The same build put back there, with nothing of Tasmota's changed.
            image = bytearray(flash.read_bytes())
            image[0xE000:0x10000] = before_otadata(1)
            flash.write_bytes(image)
            subprocess_start(b)
            came_back(b, "9.0.2", "the same version comes back from there")
            b.until(lambda: "Self-test passed" in b.console().split("rst:0x")[-1], 30, "it to prove itself anew")
            check(True, "and proves itself anew")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "single slot: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def split(work, tasmota, layout, port, large):
    """From one slot to two, with Tasmota's own bootloader and rescue system,
    and a power cut in each place where one may come."""
    flash = Path(work) / f"flash-{port}.bin"
    b = Bench(work, port=port, radio=port + 1, control=port + 2, args=["--layout", layout], log="split.log")

    def change(**parts):
        """Writes into the flash while the bridge is off."""
        image = bytearray(flash.read_bytes())
        for at, data in parts.values():
            image[at:at + len(data)] = data
        flash.write_bytes(image)

    def refused(what):
        try:
            b.api("POST", "firmware/split", {})
            check(False, what)
        except ApiError as e:
            check("not_supported" in str(e), what, repr(e))
    try:
        b.start()
        b.set_up()
        # The emulator's own bootloader is none that this was tried with.
        fw = b.api("GET", "firmware")
        check(fw["layout"] == "single" and not fw["can_split"], f"{layout}: not with any bootloader", fw)
        refused(f"{layout}: nor when asked for")
        if not tasmota:
            return
        rescue = Path(tasmota).read_bytes()
        b.stop_qemu()
        change(loader=(0x1000, rescue[0x1000:0x8000]), rescue=(0x10000, rescue[0x10000:0xE0000]))
        b.start()
        fw = b.api("GET", "firmware")
        check(fw["can_split"] and fw["rescue"], f"{layout}: offered with Tasmota's", fw)
        new = make_image(work, "9.0.1", pages=PAGES if large else 0).read_bytes()
        status, body = upload(b, new)
        check(status == 200, f"{layout}: an update before", status, body)
        came_back(b, "9.0.1", f"{layout}: the version to move")
        b.api("PUT", "firmware/channel", {"channel": "beta"})
        starts = len(b.api("GET", "restarts"))
        table = flash.read_bytes()[0x8000:0x9000]

        # The power goes while the image is copied.
        last = 0x1E0000 + len(new) - 0x8000
        was = flash.read_bytes()[last:last + 0x8000]
        b.api("POST", "firmware/split", {})
        b.until(lambda: flash.read_bytes()[last:last + 0x8000] != was, 30, "the copy to begin", 0.002)
        b.stop_qemu()
        now = flash.read_bytes()
        check(now[0xE000:0x10000] == b"\xff" * 0x2000 and now[0x8000:0x9000] == table, f"{layout}: cut off, the old table stands")
        check(now[0x1E0000:0x1E0000 + len(new)] != new, f"{layout}: in the middle of the copy")
        subprocess_start(b)
        runs_tasmota(b, f"{layout}: Tasmota's rescue system starts instead")
        b.stop_qemu()
        # Its upload page would write this, which may be larger than what we take.
        if large:
            new = make_image(work, "9.0.1", pages=MOST).read_bytes()
        change(app=(0xE0000, new), choice=(0xE000, before_otadata(1)))
        subprocess_start(b)
        came_back(b, "9.0.1", f"{layout}: and an upload there brings ours back")

        b.api("POST", "firmware/split", {})
        b.until(lambda: "Changing to two slots" in b.console().split("Restarting to change")[-1], 30, "the change")
        b.until(lambda: slot(b) == "app1", 60, f"{layout}: the second slot", 0.4)
        now = flash.read_bytes()
        want = (BUILD / "partition_table/partition-table-unsigned.bin").read_bytes().ljust(0x1000, b"\xff")
        check(now[0x8000:0x9000] == want, f"{layout}: the table of a new installation")
        check(now[0x1E0000:0x1E0000 + len(new)] == new, f"{layout}: moved whole")
        check(now[0x1000:0x8000] == rescue[0x1000:0x8000], f"{layout}: the bootloader is as it was")
        check(now[0x10000:0xE0000] == rescue[0x10000:0xE0000], f"{layout}: and so is the rescue system")
        fw = b.api("GET", "firmware")
        check((fw["layout"], fw["room"], fw["rescue"], fw["can_split"], fw["channel"]) == ("two", ROOM, False, False, "beta"),
              f"{layout}: two slots, the settings kept", fw)
        r = b.api("GET", "restarts")
        check(len(r) > starts and r[-1]["why"] == "update", f"{layout}: the files kept", r)
        refused(f"{layout}: and only once")
        b.stop_qemu()
        moved = flash.read_bytes()

        # The power goes after the table and before the bootloader's choice.
        change(choice=(0xE000, b"\xff" * 0x2000))
        subprocess_start(b)
        runs_tasmota(b, f"{layout}: without a choice the rescue system starts from the first slot")
        b.stop_qemu()

        if large:
            # What crashes there leads back to the rescue system as well.
            flash.write_bytes(moved)
            change(app=(0x1E0000, make_image(work, "9.0.3", fault=CRASH).read_bytes()))
            seen = b.console().count("times in a row")
            subprocess_start(b)
            b.until(lambda: b.console().count("times in a row") > seen, 60, "the guard")
            runs_tasmota(b, f"{layout}: the rescue system after crashes")
            b.stop_qemu()

        # The next update takes the rescue system's place.
        flash.write_bytes(moved)
        b.start()
        status, body = upload(b, make_image(work, "9.0.2").read_bytes())
        check(status == 200, f"{layout}: an update after", status, body)
        if came_back(b, "9.0.2", f"{layout}: it runs"):
            fw = b.api("GET", "firmware")
            check((fw["slot"], fw["previous"]) == ("app0", "9.0.1"), f"{layout}: from the first slot, with the one before it kept", fw)
        status, body = upload(b, tasmota_app(tasmota), other=True)
        check(status == 200, f"{layout}: Tasmota by its file", status, body)
        runs_tasmota(b, f"{layout}: which runs")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, f"{layout}: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def split_large(work, tasmota):
    split(work, tasmota, "safeboot", 8212, False)


def split_middle(work, tasmota):
    split(work, tasmota, "middle-slot", 8222, False)


def split_small(work, tasmota):
    """As on the Bridge Pro, with an image as large as one can be there."""
    split(work, tasmota, "small-slot", 8242, True)


def finish(work, tasmota, port, body):
    """Right after Tasmota's upload page wrote a version that makes two slots
    of one by itself, as a board's build does. body(b, put, starts, info, new)"""
    if not tasmota:
        return
    b = Bench(work, port=port, radio=port + 1, control=port + 2, args=["--layout", "safeboot"], log="finish.log")
    flash, rescue = Path(work) / f"flash-{port}.bin", Path(tasmota).read_bytes()
    new = make_image(work, "9.1.0", finishes=True).read_bytes()

    def put(**parts):
        image = bytearray(flash.read_bytes())
        for at, data in parts.values():
            image[at:at + len(data)] = data
        flash.write_bytes(image)

    def starts():
        return b.console().count("on ESP32, start ")

    def info():
        try:    # soon, or a request from before the server ran would hold up the others
            return json.loads(b.raw("GET", "/api/info", timeout=1)[1])
        except (OSError, ValueError, http.client.HTTPException):
            return {}
    try:
        b.start()
        b.stop_qemu()
        put(loader=(0x1000, rescue[0x1000:0x8000]), rescue=(0x10000, rescue[0x10000:0xE0000]), app=(0xE0000, new),
            choice=(0xE000, before_otadata(1)), nvs=(0x9000, nvs_with_tasmota(work)), files=(0x3B0000, b"\xff" * 0x50000))
        body(b, put, starts, info, new)
        left = [int(x) for x in re.findall(r"ota: (\d+) bytes of stack left", b.console())]
        check(left and min(left) > 700, "with room on the task's stack", left)
        print(f"  the end of an installation leaves {left} bytes of the stack")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "finish: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def finishes(work, tasmota):
    """An installation over Tasmota ends with two slots, also after a power cut."""
    flash = Path(work) / "flash-8252.bin"

    def body(b, put, starts, info, new):
        last = 0x1E0000 + len(new) - 0x8000
        was = flash.read_bytes()[last:last + 0x8000]
        subprocess_start(b)
        b.until(lambda: flash.read_bytes()[last:last + 0x8000] != was, 90, "the copy to begin by itself", 0.002)
        check("Self-test passed" in b.console(), "only a version that found the network does it")
        b.stop_qemu()
        subprocess_start(b)
        runs_tasmota(b, "cut off, Tasmota's rescue system starts")
        b.stop_qemu()
        # Its upload page would write the same version again.
        put(app=(0xE0000, new), choice=(0xE000, before_otadata(1)))
        b.start()
        told = []
        b.until(lambda: told.append(info()) or told[-1].get("finishing"), 60, "the page is told", 0.1)
        check(told[-1]["mode"] == "setup", "before anything was set up", told[-1])
        # The first, the one that copies and resets, the one after it.
        b.until(lambda: starts() >= 3 and info(), 60, "the end of it", 0.4)
        time.sleep(8)
        check(starts() == 3 and not info().get("finishing"), "one more start, and no other", starts())
        b.set_up()
        fw = b.api("GET", "firmware")
        check((fw["layout"], fw["slot"], fw["rescue"], fw["can_split"], fw["tasmota"]) == ("two", "app1", False, False, True), "two slots without being asked", fw)
        check(b.api("GET", "restarts")[-1]["why"] == "update", "and why it started", b.api("GET", "restarts"))
    finish(work, tasmota, 8252, body)


def at_home(work, tasmota):
    """A bridge that has run a home for long, on the Bridge Pro's table: an
    update changes it by itself, not under anybody's hands, and all is kept."""
    if not tasmota:
        return
    b = Bench(work, port=8272, radio=8273, control=8274, args=["--layout", "small-slot"], log="home.log")
    flash, rescue = Path(work) / "flash-8272.bin", Path(tasmota).read_bytes()

    def starts():
        return b.console().count("on ESP32, start ")

    def home():
        """What somebody has set up, and what the devices are."""
        devices = {i: (d["name"], d["ready"], [(e["id"], e.get("name"), e["in"]) for e in d["eps"]]) for i, d in b.devices().items()}
        rules, groups = b.api("GET", "rules"), b.api("GET", "groups")
        return {"devices": devices, "rules": {k: v for k, v in rules.items() if k != "rev"},
                "groups": [(g["id"], g["name"]) for g in groups["groups"]], "drivers": b.raw("GET", "/api/drivers")[1],
                "mqtt": {k: v for k, v in b.api("GET", "mqtt").items() if k in ("enabled", "host", "port", "topic")},
                "network": b.api("GET", "network")["hostname"], "channel": b.api("GET", "firmware")["channel"]}

    def changing():
        try:
            return json.loads(b.raw("GET", "/api/info", timeout=1)[1])
        except (OSError, ValueError, http.client.HTTPException):
            return {}
    try:
        b.start()
        b.stop_qemu()
        image = bytearray(flash.read_bytes())
        image[0x1000:0x8000], image[0x10000:0xE0000] = rescue[0x1000:0x8000], rescue[0x10000:0xE0000]
        flash.write_bytes(image)
        b.start()
        b.set_up()
        b.online()
        b.pair_all()
        b.name_all()
        lamp = next(iter(b.devices()))
        b.api("PUT", "rules", {"rules": [{"id": "r1", "name": "Bell", "on": True, "when": [{"t": "event", "name": "bell"}], "if": [],
                                          "do": [{"a": "mqtt", "topic": "home/bell", "payload": "rang", "retain": False}]}], "links": []})
        b.raw("PUT", "/api/drivers/own.zb", b"#Z2Tv1\n# made up\n")
        b.api("PUT", "firmware/channel", {"channel": "beta"})
        b.api("PATCH", "devices/" + lamp, {"name": "The first of them"})
        time.sleep(8)     # the files are written by then
        was, network = home(), b.api("GET", "zigbee/network")
        check(len(was["devices"]) > 5 and was["channel"] == "beta", "a home", was)

        status, body = upload(b, make_image(work, "9.1.0", finishes=True, pages=PAGES).read_bytes())
        check(status == 200, "the update", status, body)
        came_back(b, "9.1.0", "runs")
        b.online()
        b.api("POST", "zigbee/permit", {"seconds": 200})
        n = starts()
        time.sleep(12)
        now = changing()
        check(starts() == n and now.get("finishing") and now["mode"] == "normal", "it waits while somebody pairs a device, and says so", starts() - n, now)
        check(b.api("GET", "firmware")["layout"] == "single", "with one slot until then")

        # The power goes: the version has proved itself by now, and has still to do it.
        b.stop_qemu()
        b.start()
        b.until(lambda: starts() >= 3 and changing().get("version") == "9.1.0", 90, "two slots after that start", 0.4)
        b.online()
        time.sleep(8)
        check(starts() == 3 and not changing().get("finishing"), "one more start, and no other", starts())
        fw = b.api("GET", "firmware")
        check((fw["layout"], fw["slot"], fw["version"]) == ("two", "app1", "9.1.0"), "two slots", fw)
        now = home()
        for k in was:
            check(now[k] == was[k], f"the same {k}", was[k], now[k])
        after = b.api("GET", "zigbee/network")
        differ = [k for k in network if k != "counter" and network[k] != after.get(k)]
        check(not differ and after["counter"] >= network["counter"], "the same network", differ)
        some = next(i for i, d in b.devices().items() if d["ready"])
        check(b.raw("POST", f"/api/devices/{some}/identify", b"{}")[0] < 500, "and it answers for its devices")
    except (TimeoutError, ApiError, OSError, StopIteration, KeyError) as e:
        check(False, "at_home: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def stays(work, tasmota):
    """A board that can't have two slots: its image is damaged where nothing runs."""
    def body(b, put, starts, info, new):
        bad = bytearray(new)
        bad[bad.index(b"The start stands still")] ^= 1
        put(app=(0xE0000, bytes(bad)))
        b.start()
        b.until(lambda: "This board can't have two slots" in b.console(), 90, "it is refused")
        b.until(lambda: info() and not info().get("finishing"), 60, "the bridge goes on", 0.4)
        time.sleep(15)
        check(starts() == 2 and not info().get("finishing"), "it isn't tried over and over", starts())
        b.set_up()
        fw = b.api("GET", "firmware")
        check(fw["layout"] == "single" and fw["rescue"], "and keeps what it has", fw)
    finish(work, tasmota, 8262, body)


def crashes(work, tasmota):
    """A version that crashes at every start must not lock anyone out."""
    b = Bench(work, port=8092, radio=8093, control=8094, args=["--layout", "two-slot"], log="crash.log")
    try:
        b.start()
        b.set_up()
        bad = make_image(work, "9.0.3", fault=CRASH).read_bytes()
        if tasmota:
            # Tasmota's bootloader stays on the board, whatever it knows of trials.
            b.stop_qemu()
            flash = Path(work) / "flash-8092.bin"
            image = bytearray(flash.read_bytes())
            image[0x1000:0x8000] = Path(tasmota).read_bytes()[0x1000:0x8000]
            flash.write_bytes(image)
            b.start()
        status, body = upload(b, bad)
        check(status == 200, "a crashing version is taken", status, body)
        time.sleep(3)
        if came_back(b, BASE, "the version before it runs again"):
            n = b.console().count("Guru Meditation")
            check(1 <= n <= 6, "after a few crashes", n)
            print(f"  two slots: back after {n} crashes", flush=True)
        if not tasmota:
            return
        b.stop()
        b.home = b.qemu = None
        b = Bench(work, port=8092, radio=8093, control=8094, args=["--tasmota", tasmota], log="crash1.log")
        b.start()
        b.set_up()
        status, body = upload(b, bad)
        check(status == 200, "with one slot too", status, body)
        b.until(lambda: "times in a row" in b.console(), 60, "the guard")
        runs_tasmota(b, "Tasmota's rescue system runs then")
        print(f"  one slot: the rescue system after {b.console().count('Guru Meditation')} crashes", flush=True)
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "crashes: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def hangs(work, tasmota):
    """Nor must one whose start stands still, which no watchdog ends."""
    b = Bench(work, port=8102, radio=8103, control=8104, args=["--layout", "two-slot"], log="hang.log")
    try:
        b.start()
        b.set_up()
        status, body = upload(b, make_image(work, "9.0.3", fault=HANG).read_bytes())
        check(status == 200, "a version that hangs is taken", status, body)
        time.sleep(3)
        if came_back(b, BASE, "the version before it runs again, too", 170):
            n = b.console().count("The start stands still")
            check(1 <= n <= 6, "after a few deadlines", n)
            print(f"  back after {n} starts that stood still", flush=True)
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "hangs: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def gives_way(work, tasmota, nvs, port):
    """A version that finds no network goes, and leaves Tasmota as it was."""
    b = Bench(work, port=port, radio=port + 1, control=port + 2, args=["--layout", "small-slot", "--no-net"], log="way.log")
    flash = Path(work) / f"flash-{port}.bin"
    try:
        subprocess_start(b)
        b.until(lambda: "Started; setup" in b.console(), 30, "the first start")
        b.stop_qemu()
        image, files = bytearray(flash.read_bytes()), bytes(range(1, 252)) * 6000
        files = files[:0x150000]
        image[0x2B0000:0x400000] = files
        image[0x9000:0xE000] = nvs
        if tasmota:
            rescue = tasmota_app(tasmota)
            image[0x10000:0x10000 + len(rescue)] = rescue
        flash.write_bytes(image)
        subprocess_start(b)
        b.until(lambda: "Self-test failed: no network" in b.console(), 110, "the end of the wait")
        check(True, "it gives up")
        if tasmota:
            runs_tasmota(b, "Tasmota's rescue system runs")
            check(flash.read_bytes()[0x2B0000:0x400000] == files, "and Tasmota's files are as they were")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "gives way: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def nothing_known(work, tasmota):
    """Tasmota's settings can't be read: nobody would find the bridge."""
    gives_way(work, tasmota, b"\xff" * 0x5000, 8152)


def once_more(work, tasmota):
    """The very version that had a network here before, installed again after
    Tasmota had been back."""
    build = (BUILD / "namibridge32.bin").read_bytes()[0xB0:0xD0].hex()[:9]
    gives_way(work, tasmota, nvs_with_tasmota(work, tasmota="00c0ffee", proved=build), 8162)


def no_network(work, tasmota):
    """A version that is new here and doesn't get into the known network gives
    way to what was there before; one that did once stays."""
    b = Bench(work, port=8142, radio=8143, control=8144, args=["--layout", "small-slot", "--no-net"], log="lost.log")
    flash = Path(work) / "flash-8142.bin"
    try:
        subprocess_start(b)
        b.until(lambda: "Started; setup" in b.console(), 30, "the first start")
        b.stop_qemu()
        image = bytearray(flash.read_bytes())
        image[0x9000:0xE000] = nvs_with_tasmota(work)
        if tasmota:
            rescue = tasmota_app(tasmota)
            image[0x10000:0x10000 + len(rescue)] = rescue
        flash.write_bytes(image)
        subprocess_start(b)
        b.until(lambda: "Self-test failed: no network" in b.console(), 110, "the end of the wait")
        check(b.console().count("starting once more") == 1, "it gives up, after a second start", b.console()[-1500:])
        if tasmota:
            runs_tasmota(b, "Tasmota's rescue system runs, right after Tasmota")
        b.stop_qemu()
        # The same with a network, and then without.
        flash.write_bytes(image)
        b.args.remove("--no-net")
        b.start()
        b.until(lambda: "Self-test passed" in b.console(), 30, "the network")
        b.stop_qemu()
        b.args.append("--no-net")
        subprocess_start(b)
        time.sleep(50)
        check("Started; setup" in b.console() and "Self-test" not in b.console(), "a version that had one waits for it", b.console()[-800:])
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "no network: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def first_install(work, tasmota):
    """Right after Tasmota with two slots, the other one holds Tasmota."""
    if not tasmota:
        return
    b = Bench(work, port=8122, radio=8123, control=8124, args=["--layout", "two-slot"], log="first.log")
    flash = Path(work) / "flash-8122.bin"
    try:
        b.start()
        b.stop_qemu()
        image, new = bytearray(flash.read_bytes()), make_image(work, "9.0.5", fault=HANG).read_bytes()
        old = tasmota_app(tasmota)
        image[0x1000:0x8000] = Path(tasmota).read_bytes()[0x1000:0x8000]
        image[0x10000:0x10000 + len(old)] = old
        image[0x1E0000:0x1E0000 + len(new)] = new
        image[0xE000:0x10000] = before_otadata(2)
        image[0x9000:0xE000] = b"\xff" * 0x5000  # nothing of ours yet
        flash.write_bytes(image)
        b.qemu = None
        subprocess_start(b)
        b.until(lambda: "times in a row" in b.console(), 180, "the guard after a start that hangs")
        check(b.console().count("The start stands still") == 5, "at the sixth start", b.console().count("The start stands still"))
        runs_tasmota(b, "Tasmota runs again")
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "first install: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def erased(work, tasmota):
    """Everything erased: new again, without Tasmota's Wi-Fi network."""
    b = Bench(work, port=8112, radio=8113, control=8114, args=["--layout", "two-slot"], log="erase.log")
    flash = Path(work) / "flash-8112.bin"
    try:
        b.start()
        b.stop_qemu()
        image = bytearray(flash.read_bytes())
        if not S3:
            image[0x9000:0xE000] = nvs_with_tasmota(work)
        flash.write_bytes(image)
        b.start()
        b.set_up()
        b.online()
        b.pair_all()
        info = b.api("GET", "info")
        check(info["mode"] == "normal" and (S3 or b.api("GET", "mqtt")["host"] == "192.0.2.5"), "a bridge in use", info)
        status, body = b.raw("POST", "/api/factory-reset", json.dumps({"bridge_id": "nope"}).encode())
        check(status == 400, "not without its id", status, body)
        status, body = b.raw("POST", "/api/factory-reset", json.dumps({"bridge_id": info["bridge_id"]}).encode())
        check(status == 202, "erased by its id", status, body)
        b.cookie = None
        b.until(lambda: b.api("GET", "info")["mode"] == "setup", 40, "a new bridge", 0.4)
        last = b.console().split("rst:0x")[-1]
        check("Wi-Fi network taken over" not in last and "setup not finished" in last, "Tasmota's network isn't taken over again")
        check(S3 or b"Made up network" in flash.read_bytes()[0x9000:0xE000], "but Tasmota finds its own settings")
        b.set_up()
        check(b.api("GET", "mqtt")["host"] == "", "no MQTT server", b.api("GET", "mqtt"))
        b.online()
        check(b.devices() == {}, "no devices", b.devices())
    except (TimeoutError, ApiError, OSError) as e:
        check(False, "erased: to the end", repr(e), b.console()[-1500:])
    finally:
        b.stop()


def subprocess_start(b):
    b.wait_up = lambda *a, **k: None
    b.start()
    del b.wait_up


def before_otadata(seq):
    sys.path.insert(0, str(ROOT / "tools"))
    from emulator import otadata
    return otadata(seq).ljust(0x2000, b"\xff")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--tasmota", metavar="FACTORY.BIN")
    p.add_argument("only", nargs="*", help="these tests only")
    a = p.parse_args()
    start, room = time.monotonic(), threading.Semaphore(AT_ONCE)

    def run(f, *args):
        with room:
            try:
                f(*args)
            except (Exception, SystemExit) as e:    # a test that can't go on has failed
                check(False, f"{f.__name__}: to the end", repr(e))

    with tempfile.TemporaryDirectory() as w:
        jobs = []
        for f in (two_slots, daily, single_slot, small_slot, middle_slot, own_two, own_one, own_small, crashes, hangs, no_network, nothing_known, once_more, first_install, erased,
                  split_large, split_middle, split_small, finishes, stays, at_home):
            if a.only and f.__name__ not in a.only or S3 and f not in (two_slots, daily, own_two, crashes, hangs, erased):
                continue
            d = Path(w, f.__name__)
            d.mkdir()
            jobs.append(threading.Thread(target=run, args=(f, str(d), None if S3 else a.tasmota)))
        for j in jobs:
            j.start()
        for j in jobs:
            j.join()
    print(f"test_update: {done} checks, {failed} failed, {time.monotonic() - start:.0f} s")
    sys.exit(failed > 0 or not done)
