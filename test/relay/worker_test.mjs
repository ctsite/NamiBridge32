// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests of the usage statistics relay (relay/usage/worker.mjs), with Google
// Analytics played by the test: node --test test/relay/worker_test.mjs
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {test} from 'node:test';
import worker from '../../relay/usage/worker.mjs';

const read = (name) => readFileSync(new URL(name, import.meta.url), 'utf8');
const report = () => JSON.parse(read('../fixtures/usage/report.json'));
const update = () => JSON.parse(read('../fixtures/usage/update.json'));
const ENV = {GA_MEASUREMENT_ID: 'measurement', GA_API_SECRET: 'secret&more'};
const HOST = 'https://bridge.example';
const MAX_MODELS = 48;

// Sends a request to the relay and returns its answer, with what it sent on.
// google: the status of each answer in turn, the last one for all after it.
async function send(body, {path = '/usage/v1', method = 'POST', headers = {}, country = 'TW', env = ENV, google = [204]} = {}) {
  const text = typeof body === 'string' ? body : JSON.stringify(body);
  const all = {
    'Content-Type': 'application/json',
    'Content-Length': String(Buffer.byteLength(text ?? '')),
    'User-Agent': 'NamiBridge32',
    'CF-Connecting-IP': '192.0.2.7',
    ...headers,
  };
  for (const name of Object.keys(all)) if (all[name] === null) delete all[name];
  const request = new Request(HOST + path, {method, headers: all, body: method === 'POST' ? text : undefined});
  Object.defineProperty(request, 'cf', {value: {country}});
  const sent = [], later = [];
  const real = globalThis.fetch;
  globalThis.fetch = async (url, init) => {
    const status = google[Math.min(sent.length, google.length - 1)];
    sent.push({url: new URL(url), init, body: JSON.parse(init.body)});
    if (status === 'down') throw new TypeError('no connection');
    return new Response(null, {status});
  };
  try {
    const res = await worker.fetch(request, env, {waitUntil: (p) => later.push(p)});
    await Promise.all(later);
    const answer = await res.text();
    return {status: res.status, headers: res.headers, body: answer ? JSON.parse(answer) : null, sent};
  } finally {
    globalThis.fetch = real;
  }
}

const eventsOf = (r) => r.sent.flatMap((s) => s.body.events);
const zigbee = (n, change = {}) => Array.from({length: n}, (_, i) => ({via: 'zigbee', kind: 'lamp', maker: `_TZ3000_${String(i).padStart(8, 'x')}`,
  model: 'TS0502B', devices: 1, ...change}));

test('a daily report becomes two bridge events and one per kind of device', async () => {
  const r = await send(report());
  assert.equal(r.status, 204);
  assert.equal(r.headers.get('Cache-Control'), 'no-store');
  assert.equal(r.sent.length, 1);
  const {url, init, body} = r.sent[0];
  assert.equal(url.origin + url.pathname, 'https://www.google-analytics.com/mp/collect');
  assert.deepEqual([...url.searchParams], [['measurement_id', 'measurement'], ['api_secret', 'secret&more']]);
  assert.equal(init.method, 'POST');
  assert.deepEqual(init.headers, {'Content-Type': 'application/json'});

  const session = body.events[0].params.session_id;
  assert.match(session, /^[0-9]{10}$/);
  const always = {session_id: session, engagement_time_msec: 1,
    fw_version: '0.11.0', release: 'stable', fw_origin: 'official', channel: 'stable', board: 'zbbpro'};
  const more = {psram: 'yes', zigbee: 'online', radio_fw: 'Z-Stack 20250321', device_range: '6_20'};
  const group = (via, kind, maker, model, group_devices) => ({name: 'device_group', params: {...always, via, kind, maker, model, group_devices}});
  assert.deepEqual(body, {
    client_id: '1804289383.846930886',
    consent: {ad_user_data: 'DENIED', ad_personalization: 'DENIED'},
    user_location: {country_id: 'TW'},
    events: [
      {name: 'bridge_report', params: {
        ...always, ...more,
        report_type: 'daily', layout: 'single', network: 'wifi', bluetooth: 'on', mqtt: 'on',
        devices: 9, zigbee_devices: 7, bluetooth_devices: 1, wifi_devices: 1,
        triggers: 12, links: 2, zigbee_groups: 3, circuits: 1,
      }},
      {name: 'bridge_health', params: {
        ...always, ...more,
        uptime_range: 'under_1d', crashed: 'yes', crash_after: '1h_24h', crash_at: '400d8b2e 400d91c4 40085a10',
        uptime_h: 17, restarts: 3, crashes: 2, hangs: 0, rollbacks: 0, low_voltage: 0, power_ons: 0, zigbee_restarts: 0,
      }},
      group('zigbee', 'lamp', '_TZ3000_abcdefgh', 'TS0502B', 4),
      group('zigbee', 'switch', '_TZ3000_abcdefgh', 'TS0002', 2),
      group('bluetooth', 'climate', 'none', 'none', 1),
      group('wifi', 'lamp', 'none', 'none', 1),
      group('zigbee', 'door', 'unknown', 'other', 1),
    ],
  });
});

test('nothing of the request itself is passed on', async () => {
  const r = await send(report());
  const all = r.sent[0].url.href + JSON.stringify(r.sent[0].init);
  for (const part of ['192.0.2.7', 'NamiBridge32', 'bridge.example']) assert.ok(!all.includes(part), part);
});

test('an update is a single event with both versions', async () => {
  const r = await send(update());
  assert.equal(r.status, 204);
  const events = eventsOf(r);
  assert.deepEqual(events, [{name: 'bridge_update', params: {
    session_id: events[0].params.session_id, engagement_time_msec: 1,
    fw_version: '0.11.0', prev_version: '0.10.0', release: 'stable', fw_origin: 'official', channel: 'stable', board: 'zbbpro',
  }}]);
});

test('the test path marks every event, the other none', async () => {
  const large = {...report(), devices: MAX_MODELS, models: zigbee(MAX_MODELS)};
  const debug = await send(large, {path: '/usage/test'});
  assert.equal(debug.status, 204);
  assert.ok(eventsOf(debug).every((e) => e.params.debug_mode === 1));
  assert.ok(eventsOf(await send(large)).every((e) => !('debug_mode' in e.params)));
});

test('the country only when it is known', async () => {
  for (const country of ['XX', 'T1', null, '', 'tw', 'TWN']) {
    const r = await send(report(), {country});
    assert.equal(r.status, 204);
    assert.ok(!('user_location' in r.sent[0].body), String(country));
  }
});

test("a build of one's own says so in every event", async () => {
  for (const r of [report(), update()]) {
    const events = eventsOf(await send({...r, official: false, crash_at: null}));
    assert.ok(events.length && events.every((e) => e.params.fw_origin === 'own'));
  }
});

test('how a bridge runs', async () => {
  const health = async (change) => {
    const r = await send({...report(), ...change});
    assert.equal(r.status, 204, JSON.stringify(change));
    return eventsOf(r).find((e) => e.name === 'bridge_health').params;
  };
  const restarts = (change) => ({power: 0, planned: 0, rollback: 0, low_voltage: 0, crash: 0, watchdog: 0, zigbee: 0, other: 0, ...change});
  for (const [h, want] of [[0, 'under_1d'], [23, 'under_1d'], [24, '1d_7d'], [167, '1d_7d'], [168, '7d_30d'], [719, '7d_30d'], [720, 'over_30d']]) {
    assert.equal((await health({uptime_h: h})).uptime_range, want, String(h));
  }
  for (const [h, want] of [[0, 'under_1h'], [1, '1h_24h'], [23, '1h_24h'], [24, '1d_7d'], [168, 'over_7d'], [null, 'unknown']]) {
    assert.equal((await health({crash_after_h: h})).crash_after, want, String(h));
  }
  const quiet = await health({restarts: restarts(), crash_after_h: null, crash_at: null});
  assert.deepEqual([quiet.crashed, quiet.crash_after, quiet.crash_at, quiet.restarts, quiet.crashes], ['no', 'none', 'none', 0, 0]);
  assert.equal((await health({crash_at: null})).crash_at, 'unknown');
  assert.equal((await health({official: false, crash_at: null})).crash_at, 'unknown');
  const all = await health({restarts: {power: 1, planned: 2, rollback: 3, low_voltage: 4, crash: 5, watchdog: 6, zigbee: 7, other: 8}});
  assert.deepEqual([all.restarts, all.crashes, all.hangs, all.rollbacks, all.low_voltage, all.power_ons, all.zigbee_restarts], [36, 11, 6, 3, 4, 1, 7]);
  const hung = await health({restarts: restarts({watchdog: 1}), crash_after_h: 2});
  assert.deepEqual([hung.crashed, hung.crash_after], ['yes', '1h_24h']);
  assert.equal((await health({zigbee: 'off', radio: null})).radio_fw, 'none');
});

test('versions, boards and an empty bridge', async () => {
  const beta = {...report(), firmware: '0.11.0-beta.2', channel: 'beta', devices: 0, models: []};
  const [{params}] = eventsOf(await send(beta));
  assert.equal(params.release, 'beta');
  assert.equal(params.device_range, '0');
  assert.deepEqual([params.devices, params.zigbee_devices, params.bluetooth_devices, params.wifi_devices], [0, 0, 0, 0]);
  for (const [n, want] of [[1, '1_5'], [5, '1_5'], [6, '6_20'], [20, '6_20'], [21, '21_50'], [50, '21_50'], [51, 'over_50']]) {
    const r = await send({...report(), devices: n, models: zigbee(1, {devices: n})});
    assert.equal(eventsOf(r)[0].params.device_range, want, String(n));
  }
  for (const radio of ['EmberZNet 9.1.2.0', 'EZSP 8', 'ZNP 2.7.1']) {
    assert.equal(eventsOf(await send({...report(), radio}))[0].params.radio_fw, radio);
  }
});

test('names the relay does not know become other', async () => {
  // "constructor" is a property of every object, and must not count as known.
  const r = await send({...report(), board: 'esp32p4', devices: 1, models: zigbee(1, {kind: 'constructor'})});
  assert.equal(r.status, 204);
  const [bridge, , group] = eventsOf(r);
  assert.equal(bridge.params.board, 'other');
  assert.equal(group.params.kind, 'other');
});

test('makers and models as devices tell them, but nothing that could be an address', async () => {
  const status = async (change) => (await send({...report(), devices: 1, models: zigbee(1, change)})).status;
  for (const model of ['TS0601', 'lumi.sensor_ht.agl02', 'TRADFRI bulb E27 WS opal 980lm', 'RB 285 C', '929001953101', 'Dimmer-Switch-ZB3.0',
    'LXN-1S27LX1.0', 'Smart+ Plug', 'frient A/S', 'Signify Netherlands B.V.', 'CCT (warm)', 'A', 'x'.repeat(32)]) {
    assert.equal(await status({model}), 204, model);
  }
  for (const model of ['', ' TS0601', 'TS0601 ', 'x'.repeat(33), 'Küche', '客廳', 'a"b', 'a\\b', 'a<b>', 'a\nb', 'me@example.com', '-x',
    '00124B00DEADBEEF', 'plug 00124b00deadbeef', 5, null]) {
    assert.equal(await status({model}), 400, String(model));
    assert.equal(await status({maker: model}), 400, String(model));
  }
});

test('Analytics takes the largest report, in two requests', async () => {
  const long = (i) => String(i).padStart(32, 'x');
  const models = Array.from({length: MAX_MODELS}, (_, i) => ({via: 'zigbee', kind: 'curtain', maker: long(i), model: long(i), devices: 20}));
  const largest = {...report(), id: '2147483647.2147483647', firmware: '100.100.100-beta.100', channel: 'stable', radio: 'EmberZNet 123.123.123.123',
    uptime_h: 99999, restarts: Object.fromEntries(Object.keys(report().restarts).map((k) => [k, 999])), crash_after_h: 99999,
    crash_at: Array(8).fill('4201848e').join(' '), triggers: 999, links: 999, zigbee_groups: 999, circuits: 999, devices: 960, models};
  const r = await send(largest, {path: '/usage/test'});
  assert.equal(r.status, 204, JSON.stringify(r.body));
  assert.deepEqual(r.sent.map((s) => s.body.events.length), [25, 25]);
  const [first, second] = r.sent.map((s) => s.body);
  assert.deepEqual({...first, events: 0}, {...second, events: 0});
  assert.equal(new Set(eventsOf(r).map((e) => e.params.session_id)).size, 1);
  assert.equal(new Set(eventsOf(r).slice(2).map((e) => e.params.maker)).size, MAX_MODELS);
  for (const e of eventsOf(r)) {
    assert.ok(Object.keys(e.params).length <= 25, `${e.name} has ${Object.keys(e.params).length}`);
    for (const [k, v] of Object.entries(e.params)) {
      assert.ok(k.length <= 40 && String(v).length <= 100, `${k}: ${v}`);
    }
  }
  // One that fills its list may have more devices than are in it.
  assert.equal((await send({...largest, devices: 999})).status, 204);
  assert.equal((await send({...largest, devices: 959})).body.field, 'devices');
  assert.equal((await send({...largest, models: [...models, ...zigbee(1)]})).body.field, 'models');
  // All that the bridge ever writes is shorter than what is taken.
  assert.ok(JSON.stringify(largest).length < 8192 - 100, String(JSON.stringify(largest).length));
});

test('the rest of a large report is worth no second try of the whole', async () => {
  const large = {...report(), devices: MAX_MODELS, models: zigbee(MAX_MODELS)};
  const failed = await send(large, {google: [500, 204]});
  assert.equal(failed.status, 502);
  assert.equal(failed.sent.length, 1);
  for (const rest of [500, 'down']) assert.equal((await send(large, {google: [204, rest]})).status, 204);
});

test('a report that is not exactly right is refused, and not passed on', async () => {
  const model = (change) => ({...report(), models: [{...report().models[0], ...change}, ...report().models.slice(1)]});
  const without = (name) => { const r = report(); delete r[name]; return r; };
  const cases = [
    ['a field too many', {...report(), name: 'Living Room'}, 'name'],
    ['updated_from in a daily report', {...report(), updated_from: '0.10.0'}, 'updated_from'],
    ['an update without it', {...report(), report: 'update'}, 'updated_from'],
    ['a cause too few', {...report(), restarts: {crash: 1}}, 'restarts'],
    ['a cause too many', {...report(), restarts: {...report().restarts, task: 1}}, 'restarts'],
    ['a cause as text', {...report(), restarts: {...report().restarts, crash: 'abort()'}}, 'restarts'],
    ['too many restarts', {...report(), restarts: {...report().restarts, crash: 1000}}, 'restarts'],
    ['restarts as a list', {...report(), restarts: [1]}, 'restarts'],
    ['an uptime below zero', {...report(), uptime_h: -1}, 'uptime_h'],
    ['a time without a crash', {...report(), restarts: {...report().restarts, crash: 0}}, 'crash_after_h'],
    ['a place without a crash', {...report(), restarts: {...report().restarts, crash: 0}, crash_after_h: null}, 'crash_at'],
    ['a place in a build of one\'s own', {...report(), official: false}, 'crash_at'],
    ['a place in words', {...report(), crash_at: 'nb_bridge:ABC'}, 'crash_at'],
    ['nine places', {...report(), crash_at: Array(9).fill('4201848e').join(' ')}, 'crash_at'],
    ['an empty place', {...report(), crash_at: ''}, 'crash_at'],
    ['an unknown report', {...report(), report: 'hourly'}, 'report'],
    ['a number as text', {...report(), devices: '9'}, 'devices'],
    ['a flag as a number', {...report(), psram: 1}, 'psram'],
    ['half a device', {...report(), devices: 8.5}, 'devices'],
    ['a sum that differs', {...report(), devices: 8}, 'devices'],
    ['devices that are left out', {...report(), devices: 10}, 'devices'],
    ['too many devices', {...report(), devices: 1000}, 'devices'],
    ['models that are not a list', {...report(), models: {}}, 'models'],
    ['a model that is not an object', {...report(), models: [null]}, 'models'],
    ['a model with a field too many', model({ieee: '00124B00DEADBEEF'}), 'models'],
    ['no devices of a model', model({devices: 0}), 'models'],
    ['a Zigbee device without a maker', model({maker: null}), 'models'],
    ['a Zigbee device with neither', model({maker: null, model: null}), 'models'],
    ['a Bluetooth device with a maker', model({via: 'bluetooth'}), 'models'],
    ['another way to reach one', model({via: 'matter'}), 'models'],
    ['the same twice', {...report(), devices: 8, models: [report().models[0], report().models[0]]}, 'models'],
    ['an id that starts with 0', {...report(), id: '0123.456'}, 'id'],
    ['an id in one part', {...report(), id: '1804289383'}, 'id'],
    ['no id', {...report(), id: null}, 'id'],
    ['an id with a line after it', {...report(), id: '1.2\n'}, 'id'],
    ['a version with words', {...report(), firmware: '0.11.0-dirty'}, 'firmware'],
    ['a board with capitals', {...report(), board: 'ZBBPro'}, 'board'],
    ['another channel', {...report(), channel: 'nightly'}, 'channel'],
    ['a network by its name', {...report(), network: 'Home Wi-Fi'}, 'network'],
    ['a radio in words', {...report(), radio: 'my own'}, 'radio'],
    ['another state', {...report(), zigbee: 'forming'}, 'zigbee'],
    ...Object.keys(report()).filter((k) => k !== 'schema').map((k) => [`no ${k}`, without(k), k]),
  ];
  for (const [what, body, field] of cases) {
    const r = await send(body);
    assert.equal(r.status, 400, what);
    assert.deepEqual(r.body, {error: 'bad_report', field}, what);
    assert.equal(r.sent.length, 0, what);
  }
});

test('formats it does not know', async () => {
  for (const schema of [2, '1', undefined]) {
    const r = await send({...report(), schema});
    assert.equal(r.status, 400);
    assert.deepEqual(r.body, {error: 'schema'});
    assert.equal(r.sent.length, 0);
  }
  for (const body of ['', '{', '[]', 'null', '"x"']) {
    const r = await send(body);
    assert.equal(r.status, 400, body);
    assert.equal(r.body.error, 'bad_report', body);
  }
});

test('requests that are not a report', async () => {
  const status = async (body, options) => (await send(body, options)).status;
  assert.equal(await status(report(), {headers: {'Content-Type': 'text/plain'}}), 415);
  assert.equal(await status(report(), {headers: {'Content-Type': 'application/jsonp'}}), 415);
  assert.equal(await status(report(), {headers: {'Content-Type': 'application/json; charset=utf-8'}}), 204);
  assert.equal(await status(report(), {headers: {'Content-Length': null}}), 411);
  const long = JSON.stringify(report()) + ' '.repeat(8192);
  assert.equal(await status(long), 413);
  assert.equal(await status(long, {headers: {'Content-Length': '100'}}), 413);
  assert.equal(await status(report(), {headers: {'Content-Length': 'x'}}), 413);
  for (const path of ['/usage/', '/usage/v1/', '/usage/v2', '/usage']) assert.equal(await status(report(), {path}), 404, path);
  assert.equal(await status(null, {method: 'GET', path: '/usage/test'}), 405);
  const del = await send(null, {method: 'DELETE'});
  assert.equal(del.status, 405);
  assert.equal(del.headers.get('Allow'), 'GET, POST');
  const hello = await send(null, {method: 'GET'});
  assert.equal(hello.status, 200);
  assert.deepEqual(hello.body, {schemas: [1]});
  assert.equal(hello.headers.get('Access-Control-Allow-Origin'), null);
});

test('Google not answering, and secrets that are not set', async () => {
  for (const google of [500, 302, 'down']) {
    const r = await send(report(), {google: [google]});
    assert.equal(r.status, 502);
    assert.deepEqual(r.body, {error: 'upstream'});
  }
  for (const env of [{}, {GA_MEASUREMENT_ID: 'x'}, {GA_API_SECRET: 'x'}]) {
    const r = await send(report(), {env});
    assert.equal(r.status, 503);
    assert.equal(r.sent.length, 0);
  }
});

test('every kind the bridge tells and every board has a name', async () => {
  const listed = read('../../components/nb_zigbee/src/zb_dev.c').match(/KINDS\[\][^{]*\{([^}]*)\}/)[1];
  const kinds = [...listed.matchAll(/"(\w+)"/g)].map((m) => m[1]);
  assert.ok(kinds.length >= 18, String(kinds));
  for (const kind of kinds) {
    const r = await send({...report(), devices: 1, models: zigbee(1, {kind})});
    assert.equal(eventsOf(r)[2].params.kind, kind);
  }
  const boards = read('../../tools/release.py').match(/^BOARDS = \[(.*)\]/m)[1].match(/\w+/g);
  assert.ok(boards.length >= 3);
  for (const board of boards) assert.equal(eventsOf(await send({...report(), board}))[0].params.board, board);
});

test('no key is written down', () => {
  for (const name of ['worker.mjs', 'wrangler.toml']) {
    const source = read(`../../relay/usage/${name}`);
    assert.doesNotMatch(source, /G-[A-Z0-9]{6,}/);
    assert.doesNotMatch(source, /api_secret=\w/);
    assert.doesNotMatch(source, /account_id|zone_id/);
  }
});

const install = (change = {}) => ({schema: 1, did: 'start', board: 'zbgw03', firmware: '0.11.0', reason: null, ...change});

test('the web installer says what became of an installation', async () => {
  const at = '/usage/install';
  const r = await send(install(), {path: at});
  assert.equal(r.status, 204);
  assert.equal(r.sent[0].body.client_id, '1.1');
  const session = r.sent[0].body.events[0].params.session_id;
  assert.deepEqual(eventsOf(r), [{name: 'install_start', params: {session_id: session, engagement_time_msec: 1, fw_version: '0.11.0', release: 'stable', board: 'zbgw03'}}]);
  const failed = eventsOf(await send(install({did: 'fail', reason: 'noBoard'}), {path: at}))[0];
  assert.deepEqual([failed.name, failed.params.fail_reason], ['install_fail', 'noBoard']);
  assert.equal(eventsOf(await send(install({did: 'fail', reason: 'somethingNew'}), {path: at}))[0].params.fail_reason, 'other');
  assert.equal(eventsOf(await send(install({did: 'done', firmware: '0.12.0-beta.1'}), {path: at}))[0].params.release, 'beta');
  assert.equal(eventsOf(await send(install(), {path: '/usage/test'}))[0].params.debug_mode, 1);
  for (const [change, field] of [[{did: 'copy'}, 'did'], [{reason: 'noBoard'}, 'reason'], [{did: 'fail'}, 'reason'], [{did: 'fail', reason: 'a b'}, 'reason'],
    [{board: '<b>'}, 'board'], [{firmware: 'x'}, 'firmware'], [{ssid: 'home'}, 'ssid']]) {
    const bad = await send(install(change), {path: at});
    assert.deepEqual([bad.status, bad.body, bad.sent.length], [400, {error: 'bad_report', field}, 0]);
  }
  // A report isn't taken there, nor the other way round.
  assert.equal((await send(report(), {path: at})).status, 400);
  assert.equal((await send(install())).status, 400);
  const get = await send(undefined, {path: at, method: 'GET'});
  assert.deepEqual([get.status, get.headers.get('Allow')], [405, 'POST']);
});

test('every reason of the installer has a name in Analytics', () => {
  const words = JSON.parse(read('../../i18n/install/en.json')), code = read('../../relay/usage/worker.mjs');
  const known = /const REASONS = new Set\(\[([^\]]+)/.exec(code)[1];
  const own = new Set(Object.keys(words).filter((k) => /^x\./.test(k)).map((k) => k.slice(2).replace(/U$/, '')).filter((k) => !/^bk/.test(k)));
  for (const k of own) assert.ok(known.includes(`'${k}'`), k);
});
