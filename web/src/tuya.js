// SPDX-License-Identifier: GPL-3.0-or-later
//
// What can be set on a device, most of them Tuya's: its lights, what it does
// when the power comes back, its keys. Which of these it has only it can say,
// so it is asked when the page opens, and what it doesn't know isn't here. Of a
// kind that was asked before the bridge knows that, and only how each is set is
// read: a control without a value yet stands where it will be. What is shown
// after a change is what the device says then.

BACK.tuya = function () { return '#device/' + S.arg; };
TAB_OF.tuya = 'devices';

// out: changes on their way; n: counts them, so that an answer from before one
// isn't taken for the device's word about it.
var TU = {dev: '', doc: null, was: {}, again: 0, out: 0, n: 0};

function tuUrl() { return '/api/devices/' + S.arg + '/settings'; }
function tuId(x) { return x.key + '/' + (x.ep || 0); }
function tuItems() { return TU.dev === S.arg && TU.doc && TU.doc.items || []; }
function tuBusy() { return TU.dev === S.arg && !!TU.doc && (TU.doc.state === 'asking' || tuItems().some(function (x) { return x.busy; })); }

// How it is set isn't known yet, or it didn't say.
function tuBlank(x) { return x.value == null; }

function tuLoad() {
  var u = TU, n = u.n;
  return api('GET', tuUrl()).then(function (r) {
    if (S.scr !== 'tuya' || TU !== u || u.out || u.n !== n) return;
    if (!r.ok) { TU.doc = TU.doc || {state: 'asking', items: []}; return; } // and asked again
    // Another page asked another device meanwhile: once that has its answers.
    if (r.data.state === 'none' && TU.again < 3) {
      TU.again++;
      TU.doc = {state: 'asking', items: []};
      S.lastPoll = Date.now() + 1500 + 1500 * Math.random();
      TU.ask = true;
      return;
    }
    // One that was under way: taken, or not.
    r.data.items.forEach(function (x) {
      if (TU.was[tuId(x)] && !x.busy) {
        delete TU.was[tuId(x)];
        toast(t(x.refused ? 'tu.no' : 'tu.yes'));
      }
    });
    TU.doc = r.data;
    R();
  });
}
// v: 'anew', whatever the bridge knows of its kind.
A.tuAsk = function (v) {
  var more = TU.dev === S.arg && TU.ask;
  var u = TU = {dev: S.arg, doc: null, was: {}, again: more ? TU.again : 0, anew: v === 'anew' || more && TU.anew, out: 0, n: 0};
  return api('POST', tuUrl(), u.anew ? {anew: true} : undefined).then(function (r) {
    if (TU !== u) return; // left meanwhile
    if (r.ok) return tuLoad();
    TU.doc = {state: 'failed', why: errText(r), items: []};
    R();
  });
};
ENTER.tuya = function () { loadDevices().then(R); A.tuAsk(); };
POLL.tuya = [function () { return tuBusy() ? 700 : 0; }, function () { return TU.ask ? A.tuAsk() : tuLoad(); }];

// On the device's page.
function tuRow(d) { return d.settings ? card(navRow(t('tu.t'), ' ', '#tuya/' + d.ieee), 'm16') : ''; }

A.tuSet = function (v) {
  var p = v.split('/'), x = tuItems().filter(function (i) { return tuId(i) === p[0] + '/' + p[1]; })[0];
  if (!x || tuBlank(x) || x.value === +p[2]) return;
  var old = x.value, u = TU;
  x.value = +p[2];
  x.busy = true;
  u.was[tuId(x)] = 1;
  u.out++;
  api('PUT', tuUrl(), {key: x.key, ep: x.ep || 0, value: x.value}).then(function (r) {
    u.out--;
    u.n++;
    if (r.ok || TU !== u) return;
    x.value = old;
    x.busy = false;
    delete TU.was[tuId(x)];
    fail(r);
    R();
  });
};

function tuSwitch(x) {
  var id = 'tu-' + x.key + (x.ep || ''), key = x.ep && keyName(D.by[S.arg], x.ep);
  return '<div class="r"><label class="tx" for="' + id + '"><span class="t1">' + (key ? esc(key) + T('sep') : '') + T('tu.' + x.key) + '</span><span class="t2" role="status">' + T(tuBlank(x) ? x.busy ? 'tu.' + x.key + 'T' : 'tu.silent' : x.busy ? 'tu.busy' : 'tu.' + x.key + 'T') + '</span></label>' +
    sw(x.value === 1, 'tuSet', tuId(x) + '/' + (x.value ? 0 : 1), null, id, tuBlank(x)) + '</div>';
}
function tuPick(x, label, list) {
  return '<div class="cs"><div class="fh"><span class="t1">' + esc(label) + '</span><span class="t2" role="status">' + (tuBlank(x) ? x.busy ? '' : T('tu.silent') : x.busy ? T('tu.busy') : '') + '</span></div><div class="seg" role="group" aria-label="' + esc(label) + '">' + list.map(function (k, i) {
    return k ? '<button type="button" data-a="tuSet" data-v="' + tuId(x) + '/' + i + '" aria-pressed="' + (x.value === i) + '"' + dis(tuBlank(x)) + '>' + T(k) + '</button>' : '';
  }).join('') + '</div></div>';
}

// The bridge asks only once what there is, so there is a way to ask again. It
// says as well that the values are being read, where nothing moves by it.
function tuAnew() {
  var on = tuItems().some(function (x) { return x.busy && tuBlank(x); });
  return card(on ? '<div class="r" role="status">' + spin(16) + '<span class="tx">' + T('tu.reading') + '</span></div>' : link(t('tu.anew'), 'tuAsk', 'anew'), 'm16') + '<p class="note">' + T('tu.anewT') + '</p>';
}

V.tuya = function () {
  var d = D.by[S.arg];
  if (!d) return D.ok ? goneV('devices') : wait(t('loading'));
  var h = head(t('tu.t'), devName(d)), items = tuItems(), doc = TU.dev === S.arg && TU.doc;
  if (dvOff(d)) return h + zbOffCard();
  if (!doc || doc.state === 'asking') return h + card(skel(t('tu.asking'), 3).replace(/<span class="tile"><\/span>/g, ''), 'm16') + '<div class="live mid">' + spin(16) + '<span>' + T('tu.asking') + '</span></div>';
  if (doc.state !== 'ready') return h + '<div class="alert" role="status"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + esc(doc.why || t('tu.silent')) + '</b>' + T(doc.why ? 'tu.later' : 'tr.tip') + '</span></div>' + btn(t('tu.again'), 'tuAsk', {cls: 'mt'});
  if (!items.length) return h + '<div class="card empty m16"><h2>' + T('tu.none') + '</h2><p class="lead">' + T('tu.noneT') + '</p></div>' + tuAnew();
  var of = function () { var k = arguments; return items.filter(function (x) { return [].indexOf.call(k, x.key) >= 0; }); };
  var light = of('backlight', 'led', 'level'), start = of('start', 'stay_off'), mode = of('mode'), rest = of('lock', 'reverse', 'turbo');
  if (light.length) h += hd(t('tu.light')) + card(light.map(function (x) {
    return x.key === 'backlight' ? tuSwitch(x) : x.key === 'level' ? tuPick(x, t('tu.level'), ['tu.low', 'tu.mid', 'tu.high']) :
      tuPick(x, t('tu.led'), ['tu.led0', 'tu.led1', 'tu.led2', d.model === 'TS011F' || x.value === 3 ? 'tu.led3' : '']);
  }).join(''), 't0');
  if (start.length) h += hd(t('tu.start')) + card(start.map(function (x) {
    return x.key === 'stay_off' ? tuSwitch(x) : tuPick(x, x.ep && keyName(d, x.ep) || t(keysOf(d).length > 1 ? 'tu.all' : 'tu.one'), ['tu.start0', 'tu.start1', 'tu.start2']);
  }).join(''), 't0');
  if (mode.length) h += hd(t('tu.mode')) + card(mode.map(function (x) { return tuPick(x, keyName(d, x.ep) || t('tu.all'), ['tu.mode0', 'tu.mode1']); }).join(''), 't0') + '<p class="note">' + T('tu.modeT') + '</p>';
  if (rest.length) h += hd(t('tu.' + rest[0].key + 'H')) + card(rest.map(tuSwitch).join(''), 't0');
  return h + '<p class="note">' + T('tu.note') + '</p>' + tuAnew();
};
