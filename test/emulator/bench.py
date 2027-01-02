# SPDX-License-Identifier: GPL-3.0-or-later
"""The firmware in QEMU with a made-up home on its radio port.

    test/emulator/bench.py [--fresh] [--port 8032]

starts both, sets the bridge up without a password, pairs the home and names
its devices, and leaves it running for the page, until Ctrl-C. The tests use
the Bench class.
"""
import argparse
import http.client
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
FAKE_HOME = ROOT / "test/host/build/fake_home"
BUILD = Path(os.environ.get("NB_BUILD_ROOT", Path.home() / "esp/build/namibridge32")) / os.environ.get("NB_EMULATOR", "emulator")
GUEST = "10.0.2.15"     # what QEMU's network gives the bridge
HOST = "10.0.2.2"       # this computer, seen from the bridge

NAMES = {
    0x1A01: ("Hall switch", {"1": "Hall light", "2": "Porch light"}),
    0x1A02: ("Living room switch", {"1": "Ceiling light", "2": "Wall lights", "3": "Corner lamp"}),
    0x1A03: ("Desk plug", {}),
    0x1A04: ("Bedroom lamp", {}),
    0x1A05: ("Landing repeater", {}),
    0x1A06: ("Bathroom switch", {}),
    0x1A07: ("Stairs switch", {"1": "Stairs down", "2": "Stairs up"}),
    0x1A08: ("Reading lamp", {}),
    0x1A09: ("Kitchen presence", {}),
    0x1A0A: ("Study switch", {"1": "Study light", "2": "Shelf light", "3": "Fan", "4": "Heater"}),
    0x2B01: ("Bedside remote", {}),
    0x2B02: ("Dimmer knob", {}),
    0x2B03: ("Landing climate", {}),
    0x2B04: ("Bedroom climate", {}),
    0x2B05: ("Front door", {}),
    0x2B06: ("Study motion", {}),
}


def ieee(node):
    return "FADEC000A55A%04X" % node


class ApiError(Exception):
    def __init__(self, status, body):
        super().__init__(f"{status} {body}")
        self.status, self.body = status, body


class Bench:
    def __init__(self, work, port=8032, radio=8042, control=8043, args=(), fresh=True, log="qemu.log", copies=1):
        self.work = Path(work)
        # NB_PORTS=20000 moves all of them, when something else has one of these.
        move = int(os.environ.get("NB_PORTS", 0))
        self.flash = self.work / f"flash-{port}.bin"
        self.port, self.radio, self.control = port + move, radio + move, control + move
        self.args = list(args)
        self.log = self.work / log
        self.qemu = self.home = None
        self.cookie = None
        self.fresh = fresh
        self.copies = copies
        self.tested = 0         # frames sent in the network its radio came with, whose key is public
        self.half = False       # and the radio doesn't tell how many, until told "half"

    # -- programs
    def start(self):
        if not shutil.which("qemu-system-xtensa") or "IDF_PATH" not in os.environ:
            sys.exit("ESP-IDF's environment isn't set: see README.md")
        if not FAKE_HOME.exists() or not (BUILD / "namibridge32.bin").exists():
            sys.exit("Build first: make -C test/host fake_home && tools/build.sh emulator")
        cmd = [sys.executable, str(ROOT / "tools/emulator.py"), "--port", str(self.port), "--radio", str(self.radio),
               "--log", str(self.log), "--flash", str(self.flash), *self.args]
        if not self.home:
            for p in (self.port, self.radio, self.control, self.port + 3):
                with socket.socket() as c:
                    if not c.connect_ex(("127.0.0.1", p)):
                        raise RuntimeError(f"port {p} is taken by another program: try NB_PORTS=20000")
        if self.fresh:
            cmd.append("--fresh")
        self.fresh = False
        self.qemu = subprocess.Popen(cmd, stderr=subprocess.DEVNULL)
        if not self.home:
            self.start_home()
        self.wait_up()

    def start_home(self):
        self.home = subprocess.Popen([str(FAKE_HOME), str(self.radio), str(self.control), str(self.copies)],
                                     env={**os.environ, **({"FAKE_HOME_TESTED": str(self.tested)} if self.tested else {}),
                                          **({"FAKE_HOME_HALF": "1"} if self.half else {})})

    def stop_home(self):
        self.home.terminate()
        self.home.wait()
        self.home = None

    def stop_qemu(self):
        self.qemu.terminate()
        self.qemu.wait()

    def stop(self):
        if self.qemu:
            self.stop_qemu()
        if self.home:
            self.stop_home()

    def wait_up(self, timeout=30):
        self.until(lambda: self.api("GET", "info"), timeout, "the web server", 0.3)

    def restarted(self, do, timeout=40):
        """Does what restarts the bridge, and waits for the new start."""
        n = self.console().count("Started; setup")
        r = do()
        self.until(lambda: self.console().count("Started; setup") > n, timeout, "the restart", 0.2)
        self.wait_up(10)
        return r

    def console(self):
        return re.sub(r"\x1b\[[0-9;]*m", "", self.log.read_text("utf8", "replace")) if self.log.exists() else ""

    # -- the bridge's API
    def raw(self, method, path, body=None, headers=None, timeout=15):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=timeout)
        h = {"Host": GUEST, "X-Nami": "1", **(headers or {})}
        if self.cookie:
            h["Cookie"] = self.cookie
        try:
            c.request(method, path, body, h)
            r = c.getresponse()
            data = r.read()
            got = r.getheader("Set-Cookie")
            if got:
                self.cookie = got.split(";")[0]
            return r.status, data
        finally:
            c.close()

    def api(self, method, path, body=None):
        if body is not None and not isinstance(body, (bytes, str)):
            body = json.dumps(body, ensure_ascii=False).encode()
        # The radio installs its firmware before the bridge answers.
        status, data = self.raw(method, "/api/" + path, body, timeout=60 if path in ("zigbee", "zigbee/firmware", "zigbee/move", "zigbee/move/file") else 15)
        out = json.loads(data) if data else {}
        if status >= 300:
            raise ApiError(status, out)
        return out

    @staticmethod
    def until(check, timeout, what, every=0.1):
        end = time.monotonic() + timeout
        last = None
        while time.monotonic() < end:
            try:
                last = check()
                if last:
                    return last
            except (OSError, http.client.HTTPException, ApiError) as e:
                last = e
            time.sleep(every)
        raise TimeoutError(f"waited {timeout} s for {what}; last: {last!r}")

    def set_up(self):
        self.api("PUT", "lang", {"lang": "en"})
        self.api("POST", "admin/decline", {})
        self.api("POST", "setup/finish", {})

    # -- the home
    def ask(self, line):
        with socket.create_connection(("127.0.0.1", self.control), timeout=5) as c:
            c.sendall(line.encode())
            out = b""
            while True:
                b = c.recv(4096)
                if not b:
                    return out.decode().strip()
                out += b

    def advertise(self, mac, service, rssi=-60, times=1, gap=0.05, kind=0x16):
        """What a Bluetooth sensor sends: service data with its UUID, in hex. Or another kind of data."""
        d = bytes.fromhex(service)
        data = bytes([2, 1, 6, len(d) + 1, kind]) + d
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
            for _ in range(times):
                u.sendto(bytes.fromhex(mac) + bytes([rssi & 255]) + data, ("127.0.0.1", self.port))
                time.sleep(gap)

    def devices(self):
        return {d["ieee"]: d for d in self.api("GET", "devices")["devices"]}

    def online(self, timeout=40):
        self.until(lambda: self.api("GET", "zigbee")["state"] == "online", timeout, "the Zigbee network")

    def pair_all(self, timeout=60):
        self.api("POST", "zigbee/permit", {"seconds": 200})
        self.until(lambda: self.ask("permit") != "0", 5, "the radio to take devices")
        self.ask("join all")
        self.until(lambda: sum(d["ready"] for d in self.devices().values()) == len(NAMES) * self.copies, timeout, "the home to be paired",
                   0.5)
        self.api("POST", "zigbee/permit", {"seconds": 0})

    def name_all(self):
        for k in range(self.copies):
            more = f" {k + 1}" if k else ""
            for node, (name, eps) in NAMES.items():
                self.api("PATCH", "devices/" + ieee(node + 0x100 * k),
                         {"name": name + more, "eps": {i: n + more for i, n in eps.items()}})


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--fresh", action="store_true")
    p.add_argument("--port", type=int, default=8032)
    p.add_argument("--work", default=str(BUILD), help="where the flash file and the log go")
    a = p.parse_args()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    b = Bench(a.work, port=a.port, radio=a.port + 10, control=a.port + 11, fresh=a.fresh, log=f"bench-{a.port}.log")
    try:
        b.start()
        if b.api("GET", "info")["mode"] == "setup":
            b.set_up()
        b.online()
        if not b.devices():
            b.pair_all()
            b.name_all()
        print(f"http://127.0.0.1:{a.port}  control port {a.port + 11}", flush=True)
        b.qemu.wait()
    except KeyboardInterrupt:
        pass
    finally:
        b.stop()


if __name__ == "__main__":
    main()
