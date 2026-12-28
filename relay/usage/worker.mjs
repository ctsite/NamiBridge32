// SPDX-License-Identifier: GPL-3.0-or-later
//
// The usage statistics relay: a Cloudflare Worker between the bridges whose
// owners share statistics and Google Analytics (docs/usage-statistics.md).
//
// A bridge posts its own small report. The relay checks every field, adds
// the country the request came from, and passes the numbers on as Analytics
// events. The bridge's address, headers and anything else stay here, and
// nothing is logged or stored. The web installer says here whether an
// installation worked, for visitors who allowed the site to count, so that
// nothing of Google's is in the page that writes a board. The two values that let anyone write to the
// Analytics property are secrets of the Worker (GA_MEASUREMENT_ID and
// GA_API_SECRET), so they are in neither the firmware nor this repository.
//
// A new report format is deployed here before a firmware that sends it.

const COLLECT = 'https://www.google-analytics.com/mp/collect';
const MAX_BODY = 8192;
// Analytics takes 25 events at once. The first request has two about the
// bridge, so all kinds of devices a report can hold fit into two.
const MAX_EVENTS = 25;
const MAX_MODELS = 2 * MAX_EVENTS - 2;
const MAX_DEVICES = 999;
const MAX_HOURS = 99999;
const MAX_COUNT = 999;

const BOARDS = new Set(['zbgw03', 'zbbpro', 'mr5u']);
const KINDS = new Set(['lamp', 'switch', 'plug', 'remote', 'curtain', 'lock', 'heat', 'motion', 'door', 'water', 'alarm',
  'climate', 'light', 'plant', 'scale', 'brush', 'relay', 'other']);
const CAUSES = ['power', 'planned', 'rollback', 'low_voltage', 'crash', 'watchdog', 'zigbee', 'other'];

// Why the web installer gave up (x.* in i18n/install/).
const REASONS = new Set(['noBoard', 'stopped', 'wrongChip', 'oldChip', 'otherChip', 'noFlash', 'smallFlash', 'portGone', 'portBusy',
  'download', 'damaged', 'copy', 'verify', 'write']);

const isObject = (v) => typeof v === 'object' && v !== null && !Array.isArray(v);
const text = (pattern) => (v) => typeof v === 'string' && pattern.test(v);
const oneOf = (...values) => (v) => values.includes(v);
const flag = (v) => typeof v === 'boolean';
const count = (min, max) => (v) => Number.isInteger(v) && v >= min && v <= max;
const orNull = (good) => (v) => v === null || good(v);

const VERSION = /^[0-9]{1,3}\.[0-9]{1,3}\.[0-9]{1,3}(-beta\.[0-9]{1,3})?$/;
// A maker or a model as the device tells it. Whoever builds a device can write
// anything there, so nothing that looks like an address of one is taken.
const NAME = /^[A-Za-z0-9_]([A-Za-z0-9 ._+/()-]{0,30}[A-Za-z0-9._+/()-])?$/;
const ADDRESS = /[0-9A-Fa-f]{16}/;
const name = (v) => text(NAME)(v) && !ADDRESS.test(v);

const RESTARTS = Object.fromEntries(CAUSES.map((cause) => [cause, count(0, MAX_COUNT)]));
// Every field a report may have. Anything else in it is refused, so what
// the privacy page lists is all that can ever pass through here.
const REPORT = {
  schema: oneOf(1),
  report: oneOf('first', 'daily', 'update'),
  id: text(/^[1-9][0-9]{0,9}\.[1-9][0-9]{0,9}$/),
  firmware: text(VERSION),
  official: flag,
  board: text(/^[a-z0-9][a-z0-9-]{1,15}$/),
  channel: oneOf('stable', 'beta'),
  layout: oneOf('two', 'single', 'none'),
  psram: flag,
  network: oneOf('wifi', 'ethernet', 'none'),
  zigbee: oneOf('online', 'offline', 'repeater', 'off'),
  radio: orNull(text(/^(EmberZNet|EZSP|Z-Stack|ZNP) [0-9][0-9.]{0,14}$/)),
  bluetooth: flag,
  mqtt: flag,
  uptime_h: count(0, MAX_HOURS),
  restarts: (v) => isObject(v) && !badField(v, RESTARTS),
  crash_after_h: orNull(count(0, MAX_HOURS)),
  // Addresses in the firmware's code: the crash, then its callers.
  crash_at: orNull(text(/^[0-9a-f]{8}( [0-9a-f]{8}){0,7}$/)),
  triggers: count(0, MAX_COUNT),
  links: count(0, MAX_COUNT),
  zigbee_groups: count(0, MAX_COUNT),
  circuits: count(0, MAX_COUNT),
  devices: count(0, MAX_DEVICES),
  models: (v) => Array.isArray(v) && v.length <= MAX_MODELS,
};
const MODEL = {
  via: oneOf('zigbee', 'bluetooth', 'wifi'),
  kind: text(/^[a-z][a-z0-9_]{0,14}$/),
  maker: orNull(name),
  model: orNull(name),
  devices: count(1, MAX_DEVICES),
};

const INSTALL = {
  schema: oneOf(1),
  did: oneOf('start', 'done', 'fail'),
  board: text(/^[a-z0-9][a-z0-9-]{1,15}$/),
  firmware: text(VERSION),
  reason: orNull(text(/^[a-zA-Z]{2,15}$/)),
};

// The name of the first field that is missing, wrong or not known, or null.
function badField(value, fields) {
  for (const field of Object.keys(fields)) {
    if (!Object.hasOwn(value, field) || !fields[field](value[field])) return field;
  }
  return Object.keys(value).find((field) => !Object.hasOwn(fields, field)) ?? null;
}

// A hang that the watchdog ended is a crash to whoever has the bridge.
const crashes = (r) => r.restarts.crash + r.restarts.watchdog;

function badReport(r) {
  const fields = r.report === 'update' ? {...REPORT, updated_from: text(VERSION)} : REPORT;
  const bad = badField(r, fields);
  if (bad) return bad;
  if (r.crash_after_h !== null && !crashes(r)) return 'crash_after_h';
  // Nobody here can look up the addresses of a build of somebody's own.
  if (r.crash_at !== null && !(crashes(r) && r.official)) return 'crash_at';
  let devices = 0;
  const seen = new Set();
  for (const m of r.models) {
    if (!isObject(m) || badField(m, MODEL)) return 'models';
    // Maker and model of Zigbee devices only, and always of those.
    if ((m.via === 'zigbee') !== (m.maker !== null) || (m.maker === null) !== (m.model === null)) return 'models';
    const key = JSON.stringify([m.via, m.kind, m.maker, m.model]);
    if (seen.has(key)) return 'models';
    seen.add(key);
    devices += m.devices;
  }
  // A full list may leave some out.
  return devices === r.devices || (devices < r.devices && r.models.length === MAX_MODELS) ? null : 'devices';
}

const badInstall = (v) => badField(v, INSTALL) ?? ((v.did === 'fail') === (v.reason !== null) ? null : 'reason');

const known = (names, v) => (names.has(v) ? v : 'other');
const yes = (v) => (v ? 'yes' : 'no');
const onOff = (v) => (v ? 'on' : 'off');
// Numbers as text to group by.
const uptimeRange = (h) => (h < 24 ? 'under_1d' : h < 7 * 24 ? '1d_7d' : h < 30 * 24 ? '7d_30d' : 'over_30d');
const crashRange = (h) => (h < 1 ? 'under_1h' : h < 24 ? '1h_24h' : h < 7 * 24 ? '1d_7d' : 'over_7d');
const deviceRange = (n) => (!n ? '0' : n <= 5 ? '1_5' : n <= 20 ? '6_20' : n <= 50 ? '21_50' : 'over_50');

const version = (v) => ({fw_version: v, release: v.includes('-beta.') ? 'beta' : 'stable'});

// What the web installer did. It has no ID: all installations are one to
// Analytics, so they are counted as events and not as bridges.
const INSTALLER = '1.1';
const toInstall = (v, common) => [{name: 'install_' + v.did, params: {
  ...common, ...version(v.firmware), board: known(BOARDS, v.board), ...(v.reason && {fail_reason: known(REASONS, v.reason)}),
}}];

// The report as Analytics events: one for what the bridge is, one for how
// it runs and one for each kind of device; or, after an update, a single one
// that says which version it was updated from.
function toEvents(r, common) {
  const bridge = {
    ...common,
    ...version(r.firmware),
    // What the bridge says about its own signature: nothing here can check it.
    fw_origin: r.official ? 'official' : 'own',
    channel: r.channel,
    board: known(BOARDS, r.board),
  };
  if (r.report === 'update') {
    return [{name: 'bridge_update', params: {...bridge, prev_version: r.updated_from}}];
  }

  const of = (via) => r.models.reduce((sum, m) => sum + (m.via === via ? m.devices : 0), 0);
  const crashed = crashes(r);
  const more = {psram: yes(r.psram), zigbee: r.zigbee, radio_fw: r.radio ?? 'none'};
  return [
    {name: 'bridge_report', params: {
      ...bridge,
      ...more,
      report_type: r.report,
      layout: r.layout,
      network: r.network,
      bluetooth: onOff(r.bluetooth),
      mqtt: onOff(r.mqtt),
      device_range: deviceRange(r.devices),
      devices: r.devices,
      zigbee_devices: of('zigbee'),
      bluetooth_devices: of('bluetooth'),
      wifi_devices: of('wifi'),
      triggers: r.triggers,
      links: r.links,
      zigbee_groups: r.zigbee_groups,
      circuits: r.circuits,
    }},
    {name: 'bridge_health', params: {
      ...bridge,
      ...more,
      device_range: deviceRange(r.devices),
      uptime_range: uptimeRange(r.uptime_h),
      crashed: yes(crashed),
      crash_after: !crashed ? 'none' : r.crash_after_h === null ? 'unknown' : crashRange(r.crash_after_h),
      crash_at: !crashed ? 'none' : r.crash_at ?? 'unknown',
      uptime_h: r.uptime_h,
      restarts: CAUSES.reduce((sum, cause) => sum + r.restarts[cause], 0),
      crashes: crashed,
      hangs: r.restarts.watchdog,
      rollbacks: r.restarts.rollback,
      low_voltage: r.restarts.low_voltage,
      power_ons: r.restarts.power,
      zigbee_restarts: r.restarts.zigbee,
    }},
    ...r.models.map((m) => ({name: 'device_group', params: {
      ...bridge,
      via: m.via,
      kind: known(KINDS, m.kind),
      maker: m.maker ?? 'none',
      model: m.model ?? 'none',
      group_devices: m.devices,
    }})),
  ];
}

function answer(status, body, headers = {}) {
  const all = {'Cache-Control': 'no-store', ...headers};
  if (body === undefined) return new Response(null, {status, headers: all});
  return new Response(JSON.stringify(body), {status, headers: {...all, 'Content-Type': 'application/json'}});
}

// A new request, so none of the bridge's headers go along.
async function collect(env, payload) {
  const url = `${COLLECT}?${new URLSearchParams({measurement_id: env.GA_MEASUREMENT_ID, api_secret: env.GA_API_SECRET})}`;
  try {
    const sent = await fetch(url, {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify(payload),
      redirect: 'manual',
      signal: AbortSignal.timeout(8000),   // the bridge waits 10 seconds
    });
    return sent.ok;
  } catch {
    return false;
  }
}

export default {
  async fetch(request, env, ctx) {
    const path = new URL(request.url).pathname;
    // The test path does the same, but its events reach only Analytics'
    // DebugView and no report.
    const debug = path === '/usage/test';
    const reports = path === '/usage/v1';
    if (!debug && !reports && path !== '/usage/install') return answer(404, {error: 'not_found'});
    if (request.method === 'GET' && reports) return answer(200, {schemas: [1]});
    if (request.method !== 'POST') return answer(405, {error: 'method'}, {Allow: reports ? 'GET, POST' : 'POST'});

    // A web page can't send this type to another site without asking first,
    // and the relay never agrees, so no page can report on a visitor's behalf.
    if (!/^application\/json\s*(;|$)/i.test(request.headers.get('Content-Type') ?? '')) {
      return answer(415, {error: 'type'});
    }
    const length = request.headers.get('Content-Length');
    if (length === null) return answer(411, {error: 'length'});
    if (!(Number(length) <= MAX_BODY)) return answer(413, {error: 'size'});

    let report;
    try {
      const body = await request.arrayBuffer();
      if (body.byteLength > MAX_BODY) return answer(413, {error: 'size'});
      report = JSON.parse(new TextDecoder().decode(body));
    } catch {
      return answer(400, {error: 'bad_report', field: ''});
    }
    if (!isObject(report)) return answer(400, {error: 'bad_report', field: ''});
    if (report.schema !== 1) return answer(400, {error: 'schema'});
    const install = path === '/usage/install' || (debug && Object.hasOwn(report, 'did'));
    const field = install ? badInstall(report) : badReport(report);
    if (field) return answer(400, {error: 'bad_report', field});
    if (!env.GA_MEASUREMENT_ID || !env.GA_API_SECRET) return answer(503, {error: 'not_set_up'});

    const payload = {client_id: install ? INSTALLER : report.id, consent: {ad_user_data: 'DENIED', ad_personalization: 'DENIED'}};
    // XX is unknown and T1 is Tor: no country then.
    const country = request.cf?.country;
    if (/^[A-Z]{2}$/.test(country ?? '') && country !== 'XX') payload.user_location = {country_id: country};

    // engagement_time_msec makes the bridge count as an active user.
    const common = {session_id: String(Math.floor(Date.now() / 1000)), engagement_time_msec: 1, ...(debug && {debug_mode: 1})};
    const events = (install ? toInstall : toEvents)(report, common);
    if (!await collect(env, {...payload, events: events.slice(0, MAX_EVENTS)})) return answer(502, {error: 'upstream'});
    // What the first request has counts, so the bridge must not send it all
    // again because of the rest: that one is tried once, after the answer.
    if (events.length > MAX_EVENTS) ctx.waitUntil(collect(env, {...payload, events: events.slice(MAX_EVENTS)}));
    return answer(204);
  },
};
