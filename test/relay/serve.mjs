// SPDX-License-Identifier: GPL-3.0-or-later
//
// The relay (relay/usage/worker.mjs) as it is, on a port of this computer, with
// something in Google Analytics' place: for test/emulator/test_home.py usage.
//
//     node test/relay/serve.mjs      prints its port
//
// GET /got: every report and what Analytics would have been sent for it.
// GET /answer?code=503: what every report is answered from now on; 0: by the relay.

import {createServer} from 'node:http';
import relay from '../../relay/usage/worker.mjs';

const got = [];
let sent = [], code = 0;
globalThis.fetch = async (url, o) => {
  if (new URL(url).hostname !== 'www.google-analytics.com') throw new Error('to nobody else: ' + url);
  sent.push(JSON.parse(o.body));
  return new Response(null, {status: 204});
};

const server = createServer((req, res) => {
  const parts = [];
  req.on('data', d => parts.push(d));
  req.on('end', async () => {
    const url = new URL(req.url, 'http://relay.invalid'), body = Buffer.concat(parts);
    const say = (status, data) => { res.writeHead(status, {'Content-Type': 'application/json'}); res.end(data === undefined ? '' : JSON.stringify(data)); };
    if (url.pathname === '/got') return say(200, got);
    if (url.pathname === '/answer') { code = Number(url.searchParams.get('code')); return say(200, {}); }
    if (!url.pathname.startsWith('/usage/')) return say(404, {});
    sent = [];
    const later = [];
    const request = new Request(url, {method: req.method, headers: req.headers, body: body.length ? body : undefined});
    Object.defineProperty(request, 'cf', {value: {country: 'TW'}});
    const r = code ? new Response(null, {status: code}) : await relay.fetch(request, {GA_MEASUREMENT_ID: 'G-TEST', GA_API_SECRET: 'made up'}, {waitUntil: p => later.push(p)});
    const said = await r.text();
    await Promise.all(later);
    got.push({path: url.pathname, method: req.method, headers: req.headers, body: body.toString(), status: r.status, said, sent});
    res.writeHead(r.status, Object.fromEntries(r.headers));
    res.end(said);
  });
});
server.listen(0, '127.0.0.1', () => console.log(server.address().port));
