// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices: the list, adding one, a device's own page with its keys, their
// names, and groups. Also what the other pages ask about a device: its
// kind, its keys, how it reads in words.

// ---- The devices as the bridge has them ----------------------------------------

// by: address -> device. ev: what just happened, newest first, as
// {dev, ep, press} or {dev, ep, attr, v}, for the pages that listen.
var D = {rev: 0, by: {}, list: [], state: '', permit: 0, ok: false, ev: []};
// Values just asked for, shown until the device confirms: "dev/ep/attr".
var WANT = {};
// What became of the last command to a device, as {s, at}: 0 under way, 1 it
// says so itself, 2 it doesn't, 3 sent to one that can't say.
var TELL = {};
// A lamp rounds what it is told.
function same(attr, a, b) { return a === b || (attr === 'Dimmer' || attr === 'CT') && Math.abs(a - b) <= 3; }
function tellOf(d) {
  var x = TELL[d.ieee];
  return !x || x.s % 2 && S.now - x.at > 3000 ? '' : t('snd.' + x.s);
}

function loadDevices() {
  return api('GET', '/api/devices?since=' + D.rev).then(function (r) {
    if (!r.ok) return;
    var d = r.data, old = D.by, first = !D.ok;
    if (d.all) D.by = {};
    d.devices.forEach(function (x) {
      if (!first && old[x.ieee]) changes(old[x.ieee], x);
      x.raw = x.lqi;
      if (!x.ble) x.lqi = heardAs(x.lqi);
      guess(x);
      D.by[x.ieee] = x;
    });
    (d.presses || []).forEach(function (p) { happened({dev: p.dev, ep: p.ep, press: p.press}); });
    D.rev = d.rev;
    D.state = d.state;
    if (d.state !== 'disabled' && (d.state === 'repeater') !== rpMode()) loadZb();
    D.permit = d.permit;
    D.ok = true;
    D.list = Object.keys(D.by).map(function (k) { return D.by[k]; }).sort(function (a, b) { return byText(devName(a), devName(b)); });
  });
}
// Not one of the Zigbee network's: over Bluetooth, or on the home's network.
function own(d) { return !!(d.ble || d.lan); }
function byText(a, b) { return a.localeCompare(b, LANGS[S.lang].html, {numeric: true}); }
function happened(e) {
  e.at = Date.now();
  D.ev = [e].concat(D.ev.filter(function (o) { return o.dev !== e.dev || o.ep !== e.ep || o.attr !== e.attr; })).slice(0, 12);
}
// Values that differ from before: somebody used the device.
function changes(a, b) {
  if (b.lan && b.failed && !a.failed) gaveUp(b);
  b.eps.forEach(function (e) {
    var was = (epOf(a, e.id) || {}).values || {}, now = e.values || {}, key = b.ieee + '/' + e.id + '/';
    // Once it is what was asked for, the next change shows at once.
    for (var w in now) if (WANT[key + w] && (same(w, WANT[key + w].v, now[w]) || w === 'CurrentPositionLiftPercentage' && was[w] !== now[w]) && !mute(b)) { delete WANT[key + w]; confirmed(b); }
    for (var k in now) if (EVENTFUL[k] && was[k] != null && was[k] !== now[k]) happened({dev: b.ieee, ep: e.id, attr: k, v: now[k]});
  });
}
// The bridge says that it won't answer any more.
function gaveUp(d) {
  Object.keys(WANT).forEach(function (k) { if (k.indexOf(d.ieee + '/') === 0) { delete WANT[k]; TELL[d.ieee] = {s: 2, at: Date.now()}; } });
}
// All it was asked for has come back from it. A Bluetooth lamp says nothing:
// there the bridge has sent it.
function confirmed(d) {
  if (!Object.keys(WANT).some(function (k) { return k.indexOf(d.ieee + '/') === 0 && WANT[k].until > Date.now(); })) TELL[d.ieee] = {s: d.lamp == null ? 1 : 3, at: Date.now()};
}
// Readings that change because of something someone did, not by themselves.
var EVENTFUL = {Power: 1, Contact: 1, Occupancy: 1, Water: 1, Fire: 1, CO: 1, Movement: 1, LockState: 1, Brushing: 1, Active: 1, Weight: 1, CurrentPositionLiftPercentage: 1};

function epOf(d, id) {
  for (var i = 0; d && i < d.eps.length; i++) if (d.eps[i].id === +id) return d.eps[i];
  return null;
}
function val(d, ep, attr) {
  var w = WANT[d.ieee + '/' + ep + '/' + attr], e = epOf(d, ep), v = e && e.values ? e.values[attr] : undefined;
  if (w && w.until > S.now && v !== w.v) return w.v;
  // What it will be told once it has power is how it is going to be.
  if (d.held && d.held[attr] != null) return d.held[attr];
  if (attr === 'Power' && powerOf(d)) return powerOf(d) === 'maybe' ? null : 0;
  // What one without power last said isn't what it does now.
  return attr === 'Power' && mute(d) ? null : v;
}
function anyVal(d, attr) {
  for (var i = 0; i < d.eps.length; i++) {
    var v = val(d, d.eps[i].id, attr);
    if (v != null) return v;
  }
  return null;
}

// ---- What it is ----------------------------------------------------------------

function takes(e, c) { return (e['in'] || []).indexOf(c) >= 0; }
function sends(e, c) { return (e.out || []).indexOf(c) >= 0; }
// Device types of the Zigbee profiles that are remotes, whatever clusters
// they claim to serve.
var REMOTE_TYPES = {0: 1, 1: 1, 4: 1, 5: 1, 6: 1, 259: 1, 260: 1, 261: 1, 2048: 1, 2064: 1, 2080: 1, 2096: 1};
var ZONES = {13: 'motion', 21: 'door', 42: 'water', 40: 'alarm', 43: 'alarm', 45: 'alarm', 541: 'alarm', 277: 'remote', 271: 'remote',
  32769: 'lock', 32770: 'brush', 32771: 'other'}; // the bridge's own, for Bluetooth

// What one from another bridge is, by its model, until it has said so itself.
// One with a battery is only asked while it is awake, and some never answer;
// what they send works from the start. As [model, what it takes, what it
// sends, its zone, its device type]; a sensor does all of it on its first
// endpoint, and a type of 268 is a lamp for white only.
var MODELS = [
  [/^(TS004|lumi\.remote|lumi\.sensor_(switch|86sw)|SNZB-01)/, [], [6]],
  [/^(TS0201$|lumi\.(sens$|sensor_ht|weather)|SNZB-02)/, [1026, 1029]],
  [/^(TS0202$|lumi\.sensor_motion|SNZB-03)/, [1280], [], 13],
  [/^(TS0203$|lumi\.sensor_magnet|SNZB-04)/, [1280], [], 21],
  [/^(TS0207$|lumi\.sensor_wleak|SNZB-05)/, [1280], [], 42],
  [/^(TS050[345]|TRADFRI ?bulb.*CWS)/, [6, 8, 768]],
  [/^(TS0502|TRADFRI ?bulb.*WS)/, [6, 8, 768], [], 0, 268],
  [/^(TS0501|TRADFRI ?bulb)/, [6, 8]],
  [/^TS000\d/, [6]],
  [/^TS011F/, [6, 2820]],
  [/^TS130F/, [258]]
];
function guess(d) {
  var bare = function (e) { return !e['in'] && !e.out; };
  var m = !d.ready && MODELS.filter(function (x) { return x[0].test(d.model) && (d.sleepy || !(x[1][0] > 1000)); })[0];
  // Several keys with names on one with a battery: somebody presses them.
  if (!d.ready && !m && d.sleepy && d.eps.some(function (e) { return e.name && bare(e); })) m = MODELS[0];
  if (m) d.eps.forEach(function (e, i) {
    if (!bare(e) || i && m[1][0] > 1000) return;
    e['in'] = m[1];
    e.out = m[2];
    if (m[4]) e.device = m[4];
  });
  if (m && m[3] && d.zone == null) d.zone = m[3];
  d.known = d.ready || !!m || !!d.eps.length && !d.eps.some(bare);
}
// The bridge is asking it right now. One with a battery has to wake first.
function asking(d) { return !d.known && !d.asleep && !!(d.step || !d.sleepy); }

var SCALES = /^XMTZC0/;
function kindOf(d) {
  if (d.kind) return d.kind;
  var has = function (c) { return d.eps.some(function (e) { return takes(e, c); }); };
  var remote = d.eps.some(function (e) { return e.profile && REMOTE_TYPES[e.device] || d.sleepy && sends(e, 6) && !takes(e, 6); });
  d.kind = !d.known ? 'other' : SCALES.test(d.model) ? 'scale' : remote ? 'remote' : has(258) ? 'curtain' : has(257) ? 'lock' : has(513) ? 'heat' : has(768) || has(8) ? 'lamp' :
    has(6) ? (has(2820) || has(1794) ? 'plug' : 'switch') : ZONES[d.zone] || (has(1032) ? 'plant' : has(1030) ? 'motion' : has(1026) || has(1029) ? 'climate' :
    has(1024) ? 'light' : d.type === 'router' && !has(1280) ? 'relay' : 'other');
  return d.kind;
}
// The endpoints a person would call a key, a socket or a channel.
function keysOf(d) {
  var k = kindOf(d);
  return d.eps.filter(function (e) {
    return e.id <= 240 && (k === 'remote' ? sends(e, 6) || sends(e, 5) || takes(e, 6) || takes(e, 18) || takes(e, 1) : takes(e, 6) || takes(e, 258));
  });
}
function hex4(n) { return ('000' + (n || 0).toString(16).toUpperCase()).slice(-4); }
function nodeHex(d) { return d.node == null ? '' : '0x' + hex4(d.node); }
function devName(d) { return d.name || t('kind.' + kindOf(d)) + ' ' + hex4(d.node); }
// Aqara's with two keys tell of both pressed at once as of a third one.
function both(d, ep) { return ep === 3 && /^lumi\.(remote\.(b286|b28ac|acn004)|sensor_86sw2)/.test(d.model); }
// The name of one key: its own, or its place on the device.
function keyName(d, ep) {
  var e = epOf(d, ep);
  return e && e.name || keyPlace(d, ep);
}
function keyPlace(d, ep) {
  var ks = keysOf(d);
  if (both(d, +ep)) return t('keyBoth');
  if (ks.length < 2) return '';
  for (var i = 0; i < ks.length; i++) if (ks[i].id === +ep) return t('keyN', {n: i + 1});
  return t('keyN', {n: ep});
}
// "Porch light (Hall switch)", or the device's name alone.
function fullName(dev, ep) {
  var d = D.by[dev], k = d && ep ? keyName(d, ep) : '';
  return !d ? t('gone') : k ? t('ofDev', {k: k, d: devName(d)}) : devName(d);
}

// ---- What it says --------------------------------------------------------------

var UNITS = {Temperature: '°C', LocalTemperature: '°C', TempTarget: '°C', ThSetpoint: '%', Humidity: '%', Pressure: 'hPa', BatteryPercentage: '%', ActivePower: 'W', RMSVoltage: 'V', RMSCurrent: 'A', CO2: 'ppm', Lux: 'lx', SoilMoisture: '%', SoilConductivity: 'µS/cm', PM25: 'µg/m³', PM10: 'µg/m³', Formaldehyde: 'mg/m³', Weight: 'kg', Impedance: 'Ω', Consumable: '%',
  EnergyTotal: 'kWh', EnergyRemotelyOn: 'kWh'};
// In the order they are shown.
var READINGS = ['LockState', 'Contact', 'Occupancy', 'Water', 'Splash', 'Fire', 'CO', 'Movement', 'Brushing', 'Active', 'Weight', 'Impedance', 'Formaldehyde', 'SoilMoisture', 'Temperature', 'LocalTemperature', 'TempTarget', 'ThSetpoint', 'Humidity', 'Pressure', 'Illuminance', 'Lux', 'SoilConductivity', 'CO2', 'PM25', 'PM10', 'Light', 'Score', 'Consumable', 'ActivePower', 'RMSVoltage',
  'RMSCurrent', 'EnergyTotal'];

function attrName(a) { return te('at.', a); }
// A reading in words: "Open", "23.5 °C".
function said(a, v) {
  if (('bs.' + a + v) in BASE) return t('bs.' + a + v);
  if (typeof v !== 'number') return String(v);
  return num(v, a === 'Weight' || a === 'Formaldehyde' ? 2 : 1) + (UNITS[a] ? (UNITS[a] === '%' ? '' : '\u00a0') + UNITS[a] : '');
}
// What a thermostat calls them; Tuya's drivers use the names above.
var ALSO = {TempTarget: 'OccupiedHeatingSetpoint', ThSetpoint: 'PIHeatingDemand'};
// Each as [attribute, value, endpoint's name], that one only where several
// endpoints measure the same: a thermometer with two probes.
function readings(d) {
  var out = [];
  READINGS.forEach(function (a) {
    var of = function (e) { var v = val(d, e.id, a); return v == null && ALSO[a] ? val(d, e.id, ALSO[a]) : v; };
    var eps = d.eps.filter(function (e) { return of(e) != null; });
    // The mains are the same at each socket.
    if (a === 'RMSVoltage') eps = eps.slice(0, 1);
    eps.forEach(function (e) { out.push([a, of(e), eps.length > 1 ? e.name || t('mo.ep', {n: e.id}) : '']); });
  });
  return out;
}
function onKeys(d) { return keysOf(d).filter(function (e) { return val(d, e.id, 'Power') === 1; }); }
function onOff(d, v) { var p = powerOf(d); if (p && (v !== 1 || p === 'waking')) return t('ci.' + p); return t(v === 1 ? 'st.on' : v === 0 ? 'st.off' : mute(d) ? 'st.lost' : 'st.unknown'); }
// What it does, in a word or two.
function stateOf(d) {
  var k = kindOf(d), ks = keysOf(d);
  if (k === 'curtain') {
    var p = anyVal(d, 'CurrentPositionLiftPercentage');
    return p == null ? '' : p <= 0 ? t('st.open') : p >= 100 ? t('st.closed') : t('st.part', {n: 100 - p});
  }
  if (k === 'remote') {
    var e = D.ev.filter(function (x) { return x.dev === d.ieee && x.press; })[0];
    ks = ks.filter(function (k) { return !both(d, k.id); });
    return e ? cap(t('w.press', {key: keyName(d, e.ep) || devName(d), press: te('pr.', e.press)})) : ks.length > 1 ? tn('keys', ks.length) : '';
  }
  if (ks.length) {
    return onOff(d, val(d, ks[0].id, 'Power'));
  }
}
// One line under the name: all it says, but what only its own page tells.
var ASIDE = {RMSCurrent: 1, EnergyTotal: 1};
function lineOf(d) {
  if (!d.known) return mute(d) ? '' : t(asking(d) ? 'st.asking' : 'st.asleep');
  if (powerOf(d) && !mute(d) && keysOf(d).length) return t('ci.' + powerOf(d));
  var out = gangOf(d) || keysOf(d).length && mute(d) ? [] : [stateOf(d)].concat(kindOf(d) === 'lamp' ? lightOf(d, keysOf(d)[0]) : []);
  readings(d).forEach(function (r) {
    if (!ASIDE[r[0]]) out.push((r[2] ? r[2] + ' ' : '') + (ALSO[r[0]] ? t('rd.' + r[0], {v: said(r[0], r[1])}) : said(r[0], r[1])));
  });
  return out.filter(Boolean).join(t('sep')) || (noneYet(d) ? t('st.unknown') : '');
}
// A sensor that hasn't measured anything since the bridge knows it.
var SENSORS = {climate: 1, door: 1, motion: 1, water: 1, alarm: 1, light: 1, plant: 1};
function noneYet(d) { return SENSORS[kindOf(d)] && !readings(d).length; }
// How bright a lamp or one of its channels is, and how white, unless it shows
// a colour. One for white only may call its mode a colour all the same.
function lightOf(d, e) {
  var dim = val(d, e.id, 'Dimmer'), ct = val(d, e.id, 'CT');
  return [dim == null ? '' : t('u.pct', {n: pct(dim)}), ct && !(e.values.ColorMode < 2 && hueable(e)) ? kelvin(ct) : ''].filter(Boolean);
}
// The keys of a switch, a socket or a lamp that has several, or null.
function gangOf(d) {
  var ks = keysOf(d), k = kindOf(d);
  return d.known && ks.length > 1 && k !== 'remote' && k !== 'curtain' ? ks : null;
}
function kelvin(ct) { return t('u.k', {n: Math.round(1e4 / ct) * 100}).replace(' ', '\u00a0'); }
// The colour a lamp shows, for CSS, or ''.
function tintOf(e) {
  var v = e.values || {}, m = v.ColorMode;
  if (!takes(e, 768) || !hueable(e) || m === 2) return '';
  if (v.Hue != null && v.Sat != null && m !== 1) return 'hsl(' + Math.round(v.Hue * 360 / 254) + ' 100% ' + Math.round(100 - v.Sat / 5.08) + '%)';
  if (!v.X || !v.Y) return '';
  var X = v.X / v.Y, Z = 65536 / v.Y - X - 1, c = [3.2406 * X - 1.5372 - 0.4986 * Z, 1.8758 - 0.9689 * X + 0.0415 * Z, 0.0557 * X - 0.204 + 1.057 * Z], top = Math.max(c[0], c[1], c[2]);
  return 'rgb(' + c.map(function (n) { return Math.round(255 * Math.pow(Math.max(0, n / top), 0.45)); }).join() + ')';
}
// The light bar of a key or a lamp: as long as it is bright, in its colour.
function litBar(d, e) {
  var dim = val(d, e.id, 'Dimmer'), p = dim == null ? 100 : Math.max(12, pct(dim));
  return '<i class="bar"' + (val(d, e.id, 'Power') === 1 ? ' style="background:linear-gradient(90deg,' + (tintOf(e) || 'var(--lit)') + ' ' + p + '%,var(--unlit) ' + p + '%)"' : '') + '></i>';
}
function pct(v) { return Math.max(v > 0 ? 1 : 0, Math.round(v / 2.54)); }
function heard(d) { return d.seen ? S.now / 1000 - d.seen : null; }
// Why someone should look at it, or null.
function trouble(d) {
  return asking(d) ? null : d.key ? kyWord(d) : mute(d) ? t('tr.failed') : silent(d) ? t('tr.silent', {t: dur(heard(d))}) : low(d) ? t('tr.battery', {n: d.battery}) : null;
}
// Whether something on the wall cut it off from power (circuits.js): 'off',
// 'waking', 'maybe' or ''. That is no fault, and nobody has to look at it.
function powerOf(d) { return d.fed && can('circuits') ? ciState(d) : ''; }
function cutOff(d) { return /off|maybe/.test(powerOf(d)); }
function mute(d) { return !d.sleepy && !cutOff(d) && (d.failed || !d.ready && !!d.asleep); }
function silent(d) { return !cutOff(d) && heard(d) > (d.sleepy ? 26 : 4) * 3600; }
function low(d) { return d.battery != null && d.battery <= 15; }
// "4 min ago", in one unit: a list is read down, not to the minute.
function agoOf(s) {
  return s < 90 ? t('justNow') : t('agoT', {t: s < 3600 ? t('uptM', {m: Math.floor(s / 60)}) : s < 86400 ? t('u.h', {n: Math.floor(s / 3600)}) : t('u.d', {n: Math.floor(s / 86400)})});
}
// The CC2652 counts from its limit of hearing up, some 0.35 dB a step, so 65
// is a fine signal there; the EFR32 stays near 255 until it gets bad. Both on
// the EFR32's scale: only for what the bridge's own radio measured.
function heardAs(v) { return v && can('znp') ? Math.min(254, 3 * v) : v; }
function lqiOf(v) { return v == null ? null : v >= 140 ? 'good' : v >= 80 ? 'fair' : 'weak'; }
function lqiCls(v) { return {good: 'ok', fair: 'warn', weak: 'bad'}[lqiOf(v)] || ''; }
function sigCls(v) { return lqiOf(v) === 'weak' ? 'bad' : ''; } // beside words, only what needs a look
// Zigbee doesn't reach it now, and a ZigRouter does, over Wi-Fi (relay.js).
function byWifi(d) { return can('relay') && rlNow(d); }
function lqiPct(v) { return t('u.pct', {n: Math.min(100, Math.round(v / 2.54))}); }
function lqiText(v) { return v == null ? '—' : t('lq.' + lqiOf(v)) + t('sep') + lqiPct(v); }
// Of four bars, weak lights one, fair two, good three or all.
function barsOf(v) { return v >= 200 ? 4 : v >= 140 ? 3 : v >= 80 ? 2 : 1; }

// ---- Marks ---------------------------------------------------------------------

// A switch as it hangs on the wall: a plate with its rockers, the light of
// each lit while it is on.
function plate(states, size) {
  var n = Math.min(4, states.length), w = 34 / n, h = '';
  for (var i = 0; i < n; i++) {
    var x = 4 + i * w;
    if (i) h += '<path d="M' + x + ' 5v32" stroke="currentColor" stroke-opacity=".35" stroke-width="1"/>';
    h += '<rect x="' + (x + w / 2 - Math.min(5, w / 2 - 2)) + '" y="10" width="' + Math.min(10, w - 4) + '" height="4" rx="2" fill="' + (states[i] ? 'var(--lit)' : 'currentColor') +
      '"' + (states[i] ? '' : ' fill-opacity=".3"') + '/>';
  }
  return '<svg width="' + size + '" height="' + size + '" viewBox="0 0 42 42" aria-hidden="true"><rect x="3.5" y="4.5" width="35" height="33" rx="6" fill="var(--plate)" stroke="currentColor" stroke-opacity=".45"/>' + h + '</svg>';
}
function devMark(d) {
  var k = kindOf(d), on = onKeys(d).length;
  if (k === 'switch') return '<span class="tile plt">' + plate(keysOf(d).map(function (e) { return val(d, e.id, 'Power') === 1; }), 42) + '</span>';
  return '<span class="tile dv' + (on ? ' lit' : '') + '">' + ic('d.' + k, 24) + (k === 'lamp' && d.known && !gangOf(d) && keysOf(d)[0] ? litBar(d, keysOf(d)[0]) : '') + '</span>';
}

function lqiBars(v) {
  for (var i = 0, h = ''; i < 4; i++) h += '<path d="M' + (1.5 + 4 * i) + ' 11V' + (8 - 2.300 * i) + '"' + (i < barsOf(v) ? '' : ' opacity=".28"') + '/>';
  return '<svg width="16" height="12" viewBox="0 0 16 12" stroke="currentColor" stroke-width="2.600" aria-hidden="true">' + h + '</svg>';
}
function cell(n) {
  return '<svg width="22" height="12" viewBox="0 0 22 12" aria-hidden="true"><rect x=".6" y=".6" width="17.800" height="10.800" rx="3" fill="none" stroke="currentColor" stroke-width="1.200" opacity=".6"/><path d="M20.200 4v4" stroke="currentColor" stroke-width="1.600" stroke-linecap="round" opacity=".6"/><rect x="2.400" y="2.400" width="' +
    Math.max(1.4, n * 0.142) + '" height="7.200" rx="1.500" fill="currentColor"/></svg>';
}
// How it is heard, when it was, and its battery: in columns, so that a list
// is read down. Only what needs a look has a colour.
function facts(d) {
  var h = heard(d), q = d.lqi, one = function (bad, title, html) { return '<span' + attrs({'class': bad ? 'bad' : null, title: title}) + '>' + html + '</span>'; };
  if (h == null && q == null && d.battery == null) return '';
  return '<span class="facts">' + (byWifi(d) ? one(false, null, ic('wifi', 16) + '<span class="vh">' + T('wp.now') + '</span>') : one(lqiOf(q) === 'weak', q == null ? null : 'LQI ' + d.raw, q == null ? '' : lqiBars(q) + '<span class="vh">' + T('sig') + ' ' + esc(lqiText(q)) + '</span>')) +
    one(d.key || mute(d) || silent(d), null, d.key ? esc(kyWord(d)) : mute(d) ? T('tr.failed') : h == null ? '' : esc(agoOf(h))) +
    (d.battery == null ? '' : one(low(d), d.battery_at ? agoOf(S.now / 1000 - d.battery_at) : null, cell(d.battery) + '<span class="vh">' + T('batt') + ' </span>' + T('u.pct', {n: d.battery}))) + '</span>';
}

// ---- Telling it what to do -----------------------------------------------------

// Shows what was asked for at once; if the device doesn't confirm it, the
// old value comes back with a word about it.
function send(dev, ep, cmd, v, attr, value) {
  var key = dev + '/' + ep + '/' + attr;
  var lan = (D.by[dev] || {}).lan, dark = D.by[dev] && powerOf(D.by[dev]);
  var deaf = !attr || (D.by[dev] || {}).lamp != null && !(dark && attr === 'Power');
  // One without power gets it first, and takes a moment to start.
  var ms = dark && attr === 'Power' ? 12000 : 6000, want = {v: value, until: Date.now() + (lan ? 17000 : ms)};
  if (attr) WANT[key] = want;
  TELL[dev] = {s: 0, at: Date.now()};
  return api('POST', '/api/devices/' + dev + '/command', {ep: +ep, cmd: cmd, v: v || []}).then(function (r) {
    if (!r.ok) { delete WANT[key]; delete TELL[dev]; fail(r); return; }
    if (deaf) TELL[dev] = {s: 3, at: Date.now()};
    if (attr && dark && dark !== 'maybe' && attr !== 'Power') { TELL[dev] = {s: 5, at: Date.now()}; return true; }
    S.lastPoll = Date.now() - 1300;
    if (attr) {
      setTimeout(function late() {
        var e = epOf(D.by[dev], ep);
        if (WANT[key] !== want) return;
        // The bridge goes on asking a lamp on the network, for 15 seconds in all.
        if (lan) {
          lan = null;
          want.until = Date.now() + 11000;
          TELL[dev] = {s: 4, at: Date.now()};
          setTimeout(late, 11200);
          return;
        }
        delete WANT[key];
        if (e && e.values && !mute(D.by[dev]) && same(attr, e.values[attr], value)) { confirmed(D.by[dev]); return; }
        if (!deaf) TELL[dev] = {s: 2, at: Date.now()};
        if (S.scr !== 'device' || S.arg !== dev) toast(t('noAnswer', {name: fullName(dev, ep)}));
      }, ms + 200);
    }
    return true;
  });
}
A.key = function (v) {
  var p = v.split('/'), d = D.by[p[0]], on = d && val(d, p[1], 'Power') === 1 ? 0 : 1;
  if (!d) return;
  if (on && powerOf(d) === 'off') ciWake(d);
  send(p[0], p[1], 'Power', [on], 'Power', on);
};

// ---- The list ------------------------------------------------------------------

function whileListening() { return S.sheet && S.sheet.listen ? 1000 : 2000; }
ENTER.devices = function () { loadDevices().then(R); loadBt().then(R); };
POLL.devices = [2000, function () { return can('around') ? arPoll() : loadDevices(); }];

function devRow(d) {
  var ks = keysOf(d), k = kindOf(d), many = gangOf(d), line = lineOf(d);
  var one = d.known && ks.length === 1 && k !== 'remote' && k !== 'curtain';
  var h = '<div class="r lr"><button type="button" class="lrb" data-a="nav" data-v="#device/' + d.ieee + '">' + devMark(d) + '<span class="tx"><span class="t1 el2"' + langAttr(devName(d)) + ' title="' + esc([nodeHex(d), d.model, d.manuf].filter(Boolean).join(' ')) + '">' + esc(devName(d)) +
    '</span>' + (line ? '<span class="t2">' + esc(line) + '</span>' : '') + facts(d) + '</span>' + CHEV + '</button>';
  return h + (one ? sw(val(d, ks[0].id, 'Power') === 1, 'key', d.ieee + '/' + ks[0].id, devName(d)) : '') + (many ? keyPad(d, many, true) : '') + (can('circuits') ? ciWires(d) : '') + '</div>';
}
// One that rests with Zigbee: who it is, and nothing of what it last said,
// since that says nothing about now. No button either; the veil is over it.
function restRow(d) {
  // One from an old bridge may be of no kind yet, but its keys have names.
  var k = kindOf(d), many = gangOf(d), keys = many ? many.map(function (e) { return keyName(d, e.id); }) : d.eps.map(function (e) { return !d.ready && e.name; }).filter(Boolean);
  var what = keys.join(t('sep')) || k === 'other' && d.model || t('kind.' + k);
  return '<div class="r lr"><div class="lrb">' + (k === 'switch' ? '<span class="tile plt">' + plate(keysOf(d).map(function () { return false; }), 42) + '</span>' : '<span class="tile dv">' + ic('d.' + k, 24) + '</span>') +
    '<span class="tx"><span class="t1 el"' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</span><span class="t2">' + esc(what) + '</span></span></div></div>';
}
function found(d, q) {
  q = q.toLowerCase();
  return !q || [devName(d), d.model, d.manuf, d.ieee, t('kind.' + kindOf(d))].concat(d.eps.map(function (e) { return e.name; })).some(function (x) { return x && x.toLowerCase().indexOf(q) >= 0; });
}
function finder(id, label) {
  return '<div class="find">' + ic('find', 18) + '<label class="vh" for="' + id + '">' + esc(label) + '</label>' + inp(id, {ph: label, type: 'search', max: 40}) + '</div>';
}
function titled(title, addLabel, act, v) {
  return '<div class="hdr"><h1 class="big">' + esc(title) + '</h1>' + (addLabel ? '<button type="button" class="pill pri" data-a="' + act + '"' + (v ? ' data-v="' + v + '"' : '') + '>' + ic('plus', 16) + esc(addLabel) + '</button>' : '') + '</div>';
}
// The Zigbee radio isn't up: nothing below can work.
// The radio's states that don't pass by themselves (zb_radio_state_name).
var RADIO_BAD = {no_answer: 'zbDown', old_firmware: 'zbOld', off: 'zbDown'};
// A new bridge often starts with a radio that is too old: the same step
// wherever one lands, on the device list, on Add and on the Zigbee page.
function radioKind() { return can('znp') ? 'Z' : can('mg24') ? 'M' : ''; }
function radioFiles() {
  return 'https://github.com/' + (can('mg24') ? 'Nerivec/silabs-firmware-builder/releases' : can('znp') ? 'Koenkk/Z-Stack-firmware/tree/master/coordinator/Z-Stack_3.x.0/bin' : 'xsp1989/zigbeeFirmware/tree/master/firmware/ZigbeeBridge_SM-011-signed/EZSP');
}
function radioFirst() {
  return card('<span class="hero sm">' + ic('d.relay', 32) + '</span><h2>' + T('zbOldT') + '</h2><p class="lead">' + T('zbOldLead' + radioKind()) + '</p>' + btn(t('zb.fwPick'), 'zbFw') + dropLine() + dropErr('radio') +
    '<a class="b b3" href="' + radioFiles() + '" target="_blank" rel="noopener noreferrer">' + T('zb.fwGet') + '</a>', 'empty m16 db', 'radio');
}
// Zigbee is switched off, or helps another network: the bridge's own devices
// are known, but don't answer.
function zbOff() { return D.state === 'disabled' || rpMode(); }
function dvOff(d) { return zbOff() && !own(d); }
function zbOffLead() {
  var n = D.ok ? D.list.filter(dvOff).length : (S.zb || {}).devices || 0;
  return Tn(rpMode() ? 'rp.rest' : 'zbo.lead', n);
}
// Whatever needs Zigbee says so in this card, with the step that helps.
function zbOffCard() {
  return '<div class="card empty m16"><span class="hero sm">' + ic('d.relay', 32) + '</span><h2>' + T(rpMode() ? 'rp.off' : 'zbo.t') + '</h2><p class="lead">' + zbOffLead() + '</p>' + (rpMode() ? '' : btn(t('zbo.on'), 'zbSet', {v: 'on'})) + '</div>';
}
// The same, below something that works.
function zbOffLine() { return hd(t('zbo.t')) + card(link(t('zbo.on'), 'zbSet', 'on'), 't0') + '<p class="note">' + zbOffLead() + '</p>'; }
function btOn() { return !!S.bt && S.bt.state === 'on'; }
function radioNote() { return D.ok && !zbOff() ? radioAlert(D.state) : ''; }
function radioAlert(state) {
  if (state === 'online') return '';
  var bad = RADIO_BAD[state];
  return alertW(t(bad || (state === 'updating' ? 'zbUpdating' : 'zbStarting')), !bad);
}
function alertW(text, busy) {
  return '<div class="alert w" role="status"><span class="warn">' + (busy ? spin(20) : ic('bang', 22)) + '</span><span class="tx">' + esc(text) + '</span></div>';
}
V.devices = function () {
  // Without Zigbee only what comes over Bluetooth or Wi-Fi can be added.
  // As a repeater it has Zigbee devices that rest: one row stands for them.
  var rp = rpMode(), old = D.state === 'old_firmware' && !D.list.length, all = rp ? D.list.filter(own) : D.list, asleep = rp ? rpRestRow(D.list.length - all.length) : '';
  var h = titled(t('tab.devices'), !btOn() && !can('yeelight') && (old || zbOff()) ? '' : t('add'), 'nav', '#add') + (S.info.usage ? usCard() : '');
  if (!D.ok) return h + card(skel(t('loading'), 4), 'm16');
  if (old) return h + radioFirst();
  if (rp && !all.length) {
    return h + '<div class="card empty m16"><span class="hero sm">' + ic(btOn() ? 'bt' : 'd.lamp', 32) + '</span><h2>' + T('rp.none') + '</h2><p class="lead">' + T(btOn() ? 'rp.noneBt' : 'rp.noneLead') + '</p>' + btn(t('addDev'), 'nav', {v: '#add'}) + '</div>' + asleep;
  }
  if (zbOff() && !all.length) {
    return h + (btOn() ? '<div class="card empty m16"><span class="hero sm">' + ic('bt', 32) + '</span><h2>' + T('dvNoBt') + '</h2><p class="lead">' + esc(btHears()) + '</p>' + btn(t('addDev'), 'nav', {v: '#add'}) + '</div>' + zbOffLine() : zbOffCard());
  }
  h += radioNote();
  if (!all.length) {
    return h + '<div class="card empty">' + '<span class="hero sm">' + plate([1, 0], 46) + '</span><h2>' + T('dvNone') + '</h2><p class="lead">' + T('dvNoneLead') + '</p>' + btn(t('addDev'), 'nav', {v: '#add'}) + (can('move') ? btn(t('mv.from'), 'nav', {v: '#move', cls: 'b3'}) : btn(t('nt.from'), 'ntAsk', {cls: 'b3'})) + '</div>';
  }
  // Lamps hang below the switch that feeds them, which is found by their names, too.
  var q = S.v.find || '', list = all.filter(function (d) { return found(d, q) || can('circuits') && ciAny(d, function (l) { return found(l, q); }); });
  if (all.length > 7 || q) h += finder('find', t('findDev'));
  if (!list.length) return h + '<p class="wait">' + T('findNone', {q: q}) + '</p>';
  var rest = list.filter(dvOff);
  list = list.filter(function (d) { return !dvOff(d); });
  var bad = q ? [] : list.filter(function (d) { return trouble(d) || !d.known; });
  if (bad.length) {
    h += hd(t('dvLook')) + card(bad.map(function (d) { return devRow(d); }).join(''), 't0');
    list = list.filter(function (d) { return bad.indexOf(d) < 0; });
  }
  list = list.filter(function (d) { return !can('circuits') || !ciHangs(d); });
  if (list.length) h += (bad.length ? hd(t('dvRest')) : '') + card(list.map(function (d) { return devRow(d); }).join(''), bad.length ? 't0' : 'm16');
  if (rp) h += asleep;
  else if (zbOff()) h += zbOffLine() + (rest.length ? '<div class="card rest m16">' + rest.map(restRow).join('') + '</div>' : '');
  return h + '<p class="note ctr">' + Tn('dvCount', all.length) + '</p>' + (can('around') ? arHome() : '');
};

// ---- Adding one ----------------------------------------------------------------

// S.add: known, who was here before, as it was then. back, those of them that
// were paired again meanwhile. order, who was found, as they came: a row
// never changes its place. st, how far each was shown: 1 while it is asked, 2 as what
// it is, 9 gone. near, the Bluetooth sensors heard so far. was, its last name, for one that left. said and asked: it was
// announced, its names were asked for. late, it came behind a sheet. next,
// whom the dock offers to name. until, when the search ends. done, the person
// ended it. moved and dockAt, when something last moved under a finger.
ENTER.add = function () {
  // Back from a page this one led to (a trigger, a lamp's page): what was found
  // is still listed, and the search goes on for what is left of its time.
  var ad = S.add, back = trail.back && ad && ad.known;
  if (back) ad.base = ad.wait = true;
  else ad = S.add = {known: null, back: {}, base: true, wait: true, order: [], st: {}, was: {}, said: {}, asked: {}, late: {}, next: '', until: 0, done: false, moved: 0, dock: '', dockAt: 0, say: ''};
  loadNames().then(R);
  loadBt().then(R);
  loadRules().then(R); // for what a found device is used by already
  loadDevices().then(function () {
    if (S.scr !== 'add') return; // left meanwhile
    adSync();
    var s = back ? Math.floor((ad.until - Date.now()) / 1000) : 180;
    if (D.state !== 'old_firmware' && !zbOff() && s > 5) permit(s); else ad.wait = false;
    R();
  });
};
LEAVE.add = function () { if (D.permit) permit(0); };
POLL.add = [1000, function () { return Promise.all([loadDevices().then(adSync), S.nms && S.nms.waiting ? loadNames() : 0, loadBt(), smart() && (!HM.ho || !D.permit) && hmHere(5000)]); }];
function permit(s) {
  return api('POST', '/api/zigbee/permit', {seconds: s}).then(function (r) {
    var ad = S.add;
    if (ad) ad.wait = false;
    if (r.ok) {
      D.permit = s;
      if (ad && s) { ad.until = Date.now() + s * 1000; ad.done = false; }
      if (s && S.scr !== 'add') permit(0);
    } else if (s) fail(r);
    R();
  });
}
A.permit = function (v) { S.add.wait = true; S.add.done = false; permit(+v); };
// Enough: the search ends, and the page says what the new ones still lack, or
// leaves when that is nothing. What an app now shows is said there as well. An answer
// on its way may still say that pairing is on: done counts until the next one.
A.adDone = function () {
  var ad = S.add, on = D.permit;
  var shown = smart() && hmOn() && ad.order.some(function (id) { var d = D.by[id]; return d && d.ready && !ad.back[id] && !/relay|other/.test(kindOf(d)); });
  if (!adThen() && !shown) return nav('#devices');
  ad.done = true;
  ad.until = D.permit = 0;
  if (on) permit(0);
};

// After each answer about the devices: who is new, in the order they came, what
// is told to somebody who doesn't see the page, and whom the dock names next.
// Who was here before: one with a name, or never heard, was as well (moved in,
// say, and asleep since).
function adSync() {
  var ad = S.add;
  if (!D.ok || !ad) return;
  if (!D.permit && !ad.wait) ad.until = 0; // over, by its time or by somebody else: coming back doesn't open it again
  if (!ad.known) {
    ad.known = {};
    D.list.forEach(function (d) { if (d.ready || d.name || !d.seen) ad.known[d.ieee] = d; });
  }
  // One that was removed meanwhile is new when it comes again.
  Object.keys(ad.known).forEach(function (id) { if (!D.by[id]) delete ad.known[id]; });
  D.list.forEach(function (d) {
    var id = d.ieee, k = ad.known[id], n = d.paired_again || 0, was = k && k.paired_again || 0;
    if (ad.order.indexOf(id) >= 0) return;
    if (k && n <= was) {
      if (n < was) ad.known[id] = d; // the bridge has restarted, and counts anew
      return;
    }
    ad.order.push(id);
    if (k) ad.back[id] = k;
    if (!ad.base) ad.say = k ? adTitle(d) + t('sep') + t('adBackAsk') : t('adSayNew');
  });
  ad.order.forEach(function (id) {
    var d = D.by[id];
    if (!d) {
      if (ad.st[id] !== 9) { ad.st[id] = 9; ad.say = t('adSayGone'); }
      return;
    }
    ad.was[id] = d.ready || d.name ? devName(d) : '';
    // What was there when the page opened, or came while it was left, stands still.
    if (ad.base) ad.st[id] = d.ready ? 2 : 1;
    if (d.ready && !ad.said[id]) {
      ad.said[id] = 1;
      if (!ad.base) ad.say = ad.back[id] ? devName(d) + t('sep') + adBack(d) : t('adSayIs', {kind: t('kind.' + kindOf(d))});
    }
  });
  ad.base = false;
}
// What was here before and was paired again: its names and triggers go by its
// address, so nothing has to be set up once more. What the device itself had
// stored may be gone, which the bridge can't know.
function adBack(d) { return t(d.name ? 'adBackKept' : 'adBack'); }
// It has just joined, so what failed before says nothing: only when the bridge
// has given up asking it doesn't answer.
function adMute(d) { return mute(d) && (!S.add.back[d.ieee] || d.ready || !!d.asleep); }
// Its mark until it was read again: as it was, since the bridge forgets for
// that time what it can do, but dark. '' for one that never said what it is.
function adWas(id) {
  var k = S.add.back[id];
  return k && k.known ? devMark(Object.assign({}, k, {sleepy: false, failed: true})) : '';
}
// One without a name is called by its kind, which only its old self knows by now.
function adTitle(d) {
  var k = S.add.back[d.ieee];
  return d.ready || d.name ? devName(d) : k && k.known ? devName(Object.assign({}, k, {node: d.node})) : t('adNewDev');
}
// Whom the dock offers to name: the first that is ready and has no name. It
// keeps to that one until its names were asked for, and must not become
// another under a thumb. One that was here before has what its owner gave it.
function adPick() {
  var ad = S.add, d = D.by[ad.next];
  if (!d || d.name || ad.asked[ad.next]) ad.next = ad.order.filter(function (id) { var x = D.by[id]; return x && x.ready && !x.name && !ad.asked[id] && !ad.back[id]; })[0] || '';
  return D.by[ad.next];
}

function lanRow() { return can('yeelight') ? ylRow() : ''; }
// The one of Bluetooth stands before what goes for all.
function tips() {
  var x = tl('adTips');
  return can('bluetooth') ? x.slice(0, 3).concat(t('adTipBt'), x.slice(3)) : x;
}
V.add = function () {
  if (D.state === 'old_firmware') return titled(t('addDev')) + radioFirst() + nearby() + lanRow();
  if (rpMode()) return titled(t('addDev')) + (btOn() ? (S.bt.heard.length ? '' : wait(t('bl.on'))) + nearby() : btNote()) + lanRow() + '<p class="note">' + T('rp.addNote') + '</p>';
  if (zbOff()) {
    return titled(t('addDev')) + (!btOn() ? zbOffCard() + btNote() : (S.bt.heard.length ? '' : wait(t('bl.on'))) + nearby()) + lanRow() + (btOn() ? zbOffLine() : '');
  }
  var ad = S.add, left = D.permit, ids = ad.order, here = ids.filter(function (id) { return D.by[id]; }), n = here.length, open = !ad.done && (!!left || ad.wait || !ad.known);
  // At the end only what is new was added; what came back counts by itself, once it was read.
  var news = here.filter(function (id) { return !ad.back[id]; }).length, backs = here.filter(function (id) { return ad.back[id] && D.by[id].ready; }).length, sum = !open && (news || backs);
  if (open && !left) left = ad.until > S.now ? Math.round((ad.until - S.now) / 1000) : 180; // until the bridge has said so itself
  var h = sum ? '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + (news ? Tn('adSum', news) : Tn('adBackSum', backs)) + '</h1>' :
    '<div class="hero ripple' + (open ? ' on' : '') + '"><i></i><b>' + (open ? Math.floor(left / 60) + ':' + ('0' + left % 60).slice(-2) : ic('d.relay', 36)) + '</b></div><h1>' + T(open ? 'adOpen' : 'adShut') + '</h1>';
  h += '<p class="lead">' + T(open ? 'adLead' : sum ? 'adSumLead' : 'adShutLead') + '</p>' + radioNote() + '<p class="vh" role="status">' + esc(ad.say || '') + '</p>';
  // Always there, so that nothing below it is taken for something else when the first one comes.
  h += '<div class="fnd" id="ad-f">' + (ids.length || open ? hd(t('adNew')) + '<div class="card t0">' + (ids.length ? ids.map(adRow).join('') + (!open && n ? link(t('adMore'), 'permit', 180) : '') :
    '<div class="r" data-k="slot"><span class="tile slot"></span><span class="tx">' + T('adSlot') + '</span></div>') + '</div>' : '') + '</div>';
  if (sum && news && smart()) h += hmAlso(here.filter(function (id) { return !ad.back[id]; }));
  h += sum ? adThen() : open ? '<div class="card tips m16">' + tips().map(function (x) { return '<div>' + esc(x) + '</div>'; }).join('') + '</div>' : '';
  h += nearby() + lanRow();
  var old = S.nms && S.nms.waiting ? S.old || [] : [];
  if (old.length) h += hd(t('nt.wait')) + '<div class="card t0">' + old.slice(0, old.length > 6 ? 5 : 6).map(oldRow).join('') + (old.length > 6 ? link(t('nt.all', {n: old.length}), 'oldList') : '') + '</div>';
  return h + '<div class="grow"></div>' + adDock(open, n);
};
// One that was found: a drop until it was read, since its model alone, or its
// first keys, would make something else of it; then its mark, and a pill for its name.
function adRow(id) {
  var d = D.by[id];
  if (!d) {
    return '<div class="r gone" data-k="' + id + '"><span class="tile dv">' + ic('d.other', 24) + '</span><span class="tx"><span class="t1 el2">' + esc(S.add.was[id] || t('adNewDev')) + '</span><span class="t2">' + T('adGone') + '</span></span></div>';
  }
  var ks = keysOf(d), named = ks.map(function (e) { return e.name; }).filter(Boolean), back = S.add.back[id], was = !d.ready && adWas(id);
  var line = !d.ready ? adMute(d) ? t('tr.failed') : t(d.asleep ? 'st.asleep' : back ? 'adBackAsk' : 'st.asking') : back ? adBack(d) : d.name && named.length ? named.join(t('sep')) :
    [d.name ? t('kind.' + kindOf(d)) : '', d.model, ks.length > 1 ? tn('keys', ks.length) : ''].filter(Boolean).join(t('sep')) || t('kind.' + kindOf(d));
  // Under every mark the water it came out of, and the ring around it: adDrop() and adReveal() move them.
  // The ring goes on around one that is asked again (.bk), as around a drop.
  return '<div class="r' + (was && !d.asleep ? ' bk' : '') + '" data-k="' + id + '">' + (d.ready || was ? (was || devMark(d)).replace('>', '><i class="wt"></i><i class="rg"></i>') : '<span class="tile drp' + (d.asleep || adMute(d) ? ' zz' : '') + '"><i class="wt"></i><i class="rg"></i></span>') +
    '<span class="tx"><span class="t1 el2"' + langAttr(devName(d)) + '>' + esc(adTitle(d)) + '</span><span class="t2' + (d.ready ? back ? ' ok' : '' : adMute(d) ? ' bad' : d.asleep ? ' warn' : '') + '">' + esc(line) + '</span></span>' +
    (d.ready && !(back && d.name) ? '<button type="button" class="pill" data-a="names" data-v="' + id + '">' + T(d.name ? 'adRename' : 'adName') + '</button>' : '') + '</div>';
}
// The one next step, where the thumb is: name what waits for it, or end the
// search; afterwards leave, or look on. data-s says which of these it is, so
// that AFTER.add sees when it became another.
function adDock(open, n) {
  var ad = S.add, nx = !ad.done && adPick(), s, h;
  if (nx) {
    s = (open ? 'n' : 'm') + nx.ieee;
    // Once the search is over, Done has nothing left to end but the page.
    h = '<div class="row2">' + btn(t('adDone'), open ? 'adDone' : 'nav', {v: open ? null : '#devices', cls: 'b2'}) + btn('<span>' + T('adNext', {name: devName(nx)}) + '</span>', 'names', {v: nx.ieee, html: 1}) + '</div>';
  } else if (!open) {
    // Looking on is a row below what was found; with nothing found it is all there is to do.
    s = n ? 'c' : 'e';
    h = n ? btn(t('adList'), 'nav', {v: '#devices'}) : btn(t('adMore'), 'permit', {v: 180, off: D.state !== 'online'}) + btn(t('adList'), 'nav', {v: '#devices', cls: 'b3'});
  } else {
    // While one is still being asked, or sleeps, there is nothing to press: no button stands out.
    var busy = ad.order.some(function (id) { var d = D.by[id]; return d && !d.ready && !adMute(d); });
    s = n ? busy ? 'w' : 'd' : 's';
    h = n ? btn(t('adDone'), 'adDone', {cls: busy ? 'b2' : ''}) : btn(t('adStop'), 'nav', {v: '#devices', cls: 'b2'});
  }
  return '<div class="dock" data-s="' + s + '">' + h + '</div>';
}
// What the found devices still lack to be of use, three at most, each said of
// one device and gone once it is done: a remote that does nothing, a lamp that
// may be behind a wall switch, a switch that could have a second one. One that
// was here before is as its owner wanted it.
function adThen() {
  if (!TR.ok) return ''; // not known yet what uses them
  var rows = [], many = D.list.filter(function (d) { return d.known && keysOf(d).length; }).length > 1;
  var walls = can('circuits') && D.list.some(function (d) { return ciKeys(d).length; });
  S.add.order.forEach(function (id) {
    var d = D.by[id], k = d && d.ready && !S.add.back[id] ? kindOf(d) : '', used = k && usesOf(id).length;
    var w = k === 'remote' && !used ? ['trigWith', 'adDoKey', 'adDoKeyL'] : k === 'lamp' && walls && !d.fed && ciLamp(d) ? ['ciPick', 'adDoFed', 'adDoFedL'] : k === 'switch' && many && !used ? ['linkWith', 'adDoLink', 'adDoLinkL'] : 0;
    // A sheet in its place is an action in blue, a page of its own has the arrow.
    if (w && rows.length < 3) rows.push('<button type="button" class="r' + (w[0] === 'ciPick' ? ' lnk' : '') + '" data-a="' + w[0] + '" data-v="' + id + '"><span class="tx"><span class="t1 el2">' + T(w[1], {name: devName(d)}) + '</span><span class="t2">' + T(w[2]) + '</span></span>' + (w[0] === 'ciPick' ? '' : CHEV) + '</button>');
  });
  return rows.length ? hd(t('adThen')) + card(rows.join(''), 't0') : '';
}

// ---- A device comes in ----------------------------------------------------------

// After each drawing. A row is drawn anew every second, so what moves is
// started here, once for each device and each of its two moments, and never by
// a class: one that has been played is in S.add.st.
AFTER.add = function () {
  var ad = S.add, f = document.getElementById('ad-f'), dk = app.querySelector('.dock'), sig = dk ? dk.getAttribute('data-s') : '';
  if (ad && S.bt) {
    comesIn(document.getElementById('ad-b'), ad.near || (ad.near = {}), !ad.heard);
    ad.heard = true;
  }
  if (!ad || !ad.known || !f) return;
  if (sig !== ad.dock) { ad.dock = sig; ad.dockAt = Date.now(); }
  var rows = f.querySelectorAll('.r[data-k]'), quiet = still() || !f.animate, away = !!S.sheet || document.hidden, todo = [], n = 0, i;
  for (i = 0; i < rows.length; i++) {
    var id = rows[i].getAttribute('data-k'), d = D.by[id], was = ad.st[id] || 0, now = !d ? was : d.ready ? 2 : 1;
    // One that came behind a sheet only shows where it is, once the sheet is gone.
    if (ad.late[id] && !away) { delete ad.late[id]; if (!quiet) adRing(rows[i], 0); }
    if (id === 'slot' || now <= was) continue;
    ad.st[id] = now;
    if (!was && i) ad.moved = Date.now(); // what is below went down by a row; the first one took the empty place
    if (away) ad.late[id] = 1;
    // Where each will stand is measured before any of them moves: a row that opens pushes those after it.
    // One that was here before isn't a drop, which is for what nobody knows yet:
    // its own mark comes up, and once it was read again a last ring spreads.
    else if (!quiet && adWas(id)) { if (!was) comesUp(rows[i]); if (!was || now > 1) adRing(rows[i], 0); }
    else if (!quiet) todo.push([rows[i], was, now, i, was ? 0 : rows[i].querySelector('.tile').getBoundingClientRect()]);
  }
  todo.forEach(function (x) {
    var wait = x[1] ? 0 : 220 * n++;
    if (x[2] > 1) adReveal(x[0], x[1] ? 0 : 700 + wait);
    if (!x[1]) adDrop(x[0], x[3] > 0, wait, x[4]); // after adReveal(): until it has landed, this one's word counts
  });
};
// A tap on what has just moved, or has just become another button, isn't taken.
// In the click handler of main.js, before tapped(el): if (S.scr === 'add' && adHold(el)) return;
function adHold(el) {
  var ad = S.add, f = document.getElementById('ad-f'), now = Date.now();
  if (!ad || S.sheet || !f) return false;
  if (el.closest('.dock')) return now - ad.dockAt < 400;
  return now - ad.moved < 700 && !f.contains(el) && !!(f.compareDocumentPosition(el) & 4);
}
// Something only heard, a Bluetooth sensor or a lamp on Wi-Fi: its mark comes
// up, once. base: what was there already stands still.
function comesIn(box, seen, base) {
  [].forEach.call(box ? box.querySelectorAll('.r[data-k]') : [], function (row) {
    var id = row.getAttribute('data-k'), was = seen[id];
    seen[id] = 1;
    if (!was && !base && !S.sheet && !document.hidden && !still() && row.animate) comesUp(row);
  });
}
function comesUp(row) {
  var o = {duration: 320, easing: 'cubic-bezier(.2,.8,.2,1)'};
  row.firstChild.animate([{opacity: 0, transform: 'scale(.5)'}, {opacity: 1, transform: 'none'}], o);
  row.querySelector('.tx').animate([{opacity: 0}, {opacity: 1}], o);
}
// Heard: an answer runs in to the disc, a drop leaves it below and falls to its
// place in the list, which waits for it as an empty ring; where it lands a ring
// spreads. With grow, the list makes room first. wait: its turn, when several
// came at once. to: where its mark will stand.
function adDrop(row, grow, wait, to) {
  var tile = row.querySelector('.tile'), hero = app.querySelector('.hero.ripple'), ec = hero && hero.firstChild, dk = app.querySelector('.dock'), at = wait + 700, g;
  var ring = '2px dashed ' + getComputedStyle(tile).getPropertyValue('--sep');
  if (grow) row.animate([{height: 0, minHeight: 0, paddingTop: 0, paddingBottom: 0, overflow: 'hidden'}, {height: row.offsetHeight + 'px', minHeight: 0, overflow: 'hidden'}], {duration: 300, delay: wait + 200, fill: 'backwards', easing: 'cubic-bezier(.2,.8,.2,1)'});
  tile.animate({background: ['none', 'none'], borderRadius: ['50%', '50%'], outline: [ring, ring], outlineOffset: ['-2px', '-2px']}, at);
  [].forEach.call(tile.children, function (el) { el.animate({opacity: [0, 0]}, at); });
  [row.querySelector('.tx'), row.querySelector('.pill')].forEach(function (el) {
    if (el) el.animate({opacity: [0, 1]}, {duration: 260, delay: at - 60, fill: 'backwards', easing: 'ease-out'});
  });
  adRing(row, at);
  if (!ec || to.bottom < 0 || to.bottom > (dk ? dk.getBoundingClientRect().top : innerHeight)) return; // its place isn't in sight: no drop into nowhere, or onto the dock
  var from = hero.getBoundingClientRect(), x0 = from.left + from.width / 2 - 21, y0 = from.bottom - 34, x1 = to.left + to.width / 2 - 21, y1 = to.top + to.height / 2 - 21;
  var mv = function (f, s) { return 'translate(' + (x0 + (x1 - x0) * f) + 'px,' + (y0 + (y1 - y0) * f * f) + 'px) scale(' + s + ')'; };
  ec.animate([{transform: 'scale(1.9)', opacity: 0}, {opacity: 0.6, offset: 0.55}, {transform: 'scale(1)', opacity: 0}], {duration: 360, delay: wait, easing: 'ease-in'});
  // Outside #app, which is drawn anew meanwhile, and below a sheet. It falls,
  // slow at first and ever less to the side; small, since it passes the heading,
  // and fills its place as it lands.
  g = document.createElement('i');
  g.className = 'adg';
  document.body.appendChild(g);
  g.animate([{transform: mv(0, 0.3), opacity: 0}, {transform: mv(0.3, 0.42), opacity: 1}, {transform: mv(0.7, 0.45)}, {transform: mv(1, 1), opacity: 1}], {duration: 420, delay: wait + 280, fill: 'both', easing: 'ease-in'})
    .onfinish = function () { document.body.removeChild(g); };
}
function adRing(row, wait) {
  var rg = row.querySelector('.rg'); // none on a row whose device has left
  if (rg) rg.animate([{transform: 'scale(1)', opacity: 0.6}, {transform: 'scale(1.45)', opacity: 0}], {duration: 560, delay: wait, easing: 'ease-out'});
}
// Known: the water clears, the drop takes the shape of a mark, and the mark is
// drawn part by part, a plate with one rocker after the other, so that the
// number of keys is seen. Then its pill.
function adReveal(row, wait) {
  var tile = row.querySelector('.tile'), svg = tile.querySelector('svg'), pill = row.querySelector('.pill'), o = {duration: 320, delay: wait, fill: 'backwards', easing: 'ease-out'}, c = svg ? svg.children : [], i, len;
  tile.firstChild.animate([{opacity: 1}, {opacity: 0}], o);
  tile.animate([{borderRadius: '50%'}, {borderRadius: '12px'}], o);
  for (i = 0; i < c.length; i++) {
    o = {duration: 260, delay: wait + 140 + 80 * i, fill: 'backwards', easing: 'ease-out'};
    c[i].animate([{opacity: 0}, {opacity: 1}], o);
    // An icon is a line: it is drawn from its beginning.
    if (svg.getAttribute('fill') === 'none' && c[i].getTotalLength) {
      len = c[i].getTotalLength();
      o.duration = 480;
      c[i].animate([{strokeDasharray: len, strokeDashoffset: len}, {strokeDasharray: len, strokeDashoffset: 0}], o);
    }
  }
  if (pill) pill.animate([{opacity: 0, transform: 'scale(.85)'}, {opacity: 1, transform: 'none'}], {duration: 220, delay: wait + 400, fill: 'backwards', easing: 'ease-out'});
}

// ---- Bluetooth sensors ----------------------------------------------------------

// Only heard, never paired; and the neighbours' are heard too. So each is
// shown by its readings, which stand on its own display as well.
function loadBt() { return api('GET', '/api/bluetooth').then(function (r) { if (r.ok) S.bt = r.data; }); }
function btHears() { return t(can('keys') ? 'ky.on' : 'bl.s.on'); }
function btNote() {
  var s = S.bt && S.bt.state;
  if (!s || s === 'on' || s === 'none') return '';
  return '<p class="note">' + T('bl.s.' + s) + '</p>' + (s === 'restart' ? btn(t('restart'), 'restartAsk', {cls: 'b3'}) : '');
}
function nearby() {
  var b = S.bt;
  if (!b || b.state === 'none') return '';
  var step = function (x) { return x.rssi >= -55 ? 0 : x.rssi >= -75 ? 1 : 2; };
  // By steps, so that rows don't change places under a finger.
  var l = b.heard.slice().sort(function (x, y) { return x.encrypted - y.encrypted || step(x) - step(y) || (x.id < y.id ? -1 : 1); });
  // Heard or not, it says what it listens for: silence looks like a fault.
  return (l.length ? hd(t('bl.near')) + '<div class="card t0" id="ad-b">' + l.map(function (x) {
    var has = function (k) { return x.values[k] != null; }, says = READINGS.filter(has).slice(0, 2).map(function (k) { return said(k, x.values[k]); }).join(t('sep'));
    var k = SCALES.test(x.model) || has('Weight') ? 'scale' : x.buttons ? 'remote' : has('LockState') ? 'lock' : has('Brushing') ? 'brush' : has('Active') ? 'other' : has('SoilMoisture') ? 'plant' : has('Contact') ? 'door' : has('Water') || has('Splash') ? 'water' : has('Fire') ? 'alarm' : has('Occupancy') ? 'motion' : has('Temperature') || has('Humidity') ? 'climate' : 'other';
    return '<div class="r" data-k="' + esc(x.id) + '"><span class="tile dv">' + ic('d.' + k, 24) + '</span><span class="tx"><span class="t1 rd">' + esc(x.encrypted ? x.name || x.model : says || (x.buttons > 1 ? tn('keys', x.buttons) : t('kind.' + k))) + '</span><span class="t2">' +
      esc(x.encrypted ? t(x.key ? 'ky.enc' : 'bl.enc') : [x.name || x.model, t('bl.r' + step(x))].join(t('sep'))) + '</span></span>' +
      (x.encrypted ? (x.key ? '<button type="button" class="pill" data-a="nav" data-v="#keys">' + T('ky.get') + '</button>' : '') : '<button type="button" class="pill pri" data-a="btKeep" data-v="' + esc(x.id) + '"' + dis(S.busy.bt) + '>' + T('bl.keep') + '</button>') + '</div>';
  }).join('') + '</div><p class="note">' + T('bl.nearNote') + '</p>' : '') + (!btOn() ? '' : (l.length ? '' : hd(t('bl.name'))) + card((can('keys') ? kyRow() : '') + (can('around') ? arRow() : '') + lampRow(), l.length ? 'm16' : 't0') +
    (l.length ? '' : '<p class="note">' + esc(btHears()) + (b.around > 1 ? '</p><p class="note">' + T('bl.around', {n: b.around}) : '') + '</p>')) + btNote();
}
A.btKeep = function (id) {
  S.busy.bt = true;
  api('POST', '/api/bluetooth/keep', {id: id}).then(function (r) {
    S.busy.bt = false;
    if (!r.ok) { fail(r); R(); return; }
    return Promise.all([loadDevices(), loadBt()]).then(function () { A.names(id); R(); });
  });
};

// ---- Bluetooth lamps ---------------------------------------------------------------

// They only listen, so the person says what the lamp does. The bridge calls
// in all four encodings; then it blinks the lamp with one after the other
// until someone sees it. S.lm: step start, pair or ask, way 0 to 3.
var WAYS = 4, BLINK_MS = 2800;
function lampRow() {
  return '<button type="button" class="r" data-a="nav" data-v="#lamp"><span class="tile dv">' + ic('d.lamp', 24) + '</span><span class="tx"><span class="t1">' + T('lm.t') + '</span><span class="t2">' + T('lm.sub') + '</span></span>' + CHEV + '</button>';
}
ENTER.lamp = function () { S.lm = {step: 'start', way: 0, at: 0}; loadBt().then(R); };
LEAVE.lamp = function () { if (S.busy.lm || S.lm.step === 'pair') api('POST', '/api/bluetooth/lamp', {'do': 'stop'}); };
POLL.lamp = [1000, loadBt];
function lampDo(what, way) {
  S.busy.lm = true;
  return api('POST', '/api/bluetooth/lamp', {'do': what, way: way}).then(function (r) {
    if (!r.ok) fail(r);
    return loadBt().then(function () { S.busy.lm = false; R(); return r; });
  });
}
A.lmPair = function () {
  lampDo('pair').then(function (r) {
    if (r.ok) S.lm = {step: 'pair', way: 0, at: 0};
    if (r.ok && S.scr !== 'lamp') LEAVE.lamp(); // left meanwhile, and that stop may have come first
    R();
  });
};
A.lmBlink = function (v) {
  if (+v === WAYS) { S.lm = {step: 'start', way: 0, at: 0, none: true}; return; }
  S.lm = {step: 'ask', way: +v, at: Date.now()};
  setTimeout(R, BLINK_MS + 50);
  lampDo('blink', +v);
};
A.lmYes = function () {
  lampDo('keep', S.lm.way).then(function (r) {
    if (!r.ok) return;
    S.unnamed = r.data.id;
    loadDevices().then(function () { nav('#device/' + r.data.id); });
  });
};
V.lamp = function () {
  var l = S.lm, left = S.bt && S.bt.lamp_left;
  if (S.bt && !btOn()) return head(t('lm.t')) + btNote();
  if (l.step === 'ask') {
    var off = S.busy.lm || Date.now() - l.at < BLINK_MS;
    return '<div class="hero">' + ic('d.lamp', 36) + '</div>' + head(t('lm.ask'), t('lm.askLead')) + '<p class="note ctr">' + T('lm.try', {n: l.way + 1, all: WAYS}) + '</p><div class="grow"></div>' +
      '<div class="row2 mt">' + btn(t('lm.no'), 'lmBlink', {v: l.way + 1, cls: 'b2', off: off}) + btn(t('lm.yes'), 'lmYes', {off: off}) + '</div>' + btn(t('lm.again'), 'lmBlink', {v: l.way, cls: 'b3', off: off});
  }
  var on = l.step === 'pair' && left > 0;
  return '<div class="hero ripple' + (on ? ' on' : '') + '"><b>' + (on ? '0:' + ('0' + left).slice(-2) : ic('d.lamp', 36)) + '</b></div>' + head(t(on ? 'lm.call' : l.none ? 'lm.none' : 'lm.t'), t(on ? 'lm.callLead' : l.none ? 'lm.noneLead' : 'lm.lead')) + '<div class="grow"></div>' +
    (l.step === 'pair' ? btn(t('lm.saw'), 'lmBlink', {v: 0, cls: on ? 'mt' : 'b2 mt', off: S.busy.lm}) : '') + (on ? '' : btn(t(l.step === 'pair' || l.none ? 'lm.re' : 'lm.go'), 'lmPair', {cls: 'mt', off: S.busy.lm}));
};
// Its state is only right while the bridge hears whoever else controls it.
A.lmFollow = function (id) {
  api('POST', '/api/bluetooth/lamp', {'do': 'follow', id: id}).then(function (r) {
    if (r.ok) S.sheet = {k: 'follow', dev: id, n: D.by[id].lamp, listen: 1, until: Date.now() + 30000}; else fail(r);
    R();
  });
};
A.lmAlone = function (id) { api('POST', '/api/bluetooth/lamp', {'do': 'unfollow', id: id}).then(function (r) { if (r.ok) loadDevices().then(R); else fail(r); }); };
SHEETS.follow = function (sh) {
  var d = D.by[sh.dev], s = Math.ceil((sh.until - Date.now()) / 1000);
  if (!d) return '';
  if (d.lamp > sh.n) return sheetHead(t('lm.got'), t('lm.gotLead')) + btn(t('adDone'), 'close', {cls: 'mt'});
  return sheetHead(t('lm.follow'), t(s > 0 ? 'lm.folLead' : 'lm.folNone')) + (s > 0 ? '<div class="live mid">' + spin(16) + '<span>' + s + '</span></div>' : sheetBtns(t('lm.again'), 'lmFollow', {v: sh.dev}));
};

// ---- Names ---------------------------------------------------------------------

// A device that has just come is asked for its name and then, on a second step,
// for its keys': one thing at a time. The name is stored when the first step is
// left, so closing half-way loses nothing. One that has a name has all of it in
// one sheet. A key that is pressed marks its rocker and its field, so nobody
// has to guess which one is the second. The keys are those it had when the
// sheet opened: a field never appears while somebody types.
A.names = function (ieee) {
  var d = D.by[ieee];
  if (!d) return;
  var ks = keysOf(d);
  S.v.nm = d.name || '';
  ks.forEach(function (e) { S.v['nk' + e.id] = e.name || ''; });
  S.sheet = {k: 'names', dev: ieee, keys: ks.map(function (e) { return e.id; }), anew: !d.name, step: 0, listen: 1, from: Date.now(), moved: 0};
  S.focusId = 'nm';
  S.toast = ''; // "Saved", of the one before, would lie over the field
  if (S.add) S.add.asked[ieee] = 1; // the page for adding offers each device once
};
SHEETS.names = function (sh) {
  var d = D.by[sh.dev];
  if (!d) { toast(t('goneItLead')); return ''; }
  var k = kindOf(d), ks = sh.keys.map(function (id) { return epOf(d, id); }).filter(Boolean), many = ks.length > 1, acts = k !== 'remote';
  var hit = D.ev.filter(function (e) { return e.dev === d.ieee && e.at > sh.from; })[0], press = many ? t('nmKeysL') + (acts ? t('nmKeysSw') : '') : '';
  var h = sh.anew && many ? '<div class="stp shp"><div class="bar" aria-hidden="true"><i class="on"></i><i' + (sh.step ? ' class="on"' : '') + '></i></div><span>' + T('stepOf', {n: sh.step + 1, total: 2, name: tl('nmSteps')[sh.step]}) + '</span></div>' : '';
  h += sheetHead(t(sh.step ? 'nmKeysT' : sh.anew ? 'adName' : 'adRename'), sh.step || !sh.anew ? press : '');
  if (sh.anew && !sh.step) {
    // Who it is about, as its row in the list: one that can be switched has its
    // switch here, to see which of two lamps this is.
    var one = ks.length === 1 && acts && takes(ks[0], 6);
    h += '<div class="card idn"><div class="r">' + devMark(d) + '<span class="tx"><span class="t1 el">' + T('kind.' + k) + '</span><span class="t2">' + esc([d.model, many ? tn('keys', ks.length) : ''].filter(Boolean).join(t('sep'))) + '</span></span>' +
      (one ? sw(val(d, ks[0].id, 'Power') === 1, 'key', d.ieee + '/' + ks[0].id, t('kind.' + k)) : '') + '</div></div>' + (one ? '<p class="note">' + T('nmTry') + '</p>' : '');
  }
  h += '<form data-f="nmSave" class="col">';
  if (!sh.step) h += '<label class="lbl" for="nm">' + T('nmName') + '</label>' + nmField(sh, 'nm', {ph: t(('nmPh.' + k) in BASE ? 'nmPh.' + k : 'nmPh.other')}, sh.err);
  if (many && (sh.step || !sh.anew)) {
    // The plate as it hangs on the device's page: a rocker answers when its key is
    // pressed on the wall, shows the name as it is typed, and switches.
    h += '<div class="plate nmp n' + (acts ? Math.min(4, ks.length) : ks.length === 3 ? 3 : 2) + '">' + ks.map(function (e, i) {
      var on = val(d, e.id, 'Power'), nm = (S.v['nk' + e.id] || '').trim() || t('keyN', {n: i + 1}), is = hit && hit.ep === e.id && S.now - hit.at < 4000 ? ' hit' : '';
      return acts ? '<button type="button" role="switch" aria-checked="' + (on === 1) + '" class="rk' + is + '" data-a="key" data-v="' + d.ieee + '/' + e.id + '">' + litBar(d, e) + '<span class="nm">' + esc(nm) + '</span><span class="so">' + esc(onOff(d, on)) + '</span></button>' :
        '<div class="rk still' + is + '"><i></i><span class="nm">' + esc(nm) + '</span></div>';
    }).join('') + '</div>';
    ks.forEach(function (e, i) {
      var is = hit && hit.ep === e.id;
      h += '<label class="lbl' + (is ? ' hit' : '') + '" for="nk' + e.id + '">' + T('keyN', {n: i + 1}) + (is ? '<b>' + T('nmHit') + '</b>' : '') + '</label>' + nmField(sh, 'nk' + e.id, {cls: is ? ' hit' : ''});
    });
    if (sh.step) h += errLine(sh.err);
  }
  // On the second step the name is stored already: there is nothing to go back for, only this to leave out.
  return h + '<div class="row2">' + btn(t(sh.step ? 'later' : 'cancel'), 'close', {cls: 'b2'}) + btn(t(S.busy.nm ? 'saving' : 'save'), null, {type: 'submit', off: S.busy.nm}) + '</div></form>';
};
// A name that was refused says so at its own field, until it is another one.
function nmField(sh, id, o, err) {
  var b = (sh.bad || {})[id];
  err = b && b.v === (S.v[id] || '').trim() ? b.why : err;
  return inp(id, {cls: 'in' + (o.cls || ''), max: 32, bad: !!err, ph: o.ph, desc: err ? id + '-e' : null}) + errLine(err, id + '-e');
}
// Who has the name: another key of this device, or which one of which device.
function nmWhy(sh, r, x) {
  if (r.error === 'name') return t('nmLong');
  var o = D.by[x.dev], own = x.dev === sh.dev, key = o && x.at ? keyPlace(o, x.at) : '';
  return !o ? t('e.name_taken') : own ? key ? t('nmTwice', {key: key}) : t('nmSelf') : key ? t('nmKey', {key: key, dev: devName(o)}) :
    x.at ? t('nmOf', {dev: devName(o)}) : t('nmDev', {kind: t('kind.' + kindOf(o))});
}
A.nmSave = function () {
  var sh = S.sheet, more = sh.anew && sh.keys.length > 1 && !sh.step, body = {name: (S.v.nm || '').trim(), eps: {}};
  // The second step's button stands where this one stood: a second tap isn't its answer.
  if (Date.now() - sh.moved < 400) return;
  if (!more && sh.keys.length > 1) sh.keys.forEach(function (id) { body.eps[id] = (S.v['nk' + id] || '').trim(); });
  S.busy.nm = true;
  api('PATCH', '/api/devices/' + sh.dev, body).then(function (r) {
    S.busy.nm = false;
    sh.err = sh.bad = null;
    if (!r.ok) {
      var ids = (r.data && r.data.names || []).map(function (x) {
        var id = x.ep ? 'nk' + x.ep : 'nm';
        sh.bad = sh.bad || {};
        sh.bad[id] = {v: x.ep ? body.eps[x.ep] : body.name, why: nmWhy(sh, r, x)};
        return id;
      });
      // The second step has no field for the device's own name.
      var at = ids.filter(function (id) { return document.getElementById(id); })[0];
      if (!at) sh.err = errText(r);
      if (at || !sh.step) S.focusId = at || 'nm';
    } else if (more && S.sheet === sh) {
      sh.step = 1;
      sh.moved = sh.from = Date.now();
      sh.typed = false;
    } else {
      if (S.sheet === sh) S.sheet = null;
      toast(t('saved'));
    }
    if (r.ok) loadDevices().then(function () { if (S.scr === 'add') adSync(); R(); });
    R();
  });
};

// ---- One device ----------------------------------------------------------------

ENTER.device = function () {
  S.more = false;
  loadDevices().then(function () {
    if (S.unnamed === S.arg) A.names(S.arg); // just added
    S.unnamed = null;
    if (can('device_updates')) upSee();
    if (can('relay') && !zbOff()) loadRelays().then(R);
    if (smart()) hmHere(0).then(R);
    R();
  });
  loadRules().then(R);
  loadGroups().then(R);
};
POLL.device = [function () { return S.sheet && S.sheet.listen ? 1000 : 1500; }, function () { return Promise.all([loadDevices().then(function () { return can('relay') && rlSync(); }), grPoll(), can('device_updates') && upSee(), can('relay') && rlPoll(), smart() && hmHere(20000)]); }];

// Its keys as they hang on the wall, small in the list.
function keyPad(d, ks, small) {
  return '<div class="plate n' + Math.min(4, ks.length) + (small ? ' sm' : '') + '">' + ks.map(function (e) {
    var on = val(d, e.id, 'Power'), nm = keyName(d, e.id) || devName(d), light = on === 1 ? lightOf(d, e).join(t('sep')) : '';
    return '<button type="button" role="switch" aria-checked="' + (on === 1) + '" class="rk" data-a="key" data-v="' + d.ieee + '/' + e.id + '">' + litBar(d, e) + '<span class="nm"' + langAttr(nm) + '>' +
      esc(nm) + '</span>' + (small && !light ? '' : '<span class="so">' + esc(light || onOff(d, on)) + '</span>') + '</button>';
  }).join('') + '</div>';
}
A.keys = function (v) {
  var d = D.by[v], on = onKeys(d).length ? 0 : 1;
  keysOf(d).forEach(function (e) { if (val(d, e.id, 'Power') !== on) send(v, e.id, 'Power', [on], 'Power', on); });
};
// A slider: k names what it sets, and its value lives on the device.
function slider(k, d, ep, label, shown, v, min, max, bg, under) {
  var pos = Math.round((v - min) * 100 / (max - min));
  var id = 'sl-' + k + ep;
  return '<div class="cs"><div class="fh"><label class="cap" for="' + id + '">' + esc(label) + '</label><b>' + esc(shown) + '</b></div><input type="range" class="rng" id="' + id + '" data-i="slide" data-v="' + [k, d.ieee, ep].join('/') +
    '" min="' + min + '" max="' + max + '" value="' + v + '" aria-valuetext="' + esc(shown) + '" style="--trk:' + (bg || 'linear-gradient(90deg,var(--accent) ' + pos + '%,var(--fill) ' + pos + '%)') + '">' + (under || '') + '</div>';
}
var SLIDE = {
  dim: function (v) { return ['Dimmer', [Math.round(v * 2.54)], 'Dimmer', Math.round(v * 2.54)]; },
  // From warm on the left to cool: the slider runs against the lamp's mired.
  ct: function (v, el) { v = +el.min + +el.max - v; return ['CT', [v], 'CT', v]; },
  shut: function (v) { return ['ShutterLift', [100 - v], 'CurrentPositionLiftPercentage', 100 - v]; }
};
I.slide = function (v, el) {
  var p = el.getAttribute('data-v').split('/'), c = SLIDE[p[0]](+v, el);
  WANT[p[1] + '/' + p[2] + '/' + c[2]] = {v: c[3], until: Date.now() + 6000};
  clearTimeout(S.slideT);
  S.slideT = setTimeout(function () { send(p[1], p[2], c[0], c[1], c[2], c[3]); }, 250);
};
// The whites that bulbs are sold in, as mired, warm to cool like the slider.
var WHITES = [['warm', 333], ['natural', 250], ['cool', 154]];
function whites(d, e, ct) {
  // One that was just asked for shows at once, whatever colour it leaves.
  var hue = !WANT[d.ieee + '/' + e.id + '/CT'] && (e.values || {}).ColorMode < 2 && hueable(e);
  return '<div class="seg" role="group" aria-label="' + T('warmth') + '">' + WHITES.map(function (w) {
    return '<button type="button" aria-pressed="' + (!!ct && !hue && kelvin(ct) === kelvin(w[1])) + '" data-a="white" data-v="' + [d.ieee, e.id, w[1]].join('/') + '">' + T('wh.' + w[0]) + '</button>';
  }).join('') + '</div>';
}
// A lamp that is off takes no colour, so it goes on first. One after the
// other: two requests at once may arrive the other way round.
A.white = function (v) {
  var p = v.split('/'), white = function () { send(p[0], p[1], 'CT', [+p[2]], 'CT', +p[2]); };
  if (val(D.by[p[0]], p[1], 'Power') === 1 || powerOf(D.by[p[0]])) return white(); // without power it waits
  var key = p[0] + '/' + p[1] + '/CT';
  WANT[key] = {v: +p[2], until: Date.now() + 6000};
  send(p[0], p[1], 'Power', [1], 'Power', 1).then(function (ok) { if (ok) white(); else delete WANT[key]; });
};
var TINTS = [['red', 0, 254], ['orange', 20, 254], ['green', 85, 230], ['blue', 170, 254], ['violet', 200, 220], ['pink', 235, 170]];
function lampPad(d, ks) {
  return ks.map(function (e) {
    var dim = val(d, e.id, 'Dimmer'), ct = val(d, e.id, 'CT'), pw = val(d, e.id, 'Power'), on = pw === 1;
    var white = d.lamp != null || d.lan, lo = white ? 154 : 153, hi = white ? 370 : 500, nm = keyName(d, e.id), st = onOff(d, pw);
    var h = '<div class="cs now">' + '<span class="tile lt' + (on ? ' on' : '') + '">' + ic('d.lamp', 26) + '</span><span class="tx"><span class="t1">' + esc(nm || st) + '</span><span class="t2" role="status">' + esc(tellOf(d) || (nm ? st : '')) + '</span></span>' +
      '<button type="button" class="pwr" role="switch" aria-checked="' + on + '" data-a="key" data-v="' + d.ieee + '/' + e.id + '" aria-label="' + esc(nm || devName(d)) + '">' + ic('power', 24) + '</button></div>';
    if (takes(e, 8)) h += slider('dim', d, e.id, t('bright'), dim == null ? '—' : t('u.pct', {n: pct(dim)}), pct(dim || 0), 1, 100);
    if (takes(e, 768)) {
      h += slider('ct', d, e.id, t('warmth'), ct ? kelvin(ct) : '—', lo + hi - (ct || 300), lo, hi, 'var(--cct)', whites(d, e, ct));
      if (hueable(e)) h += '<div class="cs acts pills" role="group" aria-label="' + T('colour') + '">' + TINTS.map(function (c) {
        return '<button type="button" class="tint" style="background:hsl(' + Math.round(c[1] * 360 / 254) + ' ' + Math.round(c[2] / 2.54) + '% 62%)" data-a="tint" data-v="' + [d.ieee, e.id, c[1], c[2]].join('/') + '" aria-label="' + T('hue.' + c[0]) + '"></button>';
      }).join('') + '</div>';
    }
    return card(h, 'm16');
  }).join('');
}
// A lamp for white only says so: device types 0x010C and 0x0220. Others know
// no saturation, and have 0 where a colour would be.
function hueable(e) { var v = e.values || {}; return e.device !== 268 && e.device !== 544 && !(v.CT != null && v.Sat == null && !v.X); }
A.tint = function (v) { var p = v.split('/'); send(p[0], p[1], 'HueSat', [+p[2], +p[3]]); };
function curtainPad(d, ks) {
  return ks.map(function (e) {
    var p = val(d, e.id, 'CurrentPositionLiftPercentage');
    return card('<div class="cs acts three">' + [['ShutterOpen', 'cu.open'], ['ShutterStop', 'cu.stop'], ['ShutterClose', 'cu.close']].map(function (c) {
      return btn(t(c[1]), 'cu', {v: d.ieee + '/' + e.id + '/' + c[0], cls: 'b2 sm'});
    }).join('') + '</div>' + slider('shut', d, e.id, keyName(d, e.id) || t('cu.pos'), p == null ? '—' : t('u.pct', {n: 100 - p}), p == null ? 50 : 100 - p, 0, 100), 'm16');
  }).join('');
}
A.cu = function (v) { var p = v.split('/'); send(p[0], p[1], p[2]); };
function sensePad(d) {
  var rs = readings(d);
  if (!rs.length) return '';
  return '<div class="reads">' + rs.map(function (r) {
    return '<div class="card"><span class="t2">' + esc((r[2] ? r[2] + ' ' : '') + attrName(r[0])) + '</span><b>' + esc(said(r[0], r[1])) + '</b></div>';
  }).join('') + '</div>';
}
function remotePad(d, ks) {
  var e = D.ev.filter(function (x) { return x.dev === d.ieee && x.press; })[0];
  return '<div class="card listen"><span class="live"><span class="dot"></span>' + (e ? esc(cap(t('w.press', {key: keyName(d, e.ep) || devName(d), press: te('pr.', e.press)}))) : T('rmTry')) + '</span></div>' +
    // Those with four or six have them in pairs.
    (ks.length > 1 ? '<div class="plate n' + (ks.length === 3 ? 3 : 2) + '">' + ks.map(function (k) {
      return '<div class="rk still' + (e && e.ep === k.id && S.now - e.at < 4000 ? ' hit' : '') + '"><i></i><span class="nm">' + esc(keyName(d, k.id)) + '</span></div>';
    }).join('') + '</div>' : '');
}
V.device = function () {
  var d = D.by[S.arg];
  if (!d) return D.ok ? goneV('devices') : wait(t('loading'));
  if (dvOff(d)) return head(devName(d), t('kind.' + kindOf(d))) + zbOffCard();
  var k = kindOf(d), ks = keysOf(d), bad = trouble(d), h = '<div class="hdr"><h1' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</h1><button type="button" class="pill" data-a="names" data-v="' + d.ieee + '">' + T('nmBtn') + '</button></div>';
  h += '<p class="lead">' + esc([t('kind.' + k), d.name ? d.model : ''].filter(Boolean).join(t('sep'))) + '</p>';
  if (!d.known && !bad) {
    h += '<div class="alert w" role="status"><span class="warn">' + (asking(d) ? spin(22) : ic('bang', 22)) + '</span><span class="tx">' + esc(lineOf(d)) + '</span></div>';
  } else if (d.key) h += kyAlert(d);
  else if (bad) h += '<div class="alert" role="status"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + esc(bad) + '</b>' + T(d.sleepy ? silent(d) ? 'tr.tipSilent' : 'tr.tipSleepy' : d.lan ? 'yl.tipOff' : 'tr.tip') + '</span></div>' + (d.sleepy || d.lan || d.ble || d.lamp ? '' : card('<button type="button" class="r" data-a="nav" data-v="#map/' + d.ieee + '"><span class="tx t1">' + T('tr.map') + '</span>' + CHEV + '</button>'));
  if (can('circuits')) h += ciAlert(d);
  if (can('relay')) h += rlBox(d);
  h += k === 'remote' ? remotePad(d, ks) : k === 'lamp' ? lampPad(d, ks) : k === 'curtain' ? curtainPad(d, ks) : ks.length ? keyPad(d, ks) : '';
  if (ks.length && k !== 'remote' && k !== 'lamp') h += '<p class="tell" role="status">' + esc(tellOf(d)) + '</p>';
  if (gangOf(d)) h += btn(t(onKeys(d).length ? 'allOff' : 'allOn'), 'keys', {v: d.ieee, cls: 'b2 sm mt'});
  if (k !== 'remote') h += sensePad(d) + (noneYet(d) ? '<p class="note">' + T('rdNone') + '</p>' : '');
  if (can('circuits')) h += ciPart(d) + ciFrom(d);
  h += groupsWith(d);
  // Every trigger and link it is in.
  var uses = usesOf(d.ieee);
  h += hd(t('dvDoes')) + card(uses.map(function (u) {
    return '<button type="button" class="r" data-a="nav" data-v="' + esc(u.to) + '"><span class="tx"><span class="t1">' + esc(u.name) + '</span><span class="t2">' + esc(u.text) + '</span></span>' + CHEV + '</button>';
  }).join('') + (ks.length && k !== 'remote' ? link(t('dvLink'), 'linkWith', d.ieee) : '') + link(t('dvTrig'), 'trigWith', d.ieee), 't0');
  if (smart()) h += hmPart(d);
  if (can('tuya')) h += tuRow(d);
  var h2 = heard(d);
  // What it had over Zigbee says nothing while it is reached another way.
  var sig = byWifi(d) ? t('wp.path') : lqiText(d.lqi);
  if (d.lan) h += can('yeelight') ? ylPart(d) : '';
  else if (d.lamp != null) h += hd(t('bl.by')) + card(row('Bluetooth', d.lamp ? tn('lm.fol', d.lamp) : ' '), 't0') + '<p class="note">' + T('lm.deaf') + '</p>';
  else h += hd(t('dvSig')) + card((d.ble ? row(t('bl.by'), 'Bluetooth') + row(t('sig'), sig, sigCls(d.lqi)) : '<button type="button" class="r" data-a="nav" data-v="#map/' + d.ieee + '"><span class="k">' + T('sig') + '</span><span class="v ' + (byWifi(d) ? '' : sigCls(d.lqi)) + '">' + esc(sig) + '</span>' + CHEV + '</button>') +
    (d.battery != null ? row(t('batt'), t('u.pct', {n: d.battery}) + (d.battery_at ? t('sep') + agoOf(S.now / 1000 - d.battery_at) : ''), low(d) ? 'bad' : '') : '') + row(t('heardAt'), h2 == null ? '—' : h2 < 90 ? t('justNow') : t('agoT', {t: dur(h2)})), 't0');
  if (can('relay')) h += rlPart(d);
  if (can('read_later')) h += wkRow(d, true);
  if (can('topics')) h += tpRow(d);
  h += '<button type="button" class="disc' + (S.more ? ' open' : '') + '" data-a="more" aria-expanded="' + !!S.more + '">' + T('more') + CHEV + '</button>';
  if (S.more) h += moreOf(d);
  return h + card((own(d) ? '' : can('device_updates') ? upPart(d) : link(t('dvAsk'), 'dvAsk', d.ieee)) + link(t('dvRm'), 'dvRm', d.ieee, 'bd'), 'm16');
};
A.more = function () { S.more = !S.more; };
// Everything the bridge knows, in Tasmota's names, and a way to send any
// command.
function moreOf(d) {
  var h = d.lamp != null ? card(link(t('lm.follow'), 'lmFollow', d.ieee) + (d.lamp ? link(t('lm.alone'), 'lmAlone', d.ieee) : ''), 't0') : d.lan ? card(row(t('mo.model'), d.model), 't0') : card(row(t('mo.model'), d.model) + row(t('mo.manuf'), d.manuf) + macRow(t(d.ble ? 'mo.mac' : 'mo.ieee'), d.ble ? d.ieee.slice(4).match(/../g).join(':') : d.ieee) +
    (d.ble ? row('RSSI', d.rssi + ' dBm') : row(t('mo.node'), nodeHex(d)) + row(t('mo.type'), d.type ? t('ty.' + d.type) : '') + row('LQI', d.raw) + (can('device_updates') ? upRow(d) : '')), 't0');
  d.eps.forEach(function (e) {
    var v = e.values || {};
    h += hd(t('mo.ep', {n: e.id}) + (e.name ? t('sep') + e.name : '')) + card(Object.keys(v).length ? Object.keys(v).map(function (k) { return '<div class="r"><span class="k mono">' + esc(k) + '</span><span class="v mono">' + esc(typeof v[k] === 'object' ? JSON.stringify(v[k]) : v[k]) + '</span></div>'; }).join('') : row(t('mo.none'), ' '), 't0');
  });
  if (can('read_later')) h = wkRow(d) + h;
  return own(d) ? h : h + hd(t('mo.send')) + '<form data-f="raw"><div class="card t0">' + mqField('rw-ep', t('mo.epL'), {mode: 'numeric', flt: 'd3', ph: '1'}) + mqField('rw-cmd', t('mo.cmd'), {ph: 'Power', max: 32}) + mqField('rw-v', t('mo.val'), {ph: '1', max: 40}) + '</div>' +
    btn(t('mo.go'), null, {type: 'submit', cls: 'b2 sm mt', off: !S.v['rw-cmd']}) + '</form>';
}
A.raw = function () {
  var v = (S.v['rw-v'] || '').split(/[ ,]+/).filter(Boolean).map(Number);
  api('POST', '/api/devices/' + S.arg + '/command', {ep: +(S.v['rw-ep'] || 0), cmd: S.v['rw-cmd'].trim(), v: v}).then(function (r) { if (r.ok) toast(t('sent')); else fail(r); });
};
A.dvAsk = function (v) { api('POST', '/api/devices/' + v + '/interview').then(function (r) { if (!r.ok) return fail(r); if (can('device_updates')) return upAlong(v); toast(t('dvAsked')); loadDevices().then(R); }); };
A.dvRm = function (v) { ask(t('dvRmTitle', {name: devName(D.by[v])}), t(D.by[v].lan ? 'yl.rmLead' : D.by[v].ble ? 'bl.rmLead' : 'dvRmLead') + (smart() ? hmRm(v) : ''), t('remove'), 'dvRmGo', true); S.sheet.dev = v; };
A.dvRmGo = function () {
  var sh = S.sheet, id = S.arg;
  S.busy.ask = true;
  api('DELETE', '/api/devices/' + sh.dev).then(function (r) {
    S.busy.ask = false;
    if (r.ok) {
      if (S.sheet === sh) S.sheet = null;
      D.rev = 0;
      toast(t('dvRmDone'));
      if (!left('device', id)) nav('#devices');
    } else fail(r);
    R();
  });
};

// ---- Groups --------------------------------------------------------------------

// Zigbee knows a group by its number only, so its name and its members are in
// the bridge's document. A number that only a trigger knows is listed as well,
// for a name; so are those the bridge found on the devices.
var G = {doc: null, at: 0};
function loadGroups() {
  G.at = Date.now();
  return api('GET', '/api/groups').then(function (r) { if (r.ok) G.doc = r.data; else G.doc = G.doc || {groups: []}; return r; });
}
// Those found on the devices come in one by one.
function grPoll() { return can('groups_found') && !zbOff() && Date.now() - G.at > 15000 ? loadGroups() : 0; }
function groupsOf() {
  var l = (G.doc && G.doc.groups || []).slice(), has = {};
  l.forEach(function (g) { has[g.id] = 1; });
  rulesOf().forEach(function (r) { (r['do'] || []).forEach(function (a) { if (a.a === 'group' && !has[a.group]) { has[a.group] = 1; l.push({id: a.group}); } }); });
  return l.sort(function (a, b) { return !a.name - !b.name || (a.name ? byText(a.name, b.name) : a.id - b.id); });
}
function groupBy(id) { return groupsOf().filter(function (g) { return g.id === +id; })[0]; }
function groupName(id) { var g = groupBy(id); return g && g.name || t('grN', {n: id}); }
function membersOf(g) { return g.members || []; }
function groupOn(g) { return membersOf(g).some(function (m) { return D.by[m.dev] && val(D.by[m.dev], m.ep, 'Power') === 1; }); }
function memberName(m) { return keyName(D.by[m.dev] || {eps: []}, m.ep) || fullName(m.dev, m.ep); }
function groupUses(id) { return rulesOf().filter(function (r) { return (r['do'] || []).some(function (a) { return a.a === 'group' && a.group === +id; }); }); }
// Who is in it; nobody known yet: what it is used for.
function groupLine(g) {
  var n = groupUses(g.id).length;
  return membersOf(g).length ? membersOf(g).map(memberName).join(t('sep')) : n ? tn(g.name ? 'grUse' : 'grUseNo', n) : t('grEmpty');
}
function groupTile(on) { return '<span class="tile dv' + (on ? ' lit' : '') + '">' + ic('group', 24) + '</span>'; }
function groupRow(g, more) {
  var on = groupOn(g), key = !zbOff() && membersOf(g).length;
  return '<div class="r lr"><button type="button" class="lrb" data-a="nav" data-v="#group/' + g.id + '">' + groupTile(on && key) + '<span class="tx"><span class="t1 el2"' + langAttr(g.name || '') + '>' + esc(groupName(g.id)) + '</span><span class="t2 el2">' + esc(more ? groupState(g) : groupLine(g)) + '</span></span>' + CHEV + '</button>' +
    (key ? sw(on, 'grKey', g.id, groupName(g.id)) : '') + (more || '') + '</div>';
}
function groupFound(g, q) { return [groupName(g.id)].concat(membersOf(g).map(function (m) { return fullName(m.dev, m.ep); })).some(function (x) { return x.toLowerCase().indexOf(q.toLowerCase()) >= 0; }); }
A.grKey = function (id) {
  var g = groupBy(id), on = groupOn(g) ? 0 : 1;
  membersOf(g).forEach(function (m) {
    var d = D.by[m.dev], dark = on && d && powerOf(d) === 'off';
    if (dark) ciWake(d);
    WANT[m.dev + '/' + m.ep + '/Power'] = {v: on, until: Date.now() + (dark ? 12000 : 5000)};
  });
  api('POST', '/api/groups/command', {id: g.id, cmd: 'Power', v: [on]}).then(function (r) {
    if (!r.ok) { membersOf(g).forEach(function (m) { delete WANT[m.dev + '/' + m.ep + '/Power']; }); fail(r); }
  });
};

// The tab. Who is in more than one group is the hard part, so it is told from
// both sides: a group shows its members as keys, each with the other groups it
// is in, and the other view has every member once, with all of its groups.
ENTER.groups = function () { loadAll().then(R); };
POLL.groups = [2000, function () { return Promise.all([loadDevices(), grPoll()]); }];
A.grView = function (v) { G.byDev = v === 'dev'; };
function groupState(g) {
  var ms = membersOf(g), n = ms.filter(function (m) { return D.by[m.dev] && val(D.by[m.dev], m.ep, 'Power') === 1; }).length;
  return tn('grCount', ms.length) + (zbOff() ? '' : t('sep') + t(!n ? 'grAllOff' : n === ms.length ? 'grAllOn' : 'grSomeOn', {n: n}));
}
function isIn(g, m) { return membersOf(g).some(function (x) { return x.dev === m.dev && x.ep === m.ep; }); }
function memberKey(g, m) {
  var d = D.by[m.dev], e = d && epOf(d, m.ep), nm = memberName(m), v = m.dev + '/' + m.ep;
  if (membersOf(g).filter(function (x) { return memberName(x) === nm; }).length > 1) nm = fullName(m.dev, m.ep);
  var also = groupsOf().filter(function (x) { return x.id !== g.id && isIn(x, m); }).map(function (x) { return groupName(x.id); });
  var still = zbOff() || !e, h = (still ? '<i></i>' : litBar(d, e)) + '<span class="nm el2"' + langAttr(nm) + '>' + esc(nm) + '</span>' + (also.length ? '<span class="so el2">' + T('grAlso', {who: also.join(t('sep'))}) + '</span>' : '');
  if (still) return '<div class="rk">' + h + '</div>';
  return '<button type="button" role="switch" aria-checked="' + (val(d, m.ep, 'Power') === 1) + '" class="rk" data-a="key" data-v="' + v + '">' + h + (mute(d) ? '<span class="so bad">' + T('tr.failed') + '</span>' : powerOf(d) ? '<span class="so">' + esc(onOff(d, val(d, m.ep, 'Power'))) + '</span>' : '') + '</button>';
}
function byName(a, b) { return byText(memberName(a), memberName(b)); }
function groupCards(gs, veil) {
  var known = gs.filter(function (g) { return membersOf(g).length; }), other = gs.filter(function (g) { return !membersOf(g).length; });
  return known.map(function (g, i) {
    return '<div class="card' + (i ? ' m10' : ' m16') + veil + '">' + groupRow(g, '<div class="mems">' + membersOf(g).slice().sort(byName).map(function (m) { return memberKey(g, m); }).join('') + '</div>') + '</div>';
  }).join('') + (other.length ? (known.length ? hd(t('grUnknown')) : '') + '<div class="card' + (known.length ? ' t0' : ' m16') + veil + '">' + other.map(function (g) { return groupRow(g); }).join('') + '</div>' : '');
}
function groupsByDevice(gs, veil) {
  var by = {}, l = [];
  gs.forEach(function (g) {
    membersOf(g).forEach(function (m) {
      var k = m.dev + '/' + m.ep;
      if (!by[k]) l.push(by[k] = {m: m, gs: []});
      by[k].gs.push(g);
    });
  });
  l.sort(function (a, b) { return byName(a.m, b.m); });
  var part = function (title, l) {
    return l.length ? hd(t(title)) + '<div class="card t0' + veil + '">' + l.map(function (x) {
      var d = D.by[x.m.dev], nm = memberName(x.m), tag = d && !veil ? 'button' : 'div';
      return '<' + tag + (d && !veil ? ' type="button" data-a="nav" data-v="#device/' + d.ieee + '"' : '') + ' class="r">' + (d ? devMark(d) : '<span class="tile dv">' + ic('d.other', 24) + '</span>') +
        '<span class="tx"><span class="t1 el2"' + langAttr(nm) + '>' + esc(nm) + '</span>' + (d && devName(d) !== nm ? '<span class="t2 el2"' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</span>' : '') +
        '<span class="tags">' + x.gs.map(function (g) { return '<span class="bdg"' + langAttr(g.name || '') + '>' + esc(groupName(g.id)) + '</span>'; }).join('') + '</span></span>' + (d && !veil ? CHEV : '') + '</' + tag + '>';
    }).join('') + '</div>' : '';
  };
  return part('grSeveral', l.filter(function (x) { return x.gs.length > 1; })) + part('grOne', l.filter(function (x) { return x.gs.length < 2; }));
}
V.groups = function () {
  var off = zbOff(), gs = G.doc ? groupsOf() : [], h = titled(t('tab.groups'), t('add'), 'nav', '#group/new');
  if (!D.ok || !G.doc) return h + card(skel(t('loading'), 4), 'm16');
  if (!gs.length) return h + (off ? zbOffCard() : radioNote() + '<div class="card empty m16"><span class="hero sm">' + ic('group', 32) + '</span><h2>' + T('grNone') + '</h2><p class="lead">' + T('grNoneLead') + '</p>' + btn(t('grNew'), 'nav', {v: '#group/new'}) + '</div>');
  var known = gs.some(function (g) { return membersOf(g).length; }), dev = !!(known && G.byDev);
  if (known) {
    h += '<div class="seg" role="group" aria-label="' + T('mp.view') + '">' + ['group', 'dev'].map(function (v) {
      return '<button type="button" data-a="grView" data-v="' + v + '" aria-pressed="' + ((v === 'dev') === dev) + '">' + T(v === 'dev' ? 'grByDev' : 'grByGroup') + '</button>';
    }).join('') + '</div>';
  }
  h += off ? zbOffLine() + (known ? '' : '<p class="note">' + T(can('groups_found') ? 'grOffAll' : 'grOff') + '</p>') : radioNote();
  return h + (dev ? groupsByDevice : groupCards)(gs, off ? ' rest' : '');
};
// On a device's page: each group it is in, by which key, and with whom.
function groupsWith(d) {
  var h = groupsOf().map(function (g) {
    var mine = membersOf(g).filter(function (m) { return m.dev === d.ieee; }), rest = membersOf(g).filter(function (m) { return m.dev !== d.ieee; });
    if (!mine.length) return '';
    var ks = mine.map(function (m) { return keyName(d, m.ep); }).filter(Boolean).join(t('sep'));
    var w = rest.length ? t('grWith', {who: rest.map(memberName).join(t('sep'))}) : t('grAlone');
    return '<button type="button" class="r" data-a="nav" data-v="#group/' + g.id + '">' + groupTile(groupOn(g)) + '<span class="tx"><span class="t1 el"' + langAttr(g.name || '') + '>' + esc(groupName(g.id)) + '</span><span class="t2">' + esc(ks ? t('grKeyWith', {key: ks, w: w}) : cap(w)) + '</span></span>' + CHEV + '</button>';
  }).join('');
  return h && hd(t('grOf')) + card(h, 't0');
}

// A draft of a group, a link or a trigger, until it is saved.
// What a page asked for when it opened may come after it was left.
function left(scr, id) { return S.scr !== scr || S.arg !== id; }
// What an old link or the browser's own Back leads to may be no more.
function goneV(tab) {
  var dev = tab === 'devices';
  return head(t(dev ? 'gone' : 'goneIt'), t(dev ? 'goneLead' : 'goneItLead')) + btn(t('tab.' + tab), 'nav', {v: '#' + tab, cls: 'mt'});
}
function draft(kind, id, obj) {
  S.dr = {kind: kind, id: id, o: JSON.parse(JSON.stringify(obj)), was: drText(obj), err: null};
  S.v['dr-name'] = obj.name || '';
}
function drDirty() { var d = S.dr; if (!d) return false; d.o.name = (S.v['dr-name'] || '').trim(); return drText(d.o) !== d.was; }
// No name, or no condition, is the same as an empty one.
function drText(o) { return JSON.stringify(o, function (k, v) { return (k === 'name' || k === 'if') && v && !v.length || v === '' && k === 'name' ? undefined : v; }); }
function nameField(label, ph) {
  return '<label class="lbl in16" for="dr-name">' + esc(label) + '</label><div class="pw m6">' + inp('dr-name', {max: 32, ph: ph}) + '</div>';
}
function memberRows(ms, still) {
  return ms.map(function (m, i) {
    var d = D.by[m.dev];
    return '<div class="r">' + (d ? devMark(d) : '<span class="tile dv">' + ic('d.other', 24) + '</span>') + '<span class="tx"><span class="t1 el2">' + esc(d && keyName(d, m.ep) || fullName(m.dev, m.ep)) + '</span>' + (d && keyName(d, m.ep) ? '<span class="t2">' + esc(devName(d)) + '</span>' : '') +
      '</span>' + (still ? '' : '<button type="button" class="ib" data-a="mbRm" data-v="' + i + '" aria-label="' + T('mbRm', {name: fullName(m.dev, m.ep)}) + '">' + ic('cross', 18) + '</button>') + '</div>';
  }).join('');
}
A.mbRm = function (i) { S.dr.o.members.splice(+i, 1); };
A.mbAdd = function () { pick('member', t('mbTitle'), t('mbLead')); };
// Nothing is left of a draft on another page; signing in comes back to it.
LEAVE.trigger = LEAVE.link = LEAVE.group = function (to) { if (!LOGIN_SCREENS[to] && to !== 'offline') S.dr = null; };
// What isn't saved on the page that is open.
function unsaved() { return !!DRAFTS[S.scr] && !!DRAFTS[S.scr](); }
// A draft that would be lost asks first.
function leaving(to, back) {
  if (!unsaved()) return false;
  ask(t('drTitle'), t('drLead'), t('drGo'), 'drGo', true);
  S.sheet.to = to;
  S.sheet.back = back;
  R();
  return true;
}
A.drGo = function () { var sh = S.sheet; S.dr = S.mq = S.tz = S.sheet = null; S.hnSet = false; (sh.back ? up : nav)(sh.to); };

ENTER.group = function (id) {
  S.dr = null;
  S.miss = false;
  Promise.all([loadDevices(), loadRules(), loadGroups()]).then(function (r) {
    if (left('group', id) || S.dr || !r[2].ok) return;
    var g = groupBy(id);
    if (id === 'new') {
      for (var i = 100; groupBy(i);) i++;
      S.v['gr-id'] = String(i);
      draft('group', id, {name: '', members: []});
    } else if (g) draft('group', id, {id: g.id, name: g.name || '', members: membersOf(g)});
    else S.miss = true;
    R();
  });
};
POLL.group = [whileListening, loadDevices];
// The number can be chosen once, for a remote or another system that has its
// own; what is wrong with it, or null.
function grIdBad() {
  var n = +S.v['gr-id'], g = groupBy(n);
  return !(n >= 1 && n <= 65527) ? t('grIdBad') : g && (G.doc.groups || []).some(function (x) { return x.id === n; }) ? t('grIdUsed', {name: groupName(n)}) : null;
}
V.group = function () {
  var dr = S.dr, fresh = S.arg === 'new', off = zbOff();
  if (S.miss) return goneV('groups');
  var h = head(fresh ? t('grNew') : dr ? groupName(S.arg) : t('grTitle'), t('grLead'));
  if (!dr) return h + card(skel(t('loading'), 2), 'm16');
  var ms = dr.o.members, was = JSON.parse(dr.was).members, bad = fresh && grIdBad();
  h += nameField(t('nameLabel'), t('grPh')) + hd(t('grMem'));
  // Nobody can be told while Zigbee rests: a new group gets its name now and
  // its members later, and of an old one the name is all there is to change.
  if (off && fresh) h += card('<button type="button" class="r lnk" disabled>' + ic('plus', 20) + '<span class="tx">' + T('mbAdd') + '</span></button>', 't0') + '<p class="note">' + T('grOffNew') + '</p>';
  else if (off) h += card(ms.length ? memberRows(ms, true) : row(t(can('groups_found') ? 'grAsk' : 'grEmpty'), ' '), 't0') + '<p class="note">' + T(can('groups_found') ? 'grOffAsk' : 'grOff') + '</p>';
  else h += card(memberRows(ms) + link(t('mbAdd'), 'mbAdd', null, '', ic('plus', 20)), 't0') + (ms.length || fresh ? '' : '<p class="note">' + T('grEmpty') + '</p>');
  if (fresh) h += '<div class="card m16">' + mqField('gr-id', t('grId'), {mode: 'numeric', flt: 'd5', bad: !!bad, desc: 'gr-n'}) + '</div><p class="note" id="gr-n">' + T('grIdNote') + '</p>' + errLine(bad);
  h += errLine(dr.err) + btn(t(S.busy.dr ? 'saving' : 'save'), 'grSave', {cls: 'mt', off: S.busy.dr || !drDirty() || !dr.o.name || bad || !ms.length && (fresh && !off || was.length)});
  if (fresh) return h;
  var uses = groupUses(S.arg), kept = (G.doc.groups || []).some(function (g) { return g.id === +S.arg; });
  if (uses.length) h += hd(t('grIn')) + card(uses.map(function (r) {
    return '<button type="button" class="r" data-a="nav" data-v="#trigger/' + r.id + '"><span class="tx"><span class="t1">' + esc(r.name || t('trOne')) + '</span><span class="t2">' + esc(sentence(r)) + '</span></span>' + CHEV + '</button>';
  }).join(''), 't0');
  h += card(row(t('grId'), S.arg) + (kept && !(off && was.length) ? link(t('grRm'), 'grRm', null, 'bd') : ''), 'm24');
  return h;
};
// Always over the newest list: the bridge may have found members meanwhile,
// and what isn't in the list it is sent leaves the group.
function putGroups(change, done) {
  var dr = S.dr, id = S.arg;
  S.busy.dr = true;
  var go = function (last) {
    return loadGroups().then(function (r) {
      if (!r.ok) return r;
      var doc = JSON.parse(JSON.stringify(G.doc));
      doc.groups = change(doc.groups || []);
      return api('PUT', '/api/groups', doc).then(function (r) { return !r.ok && r.error === 'changed' && !last ? go(true) : r; });
    });
  };
  go().then(function (r) {
    S.busy.dr = false;
    if (r.ok) { toast(t(done)); if (!left('group', id)) { S.dr = null; up(backOf('group')); } } else if (dr && S.dr === dr) dr.err = errText(r); else fail(r);
    R();
  });
}
A.grSave = function () {
  drDirty();
  var o = S.dr.o, id = S.arg === 'new' ? +S.v['gr-id'] : +S.arg, was = JSON.parse(S.dr.was).members;
  var not = function (l) { return function (m) { return !l.some(function (x) { return x.dev === m.dev && x.ep === m.ep; }); }; };
  putGroups(function (list) {
    var g = list.filter(function (x) { return x.id === id; })[0];
    if (!g) list.push(g = {id: id});
    g.name = o.name;
    g.members = membersOf(g).filter(not(was.filter(not(o.members))));
    g.members = g.members.concat(o.members.filter(not(was)).filter(not(g.members)));
    return list;
  }, 'saved');
};
A.grRm = function () { var n = groupUses(S.arg).length; ask(t('grRmTitle', {name: groupName(S.arg)}), t('grRmLead') + (n ? tn('grRmUse', n) : ''), t('remove'), 'grRmGo', true); };
A.grRmGo = function () { var id = +S.arg; S.sheet = null; putGroups(function (l) { return l.filter(function (g) { return g.id !== id; }); }, 'removed'); };
