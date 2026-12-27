// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamps that a key on the wall cuts off from power (docs/circuits.md). The
// plate's key goes on as a wire and its lamps hang from it: in the list of
// devices, on a page of its own, and from the lamp's side as "Power from".

// Opened by itself, it belongs to its switch.
BACK.circuit = function () { return PATH[PATH.length - 2] || '#device/' + S.arg.split('-')[0]; };
TAB_OF.circuit = 'devices';

// The switch that feeds a lamp, if it is here and has that key.
function ciSource(d) {
  var k = d.fed && d.fed.dev && D.by[d.fed.dev];
  return k && epOf(k, d.fed.ep) ? k : null;
}
// 'off', 'waking', 'maybe' for one behind a switch the bridge doesn't know, or
// ''. What the key was just told counts before the bridge has confirmed it.
function ciState(d) {
  var k = ciSource(d), w = k && WANT[k.ieee + '/' + d.fed.ep + '/Power'];
  if (!k) return d.fed.plain && d.failed ? 'maybe' : '';
  if (w && w.until > S.now) return w.v ? d.power && 'waking' : 'off';
  return d.power || '';
}
function ciLamps(k, ep) { return D.list.filter(function (l) { return l.fed && l.fed.dev === k.ieee && l.fed.ep === ep; }); }
function ciOther(k, ep) { return (k.others || []).indexOf(ep) >= 0; }
function ciName(k, ep) { return keyName(k, ep) || devName(k); }
function ciHash(k, ep) { return '#circuit/' + k.ieee + '-' + ep; }
// A key that lamps can hang on; a lamp that can hang on one.
function ciKeys(d) { var k = kindOf(d); return own(d) || d.sleepy || d.fed || k !== 'switch' && k !== 'plug' ? [] : keysOf(d); }
function ciLamp(d) { return kindOf(d) === 'lamp' && !d.lan && !d.sleepy; }

// ---- The wire ------------------------------------------------------------------

function ciRow(l) {
  var ks = keysOf(l), s = powerOf(l), bad = mute(l);
  return '<div class="fl' + (s && !bad ? ' dark' : '') + '"><button type="button" class="lrb" data-a="nav" data-v="#device/' + l.ieee + '">' + devMark(l) + '<span class="tx"><span class="t1 el2"' + langAttr(devName(l)) + '>' + esc(devName(l)) + '</span><span class="t2' + (bad ? ' bad' : '') + '">' +
    esc(bad ? t('tr.failed') : lineOf(l)) + '</span></span>' + CHEV + '</button>' + (l.known && ks.length === 1 ? sw(val(l, ks[0].id, 'Power') === 1, 'key', l.ieee + '/' + ks[0].id, devName(l)) : '') + '</div>';
}
// What hangs on one key. solo: the key has no name beside its device's.
function ciWire(k, ep, solo) {
  var ls = ciLamps(k, ep), on = val(k, ep, 'Power') === 1, plain = ciOther(k, ep), nm = ciName(k, ep);
  if (!ls.length && !plain) return '';
  return '<div class="fw' + (on ? ' on' : '') + (solo ? ' solo' : '') + '" role="group" aria-label="' + T('ci.on', {key: nm}) + '">' + (solo ? '' : '<div class="fk"><i></i><span' + langAttr(nm) + '>' + esc(nm) + '</span></div>') + ls.map(ciRow).join('') +
    (plain ? '<div class="fl' + (on ? '' : ' dark') + '"><div class="lrb"><span class="tile dv' + (on ? ' lit' : '') + '">' + ic('d.lamp', 24) + '</span><span class="tx"><span class="t1">' + T('ci.plain') + '</span></span></div></div>' : '') + '</div>';
}
function ciWires(d) {
  var ks = ciKeys(d), h = ks.map(function (e) { return ciWire(d, e.id, ks.length < 2); }).join('');
  return h && '<div class="fed">' + h + '</div>';
}
// Hangs from its switch in the list, so it has no row of its own there. While
// Zigbee is off that switch rests, and a Bluetooth lamp goes on without it.
function ciHangs(d) {
  var k = d.fed && !zbOff() && ciSource(d);
  return !!k && ciKeys(k).some(function (e) { return e.id === d.fed.ep; });
}
function ciAny(d, f) { return D.list.some(function (l) { return l.fed && l.fed.dev === d.ieee && f(l); }); }

// ---- Telling it ------------------------------------------------------------------

// Switching a lamp on that has no power switches its key on, and with it all
// that hangs there: that is said, once.
function ciWake(d) {
  var k = ciSource(d);
  if (!k) return;
  WANT[k.ieee + '/' + d.fed.ep + '/Power'] = {v: 1, until: Date.now() + 12000};
  toast(t('ci.wakes', {key: ciName(k, d.fed.ep)}));
}
// Brightness and white of all of them. The key itself has neither, so what
// comes back is looked for on its lamps.
function ciWant(k, ep, attr, v) {
  ciLamps(k, ep).forEach(function (l) {
    keysOf(l).forEach(function (e) { if (takes(e, attr === 'CT' ? 768 : 8)) WANT[l.ieee + '/' + e.id + '/' + attr] = {v: v, until: Date.now() + 6000}; });
  });
}
I.ciSlide = function (v, el) {
  var p = el.getAttribute('data-v').split('/'), c = SLIDE[p[0]](+v, el);
  ciWant(D.by[p[1]], +p[2], c[2], c[3]);
  clearTimeout(S.slideT);
  S.slideT = setTimeout(function () { send(p[1], p[2], c[0], c[1]); }, 250);
};
A.ciWhite = function (v) {
  var p = v.split('/');
  ciWant(D.by[p[0]], +p[1], 'CT', +p[2]);
  send(p[0], p[1], 'CT', [+p[2]]);
};
// Says which key feeds a lamp, or that none does. At once, without a button.
function ciFeed(lamp, fed) {
  var d = D.by[lamp], was = d.fed;
  d.fed = fed || undefined;
  return api('PATCH', '/api/devices/' + lamp, {fed: fed}).then(function (r) {
    if (!r.ok) { if (D.by[lamp]) D.by[lamp].fed = was; fail(r); }
    return loadDevices().then(R);
  });
}
A.ciOthers = function (v) {
  var p = v.split('-'), d = D.by[p[0]], ep = +p[1], was = d.others || [];
  d.others = ciOther(d, ep) ? was.filter(function (e) { return e !== ep; }) : was.concat(ep);
  api('PATCH', '/api/devices/' + p[0], {others: d.others}).then(function (r) { if (!r.ok) { d.others = was; fail(r); R(); } });
};

// ---- One key's page ----------------------------------------------------------------

function ciAt() {
  var p = String(S.arg).split('-'), d = D.by[p[0]];
  return d && epOf(d, p[1]) ? {d: d, ep: +p[1]} : null;
}
ENTER.circuit = function () { loadDevices().then(R); loadRules().then(R); };
POLL.circuit = [1500, function () { return loadDevices(); }];
// What its lamps have in common, or that they differ.
function ciCommon(ls, attr) {
  var vs = [];
  ls.forEach(function (l) { keysOf(l).forEach(function (e) { var v = val(l, e.id, attr); if (v) vs.push(v); }); });
  return {v: vs[0], differ: vs.some(function (v) { return !same(attr, v, vs[0]); })};
}
V.circuit = function () {
  var c = ciAt();
  if (!c) return D.ok ? goneV('devices') : wait(t('loading'));
  var d = c.d, ep = c.ep, nm = ciName(d, ep), ls = ciLamps(d, ep), pw = val(d, ep, 'Power'), on = pw === 1, plain = ciOther(d, ep);
  var h = head(nm, keyName(d, ep) ? t('ci.leadOf', {d: devName(d)}) : t('ci.lead'));
  if (dvOff(d)) return h + zbOffCard();
  if (mute(d)) h += '<div class="alert" role="status"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('tr.failed') + '</b>' + T('tr.tip') + '</span></div>';
  var has = function (cl) { return ls.some(function (l) { return keysOf(l).some(function (e) { return takes(e, cl); }); }); };
  var p = '<div class="cs now"><span class="tile plt">' + plate([on], 42) + '</span><span class="tx"><span class="t1">' + esc(onOff(d, pw)) + '</span><span class="t2" role="status">' + esc(tellOf(d)) + '</span></span>' +
    '<button type="button" class="pwr" role="switch" aria-checked="' + on + '" data-a="key" data-v="' + d.ieee + '/' + ep + '" aria-label="' + esc(nm) + '">' + ic('power', 24) + '</button></div>';
  // A key that dims by itself is no wall switch; what it takes goes to it.
  if (has(8)) { var b = ciCommon(ls, 'Dimmer'); p += slider('dim', d, ep, t('bright'), b.v == null ? '—' : b.differ ? t('ci.differ') : t('u.pct', {n: pct(b.v)}), pct(b.v || 0), 1, 100); }
  if (has(768)) { var w = ciCommon(ls, 'CT'); p += slider('ct', d, ep, t('warmth'), !w.v ? '—' : w.differ ? t('ci.differ') : kelvin(w.v), 653 - (w.v || 300), 153, 500, 'var(--cct)', whites(d, epOf(d, ep), w.differ ? 0 : w.v)); }
  h += card(p.replace(/data-i="slide"/g, 'data-i="ciSlide"').replace(/data-a="white"/g, 'data-a="ciWhite"'), 'm16');
  if (ls.length && !on) h += '<p class="note">' + T('ci.held') + '</p>';
  if (!ls.length && !plain) h += '<div class="card empty m16"><span class="hero sm">' + ic('d.lamp', 32) + '</span><h2>' + T('ci.none') + '</h2><p class="lead">' + T('ci.noneLead') + '</p>' + btn(t('ci.add'), 'ciAdd') + '</div>';
  else h += hd(t('ci.lamps')) + card('<div class="fed on1">' + ciWire(d, ep, true) + '</div>' + link(t('ci.add'), 'ciAdd', null, '', ic('plus', 20)), 't0');
  h += card('<div class="r"><label class="tx" for="ci-o"><span class="t1">' + T('ci.others') + '</span><span class="t2">' + T('ci.othersT') + '</span></label>' + sw(plain, 'ciOthers', d.ieee + '-' + ep, null, 'ci-o') + '</div>', 'm16');
  linksOf().forEach(function (l) {
    var is = function (f) { return l.members.some(f); };
    if (is(function (m) { return m.dev === d.ieee && m.ep === ep; }) && is(function (m) { return ls.some(function (x) { return x.ieee === m.dev; }); })) h += '<p class="note">' + T('ci.link', {name: l.name || t('lkOne')}) + '</p>';
  });
  return h;
};

// Lamps to tick, those without a key first. They keep their places while it is
// open, so nothing moves under a finger.
A.ciAdd = function () {
  var had = {};
  D.list.forEach(function (d) { if (d.fed) had[d.ieee] = d.fed; });
  S.v['ci-q'] = '';
  S.sheet = {k: 'ciAdd', had: had, listen: 1, from: Date.now()};
};
SHEETS.ciAdd = function (sh) {
  var c = ciAt(), q = S.v['ci-q'] || '';
  if (!c) return '';
  var all = D.list.filter(ciLamp), l = all.filter(function (d) { return found(d, q); });
  var part = function (title, had) {
    var x = l.filter(function (d) { return !sh.had[d.ieee] === !had; });
    return x.length ? hd(t(title)) + card(x.map(function (d) {
      var k = ciSource(d), here = k === c.d && d.fed.ep === c.ep;
      return '<button type="button" class="r" role="checkbox" aria-checked="' + here + '" data-a="ciTick" data-v="' + d.ieee + '">' + devMark(d) + '<span class="tx"><span class="t1 el2"' + langAttr(devName(d)) + '>' + esc(devName(d)) + '</span><span class="t2">' +
        esc(k && !here ? t('ci.on', {key: fullName(k.ieee, d.fed.ep)}) : mute(d) ? t('tr.failed') : lineOf(d)) + '</span></span><span class="tck">' + ic('tick', 16) + '</span></button>';
    }).join(''), 't0') : '';
  };
  return sheetHead(t('ci.addT', {key: ciName(c.d, c.ep)}), t('ci.addL')) + (all.length > 7 || q ? finder('ci-q', t('findDev')) : '') + (l.length ? part('ci.free') + part('ci.taken', 1) : '<p class="wait">' + (q ? T('findNone', {q: q}) : T('ci.noLamps')) + '</p>') +
    '<div class="row2">' + btn(t('adDone'), 'close') + '</div>';
};
A.ciTick = function (id) {
  var c = ciAt(), d = D.by[id];
  if (!c || !d) return;
  // Taking it back puts it where it hung before.
  var is = function (f) { return !!f && f.dev === c.d.ieee && f.ep === c.ep; }, had = S.sheet.had[id];
  ciFeed(id, !is(d.fed) ? {dev: c.d.ieee, ep: c.ep} : had && !is(had) ? had : null);
};

// ---- On the pages of the switch and the lamp -------------------------------------------

function ciPart(d) {
  var ks = d.known ? ciKeys(d) : [];
  return ks.length ? hd(t(ks.length > 1 ? 'ci.each' : 'ci.feeds')) + card(ks.map(function (e) {
    var ls = ciLamps(d, e.id).map(devName).concat(ciOther(d, e.id) ? t('ci.plain') : []), nm = ks.length > 1 ? keyName(d, e.id) : '';
    return '<button type="button" class="r" data-a="nav" data-v="' + ciHash(d, e.id) + '"><span class="tx"><span class="t1 el2">' + esc(nm || ls.join(t('sep')) || t('ci.none')) + '</span>' + (nm ? '<span class="t2">' + esc(ls.join(t('sep')) || t('ci.none')) + '</span>' : '') + '</span>' + CHEV + '</button>';
  }).join(''), 't0') : '';
}
// Without power: why, and what happens when it is switched on all the same.
function ciAlert(d) {
  var k = ciSource(d), s = powerOf(d);
  if (!s || s === 'waking') return '';
  var others = k ? ciLamps(k, d.fed.ep).filter(function (l) { return l !== d; }).map(devName).concat(ciOther(k, d.fed.ep) ? t('ci.plain') : []) : [];
  return '<div class="box why" role="status">' + (k ? plate([0], 28) : ic('info', 22)) + '<span class="tx"><b>' + T('ci.' + s) + '</b>' + (!k ? T('ci.maybeT') : T(others.length ? 'ci.darkMore' : 'ci.dark', {key: fullName(k.ieee, d.fed.ep), others: others.join(t('sep'))}) + esc(t('gap')) + T('ci.held')) + '</span></div>';
}
function ciFrom(d) {
  var k = ciSource(d);
  if (!ciLamp(d) && !d.fed || zbOff()) return '';
  return hd(t('ci.from')) + card('<button type="button" class="r" data-a="ciPick" data-v="' + d.ieee + '"><span class="tx"><span class="t1 el2">' + esc(k ? fullName(k.ieee, d.fed.ep) : t(d.fed && d.fed.plain ? 'ci.else' : 'ci.always')) + '</span></span>' + CHEV + '</button>' +
    (k ? link(t('ci.show'), 'nav', ciHash(k, d.fed.ep)) : ''), 't0');
}
A.ciPick = function (id) {
  S.v['ci-q'] = '';
  S.sheet = {k: 'ciPick', dev: id, listen: 1, from: Date.now()};
};
SHEETS.ciPick = function (sh) {
  var d = D.by[sh.dev], q = S.v['ci-q'] || '', keys = [];
  if (!d) return '';
  D.list.forEach(function (k) { if (k !== d && k.known && found(k, q)) ciKeys(k).forEach(function (e) { keys.push([k, e.id]); }); });
  var one = function (on, v, pic, name, line) {
    return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="ciSet" data-v="' + v + '">' + pic + '<span class="tx"><span class="t1 el2">' + esc(name) + '</span>' + (line ? '<span class="t2">' + esc(line) + '</span>' : '') + '</span><span class="ring"></span></button>';
  };
  // The key somebody just pressed on the wall comes first: that is the quickest
  // way to say which one it is.
  var hit = function (x) { return D.ev.some(function (e) { return e.at > sh.from && e.dev === x[0].ieee && e.ep === x[1]; }); };
  keys.sort(function (a, b) { return hit(b) - hit(a); });
  return sheetHead(t('ci.pick', {name: devName(d)}), t('ci.pickL')) + '<div role="radiogroup" aria-labelledby="sh-t">' + card(one(!d.fed, '', '', t('ci.always')) + (d.lamp == null ? one(!!d.fed && !!d.fed.plain, 'plain', '', t('ci.else'), t('ci.elseT')) : ''), 'm16') +
    hd(t('ci.keys')) + finder('ci-q', t('findDev')) + (keys.length ? card(keys.map(function (x) {
      var k = x[0], nm = keyName(k, x[1]);
      return one(!!d.fed && d.fed.dev === k.ieee && d.fed.ep === x[1], k.ieee + '-' + x[1], devMark(k), nm || devName(k), nm ? devName(k) : '');
    }).join(''), 'm10') : '<p class="wait">' + (q ? T('findNone', {q: q}) : T('pkNone')) + '</p>') + '</div><div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};
A.ciSet = function (v) {
  var p = v.split('-'), id = S.sheet.dev;
  S.sheet = null;
  ciFeed(id, !v ? null : v === 'plain' ? {plain: true} : {dev: p[0], ep: +p[1]});
};
