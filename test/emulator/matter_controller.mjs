#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A Matter controller that does what it is told: one line of JSON each, one back.
//
//     matter_controller.mjs <address> <port> <folder for what it keeps>
//
// home_apps.py starts it. Nothing is looked for in the network: it is paired at its
// address, and found there again. What the emulator announces does get out of QEMU, but
// with addresses that only count inside, and an app that heard it in time went by those.

import { createRequire } from "node:module";
import { networkInterfaces } from "node:os";
import { createInterface } from "node:readline";

// matter.js is in the folder of NB_MATTER_JS, not beside this file.
const from = createRequire(`${process.env.NB_MATTER_JS ?? process.cwd()}/package.json`);
const { Environment, Logger, LogLevel } = from("@matter/general");
const { ServerNode, ControllerBehavior } = from("@matter/node");
const { PeerSet } = from("@matter/protocol");
const { ManualPairingCodeCodec } = from("@matter/types");
const { GeneralCommissioning } = from("@matter/types/clusters");
from("@matter/nodejs");

const [HOST, PORT, FOLDER] = process.argv.slice(2);
const PATIENCE = 100_000;      // the emulator counts for its keys many times longer than a chip does
Logger.level = process.env.DEBUG ? LogLevel.DEBUG : LogLevel.FATAL;
Logger.destinations.default.write = text => process.stderr.write(text + "\n");     // stdout is for the answers
Environment.default.vars.set("storage.path", FOLDER);
// It listens to this computer alone.
Environment.default.vars.set("mdns.networkInterface", Object.entries(networkInterfaces()).find(([, all]) => all.some(i => i.internal))[0]);

// Once paired a bridge is looked for by what it announces. So it is told where that is.
const there = { type: "udp", ip: HOST, port: +PORT }, find = PeerSet.prototype.for;
PeerSet.prototype.for = function (address) {
    const p = find.call(this, address);
    p.descriptor.operationalAddress ??= there;
    return p;
};
const node = await ServerNode.create(ServerNode.RootEndpoint.with(ControllerBehavior),
    { id: "test", network: { ble: false }, controller: { adminFabricLabel: "test" }, commissioning: { enabled: false } });
await node.start();

let peer;
const events = [], heard = new Set();
const sleep = ms => new Promise(r => setTimeout(r, ms));
const plain = v => JSON.parse(JSON.stringify(v ?? null, (_, x) => typeof x === "bigint" ? Number(x) : x));
const at = n => [...peer.endpoints].find(e => e.number === n);

// Every press, for as long as the endpoint is there.
function listen() {
    for (const e of peer.endpoints) {
        if (!e.events.switch || heard.has(e)) continue;
        heard.add(e);
        for (const [name, press] of [["multiPressComplete", 0], ["longPress", "hold"]]) {
            e.events.switch[name]?.on(v => events.push([e.number, press || (v.totalNumberOfPressesCounted === 2 ? "double" : "single")]));
        }
    }
}

async function seen() {
    while (!peer.lifecycle.isSeeded || !peer.lifecycle.isOnline) await sleep(100);
    listen();
}

const DO = {
    async pair({ code }) {
        const { passcode, shortDiscriminator } = ManualPairingCodeCodec.decode(code.replaceAll("-", ""));
        peer = await node.peers.forDescriptor({ addresses: [there], discriminator: shortDiscriminator << 8, commissioningMode: 1 });
        await peer.commission({ passcode, autoSubscribe: true, onAttestationFailure: () => true, regulatoryCountryCode: "XX",
            regulatoryLocation: GeneralCommissioning.RegulatoryLocationType.Outdoor });
        await seen();
    },
    // One that was paired before, with the same folder.
    async known() {
        peer = [...node.peers].find(p => p.lifecycle.isCommissioned);
        await seen();
    },
    async list() {
        listen();
        const all = {};
        for (const e of [...peer.endpoints]) {
            try { all[e.number] = plain(e.state); } catch { /* it is just being taken away */ }
        }
        return all;
    },
    async call({ calls, many }) {
        const out = calls.map(() => null);
        let next = 0;
        await Promise.all(Array.from({ length: many }, async () => {
            while (next < calls.length) {
                const i = next++, [n, cluster, name, args] = calls[i];
                try { await at(n).commands[cluster][name](args ?? undefined); } catch (e) { out[i] = String(e?.message ?? e); }
            }
        }));
        return out;
    },
    async heard() { return events.splice(0); },
    async unpair() { await peer.decommission(); },
};

const late = () => new Promise((_, no) => setTimeout(no, PATIENCE, new Error("it took too long")));
createInterface({ input: process.stdin }).on("line", async line => {
    const q = JSON.parse(line);
    let out;
    try {
        out = { r: await Promise.race([DO[q.do](q), late()]) ?? null };
    } catch (e) {
        out = { error: String(process.env.DEBUG ? e?.stack : e?.message ?? e) };
    }
    console.log(JSON.stringify(out));
}).on("close", () => process.exit(0));
console.log(JSON.stringify({ r: "ready" }));
