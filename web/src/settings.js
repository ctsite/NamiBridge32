// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings pages: the admin password, Bridge information, Logs, MQTT and
// Firmware, with Restart and Erase All Settings.

// ---- admin password ------------------------------------------------------------

// The admin password: created first on the home network during setup
// (protect), after a button hold cleared it (create), or later from Bridge
// information on a bridge that went without one (setpw). Going without one
// is offered only from the home network, before anything was decided;
// Bridge information can remove a password later.
V.create = V.protect = V.setpw = function () {
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('createTitle') + '</h1><p class="lead">' + T('createLead') + '</p>' +
    '<form class="col" data-f="create">' + userField() + pwField('apw', t('adminPw'), 'new-password') + errLine(S.err) +
    btn(t('createBtn'), null, {type: 'submit', cls: 'm16', off: (S.v.apw || '').length < 8 || S.busy.login}) +
    (adm() === 'unset' && S.info.via === 'home' ? btn(t('skip'), 'skip', {cls: 'b3'}) : '') +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
A.skip = function () { ask(t('noPwTitle'), t('noPwLead'), t('noPwBtn'), 'decline', true); };
A.decline = function () {
  S.busy.ask = true;
  api('POST', '/api/admin/decline', undefined, {quiet: 1}).then(function (r) {
    S.busy.ask = false;
    if (r.ok) { S.sheet = null; boot(); } else fail(r);
    R();
  });
};
A.setPw = function () { S.v.apw = ''; S.show.apw = false; S.err = null; go('setpw'); };
V.login = function () {
  var wait = S.retryAt && S.retryAt > S.now ? Math.ceil((S.retryAt - S.now) / 1000) : 0;
  return '<div class="hero">' + ic('lock', 34) + '</div><h1>' + T('loginTitle') + '</h1><p class="lead">' + T('loginLead', {name: bridgeName()}) + '</p>' +
    '<form class="col" data-f="login">' + userField() + pwField('apw', t('adminPw'), 'current-password', ' ') +
    errLine(wait ? t('e.too_many_attempts', {n: wait}) : S.err) +
    btn(t('loginBtn'), null, {type: 'submit', cls: 'm16', off: !(S.v.apw || '').length || S.busy.login || wait}) +
    '<p class="note">' + T('resetNote') + '</p></form>';
};
// Lets password managers file the password under this bridge.
function userField() {
  return '<input type="text" name="username" autocomplete="username" value="' + esc(S.info.hostname || bridgeName()) + '" hidden>';
}
A.create = function () { signIn('/api/admin/password'); };
A.login = function () { signIn('/api/login'); };
function signIn(path) {
  S.busy.login = true;
  S.err = null;
  api('POST', path, {password: S.v.apw || ''}, {quiet: 1}).then(function (r) {
    S.busy.login = false;
    if (r.ok) {
      S.v.apw = '';
      boot();
    } else if (r.error === 'password_set') go('login');
    else if (r.error === 'too_many_attempts') S.retryAt = Date.now() + (r.data && r.data.retry_s || 60) * 1000;
    else S.err = errText(r);
    R();
  });
}
A.logout = function () {
  api('POST', '/api/logout', undefined, {quiet: 1}).then(function () {
    S.info.session = false;
    go('login');
  });
};

// ---- Bridge information ----------------------------------------------------------

ENTER.info = function () { loadBridge().then(R); };
POLL.info = [5000, loadBridge];
ENTER.net = function () {
  S.hnErr = null;
  S.hnSet = false;
  loadInfo().then(R);
};
// The field gets the name with the first answer, which is a later one when the
// bridge was just starting.
function loadInfo() {
  return loadBridge().then(function () { if (S.bi && !S.hnSet) { S.v.hn = S.hnWas = curHost(); S.hnSet = true; } });
}
POLL.net = [5000, loadInfo];

// The bridge's name is its hostname: letters, digits and hyphens, without one
// at either end. Capitals are kept as typed; an address works with and without.
function hostOk(v) { return /^[a-z0-9]([a-z0-9-]{0,30}[a-z0-9])?$/i.test(v || ''); }
function hostField() {
  var v = S.v.hn || '', bad = /[^a-z0-9-]/i.test(v) || S.hnErr;
  return '<div class="pw t0"><label for="hn" class="vh">' + T('nameLabel') + '</label>' +
    inp('hn', {max: 32, bad: bad, desc: 'hn-e'}) + '<span class="sfx">.local</span></div>' +
    (bad ? '<p class="fe" id="hn-e" role="alert">' + T('hostBad') + '</p>' : '');
}
function curHost() { return String(S.bi && S.bi.network && S.bi.network.hostname || S.info.hostname || '').replace(/\.local$/, ''); }
// Saves the name, or the default one (null). A page open at the old .local
// name follows it there, where a bridge with a password asks to sign in
// again.
function saveHost(v) {
  var old = curHost().toLowerCase(), here = location.hostname === old + '.local';
  S.busy.hn = true;
  api('PUT', '/api/network', {hostname: v}).then(function (r) {
    S.busy.hn = false;
    if (r.ok) {
      var now = r.data && r.data.hostname || v || '';
      S.hnNo = (S.hnNo || 0) + 1;
      if (here && now && now.toLowerCase() !== old) waitRestart(t('waitMove'), '#net', 'http://' + now + '.local');
      else {
        toast(t('saved'));
        setInfo(Object.assign({}, S.info, {hostname: now}));
        // Stored from here on, whatever is typed or left before the bridge has told it once more.
        if (S.bi && S.bi.network) S.bi.network.hostname = now;
        S.v.hn = S.hnWas = now;
        loadBridge().then(refreshInfo).then(R);
      }
    } else if (r.error === 'bad_hostname') S.hnErr = 1;
    else fail(r);
    R();
  });
}
// An answer from before the name was stored has the old one, however late it comes.
function refreshInfo() {
  var no = S.hnNo;
  return api('GET', '/api/info', undefined, {quiet: 1}).then(function (r) { if (r.ok && no === S.hnNo) setInfo(r.data); });
}
A.hnDef = function () { saveHost(null); };
A.hnSave = function () { saveHost(S.v.hn); };
A.chgNet = function () { S.chg = true; go('wifi'); };

// Removing the admin password asks for it once more; the bridge then goes
// without one, as when it was skipped in setup.
A.pwRmAsk = function () { S.v.rmpw = ''; S.show.rmpw = false; S.sheet = {k: 'pwRm'}; S.focusId = 'rmpw'; };
SHEETS.pwRm = function (sh) {
  return sheetHead(t('pwRmTitle'), t('noPwLead')) + '<form data-f="pwRm" class="col">' + userField() + '<label class="lbl" for="rmpw">' + T('adminPw') + '</label>' +
    inp('rmpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) + errLine(sh.err) +
    sheetBtns(t('remove'), null, {type: 'submit', cls: 'bred', off: !S.v.rmpw || sh.busy}) + '</form>';
};
A.pwRm = function () {
  var sh = S.sheet;
  sh.busy = true;
  sh.err = null;
  api('DELETE', '/api/admin/password', {password: S.v.rmpw || ''}, {quiet: 1}).then(function (r) {
    sh.busy = false;
    if (r.ok) { S.sheet = null; S.v.rmpw = ''; toast(t('pwRmDone')); boot(); } else if (r.status === 401) needLogin();
    else if (S.sheet === sh) sh.err = errText(r);
    R();
  });
};

// What is set about the bridge itself: its name, its network, its password.
V.net = function () {
  var b = S.bi, h = head(t('nt.title'));
  if (!b) return h + hd(t('loading')) + card(skel(t('loading'), 3), 't0');
  var w = b.network || {}, v = S.v.hn, pw = adm() === 'set';
  h += hd(t('nameLabel')) + hostField() + '<p class="note">' + T('hostNote', {name: hostOk(v) ? v + '.local' : localName(curHost())}) + '</p>' +
    '<div class="row2">' + btn(t('hostDef'), 'hnDef', {cls: 'b2 sm', off: S.busy.hn}) +
    btn(t(S.busy.hn ? 'saving' : 'save'), 'hnSave', {cls: 'sm', off: !hostOk(v) || v === curHost() || S.busy.hn}) + '</div>';
  h += hd(t('ig.net')) + card((w.ethernet ? row(t('ethernet'), w.ethernet.ip || t(w.ethernet.link ? 'net.noIp' : 'net.unplugged')) : '') +
    row(t('sumWifi'), w.ssid ? w.ssid + (w.rssi != null ? t('sep') + t('lvl.' + lvlOf(w.rssi)) : '') : t('nw.none')) + (w.ethernet && w.ssid ? row(t('net.now'), routeText(w)) : '') +
    row(t('bi.ip'), w.ip) + link(t('chgNet'), 'chgNet'), 't0') + (w.ethernet ? '<p class="note">' + T('net.prefer') + '</p>' : '');
  return h + hd(t('pwHd')) + card(row(t('adminPw'), t(pw ? 'onV' : 'offV')) + (pw ? link(t('pwRm'), 'pwRmAsk', null, 'bd') : link(t('setPw'), 'setPw')), 't0');
};

// What the bridge is and how it does. Nothing here is set, but for whether it
// tells the project.
V.info = function () {
  var b = S.bi, h = head(t('infoTitle'));
  if (!b) return h + hd(t('loading')) + card(skel(t('loading'), 4), 't0');
  var w = b.network || {}, m = b.mqtt || {};
  var grp = function (title, rows) { return hd(title) + card(rows, 't0'); };
  h += grp(t('ig.run'), row(t('bk.up'), dur(b.uptime_s + since(b.rx))) + row(t('bi.reason'), te('rr.', b.reset_reason || 'unknown')) + (can('restarts') ? navRow(t('rs.row'), ' ', '#restarts') : ''));
  h += grp(t('ig.fw'), row(t('bi.ver'), b.version) + row('ESP-IDF', b.idf) + row(t('bi.built'), b.build_time));
  h += grp(t('ig.hw'), row(t('bi.board'), b.board) + row(t('bi.chip'), tn('chipV', b.cores || 1, {chip: b.chip || ''})) + row(t('bi.flash'), b.flash_mb != null ? t('u.mb', {n: b.flash_mb}) : null) +
    row('PSRAM', t(b.psram ? 'yesV' : 'none')) + macRow(t('bi.mac'), w.mac) + row(t('bi.id'), S.info.bridge_id));
  h += grp(t('ig.mem'), row(t('bi.heap'), kb(b.heap_free)) + row(t('bi.low'), kb(b.heap_min)));
  h += grp(t('ig.addr'), row(t('bk.rssi'), rssiText(w.rssi)) + row(t('bi.chan'), w.channel) + row(t('bi.ip'), w.ip) + row(t('bi.host'), localName(w.hostname)));
  h += grp(t('ig.svc'), row(t('tab.mqtt'), mqText(m.state, m.error), mqCls(m.state)));
  return h + (S.info.usage ? usSettings() : '') + '<div class="ac">' + btn(copyLabel('info', T('copyInfo')), 'copyInfo', {cls: 'b2 sm', html: 1}) +
    '</div>' + card(link(t('erBtn'), 'erAsk', null, 'bd'), 'm16');
};
// Bridge information as text, for a bug report: without what says whose home
// it is.
var HOMELY = /^(rx|ssid|bssid|mac|hostname|client_id|(wifi_)?ip|netmask|gateway|dns)$/;
A.copyInfo = function () {
  copyText(JSON.stringify(S.bi, function (k, v) { return HOMELY.test(k) ? undefined : v; }, 2), 'info');
};
A.restartAsk = function () { ask(t('restartTitle'), t('restartLead'), t('restart'), 'restartGo'); };
A.restartGo = function () {
  S.busy.ask = true;
  api('POST', '/api/restart').then(function (r) {
    S.busy.ask = false;
    if (r.ok) waitRestart(t('waitRestart'), '#bridge'); else fail(r);
    R();
  });
};

// Erase all settings, asked three times: what goes, the bridge ID (and the
// password) typed, then 5 s to cancel before the request leaves. Closing
// the sheet stops the count.
A.erAsk = function () { S.v.erid = S.v.erpw = ''; S.show.erpw = false; S.sheet = {k: 'erase', n: 0}; };
A.erNext = function () { S.sheet.n = 1; S.focusId = 'erid'; };
SHEETS.erase = function (sh) {
  var id = S.info.bridge_id || '', pw = adm() === 'set';
  if (sh.n === 2) {
    return sheetHead(t('erTitle')) + '<div class="hero badc">' + (sh.left > 0 ? '<b aria-hidden="true">' + sh.left + '</b>' : spin(40)) +
      '</div><p class="lead ctr"' + (sh.left > 0 ? '' : ' role="status"') + '>' + (sh.left > 0 ? T('erCount', {n: sh.left}) : T('waitTitle')) + '</p>' + (sh.left > 0 ? btn(t('cancel'), 'close', {cls: 'b2 mt'}) : '');
  }
  if (!sh.n) {
    return sheetHead(t('erTitle'), t('erLead')) + '<div class="tips">' + tl('erList').map(function (x) { return '<div>' + esc(x) + '</div>'; }).join('') +
      '</div><p class="note">' + T('erAfter', {id: id}) + '</p>' + sheetBtns(t('cont'), 'erNext', {cls: 'bred'});
  }
  return sheetHead(t('erTitle'), t('erType', {id: id})) + '<form data-f="erGo" class="col">' + userField() +
    '<label class="lbl" for="erid">' + T('bi.id') + '</label>' + inp('erid', {cls: 'in mono', max: 8}) +
    (pw ? '<label class="lbl" for="erpw">' + T('adminPw') + '</label>' + inp('erpw', {cls: 'in', pw: 1, ac: 'current-password', bad: !!sh.err}) : '') + errLine(sh.err) +
    sheetBtns(t('erGo'), null, {type: 'submit', cls: 'bred', off: (S.v.erid || '').toUpperCase() !== id.toUpperCase() || pw && !S.v.erpw}) + '</form>';
};
A.erGo = function () {
  var sh = S.sheet;
  sh.n = 2;
  sh.left = 5;
  sh.err = null;
  var tm = setInterval(function () {
    if (S.sheet !== sh) return clearInterval(tm);
    if (--sh.left > 0) return R();
    clearInterval(tm);
    R();
    api('POST', '/api/factory-reset', {bridge_id: S.v.erid, password: S.v.erpw || ''}, {quiet: 1}).then(function (r) {
      if (r.ok) go('erased'); else if (S.sheet === sh) { sh.n = 1; sh.err = errText(r); }
      R();
    });
  }, 1000);
};
// Nothing more to do here: the bridge has left the network.
V.erased = function () {
  return '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + T('erDone') + '</h1><p class="lead">' + T('erDoneLead', {id: S.info.bridge_id || ''}) + '</p>';
};

// ---- Logs ------------------------------------------------------------------

// The bridge's own log and, where MQTT is on, that of its messages
// (mqttlog.js): each with its place, its filter and its pause.
var LOG_MAX = 500, LG = {};
function lgAnew(k) { LG[k] = {list: [], hold: [], seq: 0, f: 'all'}; }
lgAnew('sys');
lgAnew('mqtt');
// New lines since the last one seen, oldest first. Shown newest first.
function loadLogs() {
  var k = S.lgOf, g = LG[k], since = g.ok ? g.seq : 0;
  return api('GET', '/api/logs?since=' + since + (k === 'mqtt' ? '&of=mqtt' : '')).then(function (r) {
    if (!r.ok || g !== LG[k]) return;
    S.mlAt = can('mqtt_log') && r.data.mqtt;
    if (!S.mlAt) {
      lgAnew('mqtt');
      // MQTT was switched off meanwhile, and its messages went with it.
      if (k === 'mqtt') { S.lgOf = 'sys'; return loadLogs(); }
    }
    var lines = r.data.lines || [];
    // The bridge was started anew, and counts from one again.
    if (g.ok && lines.length && lines[0].seq <= since) g.ok = false;
    if (g.ok) return lines.forEach(function (l) { addLog(g, l); });
    g.ok = true;
    g.hold = [];
    g.list = lines.slice().reverse().slice(0, LOG_MAX);
    g.seq = lines.length ? lines[lines.length - 1].seq : 0;
  });
}
// New lines go on top, or into the held list while paused.
function addLog(g, l) {
  if (l.seq <= g.seq) return;
  g.seq = l.seq;
  var into = g.paused ? g.hold : g.list;
  into.unshift(l);
  if (into.length > LOG_MAX) into.length = LOG_MAX;
}
ENTER.logs = function (of) { S.lgOf = of === 'mqtt' && can('mqtt_log') ? of : 'sys'; loadLogs().then(R); };
POLL.logs = [2000, loadLogs];

function logShown(l) {
  var f = LG[S.lgOf].f;
  return f === 'all' || (S.lgOf === 'mqtt' ? l.in === (f === 'in') : f === 'err' ? l.lv === 'E' : l.lv !== 'I');
}
V.logs = function () {
  var g = LG[S.lgOf], mq = S.lgOf === 'mqtt', hold = g.hold.length, both = !!S.mlAt;
  var h = '<div class="hdr"><h1>' + T('logsTitle') + '</h1><span class="pills"><button type="button" class="pill" data-a="copyLogs">' + copyLabel('logs', T('copy')) + '</button>' +
    '<button type="button" class="pill" data-a="pause" aria-pressed="' + !!g.paused + '">' +
    (g.paused ? T('resume') + (hold ? t('sep') + Tn('newLines', hold) : '') : T('pause')) + '</button></span></div>' + (both ? mlTabs() : '');
  // Which log it is comes first; below it the filter looks like less.
  h += '<div class="' + (both ? 'pills lft m10' : 'seg') + '" role="group" aria-label="' + T('logFilter') + '">' + (mq ? mlFilter() : ['all', 'warn', 'err'].map(function (k) { return [k, T('lf.' + k)]; })).map(function (k) {
    return '<button type="button"' + (both ? ' class="pill"' : '') + ' data-a="logF" data-v="' + k[0] + '" aria-pressed="' + (g.f === k[0]) + '">' + k[1] + '</button>';
  }).join('') + '</div>' + (mq ? mlState() : '');
  var list = g.list.filter(logShown);
  if (mq && g.ok && !list.length) return h + mlNone(g.list.length);
  h += '<div class="logs"' + (mq ? '' : ' lang="en"') + ' translate="no">';
  if (!g.ok) h += wait(t('loading'));
  else if (mq) h += list.map(mlLine).join('');
  else list.forEach(function (l) {
    h += '<div class="ll"><span class="q">' + esc(l.t) + '</span> <b class="lv-' + esc(l.lv) + '">' + esc(l.lv) + '</b> <span class="g">' + esc(l.tag) +
      '</span> <span>' + esc(l.msg) + '</span></div>';
  });
  return h + '</div><p class="note">' + T(mq ? 'ml.note' : 'logsNote') + '</p>';
};
A.pause = function () {
  var g = LG[S.lgOf];
  g.paused = !g.paused;
  if (!g.paused) { g.list = g.hold.concat(g.list).slice(0, LOG_MAX); g.hold = []; }
};
A.logF = function (v) { LG[S.lgOf].f = v; };
// The lines shown, oldest first, as they would read on a serial console.
A.copyLogs = function () {
  copyText(LG[S.lgOf].list.filter(logShown).reverse().map(S.lgOf === 'mqtt' ? mlText : function (l) { return l.t + ' ' + l.lv + ' ' + l.tag + ' ' + l.msg; }).join('\n'), 'logs');
};

// ---- MQTT ------------------------------------------------------------------

function mqForm(d) {
  S.v['mq-host'] = d.host || '';
  S.v['mq-port'] = String(d.port || 1883);
  S.v['mq-user'] = d.user || '';
  S.v['mq-pass'] = '';
  S.v['mq-topic'] = d.topic || '';
  S.v['mq-tele'] = String(d.telemetry_s || 300);
  S.mqOn = {en: !!d.enabled, ha: d.ha_discovery};
  S.mqClear = false;
  S.mqErr = null;
  S.dropped = false;
  S.mqWas = mqNow();
}
function mqNow() { return JSON.stringify([S.mqOn, S.mqClear].concat(['host', 'port', 'user', 'pass', 'topic', 'tele'].map(function (k) { return S.v['mq-' + k]; }))); }
ENTER.mqtt = function () {
  S.mq = null;
  api('GET', '/api/mqtt').then(function (r) {
    if (r.ok) { S.mq = r.data; mqForm(r.data); }
    R();
  });
};
// While a save connects, the state is read often; otherwise now and then.
POLL.mqtt = [function () { return S.mqSaving ? 1500 : 10000; }, function () {
  if (S.mqSaving && Date.now() > S.mqSaveUntil) S.mqSaving = false;
  return api('GET', '/api/mqtt').then(function (r) {
    if (!r.ok || !S.mq) return;
    S.mq.state = r.data.state;
    S.mq.error = r.data.error;
    if (r.data.state !== 'connecting') S.mqSaving = false;
  });
}];

function mqField(id, label, o) {
  // A field to fix shows it in its label too: an empty input has no text to colour.
  return '<div class="f' + (o && o.bad ? ' bad' : '') + '"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, o || {}) + '</div>';
}
function mqSw(k, label) {
  return '<div class="f"><label for="mq-' + k + '">' + esc(label) + '</label>' + sw(S.mqOn[k], 'mqSw', k, null, 'mq-' + k) + '</div>';
}

V.mqtt = function () {
  var m = S.mq;
  var h = head(t('tab.mqtt'), t('mqLead'));
  if (!m) return h + hd(t('loading')) + card(skel(t('loading'), 3), 't0');
  var st = m.state || 'off';
  var cls = st === 'connected' ? 'ok' : st === 'connecting' ? 'warn' : st === 'error' ? 'bad' : '';
  h += '<div class="st ' + cls + '" role="status"><span class="dot"></span><span>' + esc(te('ms.', st)) + (st === 'connected' || st === 'connecting' ? t('sep') + esc((m.host || '') + ':' + (m.port || '')) : '') +
    (st === 'error' && m.error ? t('sep') + esc(te('mqErr.', m.error)) : '') + '</span></div>';
  // An empty topic means the default.
  var tp = S.v['mq-topic'] || '', badTp = !/^[A-Za-z0-9_-]{0,32}$/.test(tp), e = S.mqErr;
  var pwSet = m.password && m.password.set && !S.mqClear;
  h += '<div class="card m10">' + mqSw('en', t('mf.en')) +
    mqField('mq-host', t('mf.host'), {bad: e === 'host', max: 63}) + mqField('mq-port', t('mf.port'), {mode: 'numeric', flt: 'd5', bad: e === 'port'}) +
    mqField('mq-user', t('mf.user'), {ac: 'off', max: 63}) +
    mqField('mq-pass', t('mf.pass'), {pw: 1, ac: 'new-password', max: 63, ph: pwSet ? t('mqPwSaved') : S.mqClear ? t('mqPwCleared') : ''}) +
    mqField('mq-topic', t('mf.topic'), {flt: 'pfx', max: 32, ac: 'off', ph: m.topic_default || '', bad: badTp || e === 'topic'}) +
    mqField('mq-tele', t('mf.tele'), {mode: 'numeric', flt: 'd4'}) + (can('ha') ? haRow() : '') + '</div>';
  // Characters the field took out say why, though what is left is valid.
  var bad = badTp || (S.dropped && !e) ? 'topic' : e;
  if (bad) h += errLine(t(mqWhy(bad)));
  if (pwSet) h += '<button type="button" class="tl" data-a="mqClear">' + T('mqPwClear') + '</button>';
  h += btn(S.mqSaving ? t('saving') : t('save'), 'mqSave', {off: S.mqSaving || badTp, cls: 'mt'});
  if (can('mqtt_log') && m.enabled) h += mlRow();
  var bt = tp || m.topic_default || m.topic || '';
  if (bt) h += mqTopics(bt);
  return h;
};
// What the bridge publishes, and its one command.
function mqTopics(bt) {
  var rows = [['ex.tele', 'tele/' + bt + '/STATE'],
    ['ex.lwt', 'tele/' + bt + '/LWT']].map(function (e) { return mqExRow(t(e[0]), e[1], ''); });
  rows.push(mqExRow(t('ex.stateAll'), 'cmnd/' + bt + '/State', ''), mqExRow(t('ex.result'), 'stat/' + bt + '/RESULT', ''));
  return hd(t('mqEx')) + '<div class="topics mqx">' + rows.join('') + '</div><p class="note">' + T('mqExNote') + '</p>';
}
function mqExRow(what, topic, payload) {
  return '<div><span class="xd">' + esc(what) + '</span><span class="xc" translate="no" lang="en"><code>' + esc(topic) + '</code>' +
    (payload ? '<code class="pl">' + esc(payload) + '</code>' : '') + '</span></div>';
}
A.mqSw = function (k) { S.mqOn[k] = !S.mqOn[k]; };
function mqWhy(e) { return e === 'topic' ? 'mqBadTopic' : e === 'host' ? 'mqNeedHost' : 'mqBadPort'; }
// A save that fails says so where it is seen, whatever the scroll, and
// puts the cursor in the field to fix; the line under the form stays.
function mqFail() {
  toast(t('mqNotSaved', {why: t(mqWhy(S.mqErr))}));
  S.focusId = 'mq-' + S.mqErr;
}
A.mqClear = function () { S.mqClear = true; S.v['mq-pass'] = ''; };
A.mqSave = function () {
  var v = S.v, o = S.mqOn, port = +v['mq-port'];
  S.mqErr = o.en && !v['mq-host'].trim() ? 'host' : !(port >= 1 && port <= 65535) ? 'port' : null;
  if (S.mqErr) { mqFail(); return; }
  var tele = Math.min(3600, Math.max(10, +v['mq-tele'] || 60));
  v['mq-tele'] = String(tele);
  var body = {enabled: o.en, host: v['mq-host'].trim(), port: port, user: v['mq-user'], topic: v['mq-topic'] || null,
    telemetry_s: tele, ha_discovery: o.ha};
  if (v['mq-pass']) body.password = v['mq-pass']; else if (S.mqClear) body.password = null;
  S.mqSaving = S.busy.mq = true;
  S.mqSaveUntil = Date.now() + 15000;
  var sent = mqNow();
  api('PUT', '/api/mqtt', body).then(function (r) {
    S.busy.mq = false;
    if (r.ok && !S.mq) S.mqSaving = false; // the page was opened anew meanwhile
    else if (r.ok) {
      for (var k in body) if (k !== 'password') S.mq[k] = body[k];
      S.mq.password = {set: body.password === undefined ? !!(S.mq.password && S.mq.password.set) : body.password !== null};
      S.mq.state = o.en ? 'connecting' : 'off';
      if (!o.en) S.mqSaving = false;
      S.mq.topic = body.topic || S.mq.topic_default;
      S.mqWas = sent;
      if (mqNow() === sent) { // or what was typed since would go
        v['mq-pass'] = '';
        v['mq-topic'] = S.mq.topic;
        S.mqClear = false;
        S.mqWas = mqNow();
      }
      S.lastPoll = Date.now() - 500;
    } else {
      S.mqSaving = false;
      S.mqErr = {bad_topic: 'topic', bad_host: 'host', bad_port: 'port'}[r.error] || null;
      if (S.mqErr) mqFail(); else fail(r);
    }
    R();
  });
};

// ---- Firmware --------------------------------------------------------------

function loadFw() {
  var inst = S.fwInst;
  return api('GET', '/api/firmware', undefined, {timeout: 5000, quiet: inst ? 1 : 0}).then(function (r) {
    if (r.ok) S.fw = r.data;
    if (S.scr === 'fw') fwKnown();
    if (!inst || inst !== S.fwInst) return;
    // A download the page started: once the bridge restarts into it, or
    // stops answering, wait for it as after an upload.
    var ph = r.ok ? r.data.ota && r.data.ota.phase : null;
    if (ph === 'restart' || (!r.ok && !r.status)) {
      S.fwInst = null;
      S.fwAfter = {from: inst.from};
      waitRestart(t('waitUpdate'), '#fw');
    } else if (r.status === 401) {
      // Already back from the restart, which ended the session.
      S.fwInst = null;
      S.fwAfter = {from: inst.from};
      needLogin();
    } else if (ph !== 'download' && ph !== 'verify') S.fwInst = null;
  });
}
// The bridge has found a newer version by itself: what is in it, and the way to
// install it, are there without a tap. Asked once for each, whatever comes of it.
function fwKnown() {
  var o = S.fw && S.fw.ota || {};
  if (!S.upd || S.upd === S.fwSeen || S.fwChk && S.fwChk.latest === S.upd || S.busy.chk || S.busy.ch || S.up || S.fwInst || S.fwAfter || FW_BUSY[o.phase]) return;
  S.fwSeen = S.upd;
  A.fwCheck('known');
}
// Back from an update: the old version must not show as a rollback while
// the new state loads.
ENTER.fw = function () { if (S.fwAfter) S.fw = null; loadFw().then(R); loadZb().then(R); };
// Phases in which the bridge is taking an image: no second one then.
var FW_BUSY = {download: 1, upload: 1, verify: 1, restart: 1};
POLL.fw = [function () { return S.fwInst || S.fw && S.fw.ota && FW_BUSY[S.fw.ota.phase] ? 2000 : 5000; }, loadFw];

function rejText(e) {
  // The rescue system takes a larger one than fits beside this version.
  if (e === 'too_large' && S.fw && S.fw.layout === 'single') e = 'too_large_single';
  return ('rej.' + e) in BASE ? t('rej.' + e) : errText({status: 400, error: e});
}

function progress(label, pct, note) {
  var ind = pct == null;
  return '<div class="pc"><div class="hdr"><span class="el">' + esc(label) + '</span><span>' + (ind ? '' : T('u.pct', {n: pct})) + '</span></div>' +
    '<div class="prog' + (ind ? ' ind' : '') + '" role="progressbar" aria-valuemin="0" aria-valuemax="100"' + (ind ? '' : ' aria-valuenow="' + pct + '"') + ' aria-label="' + esc(label) + '">' +
    '<i' + (ind ? '' : ' style="width:' + pct + '%"') + '></i></div><p class="note">' + note + '</p></div>';
}

V.fw = function () {
  var f = S.fw, h = head(t('fwTitle'));
  if (!f) return h + hd(t('loading')) + card(skel(t('loading'), 2), 't0');
  // The channels are those of the project's own source.
  var o = f.ota || {}, up = S.up, chk = S.fwChk, ch = (f.channels || []).length > 1 && f.source_url === f.source_default;
  h += card(row(t('fk.run'), f.version) + row(t('fk.build'), f.build) + row(t('fk.slot'), te('ly.', f.layout || 'none')) + '<button type="button" class="r" data-a="fwSrc"><span class="k">' + T('fk.src') + '</span><span class="v url">' +
    (f.source ? esc(f.source).replace(/[.\/]/g, '$&<wbr>') : T('fwNoSrc')) + '</span>' + CHEV + '</button>' + (ch ? fwChan(f) : ''), 'm16') + (ch && f.channel === 'beta' ? '<p class="note">' + T('chn.betaNote') + '</p>' : '');
  var keep = T('fwKeepPower', {v: f.version});
  if (up) return h + progress(up.phase === 'verify' ? t('ph.verify') : t('ph.upload', {f: up.file}), up.phase === 'verify' ? 100 : up.pct, keep);
  // A download, from this page or another one.
  if (o.phase === 'download') return h + progress(t('ph.download', {v: o.version || ''}), o.pct == null ? null : o.pct, keep);
  if (o.phase === 'verify' || o.phase === 'restart') return h + progress(t('ph.verify'), 100, keep);
  // What the last update came to: rejected here, or after the restart.
  if (S.fwAfter && S.fwAfter.drop) {
    h += f.can_split ? '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span>' + T('bh.dropNot') + '</span></div>' :
      '<div class="alert g">' + ic('tick', 20) + '<span>' + T('bh.dropDone') + '</span></div>';
  } else if (S.fwAfter && S.fwAfter.from) {
    if (o.phase === 'rejected' || S.fwAfter.from === f.version) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span><b>' + T('fwBackTitle') + '</b>' + T('fwBack', {v: f.version}) + '</span></div>';
    else h += '<div class="alert g">' + ic('tick', 20) + '<span>' + T('fwDone', {v: f.version}) + '</span></div>';
  }
  var rej = S.fwRej || (o.phase === 'rejected' && o.error && !S.fwAfter ? o.error : null);
  if (rej) {
    h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span><b>' + T('fwRejTitle') + '</b>' + esc(rejText(rej)) +
      '<br><span class="sub">' + T('fwStill', {v: f.version}) + '</span></span></div>';
  }
  if (chk && chk.available) {
    h += '<div class="pc"><div class="t1">' + T('fwAvail', {v: chk.latest}) + '</div>' +
      (chk.notes && chk.notes.length ? '<div class="tips">' + chk.notes.map(function (n) { return '<div>' + esc(n) + '</div>'; }).join('') + '</div>' : '') +
      btn(S.busy.inst ? t('fwStarting') : t('fwInstall', {v: chk.latest}), 'fwInstall', {cls: 'sm mt', off: S.busy.inst}) + '</div>';
  }
  var busy = !!FW_BUSY[o.phase];
  // Without a release source, updates are only uploaded.
  h += (f.source ? '<div class="ac">' + btn(S.busy.chk ? t('fwChecking') : t('fwCheck'), 'fwCheck', {cls: 'sm' + (chk && chk.available ? ' b2' : ''), off: S.busy.chk || busy}) + '</div>' : '') +
    '<div class="db' + (busy ? '">' : dropCls('fw') + '" data-drop="fw">') + btn(t('fwUpload'), 'fwPick', {cls: 'sm b2', off: busy}) + (busy ? '' : dropLine()) + '</div>' + dropErr('fw');
  if (chk && !chk.available) h += '<p class="note">' + (chk.err ? esc(chk.err) : T('fwLatest', {v: chk.latest || f.version})) + '</p>';
  if (busy) h += '<p class="note">' + T('fwBusy') + '</p>';
  return h + '<p class="note">' + T('fwNote', {file: 'namibridge32-' + f.version + '-' + (f.build || '') + '.bin'}) + '</p><p class="note">' + T(f.layout === 'two' ? 'fwSafe.two' : 'fwSafe.single') + '</p>' + card(navRow(t('fk.radio'), S.zb && S.zb.firmware || '', '#zigbee'), 'm16') + fwOnly(f, busy) + fwBackHome(f, busy) + support();
};
// The ways to support the project, the same as on the website: the text, the
// address and the picture, drawn here so that the page loads nothing. The boba
// is site/assets/boba.png as vectors; PayPal's is its own mark, on a pale tile
// because its navy is lost on a dark page. By the hotspot there is no internet
// to follow them with.
var SUPPORT = [
  ['sup.boba', 'https://tasict.bobaboba.me', '0 0 240 240', '<path fill="#F3E6D6" d="M0 0h240v240H0z"/><circle cx="120" cy="132" r="96" fill="#EBD6BF"/>' +
    '<g stroke="#4A2E22" stroke-width="5" stroke-linecap="round" stroke-linejoin="round"><path stroke-width="16" d="m137 66 8-37"/><path stroke="#2F8F83" stroke-width="8" d="m137 66 8-37"/>' +
    '<path fill="#FBF7FF" d="M78 79q42-31 84 0"/><path fill="#E7B98A" d="m75.5 93 11.5 115q1 8 9 8h48q8 0 9-8l11.5-115z"/><rect x="66" y="80" width="108" height="13" rx="6.5" fill="#FBF7FF"/>' +
    '<path stroke="#EFD0B2" d="m82.5 101 5 40"/><path fill="none" stroke-width="3" d="M114.5 120q5.5 5 11 0M109 199v-53m0 3 24 7v32l-24 7"/>' +
    '<path stroke-width="8.4" d="M104 114.3h0M136 114.3h0"/><path stroke="#EE9981" stroke-width="6.4" d="M92.5 122.7h5.5M142 122.7h5.5"/>' +
    '<path stroke="#3A2219" stroke-width="15" d="M109 146h0M109 172.3h0M109 199h0M133 161h0M133 184h0"/></g>'],
  ['sup.paypal', 'https://paypal.me/tasict', '-7.3 -7.5 66 66', '<path fill="#E6F1FF" d="M-8-8h68v68H-8z"/>' +
    '<path fill="#002991" d="M38.914 13.35c0 5.574-5.144 12.15-12.927 12.15H18.49l-.368 2.322L16.373 39H7.056l5.605-36h15.095c5.083 0 9.082 2.833 10.555 6.77a9.687 9.687 0 0 1 .603 3.58z"/>' +
    '<path fill="#60CDFF" d="M44.284 23.7A12.894 12.894 0 0 1 31.53 34.5h-5.206L24.157 48H14.89l1.483-9 1.75-11.178.367-2.322h7.497c7.773 0 12.927-6.576 12.927-12.15 3.825 1.974 6.055 5.963 5.37 10.35z"/>' +
    '<path fill="#008CFF" d="M38.914 13.35C37.31 12.511 35.365 12 33.248 12h-12.64L18.49 25.5h7.497c7.773 0 12.927-6.576 12.927-12.15z"/>']
];
function support() {
  if (S.info.via === 'hotspot') return '';
  return hd(t('sup.hd')) + '<div class="sup">' + SUPPORT.map(function (s) {
    return '<a class="b" href="' + s[1] + '" target="_blank" rel="noopener noreferrer"><svg viewBox="' + s[2] + '" fill="none" aria-hidden="true">' + s[3] + '</svg>' + T(s[0]) + '</a>';
  }).join('') + '</div><p class="note">' + T('sup.note') + '</p>';
}
function fwChan(f) {
  var off = S.busy.ch || S.up || FW_BUSY[f.ota && f.ota.phase];
  return '<div class="r"><span class="k">' + T('fk.ch') + '</span><div class="seg" role="group" aria-label="' + T('fk.ch') + '">' + f.channels.map(function (c) {
    return '<button type="button" data-a="fwCh" data-v="' + esc(c) + '" aria-pressed="' + (c === f.channel) + '"' + dis(off) + '>' + esc(te('chn.', c)) + '</button>';
  }).join('') + '</div></div>';
}
A.fwCh = function (v) {
  var was = S.fw.channel;
  if (v === was) return;
  S.fw.channel = v;
  S.fwChk = S.fwRej = null; // that was the other one's
  S.busy.ch = true;
  api('PUT', '/api/firmware/channel', {channel: v}).then(function (r) {
    S.busy.ch = false;
    if (r.ok) S.fw = r.data;
    else { if (S.fw) S.fw.channel = was; fail(r); }
    R();
  });
  R();
};
// Somebody may build a version of their own. It is a switch like any other:
// what it does shows when a file comes.
function fwOnly(f, busy) {
  return card('<div class="r"><label class="tx" for="fw-only"><span class="t1">' + T('fwOnly') + '</span><span class="t2">' + T(f.signed_only ? 'fwOnlyOn' : 'fwOnlyOff') + '</span></label>' +
    sw(f.signed_only, 'fwOnly', f.signed_only ? 0 : 1, null, 'fw-only', busy) + '</div>', 'm16');
}
A.fwOnly = function (v) {
  var on = v === '1';
  S.fw.signed_only = on;
  if (S.fwRej && !/^http/.test(S.fwRej)) S.fwRej = null; // it was about the rule there was
  api('PUT', '/api/firmware/source', {signed_only: on}).then(function (r) {
    if (r.ok) return;
    if (S.fw) S.fw.signed_only = !on;
    fail(r);
    R();
  });
};
A.fwCheck = function (v) {
  S.busy.chk = true;
  if (v !== 'known') S.fwRej = S.fwAfter = null;
  api('POST', '/api/firmware/check', undefined, {timeout: 30000}).then(function (r) {
    S.busy.chk = false;
    S.fwChk = r.ok ? r.data : r.status === 401 || v === 'known' ? null : {available: false, err: errText(r)};
    R();
  });
  R();
};
A.fwInstall = function () {
  var v = S.fwChk && S.fwChk.latest, from = S.fw && S.fw.version;
  S.busy.inst = true;
  S.fwRej = null;
  api('POST', '/api/firmware/install', undefined, {timeout: 30000}).then(function (r) {
    S.busy.inst = false;
    if (r.ok) {
      S.fwChk = null;
      S.fwInst = {from: from};
      if (S.fw) S.fw.ota = {phase: 'download', pct: 0, error: null, version: v};
    } else fail(r);
    R();
  });
  R();
};
// The way back to Tasmota: its own file, or, where it left its rescue
// system in the flash, that one. Nobody who never had Tasmota is asked back.
function fwBackHome(f, busy) {
  if (!can('tasmota') || !f.tasmota) return '';
  return hd(t('bh.hd')) + card(link(t('bh.file'), 'bhAsk') + (f.rescue ? link(t('bh.rescue'), 'bhRescue') : '') + (f.can_split ? link(t('bh.drop'), 'bhDrop', null, 'bd') : ''), 't0' + (busy ? ' vh' : '')) + '<p class="note">' + T('bh.note') + '</p>';
}
A.bhAsk = function () { ask(t('bh.title'), t('bh.lead', {n: Math.floor((S.fw.room || 0) / 1024)}), t('bh.pick'), 'bhPick', true); };
A.bhPick = function () { S.sheet = null; S.fwOther = true; document.getElementById('f-bin').click(); };
A.bhRescue = function () { ask(t('bh.resTitle'), t('bh.resLead'), t('bh.resGo'), 'bhRescueGo', true); };
A.bhRescueGo = function () {
  S.busy.ask = true;
  api('POST', '/api/firmware/rescue').then(function (r) { S.busy.ask = false; S.sheet = null; if (r.ok) go('left'); else fail(r); R(); });
};
// Two slots, as a new installation has them, in the place of the rescue system.
A.bhDrop = function () { ask(t('bh.dropTitle'), t('bh.dropLead') + (S.fw.build === 'zbgw03' ? t('bh.dropBig') : ''), t('bh.dropGo'), 'bhDropGo', true); S.sheet.warn = [t('bh.dropWarnT'), t('bh.dropWarn')]; };
A.bhDropGo = function () {
  S.busy.ask = true;
  api('POST', '/api/firmware/split').then(function (r) {
    S.busy.ask = false;
    S.sheet = null;
    if (r.ok) { S.fwAfter = {drop: 1}; waitRestart(t('bh.dropWait'), '#fw'); } else { fail(r); R(); }
  });
  R();
};
// The bridge now runs something else: this page has nobody to talk to.
V.left = function () {
  return '<div class="hero okc">' + ic('check', 40) + '</div><h1>' + T('bh.done') + '</h1><p class="lead">' + T('bh.doneLead') + '</p>' + btn(t('bh.reload'), 'reload', {cls: 'b2', v: 1});
};
A.reload = function () { location.href = '/'; };
// Where new versions are looked for: the project's own site, or another one.
A.fwSrc = function () { S.v.src = S.fw.source_url || ''; S.sheet = {k: 'src'}; S.focusId = 'src'; };
SHEETS.src = function (sh) {
  var own = S.fw && S.fw.source_default;
  return sheetHead(t('fk.src'), t(own ? 'src.leadOwn' : 'src.lead')) + '<form data-f="srcSave" class="col"><label class="lbl" for="src">' + T('src.url') + '</label>' + inp('src', {cls: 'in', max: 199, ph: own || 'https://', mode: 'url', bad: !!sh.err}) + errLine(sh.err) +
    sheetBtns(t(sh.busy ? 'saving' : 'save'), null, {type: 'submit', off: sh.busy}) +
    (own && own !== S.fw.source_url ? btn(t('src.own'), 'srcOwn', {cls: 'b3', off: sh.busy}) : '') + '</form>';
};
A.srcOwn = function () { S.v.src = S.fw.source_default; A.srcSave(); };
A.srcSave = function () {
  var sh = S.sheet;
  sh.busy = true;
  api('PUT', '/api/firmware/source', {url: (S.v.src || '').trim()}).then(function (r) {
    sh.busy = false;
    if (r.ok) { S.sheet = S.fwChk = null; toast(t('saved')); loadFw().then(R); } else sh.err = errText(r);
    R();
  });
};
A.fwPick = function () { S.fwOther = false; S.dropBad = null; document.getElementById('f-bin').click(); };
// Streams the file to the bridge. XMLHttpRequest, because fetch can't
// report upload progress.
function fwUpload(file, other) {
  S.fwChk = null;
  S.fwAfter = null;
  // A factory image (-factory.bin) is for a first install over USB: it
  // holds the bootloader and partition table too.
  if (/-factory\.bin$/i.test(file.name)) { S.fwRej = 'factory'; R(); return; }
  S.fwRej = null;
  S.up = {phase: 'upload', pct: 0, file: file.name};
  var from = S.fw && S.fw.version;
  var x = new XMLHttpRequest();
  x.open('POST', '/api/firmware/upload' + (other ? '?other=1' : ''));
  x.setRequestHeader('X-Nami', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = function (e) {
    if (e.lengthComputable && S.up) { S.up.pct = Math.min(100, Math.floor(e.loaded * 100 / e.total)); R(); }
  };
  x.upload.onload = function () { if (S.up) { S.up.phase = 'verify'; S.up.pct = 100; R(); } };
  x.onload = function () {
    var d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    S.up = null;
    if (x.status >= 200 && x.status < 300 && other) go('left');
    else if (x.status >= 200 && x.status < 300) { S.fwAfter = {from: from}; waitRestart(t('waitUpdate'), '#fw'); }
    else if (x.status === 401) needLogin();
    else S.fwRej = d && d.error || 'http_' + x.status;
    R();
  };
  // No answer after the whole file went up: most likely the bridge is
  // already restarting into it. The firmware page will tell.
  x.onerror = function () {
    var sent = S.up && S.up.phase === 'verify';
    S.up = null;
    if (sent && other) go('left');
    else if (sent) { S.fwAfter = {from: from}; waitRestart(t('waitUpdate'), '#fw'); } else toast(t('e.network'));
    R();
  };
  x.send(file);
  R();
}
// The outcome of an upload stays until the page is left; signing in again
// after the restart doesn't count.
LEAVE.fw = function (to) { if (!LOGIN_SCREENS[to]) S.fwAfter = S.fwRej = S.fwChk = S.fwSeen = null; };
