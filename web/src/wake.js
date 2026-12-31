// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading a device that sleeps: the bridge asks once, then again whenever it
// hears the device, for a day. What is asked and what comes back stand facing
// each other, since the question here is who fell silent, and where.

BACK.wake = function () { return '#device/' + S.arg; };
TAB_OF.wake = 'devices';

var WK = {dev: '', doc: null, pick: {}};
var WK_MAX = 8;
// What the clusters have that somebody may want to know, in this order.
var WK_HAS = [[1026, 'Temperature'], [1029, 'Humidity'], [1027, 'Pressure'], [1024, 'Illuminance'], [1030, 'Occupancy'], [1280, 'ZoneStatus'], [257, 'LockState'],
  [513, 'LocalTemperature'], [513, 'OccupiedHeatingSetpoint'], [6, 'Power'], [8, 'Dimmer'], [258, 'CurrentPositionLiftPercentage'],
  [1, 'BatteryPercentage'], [1, 'BatteryVoltage'], [0, 'ModelId'], [0, 'SWBuildID']];

function wkFor(d) { return can('read_later') && d.sleepy && !own(d) && d.lamp == null; }
function wkUrl(ieee) { return '/api/devices/' + ieee + '/reads'; }
function wkName(a) { return ('wk.a.' + a) in BASE ? t('wk.a.' + a) : attrName(a); }
// The battery and the model are the device's, whichever key tells them.
function wkWhole(a) { return WK_HAS.some(function (h) { return h[0] < 2 && h[1] === a; }); }
// Another key's reading says whose it is.
function wkLabel(d, x) { return (d.eps.length > 1 && x.ep && !wkWhole(x.name) ? (keyName(d, x.ep) || t('mo.ep', {n: x.ep})) + t('sep') : '') + wkName(x.name); }
function wkValue(x) { return x.name === 'BatteryVoltage' ? num(x.value / (x.value > 100 ? 1000 : 1), 1) + '\u00a0V' : said(x.name, x.value); }
function wkOn() { return WK.doc && WK.doc.state === 'waiting'; }

function wkLoad() {
  var w = WK;
  return api('GET', wkUrl(w.dev)).then(function (r) {
    if (WK !== w || S.scr !== 'wake') return;
    if (r.ok) w.doc = r.data; else if (!w.doc) w.bad = errText(r);
    R();
  });
}
ENTER.wake = function () {
  WK = {dev: S.arg, doc: null, pick: {}};
  S.v['wk-own'] = '';
  loadDevices().then(R);
  wkLoad();
};
POLL.wake = [function () { return wkOn() || !WK.doc ? 1000 : 0; }, wkLoad];

// On the device's page: in sight while something of it is wanted, among the
// rest otherwise.
function wkRow(d, here) {
  return wkFor(d) && !d.reads === !here ? card(navRow(t('wk.t'), d.reads ? te('wk.is.', d.reads) : ' ', '#wake/' + d.ieee), 'm16') : '';
}

// ---- Choosing ------------------------------------------------------------------

// What one that was never read to the end has isn't known, but its battery and
// its model it can be asked for.
function wkChoices(d) {
  var out = [], eps = d.eps.length ? d.eps : [{id: 1}];
  WK_HAS.forEach(function (h) {
    eps.filter(function (e) { return takes(e, h[0]) || h[0] < 2 && !d.ready; }).slice(0, h[0] < 2 ? 1 : 9).forEach(function (e) { out.push({ep: e.id, name: h[1]}); });
  });
  return out;
}
function wkPicked() {
  var own = (S.v['wk-own'] || '').trim();
  return Object.keys(WK.pick).map(function (k) { var p = k.split('/'); return {ep: +p[0], name: p[1]}; }).concat(own ? [{name: own}] : []);
}
A.wkPick = function (v) { if (WK.pick[v]) delete WK.pick[v]; else WK.pick[v] = 1; WK.err = ''; };
function wkSend(what) {
  var w = WK;
  S.busy.wk = true;
  return api('POST', wkUrl(w.dev), {read: what}).then(function (r) {
    S.busy.wk = false;
    if (WK !== w) return R();
    if (r.ok) { w.doc = null; return wkLoad(); }
    if (r.error === 'unknown_attribute') w.err = t('wk.odd'); else fail(r);
    R();
  });
}
A.wkGo = function () { var w = wkPicked(); if (w.length && w.length <= WK_MAX) wkSend(w); };

function wkChoose(d) {
  var n = wkPicked().length, full = n >= WK_MAX, bad = WK.err || (n > WK_MAX ? t('wk.max', {n: WK_MAX}) : '');
  return '<p class="note">' + T('wk.how') + '</p>' + hd(t('wk.what')) + '<form data-f="wkGo">' + card(wkChoices(d).map(function (x) {
    var k = x.ep + '/' + x.name, on = !!WK.pick[k], v = val(d, x.ep, x.name), no = full && !on;
    return '<button type="button" class="r' + (no ? ' no' : '') + '" role="checkbox" aria-checked="' + on + '" data-a="wkPick" data-v="' + k + '"' + dis(no) + '><span class="tx"><span class="t1">' + esc(wkLabel(d, x)) + '</span>' +
      (no ? '<span class="t2">' + T('wk.max', {n: WK_MAX}) + '</span>' : v != null ? '<span class="t2">' + T('wk.last', {v: wkValue({name: x.name, value: v})}) + '</span>' : '') + '</span><span class="tck">' + ic('tick', 16) + '</span></button>';
  }).join(''), 't0') + card(mqField('wk-own', t('wk.own'), {ph: '0402/0000', max: 39, bad: !!bad}), 'm16') + errLine(bad) + (bad ? '' : '<p class="note">' + T('wk.ownT') + '</p>') +
    btn(S.busy.wk ? t('wk.going') : n ? tn('wk.go', n) : t('wk.first'), null, {type: 'submit', cls: 'mt', off: !n || n > WK_MAX || S.busy.wk}) + '</form>';
}

// ---- What came of it --------------------------------------------------------------

A.wkStop = function () {
  var w = WK;
  api('DELETE', wkUrl(w.dev)).then(function (r) {
    if (!r.ok) return fail(r);
    if (WK === w) { w.doc = {state: 'none'}; w.pick = {}; }
    loadDevices().then(R);
  });
};
A.wkAgain = function () { wkSend((WK.doc.items || []).map(function (x) { return {ep: x.ep, name: x.name}; })); };
A.wkOften = function () {
  var w = WK, on = w.doc.often == null;
  api('PATCH', wkUrl(w.dev), {often: on}).then(function (r) { if (!r.ok) fail(r); if (WK === w) wkLoad(); });
};

// Where it stands, by what the device did: [text, more, mark, its colour].
function wkIs(o) {
  var is = function (s) { return o.items.filter(function (x) { return x.state === s; }).length; };
  var got = is('value'), no = is('none'), dumb = is('silent'), left = is('waiting');
  if (o.state === 'done') return no + dumb ? ['wk.part', 'wk.partT', 'info', ''] : ['wk.done', '', 'tick', 'ok'];
  if (o.state === 'expired') return ['wk.over', o.got ? 'wk.muteT' : o.woke ? 'wk.missT' : 'wk.overT', 'bang', 'bad'];
  return dumb ? ['wk.mute', 'wk.muteT', 'bang', 'warn'] : got + no && left ? ['wk.more', 'wk.moreT', 'moon', ''] :
    o.woke && !o.got ? ['wk.miss', 'wk.missT', 'bang', 'warn'] : ['wk.sleep', 'wk.sleepT', 'moon', ''];
}
// Newest first. What the device never fetched is one line, however often; that
// it had a question goes without saying where its answer stands above.
function wkTalk(o) {
  var out = [], lost = 0, answered = false;
  o.log.forEach(function (x) {
    var top = out[out.length - 1];
    if (/value|none/.test(x.what)) answered = true;
    if (x.what === 'got' && answered) return;
    if (x.what === 'asked') {
      if (lost) { lost--; return; }
      answered = false;
    }
    if (x.what === 'lost') {
      lost++;
      if (top && top.what === 'lost') { top.n++; return; }
    }
    out.push({what: x.what, name: x.name, ago: x.ago, n: 1});
  });
  return out;
}
function wkLine(d, o, x) {
  var it = o.items.filter(function (i) { return i.name === x.name; })[0], nm = x.name ? wkName(x.name) : '';
  return x.what === 'lost' ? x.n > 1 ? t('wk.l.lostAll', {n: x.n}) : t('wk.l.lost') : x.what === 'value' && it && it.value != null ? nm + ' ' + wkValue(it) : t('wk.l.' + x.what, {what: nm});
}
function wkState(d, o) {
  var is = wkIs(o), h = card('<div class="cs now"><span class="tile' + (is[3] ? ' ' + is[3] : '') + '">' + ic(is[2], is[2] === 'tick' ? 22 : 26) + '</span><span class="tx" role="status"><span class="t1">' + T(is[0]) + '</span>' + (is[1] ? '<span class="t2">' + T(is[1]) + '</span>' : '') + '</span></div>', 'm16');
  h += card(o.items.map(function (x) {
    return x.state === 'value' ? row(wkLabel(d, x), x.value == null ? t('wk.r.value') : wkValue(x)) : row(wkLabel(d, x), t('wk.r.' + x.state), x.state === 'waiting' ? 'sub' : 'warn');
  }).join(''), 'm16');
  if (o.state === 'waiting') {
    h += card('<div class="r"><label class="tx" for="wk-often"><span class="t1">' + T('wk.often') + '</span><span class="t2">' + (o.often == null ? T('wk.oftenT') : T('wk.oftenOn', {t: Math.floor(o.often / 60) + ':' + ('0' + o.often % 60).slice(-2)})) + '</span></label>' + sw(o.often != null, 'wkOften', null, null, 'wk-often') + '</div>', 'm16');
  }
  var talk = wkTalk(o);
  if (talk.length) {
    h += hd(t('wk.log')) + '<div class="card t0 talk"><div class="who"><span>' + T('wk.bridge') + '</span><span class="el">' + esc(devName(d)) + '</span></div><ol>' + talk.map(function (x) {
      return '<li class="' + (/asked|lost/.test(x.what) ? '' : 'its') + (/lost|silent/.test(x.what) ? ' gone' : '') + '"><span>' + esc(wkLine(d, o, x)) + '</span><small>' + esc(x.ago < 3 ? t('justNow') : ago('wk.ago', x.ago)) + '</small></li>';
    }).join('') + '</ol></div>';
  }
  return h + (o.state === 'waiting' ? btn(t('wk.stop'), 'wkStop', {cls: 'b2 mt'}) : btn(t(S.busy.wk ? 'wk.going' : 'wk.again'), 'wkAgain', {cls: 'mt', off: S.busy.wk}) + btn(t('wk.else'), 'wkStop', {cls: 'b3'}));
}

V.wake = function () {
  var d = D.by[S.arg];
  if (!d) return D.ok ? goneV('devices') : wait(t('loading'));
  var h = head(t('wk.t'), devName(d)), o = WK.dev === S.arg && WK.doc;
  if (dvOff(d)) return h + zbOffCard();
  if (!o) return h + (WK.bad ? errLine(WK.bad) : card(skel(t('loading'), 3), 'm16'));
  return h + (o.state === 'none' ? wkChoose(d) : wkState(d, o));
};
