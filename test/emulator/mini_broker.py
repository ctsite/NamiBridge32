# SPDX-License-Identifier: GPL-3.0-or-later
"""A small MQTT 3.1.1 broker for the tests: QoS 0 and 1, retained messages and
last wills, on a thread of its own. It keeps every message it gets."""
import socket
import struct
import threading
import time


def matches(pattern, topic):
    p, t = pattern.split("/"), topic.split("/")
    for i, part in enumerate(p):
        if part == "#":
            return True
        if i >= len(t) or part not in ("+", t[i]):
            return False
    return len(p) == len(t)


class Broker:
    def __init__(self, port=0):
        self.messages = []          # (time, topic, payload, retained)
        self.retained = {}
        self.clients = {}           # socket -> [patterns]
        self.cut = None             # (bytes, seconds): messages come in two parts
        self.gone = False           # nobody gets in; see away()
        self.lock = threading.Lock()
        self.server = socket.create_server(("127.0.0.1", port))
        self.port = self.server.getsockname()[1]
        threading.Thread(target=self._accept, daemon=True).start()

    def close(self):
        self.server.close()
        for c in list(self.clients):
            c.close()

    def away(self, gone):
        """Out of reach for a while; what is retained stays."""
        self.gone = gone
        for c in list(self.clients) if gone else ():
            c.shutdown(socket.SHUT_RDWR)

    def publish(self, topic, payload, retain=False):
        if isinstance(payload, str):
            payload = payload.encode()
        with self.lock:
            self.messages.append((time.monotonic(), topic, payload.decode("utf8", "replace"), retain))
            if retain:
                self.retained[topic] = payload
                if not payload:
                    del self.retained[topic]
            to = [c for c, pats in self.clients.items() if any(matches(p, topic) for p in pats)]
        for c in to:
            self._send(c, topic, payload, False)

    def wait(self, topic, check=None, since=0, timeout=10):
        """The first message on topic (a pattern) from index `since` on."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            with self.lock:
                for _, t, p, r in self.messages[since:]:
                    if matches(topic, t) and (check is None or check(p)):
                        return t, p, r
            time.sleep(0.02)
        return None

    @staticmethod
    def _packet(head, body):
        n, size = len(body), b""
        while True:
            size += bytes([n % 128 | (0x80 if n > 127 else 0)])
            n //= 128
            if not n:
                return bytes([head]) + size + body

    def _send(self, c, topic, payload, retained):
        t = topic.encode()
        packet = self._packet(0x31 if retained else 0x30, struct.pack(">H", len(t)) + t + payload)
        try:
            if self.cut:
                c.sendall(packet[:self.cut[0]])
                time.sleep(self.cut[1])
                packet = packet[self.cut[0]:]
            c.sendall(packet)
        except OSError:
            pass

    def _accept(self):
        while True:
            try:
                c, _ = self.server.accept()
            except OSError:
                return
            if self.gone:
                c.close()
                continue
            threading.Thread(target=self._serve, args=(c,), daemon=True).start()

    def _serve(self, c):
        will = None
        f = c.makefile("rb")

        def text(b, at):
            n = struct.unpack(">H", b[at:at + 2])[0]
            return b[at + 2:at + 2 + n], at + 2 + n

        try:
            while True:
                head = f.read(1)
                if not head:
                    break
                n = shift = 0
                while True:
                    b = f.read(1)[0]
                    n |= (b & 127) << shift
                    shift += 7
                    if not b & 128:
                        break
                body = f.read(n)
                kind = head[0] >> 4
                if kind == 1:
                    _, at = text(body, 0)
                    flags = body[at + 1]
                    _, at = text(body, at + 4)
                    if flags & 4:
                        topic, at = text(body, at)
                        payload, at = text(body, at)
                        will = (topic.decode(), payload, bool(flags & 0x20))
                    with self.lock:
                        self.clients[c] = []
                    c.sendall(b"\x20\x02\x00\x00")
                elif kind == 3:
                    topic, at = text(body, 0)
                    if head[0] >> 1 & 3:
                        c.sendall(b"\x40\x02" + body[at:at + 2])
                        at += 2
                    self.publish(topic.decode(), body[at:], bool(head[0] & 1))
                elif kind == 8:
                    at, codes, new = 2, b"", []
                    while at < len(body):
                        p, at = text(body, at)
                        at += 1
                        new.append(p.decode())
                        codes += b"\x00"
                    c.sendall(self._packet(0x90, body[:2] + codes))
                    with self.lock:
                        self.clients[c] += new
                        kept = [(t, p) for t, p in self.retained.items() if any(matches(x, t) for x in new)]
                    for t, p in kept:
                        self._send(c, t, p, True)
                elif kind == 12:
                    c.sendall(b"\xd0\x00")
                elif kind == 14:
                    will = None
                    break
        except (OSError, IndexError, struct.error):
            pass
        with self.lock:
            self.clients.pop(c, None)
        c.close()
        if will:
            self.publish(*will)
