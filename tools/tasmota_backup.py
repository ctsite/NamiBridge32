#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Backs up a Tasmota Zigbee bridge before NamiBridge32 takes its place.

    tools/tasmota_backup.py save 192.0.2.7 [--password …] [--out folder]
    tools/tasmota_backup.py convert folder
    tools/tasmota_backup.py install folder 192.0.2.7 namibridge32.bin
    tools/tasmota_backup.py back folder 192.0.2.7

save reads the bridge while it runs: the whole flash, its settings, rules and
files, and its Zigbee network with the devices' keys. It changes nothing
there but the level of its logs for a minute. The folder then has

    flash.bin              all of the flash, for a programmer on the bench
    tasmota.bin            the firmware, as Tasmota's upload page takes it
    config.dmp             the settings, as Tasmota's own backup has them
    files/                 the file system: Berry scripts, drivers, data
    commands.json          what the settings say, rules and timers included
    namibridge-import.jsonl   what NamiBridge32 takes over (docs/import.md)
    REPORT.md              what that is, and what has to be done by hand

convert writes the last two again, for instance after a file was corrected.
install has Tasmota put NamiBridge32 in its place, and only when the folder is
a whole backup of that very bridge. The page of a new Bridge Pro then takes
namibridge-import.jsonl (docs/import.md).
back brings Tasmota back to a board that runs NamiBridge32.

THE FOLDER HOLDS PASSWORDS AND THE ZIGBEE NETWORK'S KEYS. Nothing but this
computer's own files gets them; keep it out of any repository.
"""
import argparse
import base64
import concurrent.futures
import hashlib
import http.server
import json
import re
import socket
import struct
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request
import uuid
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import tasmota_convert  # noqa: E402

FLASH = 0x400000
SPARE = 32              # KB that stay free in Tasmota's file system
SLOT = 0x1D0000         # room for a firmware once NamiBridge32 has taken the rescue system's place
PIECE = 2048            # Tasmota's Berry gives no more in one answer
SETTINGS = ("Status 0", "Module", "Template", "GPIO", "Rule1", "Rule2", "Rule3", "Timers", "Var", "Mem", "Topic", "FullTopic",
            "GroupTopic", "MqttHost", "MqttPort", "MqttUser", "DeviceName", "Hostname", "Timezone", "TimeStd", "TimeDst",
            "Latitude", "Longitude", "TelePeriod", "SetOption65", "SetOption66", "SetOption112", "SetOption114", "SetOption118",
            "SetOption119", "SetOption120")
# What the reader of nb_move.c asks the radio for (zb_tasmota.h).
NIB, KEY, SEED, LINKS, COUNTERS = 0x0021, 0x003A, 0x0101, 4, 7
BUILD_MAGIC = b"DRBN"    # nb_ota.c
ZIGBEE_TX = 3552         # in a template
LOGS = ("WebLog", "MqttLog", "SysLog", "FileLog")


class Failed(Exception):
    pass


class Tasmota:
    def __init__(self, host, password=""):
        self.host, self.password = host, password

    def get(self, path, tries=4, timeout=10):
        h = {"Referer": f"http://{self.host}/"}
        if self.password:
            h["Authorization"] = "Basic " + base64.b64encode(b"admin:" + self.password.encode()).decode()
        for i in range(tries):
            try:
                with urllib.request.urlopen(urllib.request.Request(f"http://{self.host}{path}", headers=h), timeout=timeout) as r:
                    return r.read(), r.headers
            except urllib.error.HTTPError as e:
                if e.code == 401:
                    raise Failed("the password is wrong, or there is one: --password")
                why = e
            except OSError as e:
                why = e
            time.sleep(0.5 * (i + 1))
        raise Failed(f"{self.host} doesn't answer: {why}")

    def ask(self, command, tries=4):
        q = {"cmnd": command}
        if self.password:
            q = {"user": "admin", "password": self.password, **q}
        for i in range(tries):
            body, _ = self.get("/cm?" + urllib.parse.urlencode(q, quote_via=urllib.parse.quote))
            try:
                o = json.loads(body)
            except ValueError:
                time.sleep(0.3)
                continue
            if "WARNING" in o:
                raise Failed("the password is wrong, or there is one: --password")
            return o
        raise Failed(f"{command.split()[0]} has no readable answer")


def say(text):
    print(text, flush=True)


# ---- The flash, the settings and the files -----------------------------------------------


def read_flash(t, workers=3):
    def piece(at):
        for _ in range(5):
            got = t.ask(f"Br import flash return flash.read({at},{PIECE}).tob64()").get("Br")
            try:
                data = base64.b64decode(got, validate=True)
            except (TypeError, ValueError):
                data = b""
            if len(data) == PIECE:
                return data
            time.sleep(0.3)
        raise Failed(f"the flash can't be read at 0x{at:X}")

    out, start = bytearray(), time.monotonic()
    with concurrent.futures.ThreadPoolExecutor(workers) as pool:
        for data in pool.map(piece, range(0, FLASH, PIECE)):
            out += data
            if len(out) % 0x80000 == 0:
                say(f"  flash: {len(out) * 100 // FLASH} %, {time.monotonic() - start:.0f} s")
    return bytes(out)


def partitions(flash):
    out = {}
    for at in range(0x8000, 0x8C00, 32):
        magic, kind, sub, offset, size, name = struct.unpack("<HBBII16s", flash[at:at + 28])
        if magic != 0x50AA:
            break
        out[name.split(b"\0")[0].decode()] = (kind, sub, offset, size)
    return out


def image(flash, offset):
    """The firmware at offset, checked against its own checksums."""
    if flash[offset] != 0xE9:
        raise Failed(f"there is no firmware at 0x{offset:X}")
    at, check = offset + 24, 0xEF
    for _ in range(flash[offset + 1]):
        size = struct.unpack("<I", flash[at + 4:at + 8])[0]
        for b in flash[at + 8:at + 8 + size]:
            check ^= b
        at += 8 + size
    at += 15 - (at - offset) % 16
    if flash[at] != check:
        raise Failed("the firmware isn't whole: its checksum is wrong")
    at += 1
    if flash[offset + 23]:
        if hashlib.sha256(flash[offset:at]).digest() != flash[at:at + 32]:
            raise Failed("the firmware isn't whole: its hash is wrong")
        at += 32
    return flash[offset:at]


def running_app(flash):
    """Where the firmware that runs is: in the slot that otadata names."""
    slots = sorted((sub, offset) for kind, sub, offset, _ in partitions(flash).values() if kind == 0 and sub >= 0x10)
    data = next(((offset, size) for kind, sub, offset, size in partitions(flash).values() if kind == 1 and sub == 0), None)
    if not slots or not data:
        raise Failed("the partition table can't be read")
    seqs = [struct.unpack("<I", flash[data[0] + i * 0x1000:data[0] + i * 0x1000 + 4])[0] for i in (0, 1)]
    seq = max([s for s in seqs if s != 0xFFFFFFFF], default=1)
    return slots[(seq - 1) % len(slots)][1]


def read_files(t, out, folder="/"):
    n = 0
    page, _ = t.get("/ufsd?download=" + urllib.parse.quote(folder))
    for name in re.findall(r"href='ufsd\?download=([^']+)'", page.decode("utf-8", "replace")):
        name = urllib.parse.unquote(name)
        if name == "/" or not name.startswith(folder) or name.rstrip("/") == folder.rstrip("/"):
            continue
        body, headers = t.get("/ufsd?download=" + urllib.parse.quote(name), timeout=30)
        if "text/html" in headers.get("Content-Type", "") and b"ufsd?" in body:
            n += read_files(t, out, name)
            continue
        size = headers.get("Content-Length")
        if size and int(size) != len(body):
            raise Failed(f"{name} wasn't read whole")
        at = out / name.lstrip("/")
        if out.resolve() not in at.resolve().parents:
            raise Failed(f"a file with an odd name: {name}")
        at.parent.mkdir(parents=True, exist_ok=True)
        at.write_bytes(body)
        n += 1
    return n


# ---- Zigbee ------------------------------------------------------------------------------


class Radio:
    """Asks the bridge's radio; its replies are in the log only. Nothing in one
    names its question, so there is never more than one on its way."""

    def __init__(self, t):
        self.t, self.at, self.answers = t, 0, []

    def log(self):
        body, _ = self.t.get(f"/cs?c2={self.at}")
        head = re.match(rb"(\d+)\}1", body)
        if not head:
            raise Failed("its log can't be read")
        self.at = int(head[1])
        return body.decode("utf-8", "replace")

    def ask(self, request, entry):
        want = r'"ZbZNPReceived":"(%s[0-9A-Fa-f]*)"' % ("6133" if entry else "611C")
        for again in range(3):
            o = self.t.ask("ZbZNPSend " + request)
            if not isinstance(o.get("ZbZNPSend"), str):
                return None
            for i in range(8):
                time.sleep(0.05 if i else 0)
                m = re.search(want, self.log())
                if m:
                    if again:       # a second reply may be late
                        time.sleep(0.7)
                        self.log()
                    self.answers.append({"cmd": "ZbZNPSend " + request, "answer": m[1].upper()})
                    data = bytes.fromhex(m[1][4:])
                    return b"" if len(data) < 2 or data[0] else data[2:]
            time.sleep(0.7)
            self.log()
        raise Failed("its radio's replies don't come")

    def item(self, ident):
        return self.ask(f"211C{ident & 255:02X}{ident >> 8:02X}0000", False)

    def entry(self, table, n, size):
        return self.ask(f"213301{table & 255:02X}{table >> 8:02X}{n & 255:02X}{n >> 8:02X}0000{size:02X}", True)


def read_zigbee(t):
    """The questions of nb_move.c with their answers, one after the other."""
    out = []

    def keep(command):
        out.append({"cmd": command, "answer": t.ask(command)})
        return out[-1]["answer"]

    if "ZbConfig" not in keep("ZbConfig") or "ZbStatus0" not in keep("ZbStatus0"):
        return [], 0, 0
    devices = keep("ZbStatus1")["ZbStatus1"]
    known = set()
    for d in devices:
        one = keep("ZbStatus3 " + d["Device"])["ZbStatus3"][0]
        known.add(one.get("IEEEAddr", "").upper().replace("0X", ""))
    known.discard("")       # one that was never heard has no address, and no key
    say(f"  {len(devices)} Zigbee devices")
    if t.ask("SetOption66").get("SetOption66") != "OFF":
        raise Failed("SetOption66 is on, which would send the keys to the MQTT server; switch it off for the backup")
    levels = {k: v for k, v in t.ask("Status 3")["StatusLOG"].items() if k in LOGS}
    changed = {k: v for k, v in levels.items() if (v < 3) == (k == "WebLog")}
    radio, links, seen = Radio(t), 0, 0
    try:
        for k in reversed(LOGS):
            if k in changed:
                t.ask(f"{k} {3 if k == 'WebLog' else 2}")
        radio.log()
        if radio.item(NIB) is None:
            say("  its radio can't be asked for the devices' own keys")
            return out, len(devices), 0
        radio.item(KEY)
        for i in range(5):
            radio.entry(COUNTERS, i, 12)
        radio.item(SEED)
        for i in range(300):
            e = radio.entry(LINKS, i, 20)
            if len(e) != 20:
                break
            if e[8:16][::-1].hex().upper() in known:
                seen += 1
                links += e[16] in (1, 2)    # the others go by the key that all share
            if seen >= len(known):
                break
            if i % 50 == 49:
                say(f"  {seen} of the devices in {i + 1} places")
    finally:
        for k, v in changed.items():
            t.ask(f"{k} {v}")
    say(f"  {links} of them have a key of their own")
    return out + radio.answers, len(devices), links


# ---- The three commands --------------------------------------------------------------------


def save(a):
    t = Tasmota(a.host, a.password)
    status = t.ask("Status 0")
    if "StatusFWR" not in status:
        raise Failed("that isn't Tasmota")
    version, hostname = status["StatusFWR"]["Version"], status["StatusNET"]["Hostname"]
    out = Path(a.out or f"{hostname}-{time.strftime('%Y%m%d-%H%M')}")
    if out.exists():
        raise Failed(f"{out} is there already. Move it away, or name another folder with --out")
    out.mkdir(parents=True, mode=0o700)
    out.chmod(0o700)
    say(f"Tasmota {version} on {hostname}, into {out}")

    commands = {c: t.ask(c) for c in SETTINGS}
    commands["Status 0"] = status
    (out / "commands.json").write_text(json.dumps(commands, ensure_ascii=False, indent=1))
    config, _ = t.get("/dl")
    if len(config) < 4096:
        raise Failed("its settings can't be downloaded")
    (out / "config.dmp").write_bytes(config)
    say(f"  settings, and {read_files(t, out / 'files')} files")

    zigbee, devices, links = read_zigbee(t)
    (out / "zigbee.jsonl").write_text("".join(json.dumps(x, ensure_ascii=False) + "\n" for x in zigbee))

    if not a.no_flash:
        flash = read_flash(t)
        (out / "flash.bin").write_bytes(flash)
        app = image(flash, running_app(flash))
        (out / "tasmota.bin").write_bytes(app)
        say(f"  the firmware is whole, {len(app)} bytes")
        if len(app) > SLOT:
            say(f"  It is larger than the {SLOT >> 10} KB that NamiBridge32 has room for once it is installed: 'back' can't bring it back then.")
            say("  The way back is flash.bin, written by a cable with the case open")
    write_import(out)


def write_import(out):
    lines, report = tasmota_convert.convert(out)
    (out / "namibridge-import.jsonl").write_text("".join(json.dumps(x, ensure_ascii=False) + "\n" for x in lines))
    (out / "REPORT.md").write_text(report)
    for f in out.rglob("*"):
        f.chmod(0o700 if f.is_dir() else 0o600)
    say(report)
    say(f"NamiBridge32 takes {out / 'namibridge-import.jsonl'}")


def upload(url, name, data, headers=None, timeout=180):
    mark = uuid.uuid4().hex
    body = (f'--{mark}\r\nContent-Disposition: form-data; name="u2"; filename="{name}"\r\n'
            "Content-Type: application/octet-stream\r\n\r\n").encode() + data + f"\r\n--{mark}--\r\n".encode()
    r = urllib.request.Request(url, body, {"Content-Type": "multipart/form-data; boundary=" + mark, **(headers or {})})
    with urllib.request.urlopen(r, timeout=timeout) as f:
        return f.read()


def is_tasmota(host):
    try:
        return Tasmota(host).ask("Status 2", 1).get("StatusFWR", {}).get("Version")
    except (Failed, KeyError, AttributeError):
        return None


def wait_for(what, seconds, ready):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        got = ready()
        if got:
            return got
        time.sleep(2)
    raise Failed(f"{what} didn't come within {seconds} s")


def board_of(app):
    """The board an image of ours is for (nb_ota.c), or None."""
    mark = app[0x120:0x140] if app[:1] == b"\xe9" else b""
    return mark[4:].split(b"\0")[0].decode("ascii", "replace") if mark[:4] == BUILD_MAGIC else None


def board_with(commands):
    """The board a backup is of, by the pin that Tasmota sends to the radio on:
    names and builds are anyone's choice. None: another one."""
    pins = commands.get("Template", {}).get("GPIO") or []
    # A template leaves out GPIO6 to 8 and 11, which are the flash's.
    where = [0, 1, 2, 3, 4, 5, 9, 10, *range(12, 24)]
    tx = [gpio for gpio, what in zip(where, pins) if what == ZIGBEE_TX]
    return {(19,): "zbbpro", (2,): "zbgw03"}.get(tuple(tx))


def install(a):
    folder, t = Path(a.folder), Tasmota(a.host, a.password)
    app, commands = Path(a.image).read_bytes(), json.loads((folder / "commands.json").read_text())
    status = t.ask("Status 0")
    if status["StatusNET"]["Mac"] != commands["Status 0"]["StatusNET"]["Mac"]:
        raise Failed("the backup is of another bridge")
    flash = folder / "flash.bin"
    if not flash.exists() or flash.stat().st_size != FLASH or not (folder / "tasmota.bin").exists():
        raise Failed("the backup lacks the firmware, so there would be no way back: save it without --no-flash")
    if not (folder / "namibridge-import.jsonl").exists():
        raise Failed("the backup isn't converted yet")
    board, here = board_of(app), board_with(commands)
    if not here:
        raise Failed("its template has the Zigbee radio on other pins than a zbbpro or a zbgw03")
    if board != here:
        raise Failed(f"that image is for {board or 'something else'}, and this bridge is a {here}")
    server, me = serve({"/namibridge32.bin": app}, a.host)
    url = f"http://{me}:{server.server_port}/namibridge32.bin"
    say(f"Tasmota fetches NamiBridge32 from {url}")
    t.ask("OtaUrl " + url)
    t.ask("Upgrade 1")

    def ours():
        try:
            info = json.loads(urllib.request.urlopen(f"http://{a.host}/api/info", timeout=4).read())
            # It restarts once more, to take over the place of the rescue system.
            return None if info.get("finishing") else info.get("version")
        except (OSError, ValueError, AttributeError):
            return None
    version = wait_for("NamiBridge32", 300, ours)
    server.shutdown()
    say(f"NamiBridge32 {version} runs at http://{a.host}/")
    if here == "zbbpro":
        say(f"Open http://{a.host}/#move and give it {folder / 'namibridge-import.jsonl'}")
    else:
        say("Its Zigbee radio can't take over a network: pair the devices anew, and look into REPORT.md for the rest")


def serve(files, host):
    """These files from this computer, for that host. (server, own address)"""
    class Files(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            data = files.get(urllib.parse.unquote(self.path))
            if data is None:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            if self.command != "HEAD":
                try:
                    self.wfile.write(data)
                except OSError:     # Tasmota hangs up and asks again
                    self.close_connection = True

        do_HEAD = do_GET

        def log_message(self, *args):
            pass

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.connect((host.split(":")[0], 80))
        me = s.getsockname()[0]
    server = http.server.ThreadingHTTPServer((me, 0), Files)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server, me


def back(a):
    """NamiBridge32 leaves Tasmota's settings alone, so its own firmware and
    the files are all there is to bring back."""
    folder = Path(a.folder)
    app, host = (folder / "tasmota.bin").read_bytes(), a.host
    version = json.loads((folder / "commands.json").read_text())["Status 0"]["StatusFWR"]["Version"]
    if not is_tasmota(host):
        r = urllib.request.Request(f"http://{host}/api/firmware/rescue", b"{}", {"Content-Type": "application/json", "X-Nami": "1", "Cookie": a.cookie})
        try:
            urllib.request.urlopen(r, timeout=15).read()
            say("Restarting into Tasmota's rescue system")
        except urllib.error.HTTPError as e:
            why = e.read().decode("utf-8", "replace")
            if "no_rescue" not in why:
                raise Failed(f"NamiBridge32 refuses: {why}. With an admin password, use its Firmware page: Tasmota's rescue system, "
                             "or upload tasmota.bin there")
            if len(app) > SLOT:
                raise Failed(f"this Tasmota has {len(app) >> 10} KB and NamiBridge32 room for {SLOT >> 10}. What is left is flash.bin of the "
                             "backup, written by a cable with the case open, or a smaller build of Tasmota on its Firmware page")
            say("Uploading Tasmota")
            r = urllib.request.Request(f"http://{host}/api/firmware/upload?other=1", app,
                                       {"Content-Type": "application/octet-stream", "X-Nami": "1", "Cookie": a.cookie})
            urllib.request.urlopen(r, timeout=180).read()
        time.sleep(5)
        wait_for("Tasmota", 120, lambda: is_tasmota(host))
    now = is_tasmota(host)
    if "safeboot" in now:
        say(f"Its rescue system {now} runs; uploading Tasmota {version}")
        Tasmota(host).get("/up")    # what comes next is taken for firmware only after this page
        answer = upload(f"http://{host}/u2?fsz={len(app)}", "tasmota.bin", app, {"Referer": f"http://{host}/"})
        if not re.search(rb"(?i)successful", answer):
            say("  it doesn't say that it took it")
        time.sleep(5)
        now = wait_for("Tasmota", 150, lambda: (is_tasmota(host) or "safeboot") if "safeboot" not in (is_tasmota(host) or "safeboot") else None)
    say(f"Tasmota {now} runs")
    if now != version:
        say(f"That isn't the version of the backup, {version}")

    t = Tasmota(host, a.password)
    was, are = (tasmota_convert.settings_texts(x) for x in ((folder / "config.dmp").read_bytes(), t.get("/dl")[0]))
    if was and was[0] and was[0] != are[0]:     # what brought NamiBridge32 here, maybe
        t.ask("OtaUrl " + was[0])
    was, are = ("\0".join(x[1:]).rstrip("\0") for x in (was, are))
    say("Its settings are as they were" if was == are else "Its settings differ: restore config.dmp on Configuration, Restore Configuration")
    put_files(t, folder / "files")


def put_files(t, files):
    """Only what is missing or different. Tasmota fetches them itself."""
    have = Path(files)
    todo = []
    for f in sorted((x for x in have.rglob("*") if x.is_file()), key=lambda x: x.stat().st_size):
        name = "/" + f.relative_to(have).as_posix()
        try:
            body = t.get("/ufsd?download=" + urllib.parse.quote(name), tries=2)[0]
        except Failed:
            body = None
        if body != f.read_bytes():
            todo.append(name)
    if not todo:
        say("Its files are as they were")
        return
    secret = uuid.uuid4().hex   # in the address, since the files have passwords

    at = {name: f"/{secret}{name}" for name in todo}
    server, me = serve({at[name]: (have / name[1:]).read_bytes() for name in todo}, t.host)
    for name in todo:
        # Smallest first, so what is left out is large: mostly a radio's firmware, which Tasmota
        # needs to flash it and not to run. A file system filled to the brim keeps no settings.
        free = t.ask("UfsFree").get("UfsFree")
        size = len((have / name[1:]).read_bytes()) // 1024 + 1
        if isinstance(free, int) and size + SPARE > free:
            say(f"  {name}: left in the backup, since it has {size} KB and Tasmota's file system {free} KB of room now")
            continue
        for parent in list(Path(name).parents)[-2::-1]:
            t.ask(f"UfsMkdir {parent}")     # there already, mostly
        # A large file takes it a minute, and it answers nobody meanwhile.
        want, got, end = (have / name[1:]).read_bytes(), None, time.monotonic() + 150
        try:
            t.ask(f"UrlFetch http://{me}:{server.server_port}{urllib.parse.quote(at[name])}", 1)
        except Failed:
            pass
        while got != want and time.monotonic() < end:
            time.sleep(1)
            try:
                got = t.get("/ufsd?download=" + urllib.parse.quote(name), 1, 30)[0]
            except Failed:
                pass
        say(f"  {name}: {'brought back' if got == want else 'COULD NOT BE BROUGHT BACK'}")
    server.shutdown()
    say("Restart it once, so that its scripts run")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="do", required=True)
    s = sub.add_parser("save")
    s.add_argument("host")
    s.add_argument("--password", default="", help="of its web page")
    s.add_argument("--out", metavar="FOLDER")
    s.add_argument("--no-flash", action="store_true", help="without the firmware, which takes some minutes")
    s = sub.add_parser("convert")
    s.add_argument("folder")
    s = sub.add_parser("install")
    s.add_argument("folder")
    s.add_argument("host")
    s.add_argument("image")
    s.add_argument("--password", default="", help="of Tasmota's web page")
    s = sub.add_parser("back")
    s.add_argument("folder")
    s.add_argument("host")
    s.add_argument("--password", default="", help="of Tasmota's web page")
    s.add_argument("--cookie", default="", help="of a signed-in NamiBridge32 page, when it has an admin password")
    args = p.parse_args()
    try:
        if args.do == "save":
            save(args)
        elif args.do == "convert":
            write_import(Path(args.folder))
        elif args.do == "install":
            install(args)
        else:
            back(args)
    except Failed as e:
        sys.exit(f"Stopped: {e}")
