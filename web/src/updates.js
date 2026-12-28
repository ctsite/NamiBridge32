// SPDX-License-Identifier: GPL-3.0-or-later
//
// New firmware for a Zigbee device: from Zigbee2MQTT's collection on GitHub, or
// from a file somebody picks (.ota). Whoever has a device read again hears
// whether there is one, and is asked at once. The page for files and for what
// is under way asks the device what it runs when it opens. A file that isn't for it is turned away here already, and again by the
// bridge. Sending takes minutes, goes on without this page, and can be stopped
// until the device installs it.
//
// GitHub is the one place outside the home this page ever asks, and only
// when somebody taps a button that says so. The whole list is fetched and looked
// through here, so nobody is told what devices there are.
// Browsers have crypto.subtle on https only, so the list's checksum can't be
// used: TLS, the size and the file's own header have to do.

BACK.devfw = function () { return '#device/' + S.arg; };
TAB_OF.devfw = 'devices';

// S.upl: a file on its way to the bridge, which goes on when one leaves.
var UP = {dev: '', st: null, err: ''};
function upLoads() { return S.upl && S.upl.dev === S.arg ? S.upl : null; }

// Codes of its own first, so that a page without this part has none of them.
function upErr(code) { return ('up.e.' + code) in BASE ? t('up.e.' + code) : te('e.', code); }
function upUrl(v) { return '/api/devices/' + (v || S.arg) + '/firmware'; }
function upVer(v) { return '0x' + ('0000000' + (v >>> 0).toString(16).toUpperCase()).slice(-8); }
function upRow(d) { return d.firmware ? navRow(t('up.t'), ' ', '#devfw/' + d.ieee) : ''; }

// ---- Along with what a device can do ----

function upRuns(st) { return !!st && /offered|sending|installing/.test(st.state); }
// Whether one is under way to it, for whoever comes back to its page.
function upSee() {
  var v = S.arg, u = UP, d = D.by[v];
  if (!d || !d.firmware || u.dev === v && (u.go || !upRuns(u.st))) return;
  return api('GET', upUrl(v)).then(function (r) { if (r.ok && UP === u && !left('device', v)) { UP = {dev: v, st: r.data, err: ''}; R(); } });
}
// First what it can do, then what it runs, then the list. Whoever leaves its
// page meanwhile isn't asked anything any more.
function upAlong(v) {
  if (left('device', v)) return;
  var u = UP = {dev: v, st: null, err: '', go: 'dvAsked'}, end = Date.now() + 120000;
  var over = function () { if (left('device', v)) u.go = ''; return UP !== u || !u.go; };
  var say = function (c) { if (over()) return; u.go = ''; u.chk = c; R(); };
  var again = function () { setTimeout(step, 1000); };
  var step = function () {
    var d = D.by[v];
    if (over() || !d) return;
    if (Date.now() > end) return say({say: 'up.silent'});
    if (d.step != null) return again();
    if (!d.firmware) return say({say: 'up.cCant'});
    if (u.go === 'dvAsked') return api('POST', upUrl(v)).then(function (r) {
      if (r.ok) u.go = 'up.asking';
      else if (r.error !== 'not_supported') return say({say: r.error === 'busy' ? 'up.other' : '', err: errText(r)});
      again();
      R();
    });
    api('GET', upUrl(v)).then(function (r) {
      if (over()) return;
      if (!r.ok || r.data.state === 'asking') return again();
      if (upRuns(r.data)) { u.st = r.data; u.go = ''; return R(); }
      if (r.data.version == null) return say({say: 'up.silent'});
      u.st = r.data;
      u.go = 'up.look';
      R();
      upList().then(function (l) { return upFind(l, u.st, d); }, function () { return {say: 'up.cBad'}; }).then(function (c) {
        if (over()) return;
        say(c);
        if (c.hit && !S.sheet) { A.upNew(); R(); }
      });
    });
  };
  loadDevices().then(step);
  R();
}
// In the last card of a device: reading it again, and what came of that.
function upPart(d) {
  var u = UP.dev === d.ieee ? UP : {}, c = u.chk || {}, st = u.st, runs = upLoads() || upRuns(st);
  var line = u.go ? t(d.asleep || d.sleepy && u.go === 'up.asking' ? 'up.wake' : u.go) : c.hit ? t('fwAvail', {v: upVer(c.hit.fileVersion)}) : c.err && !c.say ? c.err :
    c.say ? UP_NO[c.say] ? t('up.no', {why: t(c.say)}) : t(c.say, c.args) : st && st.state === 'failed' ? t('up.f.' + st.why) : t(st && st.state === 'done' ? 'up.done' : 'up.also');
  return (runs ? navRow(t('up.run'), st && st.size ? t('u.pct', {n: Math.min(99, Math.floor(st.sent * 100 / st.size))}) : ' ', '#devfw/' + d.ieee) : '') +
    '<button type="button" class="r lnk" data-a="dvAsk" data-v="' + d.ieee + '"' + (u.go || runs ? ' disabled' : '') + '><span class="tx">' + T('dvAsk') + '<span class="t2' + (c.args ? ' warn' : '') + '" role="status">' +
    esc(line) + '</span></span>' + (u.go ? spin(20) : '') + '</button>' + (c.hit && !runs ? link(t('up.new', {v: upVer(c.hit.fileVersion)}), 'upNew') : '');
}
var UP_NO = {'up.cNewest': 1, 'up.cNone': 1, 'up.cNot': 1};

// ---- Zigbee2MQTT's collection ----

var UP_HOME = 'https://raw.githubusercontent.com/Koenkk/zigbee-OTA/';
var UPL = {at: 0, list: null};
// From a frame that has no origin: a page's own request to another site always
// says where the page is ("Origin"), and that is the bridge's address or name.
var UP_FRAME = '<script>onmessage=function(e){var p=e.source;fetch(e.data[0],{credentials:"omit",referrerPolicy:"no-referrer"}).then(function(r){if(!r.ok)throw 0;return r[e.data[1]]()}).then(function(d){p.postMessage([d],"*")},function(){p.postMessage(0,"*")})}<\/script>';
function upFetch(url, what) {
  var f = document.createElement('iframe'), on;
  f.hidden = true;
  f.setAttribute('sandbox', 'allow-scripts');
  f.srcdoc = UP_FRAME;
  var end = function () { removeEventListener('message', on); f.remove(); };
  return timed(new Promise(function (res, rej) {
    on = function (e) { if (e.source === f.contentWindow) e.data ? res(e.data[0]) : rej(new Error('fetch')); };
    addEventListener('message', on);
    f.onload = function () { f.contentWindow.postMessage([url, what], '*'); };
    document.body.appendChild(f);
  }), 60000).then(function (d) { end(); return d; }, function (e) { end(); throw e; });
}
function upList() {
  if (UPL.list && Date.now() - UPL.at < 600000) return Promise.resolve(UPL.list);
  return upFetch(UP_HOME + 'master/index.json', 'json').then(function (l) {
    if (!Array.isArray(l)) throw new Error('no list');
    UPL = {at: Date.now(), list: l};
    return l;
  });
}
// The bridge keeps the whole file while the device fetches it. One it has no
// room for is never offered, and it says so with both sizes.
function upBig(size, st) { return st.room != null && size > st.room; }
function upSizes(size, st, v) { return {v: upVer(v), n: Math.ceil(size / 1024), room: Math.floor(st.room / 1024)}; }
// What the list has for this device, by the rules Zigbee2MQTT goes by. say: why
// there is nothing.
function upFind(list, st, d) {
  var ok = function (v, min, max) { return (min == null || v != null && v >= min) && (max == null || v != null && v <= max); };
  var mine = list.filter(function (x) {
    return x && x.manufacturerCode === st.manuf && x.imageType === st.type && typeof x.url === 'string' && !x.url.indexOf(UP_HOME) &&
      (!x.modelId || x.modelId === d.model) && (!x.manufacturerName || x.manufacturerName.indexOf(d.manuf) >= 0) && ok(st.hw, x.hardwareVersionMin, x.hardwareVersionMax);
  });
  var newer = mine.filter(function (x) { return x.fileVersion > st.version; });
  var fit = newer.filter(function (x) { return ok(st.version, x.minFileVersion, x.maxFileVersion); }).sort(function (a, b) { return b.fileVersion - a.fileVersion; });
  var hit = fit.filter(function (x) { return !upBig(x.fileSize, st); })[0];
  if (hit) return {hit: hit};
  if (fit.length) return {say: 'up.cBig', args: upSizes(fit[0].fileSize, st, fit[0].fileVersion)};
  return {say: newer.length ? 'up.cNot' : mine.length ? 'up.cNewest' : 'up.cNone'};
}
A.upCheck = function () {
  var u = UP, d = D.by[S.arg];
  u.err = '';
  u.chk = {busy: true};
  upList().then(function (l) { return upFind(l, u.st, d); }, function () { return {bad: true}; }).then(function (c) { u.chk = c; R(); });
  R();
};
function upAskGo(x, to, size, act) {
  ask(t(act === 'upFetchGo' ? 'up.newT' : 'up.askT', {name: devName(D.by[S.arg])}), t('up.askL', {from: upVer(UP.st.version), to: upVer(to), n: Math.max(1, Math.ceil(size / 50 / 4 / 60))}), t('up.go'), act, true);
  S.sheet.file = x;
}
A.upNew = function () { var x = UP.chk.hit; upAskGo(x, x.fileVersion, x.fileSize, 'upFetchGo'); };
A.upFetchGo = function () {
  var x = S.sheet.file, u = S.upl = {dev: S.arg, get: true};
  S.sheet = null;
  if (S.scr !== 'devfw') nav('#devfw/' + S.arg);
  upFetch(x.url, 'arrayBuffer').then(function (b) {
    var f = upRead(b);
    if (!f || b.byteLength !== x.fileSize || f.at + f.size > b.byteLength || f.manuf !== x.manufacturerCode || f.type !== x.imageType || f.version !== x.fileVersion) return 'up.e.fetched';
    upSend(u, new Blob([b.slice(f.at, f.at + f.size)]));
  }, function () { return 'up.e.fetch'; }).then(function (bad) {
    if (!bad) return;
    S.upl = null;
    if (UP.dev === u.dev) { UP.err = t(bad); UP.none = t(bad + 'T'); } else toast(t(bad));
    R();
  });
};

// ---- The device, and files ----

function upGet() {
  var u = UP;
  return api('GET', upUrl()).then(function (r) {
    if (S.scr !== 'devfw' || UP !== u) return;
    if (r.ok) UP.st = r.data;
    // Asked once by itself, as soon as no other is being updated.
    if (r.ok && !u.asked && !upLoads() && (r.data.state === 'none' && !r.data.busy || r.data.state === 'silent')) return A.upAsk();
    R();
  });
}
A.upAsk = function () {
  var u = UP = {dev: S.arg, st: {state: 'asking'}, err: '', asked: true};
  return api('POST', upUrl()).then(function (r) {
    if (!r.ok) { u.asked = r.error !== 'busy'; u.st = {state: 'none', busy: !u.asked}; u.err = errText(r); }
    R();
  });
};
ENTER.devfw = function () {
  UP = {dev: S.arg, st: null, err: '', chk: UP.dev === S.arg && !upRuns(UP.st) ? UP.chk : null};
  loadDevices().then(R);
  upGet();
};
POLL.devfw = [function () { return upLoads() ? 0 : {asking: 1000, offered: 1000, sending: 2000, installing: 3000}[UP.st && UP.st.state] || 10000; }, upGet];

// The file's own header; makers put one of theirs before it.
function upRead(buf) {
  var b = new Uint8Array(buf), v = new DataView(buf), i = 0;
  while (i + 56 <= b.length && !(b[i] === 0x1E && b[i + 1] === 0xF1 && b[i + 2] === 0xEE && b[i + 3] === 0x0B)) i++;
  if (i + 56 > b.length) return null;
  return {at: i, manuf: v.getUint16(i + 10, true), type: v.getUint16(i + 12, true), version: v.getUint32(i + 14, true), size: v.getUint32(i + 52, true)};
}
A.upPick = function () {
  UP.err = '';
  UP.none = false;
  choose1('.ota,.zigbee,.bin,application/octet-stream', function (f) {
    var r = new FileReader();
    r.onerror = function () { UP.err = t('fileBad'); R(); };
    r.onload = function () {
      var x = upRead(r.result), st = UP.st || {};
      if (!x || x.at + x.size > f.size) UP.err = t('up.e.not_ota_file');
      else if (x.manuf !== st.manuf || x.type !== st.type) UP.err = t('up.e.other_device');
      else if (x.version <= st.version) UP.err = t('up.e.not_newer_device');
      else if (upBig(x.size, st)) UP.err = t('up.big', upSizes(x.size, st, x.version));
      else upAskGo(f.slice(x.at, x.at + x.size), x.version, x.size, 'upGo');
      R();
    };
    r.readAsArrayBuffer(f);
  });
};
A.upGo = function () {
  var f = S.sheet.file, u = S.upl = {dev: S.arg};
  S.sheet = null;
  upSend(u, f);
};
// XMLHttpRequest, because fetch can't report how far an upload is.
function upSend(u, f) {
  var x = new XMLHttpRequest();
  u.get = false;
  u.pct = 0;
  x.open('PUT', '/api/devices/' + u.dev + '/firmware');
  x.setRequestHeader('X-Nami', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = function (e) { if (e.lengthComputable) { u.pct = Math.min(99, Math.floor(e.loaded * 100 / e.total)); R(); } };
  x.onloadend = function () {
    var d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    S.upl = null;
    if (x.status === 401) needLogin();
    else if (S.scr !== 'devfw' || S.arg !== u.dev) return;
    else if (x.status < 200 || x.status >= 300) { UP.err = upErr(d && d.error || 'network'); UP.none = !(d && ('up.e.' + d.error) in BASE); }
    upGet();
  };
  x.send(f);
  R();
}
A.upStop = function () { api('DELETE', upUrl()).then(function (r) { if (!r.ok && r.error !== 'not_running') fail(r); upGet(); }); };

V.devfw = function () {
  var d = D.by[S.arg], st = UP.dev === S.arg && UP.st;
  if (!d) return D.ok ? goneV('devices') : wait(t('loading'));
  var h = head(t('up.t'), devName(d)), stop = btn(t('up.stop'), 'upStop', {cls: 'b2 mt', off: st && st.stopping});
  if (dvOff(d)) return h + zbOffCard();
  var bad = function (title, text) { return '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + esc(title) + '</b>' + esc(text) + '</span></div>'; };
  var now = function () { return card(row(t('up.now'), upVer(st.version)) + (st.to && st.to !== st.version ? row(t('up.to'), upVer(st.to)) : ''), 'm16'); };
  if (upLoads()) return h + (st && st.version != null ? now() : '') + progress(t(S.upl.get ? 'up.get' : 'up.load'), S.upl.get ? null : S.upl.pct, T('up.loadT'));
  if (!st || st.state === 'asking') return h + wait(t('up.asking')) + (d.sleepy ? '<p class="note">' + T('up.wake') + '</p>' : '');
  if (st.state === 'offered') return h + now() + progress(t('up.offered'), null, T(d.sleepy ? 'up.wake' : 'up.offeredT')) + stop;
  if (st.state === 'sending') return h + now() + progress(t(st.stopping ? 'up.stopping' : 'up.send'), Math.min(99, Math.floor(st.sent * 100 / st.size)), (st.left < 60 ? T('up.min1') : T('up.left', {t: dur(st.left)}))) + stop;
  if (st.state === 'installing') return h + now() + progress(t('up.inst'), null, T('up.instT'));
  if (st.state === 'done') return h + '<div class="card empty m16"><span class="hero sm okc">' + ic('check', 32) + '</span><h2>' + T('up.done') + '</h2><p class="lead">' + T('up.doneT', {v: upVer(st.version)}) + '</p>' + btn(t('up.back'), 'nav', {v: '#device/' + d.ieee}) + '</div>';
  if (st.state === 'none') return h + bad(t(st.busy ? 'up.other' : 'up.silent'), st.busy ? t('up.otherT') : UP.err || t('up.silentT')) + btn(t('up.again'), 'upAsk', {cls: 'mt'});
  if (st.state === 'silent') return h + bad(t('up.silent'), t(d.sleepy ? 'up.wake' : 'up.silentT')) + btn(t('up.again'), 'upAsk', {cls: 'mt'});
  if (st.state === 'failed') return h + now() + bad(t('up.f.' + st.why), t('up.fT.' + st.why)) + btn(t('up.again'), 'upAsk', {cls: 'mt'});
  var c = UP.chk || {}, x = c.hit;
  return h + now() + (UP.err ? UP.none ? bad(UP.err, UP.none === true ? '' : UP.none) : bad(t('up.noFile'), UP.err) : c.bad ? bad(t('up.cBad'), t('up.cBadT')) : c.args ? bad(t('up.cBigT'), t(c.say, c.args)) :
    c.say === 'up.cNewest' ? '<div class="alert g" role="status">' + ic('tick', 20) + '<span>' + T(c.say) + '</span></div>' : c.say ? '<div class="box" role="status">' + T(c.say) + '</div>' : '') +
    (x ? '<div class="pc"><div class="t1">' + T('fwAvail', {v: upVer(x.fileVersion)}) + '</div>' + btn(t('up.new', {v: upVer(x.fileVersion)}), 'upNew', {cls: 'sm mt'}) + '</div>' : '') +
    '<div class="ac">' + (x ? '' : btn(t(c.busy ? 'fwChecking' : 'fwCheck'), 'upCheck', {cls: 'sm', off: c.busy})) + btn(t('up.pick'), 'upPick', {cls: 'sm b2', off: c.busy}) + '</div>' +
    (x ? '' : '<p class="note">' + T('up.where') + '</p>') + '<p class="note">' + T('up.checks') + '</p>';
};
