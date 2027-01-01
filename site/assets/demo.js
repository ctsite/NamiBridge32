// SPDX-License-Identifier: GPL-3.0-or-later
//
// The demo's bridge. The page beside it is the one a bridge serves; here its
// requests are answered in the browser, by a made-up home that lasts until the
// page is loaded again. Nothing is sent anywhere. What it begins with comes
// from tools/build_demo.py, and what it answers is docs/http-api.md.
(() => {
  const D = window.NB_DEMO, asked = new URLSearchParams(location.search).get('l');
  const lang = D.homes[asked] ? asked : navigator.languages.map(l => l.toLowerCase().startsWith('en') ? 'en' : (D.match.find(m => l.toLowerCase().startsWith(m[0])) || [])[1]).find(l => D.homes[l]) || D.fallback;
  const G = D.homes[lang], W = D.words[lang], old = Date.now() / 1000 - D.at;
  const sec = () => Math.floor(Date.now() / 1000), clock = () => new Date().toTimeString().slice(0, 8), later = (s, f) => setTimeout(f, s * 1000);
  const OK = {}, copy = x => JSON.parse(JSON.stringify(x));
  const info = G.info, net = G.bridge.network;
  info.lang = lang;

  // ---- the log, and the messages of MQTT ----

  let started = Date.now(), away = 0, reason = 'power_on';
  const logs = {sys: [], mqtt: []}, no = {sys: 0, mqtt: 0};
  const line = (k, x, most) => { logs[k].push({seq: ++no[k], t: clock(), ...x}); logs[k].splice(0, logs[k].length - most); };
  const log = (lv, tag, msg) => line('sys', {lv, tag, msg}, 400);
  const mqtt = G.mqtt, up = () => mqtt.enabled && mqtt.state === 'connected';
  const message = (topic, msg, retained = false, came = false) => { if (up()) line('mqtt', {in: came, retained, topic, msg}, 250); };
  function hello() {
    log('I', 'mqtt', `connected to ${mqtt.host}:${mqtt.port}`);
    message(`tele/${mqtt.topic}/LWT`, 'Online', true);
    message(`tele/${mqtt.topic}/INFO1`, JSON.stringify({Info1: {Module: 'NamiBridge32', Version: info.version}}));
  }
  function boot() {
    for (const k in logs) { logs[k] = []; no[k] = 0; }
    log('I', 'boot', `NamiBridge32 ${info.version}, ESP32, restart reason: ${reason}`);
    log('I', 'wifi', `got IP ${net.ip}, RSSI -58 dBm`);
    if (up()) hello();
    log('I', 'zigbee', zb.on ? `network up, channel ${G.zigbee.channel}, ${G.zigbee.devices} devices` : 'switched off');
  }
  function restart(then) {
    later(.4, () => { away = Date.now() + 3500; later(3.5, () => { started = Date.now(); reason = 'restart'; if (then) then(); boot(); }); });
  }

  // ---- the home ----

  const dev = new Map(), changed = {}, zb = {on: true}, bt = G.bluetooth, fails = why => ({error: why});
  let rev = 1000, full = 1000, presses = [], permit = 0, joined = false;
  const touch = x => { changed[x.ieee] = ++rev; };
  const add = x => { dev.set(x.ieee, x); touch(x); };
  const end = (x, id) => x && x.eps.find(e => e.id === (id || 1)), own = x => !x.ble && !x.lan;
  G.devices.devices.forEach(x => { for (const k of ['seen', 'battery_at']) if (x[k]) x[k] = Math.floor(x[k] + old); add(x); });
  for (const x of G.restarts) if (x.at) x.at = Math.floor(x.at + old);
  G.map.at = Math.floor(G.map.at + old);
  const status = G['rules/status'], rules = G.rules, groups = G.groups;
  for (const x of Object.values(status)) x.last = Math.floor(x.last + old);
  let rulesRev = rules.rev; delete rules.rev;
  let groupsRev = groups.rev; delete groups.rev;

  // A device says how it is: to MQTT, to the links and to the triggers.
  function says(x, e, now, hops = 0) {
    const was = {...e.values}, name = e.name || x.name;
    Object.assign(e.values, now);
    if (!x.ble && !x.lan) x.seen = sec();
    touch(x);
    message(`tele/${mqtt.topic}/${name.replace(/ /g, '_')}/SENSOR`, JSON.stringify({[x.ble ? 'BLEReceived' : 'ZbReceived']: {[name]: {
      Device: x.node ? '0x' + x.node.toString(16).toUpperCase() : x.ieee, Name: name, ...now, Endpoint: e.id, ...(x.lqi ? {LinkQuality: x.lqi} : {})}}}));
    if ('Power' in now && now.Power !== was.Power) {
      feed(x, e, now.Power);
      for (const l of rules.links) {
        if (!l.on || !l.members.some(m => m.dev === x.ieee && m.ep === e.id)) continue;
        for (const m of l.members) {
          const o = dev.get(m.dev), k = end(o, m.ep);
          if (k && (o !== x || k !== e) && k.values.Power !== now.Power) command(o, {ep: m.ep, cmd: 'Power', v: [now.Power]}, hops + 1);
        }
      }
    }
    for (const r of rules.rules) {
      if (r.on && (r.when || []).some(w => w.t === 'value' && w.dev === x.ieee && (!w.ep || w.ep === e.id) && w.attr in now && is(w, now[w.attr], was[w.attr]) && (w.each || !is(w, was[w.attr])))) run(r, {value: now[r.when[0].attr], name}, hops);
    }
  }
  const is = (w, v, was) => v != null && (w.op === '=' ? v === w.v : w.op === '!=' ? v !== w.v : w.op === '<' ? v < w.v : w.op === '>' ? v > w.v : w.op === 'changes' && was !== undefined && v !== was);
  function press(x, ep, what) {
    presses = [...presses.slice(-7), {rev: ++rev, dev: x.ieee, ep, press: what}];
    x.seen = sec();
    for (const r of rules.rules) if (r.on && (r.when || []).some(w => w.t === 'press' && w.dev === x.ieee && (!w.ep || w.ep === ep) && (w.press === what || w.press === 'any'))) run(r, {value: 1, name: x.name});
  }

  // ---- triggers ----

  const minutes = s => s.slice(0, 2) * 60 + +s.slice(3);
  function holds(c) {
    if (c.c === 'value') { const e = end(dev.get(c.dev), c.ep); return !!e && is(c, e.values[c.attr]); }
    const z = zone(), now = ((sec() + z.offset_min * 60) % 86400) / 60, over = (a, b) => a <= b ? now >= a && now < b : now >= a || now < b;
    if (c.c === 'time') return over(minutes(c.from), minutes(c.to)) && (!c.days || c.days.includes(new Date((sec() + z.offset_min * 60) * 1000).getUTCDay() || 7));
    return z.sunrise != null && over(z.sunrise, z.sunset) === (c.c === 'day');
  }
  const waits = {}, alt = {};
  function run(r, by, hops = 0) {
    if (hops > 12 || !(r.if || []).every(holds)) return false;
    const s = status[r.id] = status[r.id] || {count: 0};
    s.count++; s.last = sec();
    log('I', 'rules', r.name || r.id);
    clearTimeout(waits[r.id]);
    const turn = () => (alt[r.id] = 1 - (alt[r.id] || 0)), v = x => x === '$' ? +by.value || 0 : x === 'alt' ? turn() : x;
    const text = x => String(x || '').replace(/\{(\w+)\}/g, (m, k) => k === 'alt' ? turn() : by[k] ?? m);
    const step = i => {
      const a = (r.do || [])[i];
      if (!a) return;
      if (a.a === 'wait') { waits[r.id] = later(a.s, () => step(i + 1)); return; }
      if (a.a === 'set' && dev.get(a.dev)) command(dev.get(a.dev), {ep: a.ep, cmd: a.cmd, v: (a.v || []).map(v)}, hops + 1);
      else if (a.a === 'group') groupDo(a.group, a.cmd, (a.v || []).map(v), hops + 1);
      else if (a.a === 'mqtt') message(text(a.topic), text(a.payload), !!a.retain);
      else if (a.a === 'web') log('I', 'rules', 'no address is called from the demo');
      else if (a.a === 'event') for (const o of rules.rules) if (o.on && (o.when || []).some(w => w.t === 'event' && w.name === a.name)) run(o, {value: v(a.v), name: a.name}, hops + 1);
      step(i + 1);
    };
    step(0);
    return true;
  }
  function groupDo(id, cmd, v, hops) {
    const g = groups.groups.find(g => g.id === id);
    if (g) for (const m of g.members) if (dev.get(m.dev)) command(dev.get(m.dev), {ep: m.ep, cmd, v}, hops);
  }

  // ---- commands, and lamps on a key of the wall ----

  const fedBy = (x, e) => [...dev.values()].filter(l => l.fed && l.fed.dev === x.ieee && l.fed.ep === e.id);
  const keyOn = f => { const e = end(dev.get(f.dev), f.ep); return !!e && e.values.Power === 1; };
  function feed(x, e, on) {
    for (const l of fedBy(x, e)) {
      l.power = on ? 'waking' : 'off';
      l.failed = false;
      if (!on) l.eps[0].values.Power = 0;
      else later(1.5, () => {
        if (l.power !== 'waking') return;
        const held = l.held || {};
        delete l.power; delete l.held;
        says(l, l.eps[0], {Power: 1, ...held});
      });
      touch(l);
    }
  }
  function command(x, d, hops = 0) {
    const e = end(x, d.ep), v = d.v || [], n = v[0], cmd = d.cmd;
    if (!e) return fails('no_endpoint');
    if (x.power) {
      if (cmd === 'Power' && n && x.power === 'off') return command(dev.get(x.fed.dev), {ep: x.fed.ep, cmd: 'Power', v: [1]}, hops);
      if (cmd === 'Dimmer' || cmd === 'CT') { x.held = {...x.held, [cmd]: n}; touch(x); }
      return OK;
    }
    const lamps = cmd === 'Dimmer' || cmd === 'CT' ? fedBy(x, e) : [];
    if (lamps.length) { lamps.forEach(l => command(l, {ep: 1, cmd, v}, hops)); return OK; }
    const to = {Power: () => ({Power: n === 2 ? 1 - (e.values.Power || 0) : n}), Dimmer: () => ({Dimmer: n, Power: 1}), CT: () => ({CT: n}), HueSat: () => ({Hue: n, Sat: v[1]}), PowerOnTimer: () => ({Power: 1}),
      ShutterOpen: () => ({CurrentPositionLiftPercentage: 0}), ShutterClose: () => ({CurrentPositionLiftPercentage: 100}), ShutterLift: () => ({CurrentPositionLiftPercentage: n}), ShutterStop: () => ({})}[cmd];
    if (!to) return fails('unknown_command');
    if (x.failed) return OK;    // taken, and never confirmed
    later(.15, () => {
      if (!dev.has(x.ieee) || x.power) return;
      says(x, e, to(), hops);
      clearTimeout(e.off);
      if (cmd === 'PowerOnTimer') Object.defineProperty(e, 'off', {configurable: true, writable: true, value: later(v[1] / 10, () => command(x, {ep: d.ep, cmd: 'Power', v: [0]}))});
    });
    return OK;
  }

  // ---- what happens by itself ----

  const first = model => [...dev.values()].find(x => x.model === model);
  const made = (n, model, eps, more) => ({ieee: 'FADEC000A55A' + n.toString(16).toUpperCase(), node: n, name: null, model, manuf: 'Made up', type: more ? 'end' : 'router', sleepy: !!more, ready: true, seen: sec(), lqi: 150, failed: false, eps, ...more});
  async function join() {
    const wait = s => new Promise(r => later(s, r)), n = 0x3C00 + dev.size, power = id => ({id, profile: 260, device: 256, in: [0, 4, 5, 6], out: [], values: {Power: 0}});
    for (const x of [made(n, 'TS0003', [1, 2, 3].map(power), 0), made(n + 1, 'SNZB-02D', [{id: 1, profile: 260, device: 256, in: [0, 1, 1026, 1029], out: [], values: {Temperature: 21, Humidity: 50}}], {battery: 90})]) {
      await wait(3);
      const eps = x.eps;
      Object.assign(x, {ready: false, eps: [], step: 2, asleep: false}); add(x);
      log('I', 'zigbee', `0x${x.node.toString(16).toUpperCase()} joined`);
      await wait(3);
      if (x.sleepy) { x.asleep = true; touch(x); await wait(4); }
      Object.assign(x, {ready: true, eps}); delete x.step; delete x.asleep;
      if (!x.sleepy) { x.settings = true; G.settings[x.ieee] = [{key: 'backlight', value: 1}, {key: 'led', value: 1}, ...[1, 2, 3].map(ep => ({key: 'start', ep, value: 0}))]; }
      G.map.links.push([0x1A01, x.node, 150, x.sleepy ? 1 : 2]);
      touch(x);
    }
  }
  let n = 0;
  setInterval(() => {
    if (Date.now() < away || !zb.on) return;
    n++;
    const air = first('SNZB-02D'), door = first('SNZB-04'), remote = first('TS0044');
    if (n % 9 === 0 && air) says(air, air.eps[0], {Temperature: +(23 + (n % 21) / 10).toFixed(1)});
    if (n % 23 === 0 && door) says(door, door.eps[0], {Contact: 1 - door.eps[0].values.Contact});
    if (n % 31 === 0 && remote) press(remote, 1 + n % 4, 'single');
    if (permit <= sec()) joined = false; else if (!joined) { joined = true; join(); }     // two each time it is opened
    if (G.map.running && ++G.map.asked >= G.map.total) { G.map.running = false; G.map.at = sec(); }
    if (n % 60 === 0) message(`tele/${mqtt.topic}/STATE`, JSON.stringify({Uptime: Math.floor((Date.now() - started) / 1000)}));
  }, 1000);

  // ---- time and place ----

  const tz = {auto: true, name: '', rule: '', offset_min: -new Date().getTimezoneOffset()};
  // Minutes east of UTC in a zone, at a time in seconds.
  function offset(at) {
    try {
      const p = {};
      new Intl.DateTimeFormat('en', {timeZone: tz.name || undefined, hourCycle: 'h23', year: 'numeric', month: 'numeric', day: 'numeric', hour: 'numeric', minute: 'numeric'}).formatToParts(at * 1000).forEach(x => { p[x.type] = +x.value; });
      return Math.round(Date.UTC(p.year, p.month - 1, p.day, p.hour, p.minute) / 60000 - Math.floor(at / 60));
    } catch { return tz.offset_min; }
  }
  function sun(lat, lon, at, off) {   // components/nb_bridge: minutes after midnight, or nothing at the poles
    const r = Math.PI / 180, day = Math.floor((at + off * 60) / 86400) - 10957, noon = day - lon / 360, m = (357.5291 + .98560028 * noon) % 360;
    const c = 1.9148 * Math.sin(m * r) + .02 * Math.sin(2 * m * r), l = (m + c + 180 + 102.9372) % 360, transit = noon + .0053 * Math.sin(m * r) - .0069 * Math.sin(2 * l * r);
    const d = Math.sin(l * r) * Math.sin(23.4397 * r), w = (Math.sin(-.833 * r) - Math.sin(lat * r) * d) / (Math.cos(lat * r) * Math.sqrt(1 - d * d));
    if (!(Math.abs(w) < 1)) return {};
    const mid = (transit - day) * 1440 + 720 + off, h = Math.acos(w) / r * 4, on = x => (Math.round(x) % 1440 + 1440) % 1440;
    return {sunrise: on(mid - h), sunset: on(mid + h)};
  }
  function zone() {
    const now = sec(), off = offset(now), p = rules.place;
    return {...tz, offset_min: off, now, ...(p ? {place: p, ...sun(p.lat, p.lon, now, off)} : {})};
  }
  function change() {   // the next change of the clock
    const now = sec(), off = offset(now);
    for (let lo = now, hi; lo < now + 366 * 86400; lo = hi) {
      hi = lo + 7 * 86400;
      if (offset(hi) === off) continue;
      while (hi - lo > 1) { const mid = Math.floor((lo + hi) / 2); if (offset(mid) === off) lo = mid; else hi = mid; }
      return {change: {at: hi, offset_min: offset(hi)}};
    }
    return {};
  }

  // ---- requests ----

  const wifi = {phase: 'joined', error: null, ssid: net.ssid, ip: net.ip, hostname: info.hostname}, scan = {scanning: false, networks: []};
  const near = [[net.ssid, -48, 3, true, 6], [net.ssid + ' 2.4G', -55, 3, true, 1], ['Guest', -71, 2, false, 11]].map(([ssid, rssi, level, secure, channel]) => ({ssid, rssi, level, secure, channel}));
  const lamp = {}, yeelight = {at: 0, host: ''}, asks = {}, reads = {};
  const lamps = [{id: '00021A2B3C4D5E6F', model: 'desklamp', host: '192.0.2.31'}, {id: '000200000A0B0C0D', model: 'ceiling10', host: '192.0.2.44'}];
  const found = () => lamps.filter((l, i) => (!yeelight.host || l.host === yeelight.host) && Date.now() - yeelight.at > 600 + 900 * i);
  const bulb = (ieee, name, model, more) => ({ieee, name, model, type: 'end', sleepy: false, ready: true, seen: sec(), failed: false, eps: [{id: 1, profile: 260, device: 268, in: [6, 8, 768], out: [], values: {Power: 1, Dimmer: 153, CT: 250}}], ...more});
  const view = x => { const o = copy(x); return o; };
  const LEFT_OUT = () => fails('demo');
  const long = s => new TextEncoder().encode(s || '').length > 32;

  // By method and path, tried in this order. An answer is what is sent, or {error}.
  const ROUTES = [
    ['GET', 'info', () => ({...info, hostname: net.hostname, demo: true})],
    ['GET', 'reach', () => ({via: 'home', product: 'NamiBridge32', name: net.hostname, version: info.version})],
    ['GET', 'lang', () => ({lang: info.lang})],
    ['PUT', 'lang', d => { info.lang = d.lang; }],
    ['PUT', 'time', d => { if (tz.auto) Object.assign(tz, {name: d.tz_name || '', rule: d.tz_rule || '', offset_min: d.tz_offset_min}); }],
    ['GET', 'timezone', () => ({...zone(), ...change()})],
    ['PUT', 'timezone', d => {
      if (d.auto === false) Object.assign(tz, {name: d.name || '', rule: d.rule});
      if (d.auto != null) tz.auto = d.auto;
      if (d.place) rules.place = d.place;
      return {...zone(), ...change()};
    }],
    ['GET', 'bridge', () => ({...G.bridge, uptime_s: Math.floor((Date.now() - started) / 1000), heap_free: 66000 + Math.floor(Math.random() * 4000), heap_min: 51000, reset_reason: reason,
      mqtt: {state: mqtt.enabled ? mqtt.state : 'off', error: mqtt.error, client_id: mqtt.enabled ? mqtt.topic : null}})],
    ['GET', 'network', () => G.network],
    ['PUT', 'network', d => {
      if ('hostname' in d) {
        if (d.hostname != null && !/^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$/i.test(d.hostname)) return fails('bad_hostname');
        G.network.hostname = net.hostname = info.hostname = d.hostname || G.network.default_hostname;
        log('I', 'wifi', `Host name ${net.hostname}.local`);
      }
      return G.network;
    }],
    ['POST', 'wifi/scan', () => { scan.scanning = true; later(1.6, () => { scan.scanning = false; scan.networks = near; }); }],
    ['GET', 'wifi/scan', () => scan],
    ['GET', 'wifi/status', () => wifi],
    ['POST', 'wifi/connect', d => { Object.assign(wifi, {phase: 'joining', ssid: d.ssid, ip: null}); later(2.5, () => { net.ssid = d.ssid; Object.assign(wifi, {phase: 'joined', ip: net.ip}); log('I', 'wifi', `got IP ${net.ip}, RSSI -58 dBm`); }); }],
    ['POST', 'admin/password', () => { info.admin = 'set'; info.session = true; }],
    ['DELETE', 'admin/password', () => { info.admin = 'declined'; info.session = true; }],
    ['POST', 'admin/decline', () => { info.admin = 'declined'; }],
    ['POST', 'login', () => { info.session = true; }],
    ['POST', 'logout', () => { info.session = false; }],
    ['POST', 'setup/finish', () => OK],
    ['GET', 'logs', (d, q) => {
      const l = logs[q.get('of') === 'mqtt' ? 'mqtt' : 'sys'], since = +q.get('since') || 0, from = l.length && since <= l[l.length - 1].seq ? since : 0;
      return {...(mqtt.enabled ? {mqtt: mqtt.state} : {}), lines: l.filter(x => x.seq > from)};
    }],
    ['POST', 'restart', () => restart()],
    ['POST', 'factory-reset', d => String(d.bridge_id || '').toUpperCase() === info.bridge_id ? OK : fails('bad_confirm')],
    ['GET', 'mqtt', () => ({...mqtt, state: mqtt.enabled ? mqtt.state : 'off'})],
    ['PUT', 'mqtt', d => {
      if ((d.enabled ?? mqtt.enabled) && !(d.host ?? mqtt.host)) return fails('bad_host');
      const {password, ...rest} = d;
      Object.assign(mqtt, rest, {topic: d.topic || (('topic' in d) ? mqtt.topic_default : mqtt.topic), error: null, state: 'connecting'});
      if (password !== undefined) mqtt.password = {set: password !== null};
      logs.mqtt = []; no.mqtt = 0;
      if (mqtt.enabled) later(1.5, () => { mqtt.state = 'connected'; hello(); }); else { mqtt.state = 'off'; log('I', 'mqtt', 'off'); }
    }],

    ['GET', 'firmware', () => G.firmware],
    ['PUT', 'firmware/channel', d => { G.firmware.channel = d.channel; return G.firmware; }],
    ['PUT', 'firmware/source', d => {
      if ('signed_only' in d) G.firmware.signed_only = d.signed_only;
      else if (d.url && !/^https?:\/\/[^/ ]+/.test(d.url)) return fails('url');
      else G.firmware.source_url = d.url || G.firmware.source_default;
    }],
    ['POST', 'firmware/check', () => ({latest: info.version, available: false, notes: []})],
    ['POST', 'firmware/(install|upload|rescue|split)', LEFT_OUT],

    ['GET', 'zigbee', () => { const all = [...dev.values()].filter(own).length; return zb.on ? {...G.zigbee, devices: all, permit: Math.max(0, permit - sec())} : {on: false, state: 'disabled', firmware: '', firmware_file: 'hex', devices: all, permit: 0}; }],
    ['PUT', 'zigbee', d => {
      const other = d.on != null && d.on !== zb.on;
      if (other) restart(() => { zb.on = d.on; full = ++rev; });
      return {restart: other};
    }],
    ['POST', 'zigbee/permit', d => { if (!zb.on) return fails('zigbee_off'); permit = sec() + (d.seconds || 0); if (!d.seconds) permit = 0; }],
    ['GET', 'zigbee/network', () => ({type: 'namibridge32-zigbee', note: 'a made-up network, from the demo'})],
    ['(PUT|POST)', 'zigbee/(network|new-network|firmware)', LEFT_OUT],
    ['GET', 'zigbee/names', () => ({running: false, done: 0, total: 0, waiting: 0, error: asks.names && Date.now() > asks.names ? 'no_answer' : null, names: []})],
    ['POST', 'zigbee/names', () => { asks.names = Date.now() + 1500; return {running: true, done: 0, total: 0, waiting: 0, error: null, names: []}; }],
    ['DELETE', 'zigbee/names', () => { asks.names = 0; }],
    ['GET', 'zigbee/move', () => ({state: asks.move && Date.now() < asks.move ? 'reading' : 'none', step: 'network', done: 0, total: 0, devices: 0, error: asks.move && Date.now() > asks.move ? 'no_answer' : null, own: [...dev.values()].filter(own).length})],
    ['POST', 'zigbee/move', d => { if (!d.host) return fails('host'); asks.move = Date.now() + 2500; }],
    ['DELETE', 'zigbee/move', () => { asks.move = 0; }],
    ['(PUT|POST)', 'zigbee/move(/file)?', LEFT_OUT],

    ['GET', 'bluetooth', () => ({...bt, state: bt.wait ? 'restart' : bt.on ? 'on' : 'off', heard: bt.on && !bt.wait ? bt.heard : [], lamp_left: Math.max(0, Math.floor(((lamp.until || 0) - Date.now()) / 1000))})],
    ['PUT', 'bluetooth', d => { bt.on = d.on; bt.wait = true; restart(() => { bt.wait = false; }); }],
    ['GET', 'bluetooth/around', () => bt.on ? G['bluetooth/around'] : {devices: []}],
    ['POST', 'bluetooth/keep', d => {
      const x = bt.heard.find(x => x.id === d.id);
      if (!x || x.encrypted) return fails(x ? 'encrypted' : 'no_device');
      bt.heard = bt.heard.filter(o => o !== x);
      const v = x.values, zoned = 'LockState' in v ? 32769 : 'Brushing' in v ? 32770 : 0;
      const ins = [['Temperature', 1026], ['Humidity', 1029], ['SoilMoisture', 1032]].filter(([k]) => k in v).map(k => k[1]).concat(zoned ? 1280 : []);
      add({ieee: x.id, name: `${x.model} ${x.id.slice(-4)}`, model: x.model, type: 'end', ble: true, sleepy: true, ready: true, seen: sec(), failed: false, rssi: x.rssi, battery: v.BatteryPercentage ?? 100,
        lqi: Math.max(0, Math.min(255, Math.floor((x.rssi + 100) * 11 / 3))), ...(zoned ? {zone: zoned} : {}), eps: Array.from({length: x.buttons || 1}, (_, i) => ({id: i + 1, profile: 260, device: 256, in: ins, out: x.buttons ? [6] : [], values: {...v}}))});
    }],
    ['POST', 'bluetooth/lamp', d => {
      if (!bt.on) return fails('bluetooth_off');
      if (d.do === 'pair') lamp.until = Date.now() + 40000;
      else if (d.do === 'stop') lamp.until = 0;
      else if (d.do === 'follow') later(1.5, () => { const x = dev.get(d.id); if (x) { x.lamp = (x.lamp || 0) + 1; touch(x); } });
      else if (d.do === 'unfollow') { const x = dev.get(d.id); if (x) { x.lamp = 0; touch(x); } }
      else if (d.do === 'keep') { lamp.until = 0; const x = bulb('0001C0FFEE005A1E', 'LampSmart Pro 5A1E', 'LampSmart Pro', {ble: true, lamp: 0}); delete x.seen; add(x); return {id: x.ieee}; }
    }],
    ['GET', 'yeelight', () => ({searching: Date.now() - yeelight.at < 4000, found: found().map(l => ({...l, known: dev.has(l.id)}))})],
    ['POST', 'yeelight', d => { if (d.host && !/^\d+(\.\d+){3}$/.test(d.host)) return fails('bad_address'); Object.assign(yeelight, {at: Date.now(), host: d.host || ''}); }],
    ['PUT', 'yeelight', d => { const l = found().find(l => l.id === d.id); if (!l) return fails('no_device'); if (!dev.has(l.id)) add(bulb(l.id, `Yeelight ${l.model} ${l.id.slice(-4)}`, 'Yeelight ' + l.model, {lan: l.host})); }],

    ['GET', 'devices', (d, q) => {
      const since = +q.get('since') || 0, all = since < full || since > rev;
      return {rev, all, state: zb.on ? 'online' : 'disabled', permit: Math.max(0, permit - sec()), presses: since ? presses.filter(p => p.rev > since).map(({dev, ep, press}) => ({dev, ep, press})) : [],
        devices: [...dev.values()].filter(x => all || changed[x.ieee] > since)};
    }],
    ['GET', 'map', (d, q) => {
      const m = G.map, there = new Set([0, ...[...dev.values()].map(x => x.node)]), links = m.links.filter(l => there.has(l[0]) && there.has(l[1])), routes = m.routes.filter(r => there.has(r[0]) && there.has(r[2]));
      if (!m.running || !q.get('live')) return {...m, live: false, links, routes};
      const by = Object.fromEntries(routes.map(r => [r[0], r[2]])), hops = (n, i = 0) => n === 0 || i > 20 ? i : hops(by[n] ?? 0, i + 1);
      const told = new Set([0, ...routes.map(r => r[0]).sort((a, b) => hops(a) - hops(b) || a - b).slice(0, m.asked)]);
      return {...m, live: true, silent: [], links: links.filter(l => told.has(l[0])), routes: routes.filter(r => told.has(r[0]))};
    }],
    ['POST', 'map/scan', () => { if (!zb.on) return fails('zigbee_off'); Object.assign(G.map, {running: true, asked: 0}); }],
    ['GET', 'rules', () => ({rev: rulesRev, ...rules})],
    ['PUT', 'rules', d => {
      if ((d.rev ?? rulesRev) !== rulesRev) return fails('changed');
      const used = (d.links || []).flatMap(l => l.members.map(m => m.dev + m.ep));
      if (new Set(used).size !== used.length) return fails('twice');
      delete d.rev; rulesRev++;
      for (const k in rules) delete rules[k];
      Object.assign(rules, {links: [], rules: []}, d);
    }],
    ['GET', 'rules/status', () => status],
    ['POST', 'rules/run', d => {
      const r = rules.rules.find(r => r.id === d.id);
      if (!r) return fails('no_rule');
      run({...r, if: []}, {value: 1, name: r.name});
    }],
    ['GET', 'groups', () => ({...groups, rev: groupsRev})],
    ['PUT', 'groups', d => {
      if ((d.rev ?? groupsRev) !== groupsRev) return fails('changed');
      groupsRev++; groups.groups = d.groups;
    }],
    ['POST', 'groups/command', d => zb.on ? groupDo(d.id, d.cmd, d.v || []) : fails('zigbee_off')],
    ['GET', 'restarts', () => G.restarts],
    ['GET', 'drivers', () => G.drivers],
    ['PUT', 'drivers/(.+)', (d, q, name) => { if (!String(d).startsWith('#Z2Tv1')) return fails('bad_document'); if (!G.drivers.drivers.some(x => x.name === name)) G.drivers.drivers.push({name, rules: 1, devices: 0}); }],
    ['DELETE', 'drivers/(.+)', (d, q, name) => { G.drivers.drivers = G.drivers.drivers.filter(x => x.name !== name); }],
    // One that sleeps: it wakes some ten seconds after it was asked.
    ['GET', 'devices/(\\w+)/reads', (d, q, id) => {
      const o = reads[id], x = dev.get(id), ago = at => Math.floor((Date.now() - at) / 1000);
      if (!x) return fails('no_device');
      if (!o) return {state: 'none'};
      if (o.state === 'waiting' && Date.now() - o.at > 10000) {
        const now = Date.now(), more = {BatteryVoltage: 2.9, BatteryPercentage: x.battery, ModelId: x.model, SWBuildID: '2.0.6'};
        Object.assign(o, {state: 'done', often: 0, asked: 2, got: 1, woke: 1});
        o.log.push([o.at + 7000, 'lost'], [now, 'woke'], [now, 'asked'], [now, 'got']);
        for (const i of o.items) {
          const v = x.eps.map(e => (e.values || {})[i.name]).find(v => v != null) ?? more[i.name];
          Object.assign(i, v == null ? {state: 'none', status: 134} : {state: 'value', value: v});
          o.log.push([now, i.state, i.name]);
        }
        x.reads = 'done'; x.seen = sec(); touch(x);
      }
      return {state: o.state, since: ago(o.at), ...(o.often ? {often: Math.max(0, 300 - ago(o.often))} : {}), asked: o.asked, got: o.got, woke: o.woke, items: o.items,
        log: o.log.map(([at, what, name]) => ({ago: ago(at), what, ...(name ? {name} : {})})).reverse()};
    }],
    ['POST', 'devices/(\\w+)/reads', (d, q, id) => {
      const x = dev.get(id), what = d.read.map(r => r.name ? r : {name: r});
      if (!x) return fails('no_device');
      if (what.some(w => !/^([A-Z][A-Za-z]{3,}|[0-9A-F]{4}\/[0-9A-F]{4})$/i.test(w.name))) return fails('unknown_attribute');
      reads[id] = {state: 'waiting', at: Date.now(), often: 0, asked: 1, got: 0, woke: 0, log: [[Date.now(), 'asked']], items: what.map(w => ({name: w.name, ep: w.ep || 1, state: 'waiting'}))};
      x.reads = 'waiting'; touch(x);
    }],
    ['PATCH', 'devices/(\\w+)/reads', (d, q, id) => { if (reads[id]?.state !== 'waiting') return fails('not_running'); reads[id].often = d.often ? Date.now() : 0; }],
    ['DELETE', 'devices/(\\w+)/reads', (d, q, id) => { delete reads[id]; if (dev.has(id)) { delete dev.get(id).reads; touch(dev.get(id)); } }],
    ['GET', 'devices/(\\w+)/settings', (d, q, id) => {
      const a = asks.dev === id && Date.now() - asks.at;
      return a === false ? {state: 'none', items: []} : a < 1200 ? {state: 'asking', items: []} : {state: 'ready', items: (G.settings[id] || []).map(({until, ...i}) => until > Date.now() ? {...i, busy: true} : i)};
    }],
    ['POST', 'devices/(\\w+)/settings', (d, q, id) => { Object.assign(asks, {dev: id, at: Date.now()}); }],
    ['PUT', 'devices/(\\w+)/settings', (d, q, id) => {
      const i = (G.settings[id] || []).find(i => i.key === d.key && (i.ep || 0) === (d.ep || 0));
      if (!i) return fails('no_setting');
      Object.assign(i, {value: d.value, until: Date.now() + 900});
    }],
    ['POST', 'devices/(\\w+)/interview', (d, q, id) => dev.has(id) ? OK : fails('no_device')],
    ['POST', 'devices/(\\w+)/command', (d, q, id) => dev.has(id) ? command(dev.get(id), d) : fails('no_device')],
    ['DELETE', 'devices/(\\w+)', (d, q, id) => { if (!dev.delete(id)) return fails('no_device'); full = ++rev; }],
    ['PATCH', 'devices/(\\w+)', (d, q, id) => {
      const x = dev.get(id);
      if (!x) return fails('no_device');
      if (long(d.name) || Object.values(d.eps || {}).some(long)) return fails('name');
      const other = d.name && [...dev.values()].find(o => o !== x && o.name === d.name);
      if (other) return {error: 'name_taken', names: [{ep: 0, dev: other.ieee, at: 0}]};
      if (d.fed) {
        const k = dev.get(d.fed.dev);
        if (!d.fed.plain && (!k || k === x || k.fed || !end(k, d.fed.ep))) return fails('fed');
      }
      if ('fed' in d) {
        delete x.power; delete x.fed;
        if (d.fed) x.fed = d.fed;
        if (d.fed && d.fed.dev && !keyOn(d.fed)) { x.power = 'off'; x.eps[0].values.Power = 0; }
      }
      if ('others' in d) x.others = d.others;
      if ('mqtt' in d) { if (d.mqtt && (d.mqtt.retain || Object.keys(d.mqtt.alone || {}).length)) x.mqtt = d.mqtt; else delete x.mqtt; }
      if ('name' in d) x.name = d.name;
      for (const e of x.eps) if (d.eps && e.id in d.eps) e.name = d.eps[e.id];
      touch(x);
    }]
  ].map(([m, p, f]) => [new RegExp('^' + m + '$'), new RegExp('^/api/' + p + '$'), f]);
  const OPEN = /^\/api\/(info|reach|lang|login)$/;

  function answer(method, url, body) {
    const path = decodeURIComponent(url.pathname);
    if (!info.session && info.admin === 'set' && !OPEN.test(path)) return [401, fails('login_required')];
    for (const [m, p, f] of ROUTES) {
      const at = m.test(method) && p.exec(path);
      if (!at) continue;
      let d = body;
      try { d = JSON.parse(body); } catch { /* a file */ }
      const out = f(d || {}, url.searchParams, at[1]) || OK;
      return [out.error && Object.keys(out).length === 1 ? 400 : 200, out];
    }
    console.error(`demo: nothing answers ${method} ${path}`);
    return [404, fails('not_found')];
  }

  D.knows = (method, path) => ROUTES.some(([m, p]) => m.test(method) && p.test(path));     // for test/web/test_demo.mjs

  // ---- in the place of the network ----

  const real = window.fetch.bind(window);
  window.fetch = async (to, o = {}) => {
    const url = new URL(to, location.href);
    if (!url.pathname.startsWith('/api/')) return real(to, o);
    const body = o.body instanceof Blob ? await o.body.text() : o.body;
    await new Promise(r => setTimeout(r, 30 + Math.random() * 60));
    if (Date.now() < away || url.origin !== location.origin) throw new TypeError('no answer');
    const [status, data] = answer(o.method || 'GET', url, body);
    return new Response(JSON.stringify(data), {status, headers: {'Content-Type': 'application/json', 'X-Nami-Version': info.version, 'X-Nami-Update': ''}});
  };
  // Files go up with this one, and the demo takes none. What isn't for the
  // bridge isn't the demo's either.
  window.XMLHttpRequest = class extends window.XMLHttpRequest {
    open(method, to, ...more) {
      const url = new URL(to, location.href);
      this.asks = url.pathname.startsWith('/api/') && [method, url];
      if (!this.asks) super.open(method, to, ...more);
    }
    setRequestHeader(...a) { if (!this.asks) super.setRequestHeader(...a); }
    abort() { this.gone = true; if (!this.asks) super.abort(); }
    send(body) {
      if (!this.asks) return super.send(body);
      setTimeout(() => {
        if (this.gone) return;
        const [status, data] = answer(...this.asks);
        for (const [k, value] of Object.entries({status, responseText: JSON.stringify(data), readyState: 4})) Object.defineProperty(this, k, {value});
        this.dispatchEvent(new Event('load'));
      }, 500);
    }
  };
  boot();

  // By itself, and not in the website's frame, it says what it is.
  if (window.top === window) {
    document.addEventListener('DOMContentLoaded', () => {
      const bar = document.createElement('div'), a = document.createElement('a'), p = document.createElement('span'), b = document.createElement('button');
      bar.lang = W.html;
      bar.id = 'demo-bar';
      a.href = W.home + '#demo'; a.textContent = W.back;
      p.textContent = W.bar;
      b.type = 'button'; b.textContent = W.reset;
      b.onclick = () => location.replace(location.pathname + location.search);
      bar.append(a, p, b);
      const s = document.createElement('style');
      s.textContent = '#demo-bar{display:flex;flex-wrap:wrap;align-items:center;gap:0 18px;padding:4px max(16px,env(safe-area-inset-left));background:#0B2443;color:#DCE9F5;font-size:15px;line-height:1.5}' +
        '#demo-bar span{flex:1 1 15em;padding:6px 0}#demo-bar a,#demo-bar button{min-height:44px;display:inline-flex;align-items:center;padding:0;border:0;background:none;color:#fff;font:inherit;text-decoration:underline;text-underline-offset:.2em;cursor:pointer}' +
        '#demo-bar :focus-visible{outline:3px solid #fff;outline-offset:2px;border-radius:4px}' +
        '@media(max-width:640px){#demo-bar{padding-bottom:8px}#demo-bar span{order:1;flex-basis:100%;padding:0;font-size:14px}#demo-bar button{margin-left:auto}}';
      document.head.append(s);
      document.body.prepend(bar);
    });
  }
})();
