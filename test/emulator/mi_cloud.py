# SPDX-License-Identifier: GPL-3.0-or-later
"""A made-up Xiaomi cloud: the sign-in by a scanned code and the few requests
the bridge makes, checked and answered as the real one does. Which host is
meant is the first part of the path here.

It was written after Xiaomi-cloud-tokens-extractor by Piotr Machowski (MIT),
and that program's own functions get along with it."""
import base64
import hashlib
import http.server
import json
import os
import threading
import time
import urllib.parse


def rc4(key, data):
    s, j = list(range(256)), 0
    for i in range(256):
        j = (j + s[i] + key[i % len(key)]) & 255
        s[i], s[j] = s[j], s[i]
    out, i, j = bytearray(), 0, 0
    for n in range(1024 + len(data)):
        i = (i + 1) & 255
        j = (j + s[i]) & 255
        s[i], s[j] = s[j], s[i]
        if n >= 1024:
            out.append(data[n - 1024] ^ s[(s[i] + s[j]) & 255])
    return bytes(out)


def b64(data):
    return base64.b64encode(data).decode()


class Cloud:
    USER = 1234567890

    def __init__(self, timeout=300):
        self.timeout = timeout
        self.secret, self.token = b64(os.urandom(16)), b64(os.urandom(90)) + "/+="
        self.homes = {}             # region: {home: [device]}
        self.shared = {}            # region: {(home, owner): [device]}
        self.keys = {}              # did: key
        self.broken = None          # what goes wrong
        self.patience = 600         # how long it waits for the scan before it wants to be asked again
        self.onward = False         # the token comes with an answer that sends on
        self.asked, self.wrong = [], []
        self.scanned = threading.Event()
        self.tickets = 0
        cloud = self

        class H(http.server.BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def do_GET(self):
                cloud.get(self)

            def do_POST(self):
                cloud.post(self)

            def log_message(self, *a):
                pass

            def say(self, status, text, headers=()):
                data = text.encode()
                self.send_response(status)
                for k, v in headers:
                    self.send_header(k, v)
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                self.wfile.write(data)
        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), H)
        self.server.daemon_threads = True
        self.port = self.server.server_port
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def add(self, region, home, name, mac, key, did=None, shared=None):
        did = did or "blt.3." + hashlib.sha256(mac.encode()).hexdigest()[:14]
        where = self.shared.setdefault(region, {}).setdefault((home, shared), []) if shared else self.homes.setdefault(region, {}).setdefault(home, [])
        where.append({"did": did, "name": name, "mac": mac, "token": "0" * 32, "model": "made.up.v1"})
        self.keys[did] = key

    def get(self, h):
        _, host, path = h.path.split("/", 2)
        path, _, query = path.partition("?")
        q = dict(urllib.parse.parse_qsl(query))
        base = "http://%s/" % h.headers["Host"]
        if host == "account.xiaomi.com" and path == "longPolling/loginUrl":
            if self.broken == "code":
                return h.say(200, '&&&START&&&{"code":70016,"desc":"no"}')
            if q.get("sid") != "xiaomiio" or q.get("callback") != "https://sts.api.io.mi.com/sts" or q.get("qs") != "%3Fsid%3Dxiaomiio%26_json%3Dtrue":
                self.wrong.append(h.path)
            self.tickets += 1
            t = "lp_%08d" % self.tickets
            return h.say(200, "&&&START&&&" + json.dumps({
                "loginUrl": base + "account.xiaomi.com/longPolling/login?ticket=%s&dc=sgp" % t, "qr": base + "account.xiaomi.com/pass/qr/login?ticket=%s&_qrsize=480" % t,
                "lp": base + "lp.account.xiaomi.com/lp/s?k=" + t, "timeout": self.timeout, "code": 0, "result": "ok"}))
        if host == "lp.account.xiaomi.com":
            if not self.scanned.wait(self.patience):
                return h.say(504, "")   # asked again, then
            return h.say(200, "&&&START&&&" + json.dumps({
                "userId": self.USER, "ssecurity": self.secret, "cUserId": "c-user", "passToken": "pass-token-of-the-account", "psecurity": "x",
                "location": base + "sts.api.io.mi.com/sts?d=1&auth=" + urllib.parse.quote(self.token[:20]), "code": 0}))
        if host == "sts.api.io.mi.com" and path == "sts":
            if self.broken == "token":
                return h.say(200, "ok")
            token = [("Set-Cookie", "userId=%d; Path=/" % self.USER), ("Set-Cookie", "serviceToken=%s; Path=/; HttpOnly" % self.token)]
            if self.onward:
                return h.say(302, "elsewhere", token + [("Location", base + "sts.api.io.mi.com/ok")])
            return h.say(200, "ok", token)
        if host == "sts.api.io.mi.com":
            return h.say(200, "ok")
        h.say(404, "")

    def post(self, h):
        h.rfile.read(int(h.headers.get("Content-Length") or 0))
        path, _, query = h.path.partition("?")
        _, host, path = path.split("/", 2)
        q = dict(urllib.parse.parse_qsl(query))
        region = "cn" if host == "api.io.mi.com" else host.split(".")[0]
        cookies = dict(c.strip().split("=", 1) for c in (h.headers["Cookie"] or "").split(";"))
        if self.broken == "refuse" or cookies.get("serviceToken") != self.token or cookies.get("userId") != str(self.USER) or h.headers["MIOT-ENCRYPT-ALGORITHM"] != "ENCRYPT-RC4":
            return h.say(401, "")
        key = hashlib.sha256(base64.b64decode(self.secret) + base64.b64decode(q["_nonce"])).digest()

        def sign(**p):
            text = "&".join(["POST", "/" + path.replace("app/", "", 1)] + ["%s=%s" % x for x in p.items()] + [b64(key)])
            return b64(hashlib.sha1(text.encode()).digest())
        data = rc4(key, base64.b64decode(q["data"])).decode()
        minutes = int.from_bytes(base64.b64decode(q["_nonce"])[8:], "big")
        if (rc4(key, base64.b64decode(q["rc4_hash__"])).decode() != sign(data=data) or q["signature"] != sign(data=q["data"], rc4_hash__=q["rc4_hash__"]) or
                q["ssecurity"] != self.secret or abs(minutes - time.time() / 60) > 2):
            self.wrong.append(h.path)
            return h.say(400, "")
        self.asked.append((region, path, data))
        answer = json.dumps({"code": 0, "message": "ok", "result": self.answer(region, path, json.loads(data))}, ensure_ascii=False)
        h.say(200, b64(rc4(key, answer.encode())))

    def answer(self, region, path, ask):
        own, shared = self.homes.get(region, {}), self.shared.get(region, {})
        if path == "app/v2/homeroom/gethome":
            return {"homelist": [{"id": str(x), "name": "home", "roomlist": []} for x in own], "has_more": False}
        if path == "app/v2/user/get_device_cnt":
            return {"own": {}, "share": {"share_family": [{"home_id": x, "home_owner": o} for x, o in shared]}}
        if path == "app/v2/home/home_device_list":
            l = own.get(ask["home_id"]) if ask["home_owner"] == self.USER else shared.get((ask["home_id"], ask["home_owner"]))
            return {"device_info": l, "has_more": False}
        if path == "app/v2/device/blt_get_beaconkey":
            return {"beaconkey": self.keys.get(ask["did"], ""), "mac": ""}
        return None
