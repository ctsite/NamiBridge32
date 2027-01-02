#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A HomeKit controller that does what it is told: one line of JSON each, one back.

    hap_controller.py <address> <port>

home_apps.py starts it, with a Python that has aiohomekit. Nothing is looked for
in the network, since the emulator can't be found there.
"""
import asyncio
import json
import sys
from unittest.mock import MagicMock

from aiohomekit.characteristic_cache import CharacteristicCacheMemory
from aiohomekit.controller.ip.controller import IpController
from aiohomekit.controller.ip.discovery import IpDiscovery
from aiohomekit.model.categories import Categories
from aiohomekit.model.feature_flags import FeatureFlags
from aiohomekit.model.status_flags import StatusFlags
from aiohomekit.zeroconf import HomeKitService

HOST, PORT = sys.argv[1], int(sys.argv[2])
# The emulator counts for its keys many times longer than a chip does.
PATIENCE = 60


def about(ident):
    return HomeKitService(name="bridge", id=ident, model="bridge", feature_flags=FeatureFlags(0), status_flags=StatusFlags(0), config_num=1,
                          state_num=1, category=Categories.BRIDGE, protocol_version="1.0", type="_hap._tcp.local.", address=HOST, addresses=[HOST], port=PORT)


class Controller:
    def __init__(self):
        self.c = IpController(char_cache=CharacteristicCacheMemory(), zeroconf_instance=MagicMock())
        self.p, self.news = None, []

    async def pair(self, q):
        finish = await IpDiscovery(self.c, about("00:00:00:00:00:00")).async_start_pairing("bridge")
        self.p = await finish(q["code"])
        self.p._async_description_update(about(self.p.id))
        self.p.dispatcher_connect(lambda d: self.news.extend([*k, v.get("value")] for k, v in d.items()))
        return self.p.id

    async def list(self, _):
        return await self.p.list_accessories_and_characteristics()

    async def get(self, q):
        return [[*k, v] for k, v in (await self.p.get_characteristics([tuple(i) for i in q["ids"]])).items()]

    async def put(self, q):
        return [[*k, v] for k, v in (await self.p.put_characteristics([tuple(i) for i in q["values"]])).items()]

    async def listen(self, q):
        await self.p.subscribe([tuple(i) for i in q["ids"]])

    async def heard(self, _):
        out, self.news[:] = list(self.news), []
        return out

    async def crowd(self, q):
        """A home's other hubs and phones: more connections of the same pairing, each reads everything and listens."""
        self.more = [self.c.load_pairing(f"more{i}", dict(self.p.pairing_data)) for i in range(q["many"])]
        self.hears = [set() for _ in self.more]

        async def one(i, m):
            m._async_description_update(about(self.p.id))
            m.dispatcher_connect(lambda d: self.hears[i].update(d))
            for again in (True, True, False):
                try:
                    await m.list_accessories_and_characteristics()
                    return await m.subscribe([tuple(x) for x in q["ids"]])
                except Exception:  # noqa: BLE001, as a hub tries again
                    if not again:
                        raise
        return [repr(r) for r in await asyncio.gather(*[one(i, m) for i, m in enumerate(self.more)], return_exceptions=True) if isinstance(r, Exception)]

    async def crowd_heard(self, _):
        """Of each of them: what has changed since this was asked last."""
        out, self.hears[:] = [sorted(h) for h in self.hears], [set() for _ in self.hears]
        return out

    async def crowd_leaves(self, _):
        for m in self.more:
            await m.close()

    async def unpair(self, _):
        return await self.p.remove_pairing(self.p.pairing_data["iOSPairingId"])


async def main():
    c = Controller()
    print(json.dumps({"r": "ready"}), flush=True)
    while line := await asyncio.get_running_loop().run_in_executor(None, sys.stdin.readline):
        q = json.loads(line)
        try:
            out = {"r": await asyncio.wait_for(getattr(c, q["do"])(q), PATIENCE)}
        except Exception as e:  # noqa: BLE001
            out = {"error": repr(e)}
        print(json.dumps(out, default=str), flush=True)


asyncio.run(main())
