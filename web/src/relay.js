// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Wi-Fi path (docs/wifi-backup.md): a ZigRouter beside a device, or another
// NamiBridge32 that is a repeater in this network, carries
// what Zigbee doesn't deliver. Chosen and tried on the device's own page, told
// of wherever it says how a device is reached, and an arc on the network map.

var RL = {list: [], at: 0};

function loadRelays() {
  RL.at = Date.now();
  return api('GET', '/api/relays').then(function (r) { if (r.ok) RL.list = r.data; });
}
function rlPoll() { return can('relay') && !zbOff() && Date.now() - RL.at > (S.sheet && S.sheet.listen ? 900 : 5000) ? loadRelays() : 0; }
function rlOf(ieee) { return RL.list.filter(function (r) { return r.ieee === ieee; })[0]; }
function rlName(ieee) { return D.by[ieee] ? devName(D.by[ieee]) : t('wp.gone'); }
// How the path of a device is. The list of ZigRouters may be some seconds old,
// while a device is told at once when something changes.
function rlAt(d) { return {state: d.relay.state, used: rlNow(d) ? 0 : (rlOf(d.relay.by) || {}).used}; }
// Zigbee doesn't reach it at present, and its ZigRouter does.
function rlNow(d) { return can('relay') && !!d.relay && !!d.relay.now; }
// One that sleeps fetches what is for it from its own router only.
function rlCan(d) { return can('relay') && !own(d) && !d.sleepy && d.ready && !rlOf(d.ieee); }
function rlUsed(r) { return r.used != null && r.used < 60; }
// 'used', 'ready' or 'lost' for the arc, or '' where there is no path.
function rlAir(r) { return !r.state || r.state === 'off' ? '' : r.state !== 'ready' ? 'lost' : rlUsed(r) ? 'used' : 'ready'; }
function rlState(r) { return t(r.state === 'ready' && rlUsed(r) ? 'wp.s.used' : 'wp.s.' + r.state); }
// The signal of a ZigRouter's own Wi-Fi, on the scale of the bars. 0: it is on a
// cable, and there is none.
function rlBars(r) { return !r.rssi ? '' : lqiBars(r.rssi >= -60 ? 254 : r.rssi >= -70 ? 160 : r.rssi >= -80 ? 100 : 40); }

// How a path goes, by both its ends: a cable only when both are on one. Null
// where the other end doesn't tell, while the bridge itself is on a cable.
function rlWired() { return !!S.bi && !!S.bi.network && S.bi.network.route === 'ethernet'; }
function rlVia(r) { return !r || r.rssi == null && rlWired() ? null : r.rssi === 0 && rlWired() ? 'cable' : 'wifi'; }
function rlLink(via) { return via === 'cable' ? t('wp.cable') : 'Wi-Fi'; }

// ---- On a device's page ------------------------------------------------------------

function rlBox(d) {
  return rlNow(d) ? '<div class="box why" role="status">' + ic('wifi', 22) + '<span class="tx"><b>' + T('wp.now') + '</b>' + T('wp.nowT', {by: rlName(d.relay.by)}) + '</span></div>' : '';
}
function rlPart(d) {
  if (!can('relay')) return '';
  var mine = D.list.filter(function (x) { return x.relay && x.relay.by === d.ieee; }), r = rlOf(d.ieee), h = '';
  // A ZigRouter: how its path is, and whom it carries for.
  if (r && r.state) h += hd(t('wp.path')) + card('<div class="r"><span class="k">' + T('wp.state') + '</span><span class="v">' + esc(rlState(r)) + '</span></div>' + (r.rssi == null ? '' : r.rssi ? row(t('wp.wifi'), r.rssi + ' dBm') : row(t('wp.link'), t('wp.cable'))) + mine.map(function (x) {
    return '<button type="button" class="r" data-a="nav" data-v="#device/' + x.ieee + '">' + devMark(x) + '<span class="tx"><span class="t1 el2"' + langAttr(devName(x)) + '>' + esc(devName(x)) + '</span><span class="t2">' + T(rlNow(x) ? 'wp.now' : 'wp.idle') + '</span></span>' + CHEV + '</button>';
  }).join(''), 't0');
  if (!rlCan(d) || !d.relay && !RL.list.length) return h;
  var by = d.relay && d.relay.by;
  return h + hd(t('wp.t')) + card('<button type="button" class="r" data-a="rlPick" data-v="' + d.ieee + '"><span class="tx"><span class="t1 el2">' + (by ? esc(rlName(by)) : T('wp.none')) + '</span><span class="t2">' + (by ? esc(rlState(rlAt(d))) : T('wp.noneT')) + '</span></span>' + CHEV + '</button>' +
    (by ? link(t('wp.try'), 'rlTry', d.ieee) : ''), 't0');
}

// ---- Choosing one ------------------------------------------------------------------

// Those that hear the device best come first, by what the last scan of the
// network told; without one nothing is said of it.
function rlHears(d) {
  var q = {};
  ((M.full || M.data || {}).links || []).forEach(function (l) {
    var o = l[0] === d.node ? l[1] : l[1] === d.node ? l[0] : null;
    if (o != null && l[2]) q[o] = Math.max(q[o] || 0, l[2]);
  });
  return function (r) { return D.by[r.ieee] && q[D.by[r.ieee].node] || 0; };
}
A.rlPick = function (id) {
  S.sheet = {k: 'rlPick', dev: id, listen: 1};
  loadRelays().then(R);
  loadMap().then(R);
};
SHEETS.rlPick = function (sh) {
  var d = D.by[sh.dev], by = d && d.relay && d.relay.by;
  if (!d) return '';
  var hears = rlHears(d), one = function (on, v, pic, name, line, end) {
    return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="rlSet" data-v="' + v + '">' + pic + '<span class="tx"><span class="t1 el2">' + esc(name) + '</span>' + (line ? '<span class="t2">' + esc(line) + '</span>' : '') + '</span>' + (end || '') + '<span class="ring"></span></button>';
  };
  // They keep their places while it is open.
  sh.order = sh.order || RL.list.slice().sort(function (a, b) { return hears(b) - hears(a); }).map(function (r) { return r.ieee; });
  RL.list.forEach(function (r) { if (sh.order.indexOf(r.ieee) < 0) sh.order.push(r.ieee); });
  return sheetHead(t('wp.pick', {name: devName(d)}), t('wp.pickL')) + '<div role="radiogroup" aria-labelledby="sh-t">' + card(one(!by, '', '', t('wp.none'), t('wp.noneT')) + sh.order.filter(function (i) { return D.by[i] && i !== d.ieee; }).map(function (i) {
    var r = rlOf(i) || {ieee: i}, q = hears(r);
    return one(by === i, i, devMark(D.by[i]), rlName(i), [q ? t('wp.hears', {q: t('lq.' + lqiOf(q))}) : '', r.state ? rlState(r) : ''].filter(Boolean).join(t('sep')));
  }).join(''), 'm16') + '</div><p class="note">' + T('wp.tied') + '</p><div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};
// Stored at once. A new one gets its key by Zigbee, is looked for over Wi-Fi and
// tried, all in the same sheet.
A.rlSet = function (by) {
  var id = S.sheet.dev, d = D.by[id], was = d.relay;
  if ((was && was.by || '') === by) { S.sheet = null; return; }
  d.relay = by ? {by: by, state: 'unknown', now: false} : undefined;
  S.sheet = by ? {k: 'rlTry', dev: id, listen: 1, from: Date.now()} : null;
  api('PATCH', '/api/devices/' + id, {relay: by ? {by: by} : null}).then(function (r) {
    if (!r.ok) { if (D.by[id]) D.by[id].relay = was; S.sheet = null; fail(r); }
    return Promise.all([loadDevices(), loadRelays()]).then(R);
  });
};

// ---- Trying it: the ZigRouter reads the device, nothing is switched ------------------

var RL_KEY_MS = 30000; // so long a new one may take to get its key
A.rlTry = function (id) { S.sheet = {k: 'rlTry', dev: id, listen: 1, from: Date.now()}; Promise.all([loadDevices(), loadRelays()]).then(rlSync).then(R); };
A.rlAgain = function () { A.rlTry(S.sheet.dev); };
function rlSync() {
  var sh = S.sheet, d = sh && sh.k === 'rlTry' && D.by[sh.dev], url = d && '/api/devices/' + sh.dev + '/relay';
  if (!d || !d.relay || sh.res || sh.wait) return;
  if (!sh.asked && /unknown|no_key/.test(rlAt(d).state) && Date.now() - sh.from < RL_KEY_MS) return;
  sh.wait = true;
  return api(sh.asked ? 'GET' : 'POST', url, sh.asked ? undefined : {}).then(function (r) {
    sh.wait = false;
    if (!r.ok) { if (r.error !== 'busy') sh.res = 'failed'; }
    else if (!sh.asked) sh.asked = true;
    else if (r.data.state === 'done') sh.res = r.data.result;
    else if (r.data.state === 'none') sh.asked = false; // somebody else's came between
    if (S.sheet === sh) R();
  });
}
SHEETS.rlTry = function (sh) {
  var d = D.by[sh.dev], by = d && d.relay && rlName(d.relay.by), ok = sh.res === 'delivered', v = by && {name: devName(d), by: by};
  if (!by) return '';
  var step = function (done, bad, text) { return '<li' + (done ? ' class="ok"' : '') + '>' + (bad ? '<span class="bad">' + ic('bang', 20) + '</span>' : done ? '<span class="ok">' + ic('check', 20) + '</span>' : spin(20)) + '<span>' + esc(text) + '</span></li>'; };
  var link1 = !!sh.asked, h = sheetHead(t(ok ? 'wp.ok' : sh.res ? 'wp.bad' : 'wp.trying'), sh.res ? '' : t('wp.tryL'));
  if (!sh.res) h += '<ol class="wpst" role="status">' + step(link1, false, t('wp.step1', v)) + (link1 ? step(false, false, t('wp.step2', v)) : '') + '</ol>';
  else h += '<div class="box why" role="status"><span class="' + (ok ? 'ok' : 'bad') + '">' + ic(ok ? 'check' : 'bang', 22) + '</span><span class="tx">' + esc(te('wp.r.', sh.res, v)) + '</span></div>';
  return h + '<div class="row2">' + (sh.res && !ok ? btn(t('closeBtn'), 'close', {cls: 'b2'}) + btn(t('wp.again'), 'rlAgain') : btn(t('closeBtn'), 'close', {cls: ok ? '' : 'b2'})) + '</div>';
};

// ---- As a repeater -------------------------------------------------------------------

// Whether this one carries messages for the bridge of the network it strengthens.
// That bridge chooses it, on a device's page.
function rlCarry(c) {
  if (!c) return '';
  var is = !c.on ? 'off' : !c.key ? 'none' : !c.linked ? 'wait' : c.used == null ? 'on' : 'used';
  return hd(t('wp.path')) + card('<div class="r"><label class="tx" for="rl-c"><span class="t1">' + T('wp.c.t') + '</span><span class="t2" role="status">' +
    T('wp.c.' + is, {t: agoOf(c.used || 0)}) + '</span></label>' + sw(c.on, 'rlCarrySw', null, null, 'rl-c', S.busy.rl) + '</div>', 't0') + (is === 'used' ? '' : '<p class="note">' + T('wp.c.note') + '</p>');
}
A.rlCarrySw = function () {
  var c = S.zb.carrier, was = c.on;
  c.on = !was;
  S.busy.rl = true;
  api('POST', '/api/zigbee/repeater', {'do': 'carry', on: c.on}).then(function (r) {
    if (!r.ok) { c.on = was; fail(r); }
    return r.ok && loadZb();
  }).then(function () { S.busy.rl = false; R(); });
};

// ---- On the network map --------------------------------------------------------------

// The paths there are, each from a ZigRouter's node to the bridge. A repeater is at
// the other end of the one it carries messages on.
function rlArcs() {
  var c = rpMode() && S.zb && S.zb.carrier, o = c && M.node[M.data.self], r = c && {state: c.linked ? 'ready' : 'away', used: c.used};
  if (rpMode()) return c && c.on && c.key && o && o.d ? [{r: Object.assign(r, {ieee: o.d.ieee}), air: rlAir(r), o: o}] : [];
  return RL.list.map(function (r) { return {r: r, air: rlAir(r), o: mapNode(r.ieee)}; }).filter(function (a) { return a.air && a.o; });
}
// The bridge's own connection isn't in the list of ZigRouters.
function rlMap() { return RL.list.some(function (r) { return rlAir(r); }) && loadBridge(); }
// What stands at the top of an arc.
function rlSays(a) { var v = rlVia(a.r); return v ? rlLink(v) : rlState(a.r); }
// Both ends of a path tell of it, apart from the links: how each is connected,
// and how the path is. The one that is looked at comes first.
function rlEnds(o) {
  var as = rlArcs().filter(function (a) { return !o.n || a.o === o; }), w = S.bi && S.bi.network || {}, end = function (n, r, more) {
    var nm = mapName(n);
    return '<div><span class="el"' + langAttr(nm) + '>' + esc(nm) + '</span><span class="air">' + rlBars(r) + (r.rssi == null ? '' : '<span>' + esc(rlLink(r.rssi ? '' : 'cable')) + '</span>') + more + '</span></div>';
  };
  if (!as.length) return '';
  // How the coordinator is connected isn't told there.
  if (rpMode()) return '<div class="wpg"><b>' + T('wp.path') + '</b>' + end(as[0].o, {rssi: rlWired() ? 0 : w.rssi}, '<span class="air ' + as[0].air + '">' + esc(rlState(as[0].r)) + '</span>') + '</div>';
  var here = end(M.node[0], {rssi: rlWired() ? 0 : w.rssi}, ''), there = as.map(function (a) { return end(a.o, a.r, '<span class="air ' + a.air + '">' + esc(rlState(a.r)) + '</span>'); }).join('');
  return '<div class="wpg"><b>' + T('wp.path') + '</b>' + (o.n ? there + here : here + there) + '</div>';
}
// The same in the list, before the links.
function rlRows() {
  return hd(t('wp.path')) + card(rlArcs().map(function (a) {
    var nm = mapName(a.o);
    return '<button type="button" class="r" data-a="nav" data-v="#map/' + a.r.ieee + '">' + devMark(a.o.d) + '<span class="tx"><span class="t1 el2"' + langAttr(nm) + '>' + esc(nm) + '</span><span class="t2">' + T(rlVia(a.r) ? 'wp.toBy' : 'wp.to', {name: mapName(M.node[0]), link: rlLink(rlVia(a.r))}) + '</span></span><span class="air sg ' + a.air + '">' + rlBars(a.r) + esc(rlState(a.r)) + '</span></button>';
  }).join(''), 't0') + hd('Zigbee');
}
// Whether it is what is looked at: the way of the one that is picked, or an end.
function rlShown(a, sel) { return !sel || !sel.n || sel === a.o || byWifi(sel.d || {}) && sel.d.relay.by === a.r.ieee; }
// The arc leaves the mesh and runs above it, or it would pass for one of its
// links. As high on the screen whatever the magnification.
function rlDraw(x, a, pr, R3, now, calm, colour, grey, alpha) {
  var f, q, p = [], u = a.o, b = M.node[0], h = (0.5 * R3 + 0.2 * Math.hypot(u.at.x - b.at.x, u.at.y - b.at.y, u.at.z - b.at.z)) / Math.max(1, M.zoom), i, lost = a.air === 'lost';
  if (!u.p || !b.p) return;
  for (i = 0; i <= 40; i++) {
    f = i / 40;
    q = pr(u.at.x + (b.at.x - u.at.x) * f, u.at.y + (b.at.y - u.at.y) * f + h * 4 * f * (1 - f), u.at.z + (b.at.z - u.at.z) * f);
    if (Math.hypot(q.x - u.p.x, q.y - u.p.y) > u.r + 2 && Math.hypot(q.x - b.p.x, q.y - b.p.y) > b.r + 2) p.push(q);
  }
  if (p.length < 3) return;
  x.globalAlpha = alpha; x.strokeStyle = lost ? grey : colour; x.lineWidth = 2.2;
  x.setLineDash(lost ? [1, 6] : [6, 6]);
  x.beginPath(); p.forEach(function (s, n) { if (n) x.lineTo(s.x, s.y); else x.moveTo(s.x, s.y); }); x.stroke();
  x.setLineDash([]);
  // Both ways: commands one way, what devices say the other.
  if (a.air === 'used') for (x.fillStyle = colour, i = 0; i < 4; i++) {
    f = calm ? (i + 1) / 5 : (now / 3200 + (i >> 1) / 2) % 1;
    q = p[Math.round((i & 1 ? 1 - f : f) * (p.length - 1))];
    x.beginPath(); x.arc(q.x, q.y, 3, 0, 7); x.fill();
  }
  a.top = p.reduce(function (m, s) { return s.y < m.y ? s : m; });
}
