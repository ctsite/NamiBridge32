// SPDX-License-Identifier: GPL-3.0-or-later
//
// The network map: how each device's signal reaches the bridge. What relays
// is a mesh in the air, drawn from what its members hear of each other; what
// sleeps hangs on the one that relays for it; what nobody has a way to floats
// on the water below. While the bridge asks, each link grows as it is told of.
// Drawn on a canvas with its own projection. docs/web-ui.md says why.

var M = {
  data: null, node: {}, list: [], links: [], sel: null, all: true, asList: false,
  yaw: 0.5, pitch: 0, zoom: 1, vy: 0, vp: 0, w: 0, h: 0, born: 0, raf: 0, img: {},
  at: {},       // where each stands on the way to its place
  grow: null    // since when a link is drawn, while not all of them are
};
var HOP = 92, GROW = 480;
function shell(h) { return HOP * Math.pow(h, 0.7); }
function pair(a, b) { return a < b ? a + '/' + b : b + '/' + a; }

function loadMap() {
  return api('GET', '/api/map?live=1').then(function (r) {
    if (!r.ok) return;
    var m = r.data, was = M.data && M.data.live;
    if (!M.data) M.born = 0;
    if (!m.live) M.full = m;
    M.data = m.live ? soFar(m) : m;
    if (m.live && !M.grow) M.grow = {};
    model();
    if (m.live || was) grown(m.live ? m : M.data);
    wake();
  });
}
// What the scan has found, and for those it hasn't asked yet what was known.
function soFar(m) {
  var old = m.at && M.full || {links: [], routes: [], nodes: []}, told = {}, sent = {}, from = function (l) { return l[0]; };
  m.links.forEach(function (l) { told[from(l)] = 1; });
  m.routes.forEach(function (l) { sent[from(l)] = 1; });
  return Object.assign({}, m, {links: m.links.concat(old.links.filter(function (l) { return !told[from(l)]; })), routes: m.routes.concat(old.routes.filter(function (l) { return !sent[from(l)]; })),
    nodes: m.nodes && m.nodes.concat((old.nodes || []).filter(function (n) { return !m.nodes.some(function (x) { return x[0] === n[0]; }); }))});
}
// The links that are new begin to grow, those next to the bridge first, one
// after the other until the next answer.
function grown(m) {
  var now = performance.now(), k = {}, add = function (a, b) { var i = pair(a, b); if (M.grow && M.grow[i] == null && M.q[i] !== undefined) k[i] = Math.min((M.node[a] || {}).hops || 0, (M.node[b] || {}).hops || 0); };
  m.links.forEach(function (l) { add(l[0], l[1]); });
  m.routes.forEach(function (l) { add(l[0], l[2]); });
  Object.keys(k).sort(function (a, b) { return k[a] - k[b]; }).forEach(function (i, n, all) { M.grow[i] = now + n * Math.min(70, 900 / all.length); });
}
// The page opens the same way, all at once: hop by hop, then what is between.
function opening(now) {
  M.grow = {};
  M.links.forEach(function (l, i) {
    var a = M.node[l[0]], b = M.node[l[1]], c = a && b && (a.up === b.n ? a : b.up === a.n ? b : null);
    M.grow[pair(l[0], l[1])] = now + (c ? (c.hops - 1) * 240 + i % 7 * 25 : 500 + 500 * i / M.links.length);
  });
}

// ---- Who goes through whom -------------------------------------------------------

// Fills M.node: address -> {d, up: the next step to the bridge, hops, lqi
// of that step, x, y, z}. The bridge is 0. In another network that is its
// coordinator, and who is there is told with the map.
function model() {
  var m = M.data, q = {}, up = {}, by = {}, k, key = pair, far = rpMode(), scale = far ? rmScale(m) : 0;
  if (!m) return;
  // A link is as good as its worse direction. 0 is a neighbour that didn't
  // tell, not a bad signal.
  m.links.forEach(function (l) {
    var i = key(l[0], l[1]), v = (l[0] ? l[2] : far ? Math.min(254, l[2] * scale) : heardAs(l[2])) || null;
    q[i] = q[i] && v ? Math.min(q[i], v) : q[i] || v;
    if (l[3] === 1) up[l[1]] = l[0];
  });
  m.routes.forEach(function (r) { if (r[1] === 0) up[r[0]] = r[2]; });
  if (far) rmOwn(m, up, q);
  M.q = q;
  M.links = Object.keys(q).map(function (i) { var p = i.split('/'); return [+p[0], +p[1], q[i]]; });
  by[0] = {n: 0, hops: 0, kids: [], hang: []};
  (far ? rmDevs(m) : D.list).forEach(function (d) { if (d.node != null) by[d.node] = {n: d.node, d: d, kids: [], hang: [], silent: m.silent.indexOf(d.node) >= 0}; });
  for (k in by) {
    if (+k === 0) continue;
    var x = by[k], best = -1;
    x.up = by[up[k]] && +up[k] !== +k ? +up[k] : null;
    // No route told: most likely through the neighbour it hears best.
    if (x.up == null) M.links.forEach(function (l) {
      var o = l[0] === +k ? l[1] : l[1] === +k ? l[0] : -1;
      if (o >= 0 && by[o] && (o === 0 || !by[o].d.sleepy) && l[2] > best) { best = l[2]; x.up = o; x.guess = true; }
    });
  }
  for (k in by) {
    var n = by[k], c = 0, at = n, was = {};
    while (at && at.n !== 0 && !was[at.n]) { was[at.n] = 1; c++; at = at.up == null ? null : by[at.up]; }
    if (+k !== 0) { n.hops = at && at.n === 0 ? c : null; n.lqi = n.up == null ? null : q[key(+k, n.up)]; if (n.lqi == null && n.d) n.lqi = n.up === 0 ? n.d.lqi : null; }
  }
  for (k in by) {
    if (+k === 0) continue;
    var y = by[k];
    if (y.hops == null) { y.up = null; continue; }
    // A route of a device that no neighbour spoke of is a link, too.
    if (q[key(+k, y.up)] === undefined) { q[key(+k, y.up)] = y.lqi; M.links.push([y.n, y.up, y.lqi]); }
    y.low = y.d.sleepy || y.d.type === 'end';
  }
  // Whoever passes something on is one of the mesh, whatever it is said to be.
  for (k in by) if (by[k].up != null) by[by[k].up].low = false;
  for (k in by) if (by[k].low) by[by[k].up].hang.push(by[k]);
  M.node = by;
  M.list = Object.keys(by).map(function (i) { return by[i]; });
  place3();
}
// Where each stands. Those that relay push each other away and are pulled
// together by what they hear of each other, the closer the better they do;
// how far from the bridge says over how many steps. Not by chance: the same
// network looks the same each time, and what is there already moves little.
function place3() {
  var mesh = M.list.filter(function (o) { return !o.low && (!o.n || o.hops != null); }), lone = M.list.filter(function (o) { return o.n && o.hops == null; });
  var sign = JSON.stringify([mesh.map(function (o) { return [o.n, o.hops]; }), M.links.length, M.data.at]), spot = M.spot || (M.spot = {}), n = mesh.length, i, j, step;
  var turn = 2.39996, top = 0, far = 0;
  mesh.sort(function (a, b) { return a.hops - b.hops || a.n - b.n; });
  if (sign !== M.sign) {
    M.sign = sign;
    // To begin with evenly over a ball, one for each number of steps.
    var of = {}, nth = {};
    mesh.forEach(function (o) { of[o.hops] = (of[o.hops] || 0) + 1; });
    mesh.forEach(function (o, i2) {
      var k = nth[o.hops] = (nth[o.hops] || 0) + 1, y = 1 - 2 * (k - 0.5) / of[o.hops], r = Math.sqrt(1 - y * y), h = shell(o.hops);
      if (!spot[o.n] || spot[o.n].out) spot[o.n] = {x: Math.cos(i2 * turn) * r * h, y: y * h, z: Math.sin(i2 * turn) * r * h};
      spot[o.n].deg = 0;
    });
    var ties = M.links.filter(function (l) { var a = M.node[l[0]], b = M.node[l[1]]; return a && b && l[2] !== 0 && mesh.indexOf(a) >= 0 && mesh.indexOf(b) >= 0; });
    ties.forEach(function (l) { spot[l[0]].deg++; spot[l[1]].deg++; });
    for (step = 0; step < 140; step++) {
      var cool = 1 - step / 140, move = mesh.map(function () { return [0, 0, 0]; }), ix = {};
      mesh.forEach(function (o, i2) { ix[o.n] = i2; });
      var pull = function (a, b, f) { var p = spot[mesh[a].n], u = spot[mesh[b].n], d = [u.x - p.x, u.y - p.y, u.z - p.z], l = Math.sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) || 1; f = f(l) / l; for (var c = 0; c < 3; c++) { move[a][c] += d[c] * f; move[b][c] -= d[c] * f; } };
      var away = function (l) { return -9000 / (l * l) - (l < 44 ? (44 - l) * 0.3 : 0); };
      for (i = 0; i < n; i++) for (j = i + 1; j < n; j++) pull(i, j, away);
      ties.forEach(function (l) { var w = 1 / Math.sqrt(Math.max(spot[l[0]].deg, spot[l[1]].deg)), len = 60 + (1 - (l[2] || 90) / 254) * 130; pull(ix[l[0]], ix[l[1]], function (d) { return (d - len) * 0.05 * w; }); });
      mesh.forEach(function (o, i2) {
        if (!o.n) return;
        var p = spot[o.n], r = Math.sqrt(p.x * p.x + p.y * p.y + p.z * p.z) || 1, f = (shell(o.hops) - r) * 0.3 / r;
        [['x', 0], ['y', 1], ['z', 2]].forEach(function (c) { var v = move[i2][c[1]] + p[c[0]] * f; p[c[0]] += Math.max(-14, Math.min(14, v)) * (0.3 + 0.7 * cool); });
      });
    }
  }
  mesh.forEach(function (o) { var p = spot[o.n]; o.x = p.x; o.y = p.y; o.z = p.z; });
  mesh.forEach(function (o) {
    var r = Math.sqrt(o.x * o.x + o.y * o.y + o.z * o.z), out = r ? [o.x / r, o.y / r, o.z / r] : [0, -1, 0], k = o.hang.length;
    // Two directions across the one outwards: what sleeps fans out around it.
    var a = Math.abs(out[1]) < 0.9 ? [out[2], 0, -out[0]] : [1, 0, 0], l = Math.sqrt(a[0] * a[0] + a[2] * a[2]);
    a = [a[0] / l, 0, a[2] / l];
    var b = [out[1] * a[2], out[2] * a[0] - out[0] * a[2], -out[1] * a[0]];
    o.hang.sort(function (c, d) { return c.n - d.n; }).forEach(function (c, i2) {
      var w = i2 * turn + o.n, s = k > 1 ? 0.9 : 0.25, e = 40 + 5 * Math.sqrt(k);
      var v = [0, 1, 2].map(function (g) { return out[g] * 0.75 + (a[g] * Math.cos(w) + b[g] * Math.sin(w)) * s; });
      c.x = o.x + v[0] * e; c.y = o.y + v[1] * e; c.z = o.z + v[2] * e;
    });
  });
  // The middle of it all is what one turns, wherever in it the bridge is.
  var all = M.list.filter(function (o) { return o.x != null; }), lo = {x: 0, y: 0, z: 0}, hi = {x: 0, y: 0, z: 0};
  all.forEach(function (o) { for (var c in lo) { lo[c] = Math.min(lo[c], o[c]); hi[c] = Math.max(hi[c], o[c]); } });
  all.forEach(function (o) { for (var c in lo) o[c] -= (lo[c] + hi[c]) / 2; far = Math.max(far, Math.sqrt(o.x * o.x + o.z * o.z)); top = Math.max(top, Math.abs(o.y)); });
  M.reach = Math.max(far, 120) + 16;
  M.deep = Math.max(top, 70) + 34;
  lone.sort(function (a, b) { return a.n - b.n; }).forEach(function (o, i2) {
    var r = M.reach * (0.35 + 0.6 * Math.sqrt((i2 + 0.5) / lone.length)), w = i2 * turn + 0.3;
    o.x = Math.cos(w) * r; o.y = -M.deep; o.z = Math.sin(w) * r;
    spot[o.n] = {x: o.x, y: o.y, z: o.z, out: 1};
  });
}
// The steps from a device to the bridge, itself first.
function chain(o) {
  var out = [];
  while (o && out.length < 32) { out.push(o); if (o.n === 0) return out; o = o.up == null ? null : M.node[o.up]; }
  return o ? out : [out[0]].filter(Boolean);
}
function worst(o) {
  var c = chain(o), w = null;
  c.forEach(function (s, i) { if (i < c.length - 1 && s.lqi != null && (w == null || s.lqi < w.lqi)) w = s; });
  return w;
}
function mapName(o) { return rpMode() ? rmName(o) : o.n === 0 ? bridgeName() : devName(o.d); }
// Where every way leads, within a sentence.
function mapTo() { return {to: t(rpMode() ? 'rp.toCo' : 'mp.toBr')}; }
// The bridge can be picked where it has more to tell than its name.
function mapNode(id) { var d = D.by[id]; return id === 'bridge' ? arcs().length || M.data && (M.data.nodes || []).length ? M.node[0] : null : rpMode() ? M.node[parseInt(id, 16)] : d && M.node[d.node]; }
function arcs() { return can('relay') && M.data ? rlArcs() : []; }

// ---- The page --------------------------------------------------------------------

// One picked in the list is shown in the picture, and Back leads to the list.
function mapBack() { return cameFrom(rpMode() ? '#repeater' : '#bridge')(); }
BACK.map = function () { return M.back && !M.asList ? '#map' : mapBack(); };
ENTER.map = function (ieee, from) {
  if (from !== 'map') M.back = M.back && trail.back;
  else if (!ieee && M.back) { M.asList = true; M.back = false; }
  else if (ieee && M.asList) M.back = true;
  M.sel = ieee || null;
  M.vy = M.vp = 0;
  if (from !== 'map') { M.born = 0; M.at = {}; M.mine = false; }
  if (ieee) M.asList = false;
  // Not the one of the network it was in before it changed its role.
  if (M.data && !!M.data.nodes !== rpMode()) { M.data = M.full = null; M.spot = {}; }
  mapLoad().then(R);
  if (can('relay')) (rpMode() ? loadBridge() : loadRelays().then(rlMap)).then(R);
};
function mapLoad() { return (rpMode() ? rpLoad() : loadDevices()).then(loadMap); }
function mapDead() { return (rpMode() ? S.zb || {} : D).state !== 'online'; }
LEAVE.map = function (to) { M.last = 0; if (to !== 'map') { cancelAnimationFrame(M.raf); M.raf = 0; } };
POLL.map = [function () { return M.data && M.data.running ? 1000 : 10000; }, function () { return Promise.all([mapLoad(), can('relay') && Promise.resolve(rlPoll()).then(function (r) { return r !== 0 && rlMap(); })]); }];
A.mapScan = function () {
  api('POST', '/api/map/scan').then(function (r) { if (r.ok) { if (M.data) M.data.running = true; S.lastPoll = 0; } else fail(r); R(); });
};

A.mapAll = function () { M.all = !M.all; wake(); };
A.mapView = function (v) { M.asList = v === 'list'; if (!M.asList) wake(); };
A.mapZoom = function (v) { zoomBy(v === 'in' ? 1.3 : 1 / 1.3); };
A.mapHome = function () { M.mine = true; M.yaw = 0.5; M.pitch = 0; M.zoom = 1; M.vy = M.vp = 0; wake(); };
A.mapNone = function () { M.sel = null; M.back = false; if (S.arg) nav('#map'); wake(); };

// The way it goes now: where Zigbee doesn't get through, to its ZigRouter and
// from there over Wi-Fi.
function wayNow(o) {
  var z = o.d && byWifi(o.d) && mapNode(o.d.relay.by);
  return z ? [o, z, M.node[0]] : chain(o);
}
// The step that isn't Zigbee, by what it goes over.
function wfMark(d, size, tag) {
  var v = rlVia(rlOf(d.relay.by)) || 'wifi';
  return ic(v, size) + '<' + tag + '> ' + esc(rlLink(v)) + '</' + tag.split(' ')[0] + '>';
}
function wayOf(o) {
  var c = wayNow(o), air = o.d && byWifi(o.d) && c.length > 2;
  return '<ol class="route">' + c.map(function (s, i) {
    var last = i === c.length - 1, q = air ? rlHears(o.d)({ieee: o.d.relay.by}) || null : s.lqi;
    if (air && i === 1) return '<li><span' + langAttr(mapName(s)) + '>' + esc(mapName(s)) + '</span><i class="wf">' + wfMark(o.d, 16, 'span class="vh"') + ic('chev', 12) + '</i></li>';
    return '<li' + (i ? '' : ' class="me"') + '><span' + langAttr(mapName(s)) + '>' + esc(mapName(s)) + '</span>' + (last ? '' : '<i class="' + lqiCls(q) + '">' + (q == null ? '' : '<b>' + esc(lqiPct(q)) + '</b><span class="vh"> ' + T('lq.' + lqiOf(q)) + '</span>') + ic('chev', 12) + '</i>') + '</li>';
  }).join('') + '</ol>';
}
function reachText(o) {
  if (cutOff(o.d)) return t('ci.' + powerOf(o.d));
  if (byWifi(o.d)) return t('wp.nowT', {by: rlName(o.d.relay.by)});
  if (o.hops == null) return t('mp.lone', mapTo());
  var w = worst(o), c = chain(o);
  if (!w) return o.hops === 1 ? t('mp.direct', mapTo()) : tn('mp.hops', o.hops, mapTo());
  if (o.hops === 1) return t('mp.directQ', Object.assign(mapTo(), {q: t('lq.' + lqiOf(w.lqi))}));
  return tn('mp.hops', o.hops, mapTo()) + t('gap') + (lqiOf(w.lqi) === 'good' ? t('mp.allGood') : t('mp.worst', {a: mapName(w), b: mapName(M.node[w.up]), q: t('lq.' + lqiOf(w.lqi)), n: c.length}));
}
function mapRuns(m) { return '<p class="live">' + spin(16) + '<span>' + (m.total ? T('mp.run', {a: m.asked, b: m.total}) : T('loading')) + '</span></p>'; }
function mapAsk() { return btn(t('mp.scan'), 'mapScan', {cls: 'sm', off: mapDead()}); }
function mapLead() { return T(rpMode() ? 'rp.mapLead' : 'mp.firstLead'); }
function mapPanel() {
  var m = M.data, o = M.sel && mapNode(M.sel), h = '';
  if (o) {
    h = '<div class="mpan" role="status"><div class="hdr"><b class="el"' + langAttr(mapName(o)) + '>' + esc(mapName(o)) + '</b><button type="button" class="ib" data-a="mapNone" aria-label="' + T('closeBtn') + '">' + ic('cross', 18) + '</button></div>';
    if (!o.n) return h + (rpMode() ? rmSub(o) : '<p>' + T('wp.coord', {product: productName()}) + '</p>') + (can('relay') ? rlEnds(o) : '') + '</div>';
    return h + (o.d.far ? rmSub(o) : '') +
      (o.hops || byWifi(o.d) ? wayOf(o) : '') + '<p>' + esc(reachText(o)) + (o.guess && !byWifi(o.d) ? ' ' + T('mp.guess') : '') + '</p>' + (o.d.me ? rmThru() : '') + facts(o.d) + (can('relay') ? rlEnds(o) : '') + (o.d.far ? '' : btn(t('mp.open'), 'nav', {v: '#device/' + o.d.ieee, cls: 'b2 sm'})) + '</div>';
  }
  if (m.running) return '<div class="mpan">' + mapRuns(m) + '</div>';
  if (!m.at) return '<div class="mpan"><b>' + T(rpMode() ? 'rp.mapFirst' : 'mp.first') + '</b><p>' + mapLead() + '</p>' + mapAsk() + '</div>';
  var weak = M.list.filter(function (x) { return x.n && x.lqi != null && lqiOf(x.lqi) === 'weak'; }).length;
  var mute = M.list.filter(function (x) { return x.n && x.silent && !cutOff(x.d) && !byWifi(x.d); }).length; // no power is no silence
  h = '<div class="mpan slim"><p>' + esc((rpMode() ? tn('dvCount', M.list.length - 2) + t('gap') + tn('rp.thru', rmKids().length) : tn('dvCount', M.list.length - 1)) + t('gap') + tn('mp.weak', weak) + (mute ? t('gap') + tn('mp.silent', mute) : '')) + '<br><small>' + (S.now / 1000 - m.at < 90 ? T('mp.now') : T('mp.at', {t: dur(S.now / 1000 - m.at)})) + (arcs().length ? '<br>' + T('wp.hint') : '') + '</small></p>';
  return h + '<button type="button" class="pill" data-a="mapScan">' + T('mp.again') + '</button></div>';
}
V.map = function () {
  if (rpMode() ? mapDead() && S.zb && !(M.data && M.data.at) : zbOff()) return '<h1>' + T('tab.map') + '</h1>' + (rpMode() ? '<p class="wait">' + T('rp.mapOff') + '</p>' : zbOffCard());
  var h = '<div class="mtop"><h1>' + T('tab.map') + '</h1><div class="seg" role="group" aria-label="' + T('mp.view') + '">' + [['3d', 'mp.v3d'], ['list', 'mp.vList']].map(function (v) {
    return '<button type="button" data-a="mapView" data-v="' + v[0] + '" aria-pressed="' + ((v[0] === 'list') === M.asList) + '">' + T(v[1]) + '</button>';
  }).join('') + '</div></div>';
  if (!M.data) return h + wait(t('loading'));
  if (M.asList) return h + '<div class="mlist">' + mapList() + '</div>';
  return h + '<div class="sea" id="sea"><canvas id="mapc" tabindex="0" role="img" aria-label="' + T('mp.aria') + '" width="' + Math.round(M.w * dpr()) + '" height="' + Math.round(M.h * dpr()) + '"></canvas>' +
    (M.data.at ? '<div class="mkey"><span>' + T('sig') + '</span>' + ['good', 'fair', 'weak'].map(function (q) { return '<span class="' + q + '"><i></i>' + T('lq.' + q) + '</span>'; }).join('') + (arcs().length ? '<span class="air"><i></i>' + T('wp.path') + '</span>' : '') + '</div>' : '') +
    '<div class="mbtn"><button type="button" data-a="mapZoom" data-v="in" aria-label="' + T('mp.in') + '">' + ic('plus', 20) + '</button><button type="button" data-a="mapZoom" data-v="out" aria-label="' + T('mp.out') + '">' + ic('minus', 20) + '</button>' +
    '<button type="button" data-a="mapHome" aria-label="' + T('mp.home') + '">' + ic('home', 20) + '</button><button type="button" data-a="mapAll" aria-pressed="' + M.all + '" aria-label="' + T('mp.all') + '">' + ic('mesh', 20) + '</button></div></div>' + mapPanel();
};
function mapList() {
  var run = M.data.running;
  if (!M.data.at) return card('<div class="cs"><p class="lead">' + mapLead() + '</p>' + (run ? mapRuns(M.data) : mapAsk()) + '</div>', 'm16');
  var list = M.list.filter(function (o) { return o.n; }).map(function (o) { var w = worst(o); return {o: o, q: o.hops == null ? -1 : w ? w.lqi : 256}; }).sort(function (a, b) { return a.q - b.q; });
  return '<p class="lead">' + T('mp.listLead', mapTo()) + '</p>' + (arcs().length ? rlRows() : '') + card(list.map(function (x) {
    var o = x.o, c = chain(o).slice(1), q = x.q < 0 ? null : x.q;
    return '<button type="button" class="r" data-a="nav" data-v="#map/' + o.d.ieee + '">' + devMark(o.d) + '<span class="tx"><span class="t1 el2"' + langAttr(mapName(o)) + '>' + esc(mapName(o)) + '</span><span class="t2">' + esc(o.hops == null || byWifi(o.d) ? reachText(o) : c.length < 2 ? t('mp.direct', mapTo()) : t('mp.via', {v: c.slice(0, -1).map(mapName).join(t('sep'))})) +
      '</span></span><span class="' + (byWifi(o.d) || q == null && cutOff(o.d) ? '' : q == null ? 'bad' : lqiCls(q)) + ' sg">' + (byWifi(o.d) ? wfMark(o.d, 18, 'b') : q == null ? cutOff(o.d) ? '' : T('mp.none') : q === 256 ? '' : lqiBars(q) + '<b>' + esc(lqiPct(q)) + '</b><span class="vh"> ' + T('lq.' + lqiOf(q)) + '</span>') + '</span></button>';
  }).join(''), 'm16') + '<div class="ac">' + (run ? mapRuns(M.data) : btn(t('mp.again'), 'mapScan', {cls: 'b2 sm'})) + '</div>' + (rpMode() ? rnCard(S.zb || {}) : '');
}

// ---- Drawing ---------------------------------------------------------------------

function dpr() { return Math.min(2, window.devicePixelRatio || 1); }
function still() { return window.matchMedia && matchMedia('(prefers-reduced-motion: reduce)').matches; }
function wake() { if (!M.raf && S.scr === 'map' && !M.asList) M.raf = requestAnimationFrame(paint); }
function zoomBy(f) { M.zoom = Math.max(0.5, Math.min(4, M.zoom * f)); wake(); }
// After each render: the canvas keeps its size, and its events once.
AFTER.map = function () {
  var c = document.getElementById('mapc'), box = document.getElementById('sea');
  if (!c || !box) return;
  if (box.clientWidth !== M.w || box.clientHeight !== M.h) { M.w = box.clientWidth; M.h = box.clientHeight; R(); }
  if (M.c !== c) { M.c = c; grip(c); }
  wake();
};
window.addEventListener('resize', function () { if (S.scr === 'map') R(); });

function colours() {
  var s = getComputedStyle(document.documentElement), g = function (n) { return s.getPropertyValue('--' + n).trim(); };
  return {sea: g('sea'), foam: g('foam'), bg: g('bg'), card: g('card'), text: g('text'), sub: g('sub'), accent: g('accent'), warn: g('warn'), bad: g('bad'), lit: g('lit'), wifi: g('m-wifi')};
}
// An icon as a picture in a colour, for the canvas.
function pic(name, colour) {
  var k = name + colour, i = M.img[k];
  if (!i) {
    i = M.img[k] = new Image();
    i.onload = wake;
    i.src = 'data:image/svg+xml,' + encodeURIComponent(ic(name, 48).replace('<svg ', '<svg xmlns="http://www.w3.org/2000/svg" ').replace(/currentColor/g, colour));
  }
  return i.complete && i.naturalWidth ? i : null;
}

function paint(now) {
  M.raf = 0;
  var c = M.c, x = c && c.isConnected && c.getContext('2d');
  if (!x || S.scr !== 'map' || M.asList || !M.w || !M.data) return;
  // On a tall screen a little more from above, where the water fills it better.
  if (!M.pitch) M.pitch = M.h > M.w ? 0.42 : 0.3;
  var calm = still(), P = colours(), live = M.data.live, more = !!live && !calm, dt = M.last ? Math.min(60, now - M.last) : 16;
  M.last = now;
  if (!M.born) { M.born = now; if (!calm && !live && M.data.at) opening(now); }
  if (calm && !live) M.grow = null;
  // How much of a link is drawn, and how long it has been there.
  var part = function (a, b) {
    if (!M.grow) return 1;
    var f = M.grow[pair(a, b)];
    f = f == null ? 0 : calm ? 1 : Math.max(0, Math.min(1, (now - f) / GROW));
    return 1 - Math.pow(1 - f, 3);
  };
  var age = function (a, b) { return M.grow && !calm ? now - M.grow[pair(a, b)] - GROW : 1e9; };
  // It turns by itself while the bridge asks, and a little as it opens, until
  // somebody takes hold of it.
  if (!M.mine && !calm && !M.sel) {
    var spin1 = live ? 0.00016 : Math.max(0, 1 - (now - M.born) / 2600) * 0.0005;
    M.yaw += spin1 * dt;
    if (spin1) more = true;
  }
  if (Math.abs(M.vy) + Math.abs(M.vp) > 0.0004 && !M.held) { M.yaw += M.vy; M.pitch = tilt(M.pitch + M.vp); M.vy *= 0.93; M.vp *= 0.93; more = true; }
  // Each on the way to its place, and the size of it all with them.
  var ease = calm ? 1 : 1 - Math.exp(-dt / 190), to = function (o, k, v) { var d = v - o[k]; if (Math.abs(d) < 0.4 || o[k] == null) o[k] = v; else { o[k] += d * ease; more = true; } };
  // Upright on a phone, flatter than a ball on a wide screen.
  var tall = M.h > M.w ? 1.2 : 0.8;
  to(M, 'r3', M.reach); to(M, 'h3', M.deep * tall);
  M.list.forEach(function (o) { var a = M.at[o.n] || (M.at[o.n] = {}); to(a, 'x', o.x); to(a, 'y', o.y * tall); to(a, 'z', o.z); o.at = a; });
  var R3 = M.r3, H3 = M.h3, cy = Math.cos(M.yaw), sy = Math.sin(M.yaw), cp = Math.cos(M.pitch), sp = Math.sin(M.pitch), far = R3 * 3.4;
  // Fits the width beside the buttons, and between top and water the height. Many are drawn smaller.
  var many = Math.min(1, Math.sqrt(30 / M.list.length)), up3 = H3 * cp + R3 * sp * 0.6, down = H3 * cp + R3 * 1.2 * sp;
  var aside = M.w < 600 ? 28 : 0, fit = Math.min((M.w - aside) / 2.12 / R3, (M.h - 56) / (up3 + down)) * M.zoom, midY = 34 + (M.h - 56) * up3 / (up3 + down);
  var pr = function (px, py, pz) {
    var x1 = px * cy - pz * sy, z1 = px * sy + pz * cy, depth = z1 * cp + py * sp, s = far / (far - depth) * fit;
    return {x: (M.w - aside) / 2 + x1 * s, y: midY - (py * cp - z1 * sp) * s, s: s, d: depth};
  };
  x.setTransform(dpr(), 0, 0, dpr(), 0, 0);
  x.clearRect(0, 0, M.w, M.h);
  x.lineCap = 'round';
  var ring = function (r) { x.beginPath(); for (var i = 0; i <= 72; i++) { var a = i * Math.PI / 36, p = pr(Math.cos(a) * r, -H3, Math.sin(a) * r); if (i) x.lineTo(p.x, p.y); else x.moveTo(p.x, p.y); } };
  var on = {}, sel = M.sel && mapNode(M.sel), way = sel ? wayNow(sel) : [], air = sel && sel.d && byWifi(sel.d) && way.length > 2 ? pair(way[0].n, way[1].n) : '';
  way.forEach(function (s) { on[s.n] = 1; });
  if (sel && sel.n && sel.d.me) rmKids().forEach(function (o) { on[o.n] = 1; }); // and who comes this way
  // While it is built, one is there when its line has reached it.
  var lit = function (o) { return !o.n || !M.grow || o.up != null && part(o.n, o.up) >= 1; };
  var seen = M.list.filter(function (o) { return lit(o) || live; });
  seen.forEach(function (o) {
    o.p = pr(o.at.x, o.at.y, o.at.z);
    o.r = Math.max(5, Math.min(26, (o.n ? o.low ? 8.5 : 13 : 19) * many * o.p.s / fit * Math.sqrt(M.zoom) * (M.w < 500 ? 0.92 : 1.15)));
  });
  // What is further away is paler.
  var fog = function (d) { return 0.42 + 0.58 * Math.max(0, Math.min(1, (d + R3) / (2 * R3))); };
  var faint = function (o) { return (sel && !on[o.n] ? 0.22 : 1) * (lit(o) ? 1 : 0.5); };
  var tone = function (l) { var q = lqiOf(l); return q === 'weak' ? P.bad : q === 'fair' ? P.warn : P.sea; };

  // The water: waves from under the bridge, and what is above throws a shadow.
  ring(R3 * 1.05);
  x.globalAlpha = 1; x.fillStyle = P.foam; x.fill();
  x.strokeStyle = P.sea; x.lineWidth = 1;
  [0.33, 0.66, 1.05].forEach(function (r) { x.globalAlpha = 0.22; ring(R3 * r); x.stroke(); });
  if (live && !calm) [0, 0.5].forEach(function (o) { var f = (now / 2800 + o) % 1; x.globalAlpha = 0.5 * (1 - f); x.lineWidth = 1.5; ring(R3 * 1.05 * f); x.stroke(); });
  x.fillStyle = P.sea;
  seen.forEach(function (o) { if (o.hops == null && o.n) return; var p = pr(o.at.x, -H3, o.at.z), r = (o.n ? o.low ? 4 : 6 : 10) * p.s / fit * many * Math.sqrt(M.zoom); x.globalAlpha = 0.13 * faint(o); x.beginPath(); x.ellipse(p.x, p.y, r, r * Math.max(0.15, sp), 0, 0, 7); x.fill(); });

  // Links and devices, those further away first. The way each device goes has
  // the colour of its signal; what else they hear of each other is the mesh.
  var items = seen.map(function (o) { return [o.p.d + 4 + (on[o.n] ? 1e6 : 0), knot, o]; }), near = [];
  M.links.forEach(function (l) {
    var a = M.node[l[0]], b = M.node[l[1]];
    if (!a || !b || a === b) return;
    var c2 = a.up === b.n ? a : b.up === a.n ? b : null, u = c2 ? M.node[c2.up] : a.hops > b.hops ? b : a, o = u === a ? b : a;
    // What a sleeping one hears besides its own says nothing: it forgets.
    if (!c2 && (a.low || b.low || a.hops == null || b.hops == null)) return;
    items.push([(pr(a.at.x, a.at.y, a.at.z).d + pr(b.at.x, b.at.y, b.at.z).d) / 2 + (c2 && on[a.n] && on[b.n] ? 1e5 : 0), cable, c2, u, o, l[2]]);
  });
  var over = arcs().filter(function (a) { return a.o.p; }), arc = function (a) { rlDraw(x, a, pr, R3, now, calm, P.wifi, P.sub, rlShown(a, sel) ? 1 : 0.2); };
  over.forEach(function (a) { items.push([(a.o.p.d + pr(M.node[0].at.x, M.node[0].at.y, M.node[0].at.z).d) / 2, arc, a]); if (a.air === 'used' && !calm) more = true; });
  items.sort(function (a, b) { return a[0] - b[0]; }).forEach(function (i) { i[1](i[2], i[3], i[4], i[5], i[0]); });
  x.setLineDash([]);
  // What the chosen device says, on its way.
  if (sel && (sel.hops || air) && !calm && !M.grow) {
    var f1 = (now / 750) % (way.length + 0.6), i1 = Math.floor(f1), s1 = way[i1], u1 = way[i1 + 1], dot;
    if (u1 && s1.p && u1.p && !(air && i1)) { // on the arc there are dots already
      dot = between(s1, u1, f1 - i1);
      x.globalAlpha = 1; x.fillStyle = P.accent; x.beginPath(); x.arc(dot.x, dot.y, 5.5, 0, 7); x.fill(); x.strokeStyle = P.card; x.lineWidth = 2; x.stroke();
    }
    more = true;
  }
  if (M.grow && !live) {
    // Drawn, all of it.
    if (Object.keys(M.grow).every(function (i) { return now - M.grow[i] > GROW + 900; })) M.grow = null; else more = true;
  }
  names();
  if (more) wake(); else M.last = 0;

  function between(a, b, f) { return pr(a.at.x + (b.at.x - a.at.x) * f, a.at.y + (b.at.y - a.at.y) * f, a.at.z + (b.at.z - a.at.z) * f); }
  // From u, which is nearer to the bridge, to o. own: it is somebody's way.
  function cable(own, u, o, q, d) {
    var f = part(u.n, o.n), since = age(u.n, o.n), mine = sel && (o === sel || u === sel), hot = air ? pair(o.n, u.n) === air : own && on[own.n] && on[u.n];
    var a = own ? 0.95 : !M.all ? 0 : 0.2 + 0.42 * (q == null ? 0.2 : q / 254), w = own ? 1.7 + (q == null ? 0.4 : q / 127) : 1.2;
    if (sel) a = hot ? 1 : mine && M.all ? 0.8 : a * 0.2;
    a *= hot ? 1 : fog(d);
    x.strokeStyle = hot && lqiOf(q) === 'good' ? P.accent : own || mine ? tone(q) : P.sea;
    if (own && own.low) w *= 0.75;
    if (!u.p) return;
    // From rim to rim, not across what stands there.
    var end = o.p || pr(o.at.x, o.at.y, o.at.z), dx = end.x - u.p.x, dy = end.y - u.p.y, len = Math.sqrt(dx * dx + dy * dy) || 1, off = o.p ? o.r : 0;
    if (len <= u.r + off) return;
    var line = function (to) {
      var l = Math.min(Math.sqrt((to.x - u.p.x) * (to.x - u.p.x) + (to.y - u.p.y) * (to.y - u.p.y)), len - off);
      if (l <= u.r) return;
      x.setLineDash((own || mine) && lqiOf(q) === 'weak' ? [w * 2.2, w * 2.4] : []); x.lineWidth = w; x.beginPath(); x.moveTo(u.p.x + dx * u.r / len, u.p.y + dy * u.r / len); x.lineTo(u.p.x + dx * l / len, u.p.y + dy * l / len); x.stroke();
    };
    // Known from before, and not asked for yet.
    if (f < 1 && live && o.p) { x.globalAlpha = a * 0.22; line(o.p); }
    if (!f) return;
    // One that was just found is bright for a moment.
    if (since < 900) { a = Math.max(a, 0.9 * (since < 0 ? 1 : 1 - since / 900)); if (!own) w = 1.6; }
    if (!a) return;
    x.globalAlpha = a;
    line(between(u, o, f));
    if (f < 1) { var tip = between(u, o, f); x.setLineDash([]); x.fillStyle = x.strokeStyle; x.beginPath(); x.arc(tip.x, tip.y, w + 1.2, 0, 7); x.fill(); }
    if (mine && !own && q && f === 1) near.push([q, [0.5, 0.35, 0.65].map(function (g) { var p = between(u, o, g); return [p.x, p.y - 7, 0.5]; })]);
  }
  function knot(o) {
    var up = !o.low, p = o.p, rad = o.r, hot = M.sel && (o.d ? o.d.ieee : 'bridge') === M.sel, cut = o.n && cutOff(o.d), bad = o.n && !cut && !byWifi(o.d) && (o.silent || o.d.failed && !o.d.sleepy), lost = o.n && (cut || o.hops == null);
    var fg = hot || on[o.n] ? 1 : fog(p.d), since = o.up == null ? 1e9 : age(o.n, o.up);
    if (since > 0 && since < 500) { x.globalAlpha = 0.6 * (1 - since / 500); x.strokeStyle = P.sea; x.lineWidth = 2; x.beginPath(); x.arc(p.x, p.y, rad + 16 * since / 500, 0, 7); x.stroke(); }
    // Nothing shines through, however pale it is.
    x.globalAlpha = 1; x.fillStyle = P.bg; x.beginPath(); x.arc(p.x, p.y, rad, 0, 7); x.fill();
    x.globalAlpha = faint(o) * fg;
    if (hot) { x.fillStyle = P.accent; x.globalAlpha = 0.2; x.beginPath(); x.arc(p.x, p.y, rad + 7, 0, 7); x.fill(); x.globalAlpha = 1; }
    x.beginPath(); x.arc(p.x, p.y, rad, 0, 7);
    x.fillStyle = o.n ? P.card : P.sea; x.fill();
    x.lineWidth = hot ? 3 : up ? 2 : 1.5; x.strokeStyle = bad ? P.bad : hot || on[o.n] ? P.accent : lost ? P.sub : P.sea; x.setLineDash(lost ? [3, 3] : []); x.stroke(); x.setLineDash([]);
    // This one, in somebody else's network.
    if (o.n && o.d.me) { x.lineWidth = 2; x.strokeStyle = P.accent; x.beginPath(); x.arc(p.x, p.y, rad + 5, 0, 7); x.stroke(); }
    var im = pic(o.n ? 'd.' + kindOf(o.d) : rpMode() ? 'bridge' : 'hero', o.n ? bad ? P.bad : P.text : P.card), z = rad * (o.n ? 1.2 : 1.35);
    if (im) x.drawImage(im, p.x - z / 2, p.y - z / 2, z, z);
  }
  // Under each device its name, and how well its step to the bridge is
  // heard: every device has just one, so the number needs no place on the
  // line. Signals first, the weak ones before all, then names where they fit.
  function names() {
    var list = seen.filter(function (o) { return (!sel || on[o.n]) && lit(o); }), taken = list.map(function (o) { return [o.p.x - o.r, o.p.y - o.r, o.p.x + o.r, o.p.y + o.r, o.n]; }), font = getComputedStyle(document.body).fontFamily;
    taken.push([M.w - 60, 0, M.w, 190, -1], [0, 0, M.w - 60, 28, -1]); // the buttons, and what the colours mean
    var hits = function (k, b) { return k[0] < b[2] && k[2] > b[0] && k[1] < b[3] && k[3] > b[1]; };
    var free = function (b, n) { return !taken.some(function (k) { return k[4] !== n && hits(k, b); }); };
    var clear = function (b) { return !taken.some(function (k) { return k[4] < 0 && hits(k, b); }); };
    var write = function (s, px, py, colour) { x.globalAlpha = 1; x.strokeStyle = P.bg; x.lineWidth = 3.5; x.strokeText(s, px, py); x.fillStyle = colour; x.fillText(s, px, py); };
    var rank = function (o) { return (on[o.n] ? 1e6 : 0) + (o.n && !o.d.me ? 0 : 1e5) + (lqiOf(o.lqi) === 'weak' ? 2e4 : 0) + (o.low ? -5e3 : 0) + (o.at.told ? 60 : 0) + o.p.d; };
    list.sort(function (a, b) { return rank(b) - rank(a); });
    x.textBaseline = 'top'; x.lineJoin = 'round';
    // Each arc says what it is, not by its colour alone.
    over.forEach(function (a) {
      if (!a.top || !rlShown(a, sel)) return;
      x.font = '600 12px ' + font; x.textAlign = 'center';
      var s = rlSays(a), w = x.measureText(s).width / 2 + 3, px = Math.max(w + 4, Math.min(M.w - 64 - w, a.top.x)), py = Math.max(30, a.top.y - 17);
      write(s, px, py, a.air === 'lost' ? P.sub : P.wifi);
      taken.push([px - w, py, px + w, py + 14, -1]);
    });
    // The first of the places that is free; answers which, or -1.
    var tag = function (q, places, n) {
      var s = lqiPct(q), w, i, j, b;
      x.font = '600 11px ' + font;
      w = x.measureText(s).width + 15;
      for (i = 0; i < places.length; i++) {
        b = [places[i][0] - w * places[i][2], places[i][1]];
        b.push(b[0] + w, b[1] + 13);
        if (b[0] < 2 || b[2] > M.w - 2 || !free(b, n)) continue;
        taken.push(b.concat(-1));
        x.globalAlpha = 0.8; x.fillStyle = P.bg; x.fillRect(b[0] - 1, b[1], w + 2, 13);
        x.globalAlpha = 1; x.textAlign = 'left'; x.fillStyle = x.strokeStyle = tone(q); x.fillText(s, b[0] + 14, b[1] + 1);
        x.lineWidth = 2;
        for (j = 0; j < 4; j++) { x.globalAlpha = j < barsOf(q) ? 1 : 0.28; x.beginPath(); x.moveTo(b[0] + 1.5 + 3 * j, b[1] + 10.5); x.lineTo(b[0] + 1.5 + 3 * j, b[1] + 8 - 2 * j); x.stroke(); }
        return i;
      }
      return -1;
    };
    // In somebody else's network these two are what one looks for: before the numbers.
    var ends = function (o) { return rpMode() && (!o.n || o.d.me); }, tell = function (o) {
      var s = mapName(o);
      if (s.length > 18) s = s.slice(0, 17) + '…';
      x.font = (on[o.n] || !o.n ? '600 13px ' : '12px ') + font;
      // Near an edge the name moves in, rather than being cut off.
      var w = x.measureText(s).width / 2 + 3, mid = Math.max(w + 4, Math.min(M.w - w - 4, o.p.x)), under = o.p.y + o.r + (o.sig ? 16 : 3), c, y;
      var spots = [[mid, under], [mid, o.p.y - o.r - 18]];
      if (ends(o)) spots.push([o.p.x + o.r + 8 + w, o.p.y - 8], [o.p.x - o.r - 8 - w, o.p.y - 8]);
      var fits = function (ok) { return spots.some(function (at) { c = at[0]; y = at[1]; return c - w > 2 && c + w < M.w - 2 && ok([c - w, y, c + w, y + 16], o.n); }); };
      o.at.told = fits(free);
      // These two always have one: over a device or a line then, but not over each other's.
      if (!o.at.told && ends(o)) { o.at.told = true; if (!fits(clear)) { c = mid; y = under; } }
      if (!o.at.told) return;
      taken.push([c - w, y, c + w, y + 16, -1]);
      x.textAlign = 'center'; write(s, c, y, o.low && !on[o.n] ? P.sub : P.text);
    };
    list.forEach(function (o) { o.sig = 0; if (ends(o)) tell(o); });
    list.forEach(function (o) {
      var p = o.p, r = o.r;
      o.sig = o.lqi != null && !tag(o.lqi, [[p.x, p.y + r + 2, 0.5], [p.x + r + 2, p.y - 7, 0], [p.x - r - 2, p.y - 7, 1], [p.x, p.y - r - 15, 0.5]], o.n);
    });
    near.forEach(function (l) { tag(l[0], l[1]); });
    list.forEach(function (o) { if (!ends(o)) tell(o); });
  }
}
function tilt(p) { return Math.max(-0.3, Math.min(1.5, p)); }

// ---- Turning it -------------------------------------------------------------------

function grip(c) {
  var at = {}, moved = 0, gap = 0;
  var spread = function () { var k = Object.keys(at); return k.length < 2 ? 0 : Math.hypot(at[k[0]][0] - at[k[1]][0], at[k[0]][1] - at[k[1]][1]); };
  c.addEventListener('pointerdown', function (e) { at[e.pointerId] = [e.clientX, e.clientY]; moved = 0; gap = spread(); M.held = true; M.mine = true; M.vy = M.vp = 0; try { c.setPointerCapture(e.pointerId); } catch (x) { /* gone already */ } });
  c.addEventListener('pointermove', function (e) {
    var p = at[e.pointerId];
    if (!p) return;
    var dx = e.clientX - p[0], dy = e.clientY - p[1];
    at[e.pointerId] = [e.clientX, e.clientY];
    moved += Math.abs(dx) + Math.abs(dy);
    if (Object.keys(at).length > 1) { var g = spread(); if (gap) zoomBy(g / gap); gap = g; return; }
    if (moved < 6) return;
    M.vy = dx * 0.008; M.vp = dy * 0.006;
    M.yaw += M.vy; M.pitch = tilt(M.pitch + M.vp);
    wake();
  });
  var up = function (e) {
    var tap = at[e.pointerId] && moved < 6 && e.type === 'pointerup' && Object.keys(at).length === 1;
    delete at[e.pointerId];
    gap = 0;
    M.held = Object.keys(at).length > 0;
    if (still()) M.vy = M.vp = 0;
    if (tap) choose(e.offsetX, e.offsetY);
    wake();
  };
  c.addEventListener('pointerup', up);
  c.addEventListener('pointercancel', up);
  c.addEventListener('wheel', function (e) { e.preventDefault(); zoomBy(Math.exp(-e.deltaY * 0.0016)); }, {passive: false});
  c.addEventListener('keydown', function (e) {
    var k = {ArrowLeft: [-0.15, 0], ArrowRight: [0.15, 0], ArrowUp: [0, 0.1], ArrowDown: [0, -0.1]}[e.key];
    if (k) { M.yaw += k[0]; M.pitch = tilt(M.pitch + k[1]); } else if (e.key === '+' || e.key === '=') zoomBy(1.2); else if (e.key === '-') zoomBy(1 / 1.2); else return;
    e.preventDefault();
    wake();
  });
}
// The nearest device under a tap, with room for a fingertip.
function choose(px, py) {
  var best = null, dist = 1e9;
  M.list.forEach(function (o) {
    if (!o.n && !arcs().length || !o.p) return;
    var d = Math.hypot(o.p.x - px, o.p.y - py) - o.r;
    if (d < 16 && d < dist) { dist = d; best = o; }
  });
  M.sel = !best ? null : best.d ? best.d.ieee : 'bridge';
  history.replaceState(null, '', best ? '#map/' + M.sel : '#map');
  markHist();
  S.at = location.hash; // so that nav() to where one was before is one again
  S.arg = M.sel;
  trail(S.at);
  R();
}
