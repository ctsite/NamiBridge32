// SPDX-License-Identifier: GPL-3.0-or-later
//
// How one device's values go out over MQTT: which are also sent alone, under
// what name, and whether the server keeps the last one. A row shows the end
// of the topic as it is, since that is what has to match on the other side.
// Below them, what to send to it. Every line can be copied whole.

BACK.topics = function () { return '#device/' + S.arg; };
TAB_OF.topics = 'devices';

// Sent alone unless a device says otherwise, and as what (nb_topics.c).
var TP_ALWAYS = {Contact: 'Contact', ZoneStatusChange: 'Contact', Temperature: 'Temperature', Humidity: 'Humidity', Illuminance: 'Illuminance', BatteryPercentage: 'BatteryPercentage'};

function tpWay(d, a) {
  var own = d.mqtt && d.mqtt.alone && d.mqtt.alone[a], def = TP_ALWAYS[a];
  if (own === false || !own && !def) return null;
  return {name: own && own.name || def || a, keep: !(own && own.retain === false)};
}
// What it has said so far, and what is set for it.
function tpAttrs(d) {
  var out = [], add = function (a) { if (out.indexOf(a) < 0) out.push(a); };
  Object.keys(TP_ALWAYS).forEach(function (a) {
    if (anyVal(d, a) != null || a === 'BatteryPercentage' && d.battery != null || a === 'ZoneStatusChange' && d.eps.some(function (e) { return takes(e, 1280); })) add(a);
  });
  d.eps.forEach(function (e) { Object.keys(e.values || {}).forEach(function (a) { if (/^[A-Za-z]\w{0,31}$/.test(a)) add(a); }); });
  Object.keys(d.mqtt && d.mqtt.alone || {}).forEach(add);
  return out;
}
function tpLevel(name) { return name.replace(/[+# ]/g, '_'); }
function tpBase(d, name) { return 'tele/' + (S.mqTopic || '…') + '/' + (name || d.name ? tpLevel(name || d.name) : nodeHex(d).replace('0x', '')) + '/'; }
// The whole message goes under the name of the key it came from, a single
// value always under the device's.
function tpWhole(d) {
  return d.eps.map(function (e) { return tpBase(d, e.name); }).concat(d.eps.length ? [] : tpBase(d)).filter(function (b, i, l) { return l.indexOf(b) === i; });
}

// On the device's page.
function tpRow(d) {
  var n = tpAttrs(d).filter(function (a) { return tpWay(d, a); }).length;
  return card(navRow('MQTT', n ? tn('tp.n', n) : t('tp.whole'), '#topics/' + d.ieee), 'm16');
}

ENTER.topics = function () {
  loadDevices().then(R);
  api('GET', '/api/mqtt').then(function (r) { if (r.ok) { S.mqTopic = r.data.topic; R(); } });
};
POLL.topics = [3000, loadDevices];
V.topics = function () {
  var d = D.by[S.arg];
  if (!d) return D.ok ? goneV('devices') : wait(t('loading'));
  var all = tpAttrs(d), alone = all.filter(function (a) { return tpWay(d, a); }), rest = all.filter(function (a) { return !tpWay(d, a); });
  var line = function (a) {
    var w = tpWay(d, a), v = tpLast(d, a);
    var b = '" data-a="tpEdit" data-v="' + esc(a) + '"><span class="tx"><span class="t1">' + esc(attrName(a)) + '</span>', topic = w && tpBase(d) + w.name;
    if (!w) return '<button type="button" class="r' + b + (v == null ? '' : '<span class="t2">' + esc(tpSaid(a, v)) + '</span>') + '</span>' + CHEV + '</button>';
    return '<div class="r lr"><button type="button" class="lrb' + b + '<span class="t2 mono">…/' + esc(w.name) + '</span></span><span class="v fx">' + T(w.keep ? 'tp.kept' : 'tp.not') + '</span>' + CHEV + '</button>' +
      (S.mqTopic ? copyMac(topic, topic) : '') + '</div>';
  };
  var h = head(t('tp.t', {name: devName(d)}), t('tp.lead'));
  h += hd(t('tp.msg')) + card(tpWhole(d).map(function (b) { return mqRow(b + 'SENSOR', '', !!S.mqTopic); }).join('') +
    '<div class="f"><label for="tp-all">' + T('tp.keep') + '</label>' + sw(d.mqtt && d.mqtt.retain, 'tpAll', null, null, 'tp-all', S.busy.tp) + '</div>', 't0');
  if (alone.length) h += hd(t('tp.alone')) + card(alone.map(line).join(''), 't0');
  h += '<p class="note">' + T('tp.keepNote') + '</p>';
  if (rest.length) h += hd(t('tp.rest')) + card(rest.map(line).join(''), 't0');
  var like = tpLike(d);
  if (like.length) h += btn(tn('tp.like', like.length), 'tpLike', {cls: 'b2 sm mt', off: S.busy.tp});
  return h + tpSend(d);
};

// ---- What to send to it --------------------------------------------------------

// The bridge takes the first device or key of that name, whatever its case, so
// a name that is there twice may mean another one.
function tpOnce(name) {
  var n = 0, l = (name || '').toLowerCase(), is = function (x) { if ((x.name || '').toLowerCase() === l) n++; };
  if (l) D.list.forEach(function (d) { is(d); d.eps.forEach(is); });
  return n === 1;
}
// How ZbSend finds one key: by its own name, or the device's and its number,
// or the address, which stays when the device joins anew.
function tpTo(d, e, many) {
  if (tpOnce(e.name)) return {Device: e.name};
  var o = {Device: tpOnce(d.name) ? d.name : '0x' + d.ieee};
  if (many) o.Endpoint = e.id;
  return o;
}
// What a key can be told, as [cluster, command, an example, what the numbers are].
var TP_SEND = [[6, 'Power', 1, 'tp.pw'], [8, 'Dimmer', 127, 'tp.dim'], [768, 'CT', 300, 'tp.ct'], [258, 'ShutterLift', 50, 'tp.lift']];
function tpSend(d) {
  var ks = kindOf(d) === 'remote' ? [] : keysOf(d), rows = '';
  ks.forEach(function (e) {
    TP_SEND.forEach(function (c) {
      if (!takes(e, c[0])) return;
      var o = tpTo(d, e, ks.length > 1);
      o.Send = {};
      o.Send[c[1]] = c[2];
      rows += mqRow(JSON.stringify(o), o.Endpoint ? t('tp.key', {k: keyName(d, e.id), what: t(c[3])}) : t(c[3]));
    });
  });
  return rows && hd(t('tp.send')) + card(mqRow('cmnd/' + (S.mqTopic || '…') + '/ZbSend', t('tp.to'), !!S.mqTopic) + rows, 't0');
}
function tpLast(d, a) { var v = anyVal(d, a); return v == null && a === 'BatteryPercentage' ? d.battery : v; }
function tpSaid(a, v) { return typeof v === 'object' ? JSON.stringify(v) : said(a, v); }

// ---- One value ---------------------------------------------------------------

A.tpEdit = function (a) {
  var w = tpWay(D.by[S.arg], a);
  S.v['tp-on'] = w ? '1' : '';
  S.v['tp-keep'] = !w || w.keep ? '1' : '';
  S.v['tp-name'] = w ? w.name : TP_ALWAYS[a] || a;
  S.sheet = {k: 'topic', attr: a};
};
function tpBad(n) { return !n || n === 'SENSOR' || /[+#/\s]/.test(n); }
SHEETS.topic = function (sh) {
  var d = D.by[S.arg], a = sh.attr, on = S.v['tp-on'] === '1', n = fv('tp-name'), v = d && tpLast(d, a);
  if (!d) return '';
  var twin = on && tpAttrs(d).filter(function (x) { var w = x !== a && tpWay(d, x); return w && w.name === n; })[0];
  return sheetHead(attrName(a), v == null ? '' : t('tp.now', {v: tpSaid(a, v)})) + '<form data-f="tpSave" class="col">' + card(swField('tp-on', t('tp.on')) +
    (on ? mqField('tp-name', t('tp.name'), {max: 32, ph: TP_ALWAYS[a] || a, bad: n && tpBad(n)}) + swField('tp-keep', t('tp.keep')) : '')) +
    (on ? '<p class="note mono tpc">' + esc(tpBase(d)) + '<wbr>' + esc(n || '…') + '</p>' : '<p class="note">' + T('tp.off') + '</p>') +
    (n && on && tpBad(n) ? '<p class="note bad">' + T('tp.bad') + '</p>' : twin ? '<p class="note">' + T('tp.twin', {what: attrName(twin)}) + '</p>' : '') +
    errLine(sh.err) + sheetBtns(t(S.busy.tp ? 'saving' : 'save'), null, {type: 'submit', off: S.busy.tp || on && tpBad(n)}) + '</form>';
};
// Only what differs from always is kept, so that a device without wishes has
// none. It is noted here at once: the next change may come before the list does,
// and would take this one back.
function tpPut(d, mqtt) {
  S.busy.tp = true;
  R();
  return api('PATCH', '/api/devices/' + d.ieee, {mqtt: mqtt}).then(function (r) {
    S.busy.tp = false;
    if (r.ok && D.by[d.ieee]) D.by[d.ieee].mqtt = mqtt;
    return r;
  });
}
function tpOwn(d) { var m = copy(d.mqtt || {}); m.alone = m.alone || {}; return m; }
A.tpSave = function () {
  var sh = S.sheet, d = D.by[S.arg], m = tpOwn(d), a = sh.attr, n = fv('tp-name'), def = TP_ALWAYS[a];
  if (S.v['tp-on'] !== '1') m.alone[a] = false;
  else { m.alone[a] = {}; if (n !== (def || a)) m.alone[a].name = n; if (S.v['tp-keep'] !== '1') m.alone[a].retain = false; }
  if (def ? m.alone[a] && !Object.keys(m.alone[a]).length : !m.alone[a]) delete m.alone[a];
  tpPut(d, m).then(function (r) {
    if (r.ok) { S.sheet = null; toast(t('saved')); loadDevices().then(R); } else sh.err = errText(r);
    R();
  });
};
A.tpAll = function () {
  var d = D.by[S.arg], m = tpOwn(d);
  if (m.retain) delete m.retain; else m.retain = true;
  tpPut(d, m).then(function (r) { if (r.ok) loadDevices().then(R); else fail(r); R(); });
};

// ---- The same for its kind ---------------------------------------------------

// A home has a dozen of the same sensor. Those that differ from this one.
function tpKey(m) {
  var al = m && m.alone || {};
  return JSON.stringify([!!(m && m.retain), Object.keys(al).sort().map(function (a) { return [a, al[a] && (al[a].name || ''), al[a] && al[a].retain !== false]; })]);
}
function tpLike(d) {
  return D.list.filter(function (x) { return x !== d && d.model && x.model === d.model && x.manuf === d.manuf && tpKey(x.mqtt) !== tpKey(d.mqtt); });
}
A.tpLike = function () {
  var d = D.by[S.arg], m = tpOwn(d), l = tpLike(d);
  l.reduce(function (p, x) { return p.then(function (bad) { return bad || tpPut(x, m).then(function (r) { return r.ok ? null : r; }); }); }, Promise.resolve(null)).then(function (bad) {
    if (bad) fail(bad); else toast(tn('tp.done', l.length));
    loadDevices().then(R);
  });
};
