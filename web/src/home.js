// SPDX-License-Identifier: GPL-3.0-or-later
//
// Smart Home (docs/smart-home.md): HomeKit or Matter, one of the two or
// neither, the code an app adds the bridge with, and which devices it shows
// there. What can be shown, and how much of the room each takes, is for the
// bridge to say: nothing here knows what either of them has a category for.

ICONS.house = [24, 2, '<path d="M3.500 11.500 12 4l8.500 7.500"/><path d="M6 9.800V20h12V9.800"/><path d="M10 20v-5.500h4V20"/>'];
ICONS.dash = [16, 2.4, '<path d="M4 8h8"/>'];
TAB_OF.smart = 'bridge';
BACK.smart = '#bridge';
BACK.shown = BACK.pairing = '#smart';
ASKS.hmPick = ASKS.hmSwitch = ASKS.hmOff = ASKS.hmUnpair = 1;

// ho: GET home. doc: GET home/devices, `of` which platform, and by: its devices
// by their address. o and was: what isn't shown, as chosen on the page and as it
// was when that began. flt, snap: what is listed, and by which choice. bad: the
// answer that wasn't one. pr: the pairing code, for as long as its page is open.
var HM = {at: 0, flt: 'all'}, HM_APP = {homekit: 'HomeKit', matter: 'Matter'};
var HM_SECT = {lamp: 'lamps', 'switch': 'switches', plug: 'switches', curtain: 'covers', climate: 'sensors', door: 'sensors', motion: 'sensors', water: 'sensors', alarm: 'sensors',
  light: 'sensors', plant: 'sensors', remote: 'remotes'};

// The platform that is on, '' without one.
function hmOn() { return HM.ho && HM.ho.platform !== 'off' ? HM.ho.platform : ''; }
function hmApp(p) { return t('hm.app.' + p); }
function hmLost() { return !!S.lostAt && Date.now() - S.lostAt > 5000; }
function hmLoad() { return api('GET', '/api/home').then(function (r) { if (r.ok) HM.ho = r.data; return r; }); }
// p: a platform that isn't on, which somebody is about to switch on.
function hmDocs(p) {
  return api('GET', '/api/home/devices' + (p ? '?for=' + p : '')).then(function (r) {
    HM.bad = r.ok ? null : r;
    if (!r.ok) return r;
    HM.doc = r.data;
    HM.of = p || hmOn();
    HM.at = Date.now();
    HM.all = [];
    HM.by = {};
    r.data.items.forEach(function (i) {
      var id = i.id.split('/'), d = HM.by[id[0]];
      if (!id[1]) HM.all.push(HM.by[i.id] = {id: i.id, n: i.n || 0, no: i.no || '', quiet: i.quiet || 0, keys: []});
      else if (d) d.keys.push({u: i.id, ep: +id[1], n: i.n || 0});
    });
    return r;
  });
}
// Both, for the platform that is on, when what is here is older than ms.
function hmHere(ms) {
  return hmLoad().then(function () {
    if (hmOn() && (HM.of !== hmOn() || Date.now() - HM.at >= ms)) return hmDocs();
  });
}

// ---- What is shown, and what it takes -----------------------------------------
//
// A unit is a device, or of one with several keys each key. A choice is the
// units that aren't shown.

function hmUnits(x) { return x.keys.length ? x.keys.map(function (k) { return k.u; }) : [x.id]; }
function hmIn(x, o) { return hmUnits(x).filter(function (u) { return !o[u]; }).length; }
function hmTakes(x, o) { return x.no || !hmIn(x, o) ? 0 : x.keys.reduce(function (n, k) { return n + (o[k.u] ? 0 : k.n); }, x.n); }
function hmUsed(o) { return HM.all.reduce(function (n, x) { return n + hmTakes(x, o); }, 0); }
function hmCount(o) { return HM.all.filter(function (x) { return !x.no && hmIn(x, o); }).length; }
function hmCopy(o) { var c = {}, k; for (k in o) c[k] = 1; return c; }
// From the bridge's list, and back: there a device whose keys are all out is out
// itself, or what else there is of it would stay. What isn't among the devices
// now stays in it as it was.
function hmOut() {
  var o = {};
  HM.doc.out.forEach(function (u) { o[u] = 1; });
  HM.all.forEach(function (x) { if (x.keys.length && o[x.id]) { delete o[x.id]; hmUnits(x).forEach(function (u) { o[u] = 1; }); } });
  return o;
}
function hmList(o) {
  o = hmCopy(o);
  HM.all.forEach(function (x) { if (x.keys.length && !hmIn(x, o)) { hmUnits(x).forEach(function (u) { delete o[u]; }); o[x.id] = 1; } });
  return Object.keys(o);
}
// What the page's choice changes: {unit: whether it goes}.
function hmDiff() {
  var ch = {}, k;
  for (k in HM.o) if (!HM.was[k]) ch[k] = true;
  for (k in HM.was) if (!HM.o[k]) ch[k] = false;
  return ch;
}
function hmDirty() { return !!HM.o && Object.keys(hmDiff()).length > 0; }
// Stores that, on top of what the bridge has at that moment: devices may have
// come and gone since the page was opened.
function hmStore(ch, p, tries) {
  return hmDocs(p).then(function (r) {
    if (!r.ok) return r;
    var was = hmOut(), o = hmCopy(was), u, body;
    for (u in ch) if (ch[u]) o[u] = 1; else delete o[u];
    if (HM.o) { HM.was = was; HM.o = o; }
    if (hmUsed(o) > HM.doc.max && hmUsed(o) > hmUsed(was)) return {ok: false, status: 409, error: 'limit'};
    body = {rev: HM.doc.rev, out: hmList(o)};
    if (p) body['for'] = p;
    return api('PUT', '/api/home/devices', body).then(function (r) {
      return !r.ok && r.error === 'changed' && tries !== 0 ? hmStore(ch, p, tries == null ? 2 : tries - 1) : r;
    });
  });
}
function hmErr(r) { return r.error === 'limit' ? t('hm.qFull', {max: HM.doc.max}) : errText(r); }
// One thing at once, on a page without a button to save.
function hmNow(ch) {
  S.busy.hm = true;
  return hmStore(ch).then(function (r) {
    if (!r.ok && r.status !== 401) toast(hmErr(r));
    return hmHere(0);
  }).then(function () { S.busy.hm = false; R(); });
}

// ---- The row on the Bridge tab, and the page behind it --------------------------

function hmRow(go2) {
  var h = HM.ho, bad = h && h.state === 'failed';
  return go2('house', t('hm.t'), !h ? '' : bad ? t('hm.failed') : hmOn() ? HM_APP[hmOn()] : t('ms.off'), '#smart', bad ? 'bad' : '');
}

ENTER.smart = function () { hmHere(0).then(R); };
POLL.smart = [3000, function () {
  var had = (HM.ho || {}).shown;
  return hmLoad().then(function () { return hmHere(HM.ho && HM.ho.shown !== had ? 0 : 15000); });
}];
V.smart = function () {
  var h = HM.ho, p = hmOn(), doc = p && HM.of === p && HM.doc, full = p && h.shown >= h.max, other = p === 'homekit' ? 'matter' : 'homekit';
  if (!h) return head(t('hm.t')) + card(skel(t('loading'), 3), 'm16');
  if (!p) {
    return head(t('hm.t'), t('hm.lead')) + card(row(t('hm.plat'), t('ms.off')), 'm16') + card(['homekit', 'matter'].filter(can).map(function (x) { return link(t('hm.on', {to: t('hm.pn.' + x)}), 'hmPick', x); }).join(''), 'm16') +
      '<p class="note">' + T('hm.offNote') + '</p>';
  }
  var more = card((can(other) ? link(t('hm.sw', {to: t('hm.pn.' + other)}), 'hmSwitch', other) : '') + link(t('hm.off', {ps: HM_APP[p]}), 'hmOff'), 'm16');
  if (h.state === 'failed') {
    return head(t('hm.t')) + '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('hm.failT', {ps: HM_APP[p]}) + '</b>' + te('hm.e.', h.error) + '</span></div>' + btn(t('restart'), 'restartAsk', {cls: 'mt'}) + more;
  }
  if (h.state !== 'on') return head(t('hm.t')) + alertW(t('hm.begins', {ps: HM_APP[p]}), 1) + more;
  return head(t('hm.t')) + (full ? '<div class="alert w wr"><span class="tx"><b>' + T('hm.fullT', {ps: HM_APP[p], max: h.max}) + '</b>' + T('hm.fullL') + '</span><button type="button" class="pill" data-a="nav" data-v="#shown">' + T('hm.fullGo') + '</button></div>' : '') +
    card(row(t('hm.plat'), t('hm.pn.' + p)) + navRow(t('hm.code'), hmPaired(p, h.paired), '#pairing') + navRow(t('hm.devs'), doc ? tn('hm.n', hmCount(hmOut())) : '', '#shown'), 'm16') +
    (doc ? card('<div class="r"><span class="tx t1">' + T('hm.auto') + '</span>' + sw(doc.auto && !full, 'hmAuto', doc.auto ? 'off' : 'on', t('hm.auto'), null, full || S.busy.hm) + '</div>', 'm16') +
      '<p class="note">' + T(doc.auto && !full ? 'hm.autoOn' : 'hm.autoOff', {app: hmApp(p)}) + '</p>' : '') + more;
};
function hmPaired(p, n) { return n ? p === 'matter' ? tn('hm.in', n) : t('hm.paired') : t('hm.unpaired'); }
A.hmAuto = function (v) {
  S.busy.hm = true;
  hmDocs().then(function (r) { return r.ok ? api('PUT', '/api/home/devices', {rev: HM.doc.rev, auto: v === 'on'}) : r; }).then(function (r) {
    if (!r.ok) fail(r);
    return hmHere(0);
  }).then(function () { S.busy.hm = false; R(); });
};
A.hmPick = function (p) { nav('#shown/' + p); };
// To the other one: with the same choice, unless it has no room for that, which
// is seen to before the restart.
A.hmSwitch = function (p) {
  if (S.busy.hm) return;
  S.busy.hm = true;
  hmDocs(p).then(function (r) {
    S.busy.hm = false;
    if (S.scr !== 'smart' || S.sheet) return;
    if (!r.ok) return fail(r);
    if (HM.doc.first || hmUsed(hmOut()) > HM.doc.max) return nav('#shown/' + p);
    S.sheet = {k: 'hmOn', to: p, n: hmCount(hmOut())};
    R();
  });
};
A.hmOff = function () { ask(t('hm.offT', {ps: HM_APP[hmOn()]}), t('hm.offLead', {app: hmApp(hmOn()), name: bridgeName()}), t('hm.offGo'), 'hmOffGo'); };
A.hmOffGo = function () { hmPut('off', '#smart'); };
// The platform, which takes a restart.
function hmPut(p, then) {
  var sh = S.sheet, p2 = HM_APP[p];
  S.busy.ask = true;
  return (sh.ch ? hmStore(sh.ch, p) : Promise.resolve({ok: true})).then(function (r) { return r.ok ? api('PUT', '/api/home', {platform: p}) : r; }).then(function (r) {
    S.busy.ask = false;
    if (!r.ok) sh.err = hmErr(r);
    else {
      HM = {at: 0, flt: 'all'};
      if (r.data.restart) waitRestart(p2 ? t('hm.wait', {ps: p2}) : t('waitRestart'), then); else { S.sheet = null; nav(then); }
    }
    R();
  });
}
// Before it is on, and before it is the other one.
SHEETS.hmOn = function (sh) {
  var from = hmOn(), v = {ps: HM_APP[sh.to], app: from && hmApp(from), name: bridgeName()};
  return sheetHead(t(from ? 'hm.swT' : 'hm.onT', v), t(from ? 'hm.swLead' : 'hm.onLead', v)) + (sh.n ? '<p class="note">' + Tn('hm.then', sh.n, {app: hmApp(sh.to)}) + '</p>' : '') + errLine(sh.err) +
    btn(t(from ? 'hm.swGo' : 'hm.onGo'), 'hmOnGo', {off: S.busy.ask}) + btn(t('cancel'), 'close', {cls: 'b3', off: S.busy.ask});
};
A.hmOnGo = function () { hmPut(S.sheet.to, '#pairing'); };

// ---- Choosing the devices --------------------------------------------------------

// The platform that is to be switched on with this choice, if any.
function hmTo() { return S.arg && S.arg !== hmOn() ? S.arg : ''; }
LEAVE.shown = function (to) { if (!LOGIN_SCREENS[to] && to !== 'offline') HM.o = null; };
ENTER.shown = function (p) {
  if (p && !HM_APP[p]) { S.arg = p = null; }
  // Back from signing in, or from a bridge that was away: the ticks are still there.
  if (!HM.o || HM['for'] !== p) { HM.doc = HM.o = null; HM['for'] = p; HM.flt = 'all'; S.v['hm-q'] = ''; }
  hmBegin().then(R);
};
function hmBegin() {
  return hmLoad().then(function () { return Promise.all([loadDevices(), hmDocs(hmTo())]); }).then(function () {
    if (HM.doc && !HM.o && S.scr === 'shown') { HM.was = hmOut(); HM.o = hmCopy(HM.was); }
  });
}
POLL.shown = [4000, function () { return HM.o ? Promise.all([hmLoad(), loadDevices()]) : hmBegin(); }];

function hmDev(x) { return D.by[x.id]; }
function hmKey(x, k) { return keyName(hmDev(x), k.ep) || t('keyN', {n: k.ep}); }
// The lamps that hang on a device's keys, as in the list of devices: each
// there, unless one of the two can't be shown.
function hmFeeder(x) {
  var f = (hmDev(x) || {}).fed, k = f && HM.by[f.dev];
  return k && k !== x && !k.no && hmDev(k) && !hmDev(k).fed ? k : null;
}
function hmFeeds(x) { return HM.all.filter(function (l) { return !l.no && hmDev(l) && hmFeeder(l) === x; }); }
function hmTree(x) { return [x].concat(hmFeeds(x)); }
function hmUnder(xs) { return xs.reduce(function (us, x) { return hmTree(x).reduce(function (l, y) { return l.concat(hmUnits(y)); }, us); }, []); }
// What is listed: by section, [[its name, its devices]]. By what was ticked when
// the filter was chosen, or a row would leave the moment it is ticked.
function hmListed() {
  var q = (S.v['hm-q'] || '').trim(), by = {}, o = HM.snap;
  HM.all.forEach(function (x) {
    if (x.no || !hmDev(x) || hmFeeder(x)) return;
    var all = hmTree(x);
    if (q && !all.some(function (y) { return found(hmDev(y), q); })) return;
    if (HM.flt !== 'all' && !all.some(function (y) { var n = hmIn(y, o); return HM.flt === 'in' ? n > 0 : n < hmUnits(y).length; })) return;
    var s = HM_SECT[kindOf(hmDev(x))] || 'others';
    (by[s] = by[s] || []).push(x);
  });
  return ['lamps', 'switches', 'covers', 'sensors', 'remotes', 'others'].filter(function (s) { return by[s]; }).map(function (s) {
    return [s, by[s].sort(function (a, b) { return byText(devName(hmDev(a)), devName(hmDev(b))); })];
  });
}
// What saving does to a unit. With a choice nobody made before there is nothing to say.
function hmPend(u) { return HM.doc.first || !HM.was[u] === !HM.o[u] ? '' : HM.o[u] ? 'rm' : 'add'; }
function hmGoes(p) { return p === 'rm' && HM.ho.paired && !hmTo() ? ' bad' : ''; }

function hmTck(mixed) { return '<span class="tck">' + ic(mixed ? 'dash' : 'tick', 16) + '</span>'; }
function hmBtn(x) {
  var d = hmDev(x), p = x.keys.length ? '' : hmPend(x.id), m = Math.round(x.quiet / 30), ago = x.quiet >= 60 ? tn('hm.mon', m) : tn('hm.day', x.quiet);
  var h = (kindOf(d) === 'switch' ? '<span class="tile plt">' + plate(keysOf(d).map(function () { return false; }), 42) : '<span class="tile dv">' + ic('d.' + kindOf(d), 24)) + '</span><span class="tx"><span class="t1 el"' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</span>' +
    (p ? '<span class="t2' + hmGoes(p) + '">' + T(p === 'rm' ? 'hm.pRm' : 'hm.pAdd') + '</span>' : x.quiet ? '<span class="t2">' + T(HM.doc.first && HM.o[x.id] ? 'hm.quietOff' : 'hm.quiet', {t: ago}) + '</span>' : '') + '</span>';
  // One with keys has no tick of its own: its plate has one for each.
  return x.keys.length ? '<div class="lrb">' + h + '</div>' : '<button type="button" class="lrb" role="checkbox" aria-checked="' + !HM.o[x.id] + '" data-a="hmTick" data-v="' + x.id + '">' + h + hmTck() + '</button>';
}
function hmPlate(x) {
  return '<div class="plate sm hks n' + Math.min(4, x.keys.length) + '" role="group" aria-label="' + T('hm.keysOf', {name: devName(hmDev(x))}) + '">' + x.keys.map(function (k) {
    var p = hmPend(k.u), nm = hmKey(x, k);
    return '<button type="button" class="hk" role="checkbox" aria-checked="' + !HM.o[k.u] + '" data-a="hmTick" data-v="' + k.u + '">' + hmTck() + '<span class="nm"' + langAttr(nm) + '>' + esc(nm) + '</span>' +
      (p ? '<span class="so' + hmGoes(p) + '">' + T(p === 'rm' ? 'hm.kRm' : 'hm.kAdd') + '</span>' : '') + '</button>';
  }).join('') + '</div>';
}
function hmWires(x) {
  var ls = hmFeeds(x), ks = keysOf(hmDev(x)), h = '';
  (ks.length > 1 ? ks : [null]).forEach(function (e) {
    var on = ls.filter(function (l) { return !e || hmDev(l).fed.ep === e.id; });
    if (on.length) h += '<div class="fw' + (e ? '' : ' solo') + '">' + (e ? '<div class="fk"><i></i>' + esc(keyName(hmDev(x), e.id)) + '</div>' : '') + on.map(function (l) { return '<div class="fl">' + hmBtn(l) + '</div>'; }).join('') + '</div>';
  });
  return h && '<div class="fed">' + h + '</div>';
}
function hmDevRow(x, full) { return '<div class="r lr hp' + (full ? ' full' : '') + '" data-k="' + x.id + '">' + hmBtn(x) + (x.keys.length ? hmPlate(x) : '') + hmWires(x) + '</div>'; }
// A heading whose tick is for all that is listed below it.
function hmHead(key, label, xs, full, cls) {
  var us = hmUnder(xs), n = us.filter(function (u) { return !HM.o[u]; }).length, mixed = n && n < us.length;
  return '<button type="button" class="hg' + (cls || '') + (full ? ' full' : '') + '" role="checkbox" aria-checked="' + (mixed ? 'mixed' : n > 0) + '" data-a="hmAll" data-v="' + key + '" aria-label="' + T('hm.allOf', {what: label}) + '"><span>' + esc(label) + '</span>' + hmTck(mixed) + '</button>';
}
// Those that can't be chosen say why.
function hmNot(app) {
  var q = (S.v['hm-q'] || '').trim(), ps = HM_APP[S.arg || hmOn()], h = '';
  if (HM.flt === 'in') return '';
  ['wait', 'no'].forEach(function (s) {
    var xs = HM.all.filter(function (x) { return x.no && (x.no === 'wait') === (s === 'wait') && hmDev(x) && (!q || found(hmDev(x), q)); });
    if (xs.length) h += hd(t(s === 'wait' ? 'hm.secWait' : 'hm.secNo', {app: app})) + card(xs.map(function (x) {
      var d = hmDev(x);
      return '<div class="r no"><span class="tile dv">' + ic('d.' + kindOf(d), 24) + '</span><span class="tx"><span class="t1 el"' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</span><span class="t2">' + hmWhy(x, d, ps) + '</span></span></div>';
    }).join(''), 't0');
  });
  return h;
}
function hmWhy(x, d, ps) { return x.no === 'kind' ? T('hm.noKind', {ps: ps, kind: t('kind.' + kindOf(d)).toLowerCase()}) : T(x.no === 'wait' ? 'hm.noWait' : 'hm.noNone'); }

V.shown = function () {
  var p = S.arg || hmOn() || 'homekit', app = hmApp(p), h = head(t('hm.devs'), t('hm.pick', {app: app}));
  if (!HM.o || !HM.doc) {
    if (HM.bad && (hmLost() || HM.bad.status)) return h + '<div class="card empty m16"><span class="hero badc">' + ic('bang', 36) + '</span><h2>' + T('hm.badT') + '</h2><p class="lead">' + esc(HM.bad.status ? errText(HM.bad) : t('hm.badL')) + '</p></div>';
    return h + card(skel(t('loading'), 5), 'm16');
  }
  if (!HM.all.length) {
    return h + '<div class="card empty m16"><span class="hero sm">' + ic('house', 32) + '</span><h2>' + T('dvNone') + '</h2><p class="lead">' + T('hm.empty', {app: app}) + '</p>' + btn(t('addDev'), 'nav', {v: '#add', cls: 'b2'}) + '</div>' + hmDock();
  }
  var can = HM.all.filter(function (x) { return !x.no && hmDev(x); }), many = can.length > 8, secs = hmListed(), q = (S.v['hm-q'] || '').trim(), full = hmUsed(HM.o) >= HM.doc.max;
  var all = secs.reduce(function (l, s) { return l.concat(s[1]); }, []), n = can.filter(function (x) { return hmIn(x, HM.o); }).length, not = hmNot(app);
  if (can.some(function (x) { return dvOff(hmDev(x)); })) h += '<div class="box">' + T(rpMode() ? 'hm.rpOff' : 'hm.zbOff', {app: app}) + '</div>';
  if (many) {
    h += finder('hm-q', t('findDev')) + '<div class="seg" role="group" aria-label="' + T('hm.list') + '">' + [['all', t('hm.fAll')], ['in', t('hm.fIn', {n: n})], ['out', t('hm.fOut', {n: can.length - n})]].map(function (f) {
      return '<button type="button" data-a="hmFlt" data-v="' + f[0] + '" aria-pressed="' + (HM.flt === f[0]) + '">' + esc(f[1]) + '</button>';
    }).join('') + '</div>';
  }
  if (all.length) {
    h += hmHead('*', HM.flt !== 'all' || q ? tn('hm.these', all.reduce(function (a, x) { return a + hmTree(x).length; }, 0)) : t('hm.every'), all, full, ' top1');
    if (!many) h += card(all.map(function (x) { return hmDevRow(x, full); }).join(''), 't0');
    else secs.forEach(function (s) {
      h += (s[1].length > 1 ? hmHead(s[0], t('hm.sec.' + s[0]), s[1], full) : hd(t('hm.sec.' + s[0]))) + card(s[1].map(function (x) { return hmDevRow(x, full); }).join(''), 't0');
    });
  } else if (q) h += not ? '' : '<p class="wait">' + T('findNone', {q: q}) + '</p>';
  else if (HM.flt !== 'all') h += '<p class="note m16">' + T(HM.flt === 'out' ? 'hm.noneOut' : 'hm.noneIn') + '</p>';
  return h + not + hmDock();
};
// How many, what saving changes, and the one button, where the thumb is.
function hmDock() {
  var p = S.arg || hmOn(), n = hmUsed(HM.o), max = HM.doc.max, over = n - max, ch = hmDiff(), first = HM.doc.first, parts = [], lost = hmLost(), to = hmTo(), busy = S.busy.hm, any = Object.keys(ch).length;
  // Devices and keys apart: a key that goes leaves its switch among the devices shown.
  [[false, 'hm.qAdd'], [true, 'hm.qRm']].forEach(function (k) {
    var us = Object.keys(ch).filter(function (u) { return ch[u] === k[0]; }), ks = us.filter(function (u) { return u.indexOf('/') > 0; }).length, w = [];
    if (us.length > ks) w.push(tn('hm.qDev', us.length - ks));
    if (ks) w.push(tn('hm.qKey', ks));
    if (us.length && !first) parts.push(t(k[0] ? 'hm.qRm' : 'hm.qAdd', {what: w.join(t('hm.qAnd'))}));
  });
  var q = lost ? T('hm.qLost') : over > 0 ? '<span class="bad">' + T('hm.qOver', {ps: HM_APP[p], max: max, n: over}) + '</span>' : !over ? '<span class="warn">' + T('hm.qFull', {max: max}) + '</span>' :
    p === 'matter' ? T('hm.qParts', {n: n, max: max}) : Tn('hm.q', n, {max: max});
  if (parts.length && over <= 0 && !lost) q += '<span class="nx">' + T('hm.qAfter', {what: parts.join(t('hm.qJoin'))}) + '</span>';
  return '<div class="grow"></div><div class="dock"><div class="hq" role="status">' + q + '<span class="gau' + (over > 0 ? ' bad' : !over ? ' warn' : '') + '"><i style="width:' + Math.min(100, Math.round(n / max * 100)) + '%"></i></span></div>' + errLine(HM.err) +
    btn(busy ? t('saving') : over > 0 ? t('hm.untick', {n: over}) : to ? t('hm.next') : any || first ? t('save') : t('hm.same'), 'hmGo', {off: busy || over > 0 || lost || !to && !any && !first}) + '</div>';
}
// The limit stops a tick, not the saving.
function hmTry(o, all) {
  var now = hmUsed(HM.o), then = hmUsed(o), max = HM.doc.max;
  if (then > max && then > now) return toast(all ? t('hm.room', {n: Math.max(0, max - now)}) : t('hm.stopAt', {max: max}));
  HM.o = o;
  HM.err = '';
}
function hmFlip(us, all) {
  var o = hmCopy(HM.o), on = us.every(function (u) { return !o[u]; });
  // Where nothing more fits, a heading with some of its own ticked lets go of them.
  if (all && hmUsed(HM.o) >= HM.doc.max && us.some(function (u) { return !o[u]; })) on = true;
  us.forEach(function (u) { if (on) o[u] = 1; else delete o[u]; });
  hmTry(o, all);
}
A.hmTick = function (u) { hmFlip([u]); };
A.hmAll = function (key) { hmFlip(hmUnder(hmListed().reduce(function (l, s) { return key === '*' || key === s[0] ? l.concat(s[1]) : l; }, [])), true); };
A.hmFlt = function (f) { HM.flt = f; HM.snap = hmCopy(HM.o); };
A.hmGo = function () {
  var ch = hmDiff(), gone = Object.keys(ch).filter(function (u) { return ch[u]; });
  if (hmTo()) S.sheet = {k: 'hmOn', to: hmTo(), n: hmCount(HM.o), ch: ch};
  else if (gone.length && HM.ho.paired) S.sheet = {k: 'hmStop', us: gone};
  else hmSave();
};
function hmSave() {
  S.busy.hm = true;
  HM.err = '';
  hmStore(hmDiff()).then(function (r) {
    S.busy.hm = false;
    if (!r.ok) HM.err = r.error === 'limit' ? '' : t('hm.notSaved', {why: errText(r)});
    else {
      HM.o = null;
      toast(t('saved'));
      if (S.scr === 'shown') up('#smart');
    }
    R();
  });
}
// Only when something leaves an app that is paired: what goes with it, once.
function hmUnitName(u) {
  var id = u.split('/'), d = D.by[id[0]];
  return d ? id[1] ? t('ofDev', {k: keyName(d, +id[1]), d: devName(d)}) : devName(d) : t('gone');
}
SHEETS.hmStop = function (sh) {
  var us = sh.us, one = us.length === 1, some = us.slice(0, us.length > 6 ? 5 : 6), app = hmApp(hmOn() || 'homekit');
  return sheetHead(one ? t('hm.oneT', {name: hmUnitName(us[0])}) : t('hm.manyT', {n: us.length}), t(one ? 'hm.oneL' : 'hm.manyL', {app: app})) +
    (one ? '' : '<div class="card names">' + some.map(function (u) { return '<div>' + esc(hmUnitName(u)) + '</div>'; }).join('') + (us.length > some.length ? '<div class="more">' + T('hm.others', {n: us.length - some.length}) + '</div>' : '') + '</div>') +
    '<p class="note">' + T('hm.stopKeep') + '</p><div class="row2 lng">' + btn(t('cancel'), 'close', {cls: 'b2'}) + btn(t('hm.stopGo'), 'hmStopGo', {cls: 'bred'}) + '</div>';
};
A.hmStopGo = function () {
  var sh = S.sheet, ch = {};
  S.sheet = null;
  if (!sh.one) return hmSave();
  ch[sh.us[0]] = true;
  hmNow(ch);
};

// ---- On a device's own page, and after devices were added ---------------------------

function hmPart(d) {
  var p = hmOn(), x = p && HM.of === p && HM.by[d.ieee], o = x && hmOut(), app = p && hmApp(p), kind = t('kind.' + kindOf(d));
  if (!x) return '';
  if (x.no) return hd(t('hm.inApp', {app: app})) + '<div class="box t0">' + hmWhy(x, d, HM_APP[p]) + (x.no === 'wait' ? '' : ' ' + T('hm.noStill')) + '</div>';
  return hd(t('hm.inApp', {app: app})) + card((x.keys.length ? x.keys : [{u: x.id, n: x.n}]).map(function (k) {
    var on = !o[k.u], nm = k.ep ? hmKey(x, k) : t('hm.show', {app: app}), c = hmCopy(o);
    delete c[k.u];
    var stuck = !on && hmUsed(c) > HM.doc.max;
    return '<div class="r"><span class="tx"><span class="t1"' + langAttr(nm) + '>' + esc(nm) + '</span>' + (stuck ? '<span class="t2">' + T('hm.stuck', {max: HM.doc.max}) + '</span>' : k.ep ? '' : '<span class="t2">' + T('hm.cat', {kind: kind}) + '</span>') + '</span>' +
      sw(on, 'hmDev', k.u, nm, null, stuck || S.busy.hm) + '</div>';
  }).join(''), 't0') + (x.keys.length ? '<p class="note">' + T('hm.keysNote', {app: app}) + '</p>' : '');
}
A.hmDev = function (u) {
  var ch = {};
  ch[u] = !hmOut()[u];
  if (ch[u] && HM.ho.paired) S.sheet = {k: 'hmStop', us: [u], one: true}; else hmNow(ch);
};
// What removing a device takes with it.
function hmRm(id) { var x = hmOn() && HM.of === hmOn() && HM.by[id]; return x && !x.no && hmIn(x, hmOut()) ? ' ' + t('hm.rm', {app: hmApp(hmOn())}) : ''; }
// One tick for all that were just added. They show up by themselves, once they have
// their names.
function hmNew(ids) {
  if (!hmOn() || HM.of !== hmOn()) return [];
  return ids.map(function (id) { return HM.by[id]; }).filter(function (x) { return x && !x.no; });
}
function hmAlso(ids) {
  var xs = hmNew(ids), o = xs.length && hmOut(), on = xs.some(function (x) { return hmIn(x, o); });
  return xs.length ? card('<button type="button" class="r" role="checkbox" aria-checked="' + on + '" data-a="hmAlso" data-v="' + xs.map(function (x) { return x.id; }).join() + '"' + dis(S.busy.hm) + '><span class="tx"><span class="t1">' + T('hm.also', {app: hmApp(hmOn())}) + '</span><span class="t2">' +
    (on ? Tn('hm.alsoOn', xs.length) : T('hm.alsoOff')) + '</span></span>' + hmTck() + '</button>', 'm16') : '';
}
A.hmAlso = function (v) {
  var xs = hmNew(v.split(',')), o = hmOut(), on = xs.some(function (x) { return hmIn(x, o); }), ch = {};
  xs.forEach(function (x) { hmUnits(x).forEach(function (u) { ch[u] = on; }); });
  hmNow(ch);
};

// ---- The pairing code ---------------------------------------------------------------

// Who sees the code can use it, and with Matter asking for it lets apps in: so it is
// asked for while somebody looks, and not kept.
LEAVE.pairing = function () { HM.pr = null; };
ENTER.pairing = function () { HM.pr = null; hmPair().then(R); };
POLL.pairing = [function () { return HM.pr ? 5000 : 2000; }, function () { return document.hidden ? hmLoad() : hmPair(); }];
function hmPair() {
  return hmLoad().then(function (r) {
    if (!r.ok || S.scr !== 'pairing') return;
    if (!hmOn() || HM.ho.state === 'failed') return up('#smart');
    if (HM.ho.state === 'on') return api('GET', '/api/home/pairing').then(function (r) { if (r.ok && S.scr === 'pairing') HM.pr = r.data; else if (r.status && !r.ok) fail(r); });
  });
}
// Rows of a picture, a bit for each module, in whole bytes.
function hmBit(q) {
  var bin = atob(q.modules), rb = Math.ceil(q.size / 8);
  return function (x, y) { return (bin.charCodeAt(y * rb + (x >> 3)) >> (7 - (x & 7))) & 1; };
}
// The white around it is part of the code: four modules, or a camera may miss it.
function hmQr(q) {
  var n = q.size, bit = hmBit(q), d = '', x, y, s;
  for (y = 0; y < n; y++) for (x = 0; x < n;) {
    for (s = x; x < n && bit(x, y);) x++;
    if (x > s) d += 'M' + s + ' ' + y + 'h' + (x - s) + 'v1h' + (s - x) + 'z'; else x++;
  }
  return '<svg class="qr" viewBox="-4 -4 ' + (n + 8) + ' ' + (n + 8) + '" role="img" aria-label="' + T('hm.qr') + '" shape-rendering="crispEdges"><path d="' + d + '" fill="#000"/></svg>';
}
V.pairing = function () {
  var c = HM.pr, p = c ? c.platform : hmOn(), h = head(t('hm.code'), p ? HM.ho.paired ? te('hm.pairMore.', p) : te('hm.pair.', p) : '');
  if (!c) return h + (HM.ho && HM.ho.state === 'starting' ? alertW(t('hm.begins', {ps: HM_APP[p]}), 1) : '') + card(skel(t('loading'), 2), 'm16');
  h += c.paired ? '<div class="alert g" role="status">' + ic('tick', 20) + '<span>' + esc(hmPaired(p, c.paired)) + '</span></div>' : '';
  h += card('<div class="code"><small>' + T('hm.codeOf.' + p) + '</small><b translate="no">' + esc(c.code) + '</b><button type="button" class="tl" data-a="hmCopy">' + copyLabel('code', T('hm.copy')) + '</button></div>', 'm16');
  // On the phone that is to add it there is nothing to scan with.
  if (p === 'homekit' && !c.paired && hsKind() === 'ios') h += '<a class="b mt" href="' + esc(c.uri) + '">' + T('hm.open') + '</a>';
  if (c.qr && c.qr.size) h += hmQr(c.qr);
  h += '<div class="m24">' + steps(tl('hm.steps.' + p, {name: bridgeName()})) + '</div><p class="note">' + T('hm.uncert') + '</p>';
  if (c.apps && c.apps.length) {
    h += hd(t('hm.apps')) + card(c.apps.map(function (a) {
      var n = hmVendor(a.vendor);
      return '<div class="r"><span class="tx"><span class="t1">' + esc(n) + '</span>' + (a.name && a.name !== n ? '<span class="t2">' + esc(a.name) + '</span>' : '') + '</span><button type="button" class="tl bd" data-a="hmUnpair1" data-v="' + a.id + '" aria-label="' + T('hm.unpairT1', {app: n}) + '">' + T('remove') + '</button></div>';
    }).join(''), 't0') + (c.apps.some(function (a) { return a.vendor === 4996; }) ? '<p class="note">' + T('hm.twice') + '</p>' : '');
  }
  return h + (c.paired ? card(link(t('hm.unpair'), 'hmUnpair', null, 'bd'), 'm24') : '');
};
// Matter's numbers for who makes an app.
var HM_VENDOR = {24582: 'Google Home', 4631: 'Alexa', 4362: 'SmartThings', 4939: 'Home Assistant'};
function hmVendor(v) { return v === 4937 ? t('hm.v.apple') : v === 4996 ? t('hm.v.devices') : HM_VENDOR[v] || t('hm.v.other', {id: hex4(v)}); }
A.hmCopy = function () { if (HM.pr) copyText(HM.pr.code, 'code'); };
A.hmUnpair1 = function (id) {
  var a = HM.pr.apps.filter(function (x) { return x.id === +id; })[0], n = a && hmVendor(a.vendor);
  if (!a) return;
  ask(t('hm.unpairT1', {app: n}), t('hm.unpairL', {app: n, name: bridgeName()}), t('remove'), 'hmUnpairGo', true);
  S.sheet.id = a.id;
};
A.hmUnpair = function () {
  var hk = HM.pr.platform === 'homekit';
  ask(t('hm.unpairT'), t('hm.unpairL', {app: t(hk ? 'hm.app.homekit' : 'hm.everyApp'), name: bridgeName()}) + (hk ? ' ' + t('hm.unpairR') : ''), t('hm.unpairGo'), 'hmUnpairGo', true);
};
A.hmUnpairGo = function () {
  var sh = S.sheet;
  S.busy.ask = true;
  api('DELETE', '/api/home/pairing' + (sh.id ? '/' + sh.id : '')).then(function (r) {
    S.busy.ask = false;
    if (!r.ok) sh.err = errText(r);
    else if (r.data.restart) waitRestart(t('waitRestart'), '#pairing');
    else { S.sheet = null; toast(t('hm.unpaired')); hmPair().then(R); }
    R();
  });
};
