// SPDX-License-Identifier: GPL-3.0-or-later
//
// Taking the place of a Tasmota bridge: read it, unplug it, take over. Each
// screen has the one thing to do now. What was read waits on the bridge, so
// the page can be left and opened again; only the last screen is this
// page's own, S.mvIn, how many devices came along.
//
// Its backup (tools/tasmota_backup.py) does as well. The page reads the file:
// drivers, MQTT and triggers go to where they are set by hand, too, and what
// its Zigbee answered goes to the bridge, which reads it like the old bridge.

function loadMv() { return api('GET', '/api/zigbee/move').then(function (r) { if (r.ok) S.mv = r.data; }); }
// Where it stands, for the row that leads here.
function mvRow() {
  var m = S.mv || {}, k = {reading: t('mv.now'), ready: m.state === 'ready' && tn('mv.wait', m.devices)}[m.state];
  return k ? navRow(t('mv.row'), k, '#move') : link(t('mv.row'), 'nav', '#move');
}

// With Zigbee off here the old bridge may go on, and is unplugged later.
function mvLater() { return !!S.zb && S.zb.state === 'disabled' && !(S.mv || {}).here; }

ENTER.move = function () { S.mvErr = S.mvF = null; S.v['mv-pw'] = ''; Promise.all([loadMv(), loadZb()]).then(R); };
LEAVE.move = function (to) { if (to !== 'login' && to !== 'offline') S.mvIn = null; };
POLL.move = [function () { return S.mv && S.mv.state === 'reading' ? 700 : 0; }, loadMv];
V.move = function () {
  var m = S.mv, count = function (n, on) { return '<div class="hero ripple' + (on ? ' on' : '') + '" role="status"><b>' + n + '</b></div>'; };
  if (S.mvIn != null) {
    var l = S.mvAs.later;
    return '<div class="hero okc">' + ic('check', 40) + '</div>' + head(tn('mv.in', S.mvIn), t(l ? 'mv.laterIn' : 'mv.inLead')) + (S.mvAs.here ? '' : alertW(l ? t('zbo.after', {host: S.mvAs.host}) : t('mv.keepOff'))) + (S.mvAs.file ? '' : '<p class="note">' + T('mv.left') + '</p>') + '<div class="grow"></div>' + btn(t('mv.see'), 'nav', {v: '#devices', cls: 'mt'});
  }
  if (!m) return head(t('mv.title'), t('mv.lead')) + card(skel(t('loading'), 2), 'm16');
  if (m.state === 'reading') {
    var part = m.total ? m.done / m.total : 0;
    return count(m.devices, 1) + head(t('mv.run')) + progress(t('mv.p.' + m.step, {n: m.done, all: m.total}), Math.round({network: 1, devices: 2 + 58 * part, keys: 60 + 39 * part}[m.step]), T('mv.runNote'));
  }
  if (m.state === 'ready') {
    return count(m.devices) + head(tn('mv.got', m.devices), t(m.here ? 'mv.hereLead' : mvLater() ? 'mv.laterLead' : 'mv.gotLead', {host: m.host})) + (S.mvErr ? alertW(S.mvErr) : '') +
      btn(t('mv.go'), 'mvGo', {cls: 'mt', off: S.busy.mv}) + btn(t('mv.again'), 'mvDrop', {cls: 'b3', off: S.busy.mv}) + (m.file ? '' : '<p class="note ctr">' + T('mv.left') + '</p>');
  }
  if (S.mvF) return mvFile(S.mvF);
  var err = S.mvErr || m.error && ('mv.e.' + m.error in BASE ? t('mv.e.' + m.error) : te('nt.e.', m.error));
  return head(t('mv.title'), t('mv.lead')) + '<form data-f="mvRead" class="m16"><label class="lbl" for="mv-host">' + T('nt.host') + '</label>' + inp('mv-host', {cls: 'in', max: 71, bad: !!err}) +
    '<label class="lbl" for="mv-pw">' + T('nt.pw') + '</label>' + inp('mv-pw', {cls: 'in', max: 64, pw: 1}) + errLine(err) + btn(t('mv.read'), '', {type: 'submit', cls: 'mt', off: S.busy.mv}) + '</form><p class="note">' + T('mv.readNote') + '</p>' +
    hd(t('mv.f.hd')) + card(link(t('mv.f.pick'), 'mvPick'), 't0') + '<p class="note">' + T('mv.f.note') + '</p>' +
    hd(t('mv.or')) + card(link(t('nt.get'), 'ntAsk'), 't0') + '<p class="note">' + T('mv.orNote') + '</p>';
};
function mvDo(method, body, then) {
  var sh = S.sheet;
  S.busy.mv = true;
  S.mvErr = null;
  // Taking over puts everything in its place, which takes its time.
  api(method, '/api/zigbee/move', body, {timeout: 30000}).then(function (r) {
    S.busy.mv = S.busy.ask = false;
    if (S.sheet === sh) S.sheet = null;
    if (!r.ok) S.mvErr = errText(r);
    else if (then) then();
    loadMv().then(R);
  });
}
A.mvRead = function () { mvDo('POST', {host: hostOf('mv-host'), password: S.v['mv-pw'] || ''}); };
A.mvDrop = function () { mvDo('DELETE'); };
// Only the person knows whether the old bridge is unplugged, so they are asked,
// unless it may go on or was this very board.
A.mvGo = function () {
  var own = S.mv.own, same = own && S.mv.same;
  if (!S.mv.here && !mvLater()) ask(t('mv.offQ'), same ? t('mv.offSame') : own ? tn('mv.offOwn', own) : t('mv.offLead'), t('mv.offGo'), 'mvGoGo', own && !same);
  else if (same) ask(t('mv.qSame'), t('mv.qSameLead'), t('mv.go'), 'mvGoGo');
  else if (own) ask(t('mv.q'), tn('mv.qLead', own), t('mv.go'), 'mvGoGo', true);
  else A.mvGoGo();
};
A.mvGoGo = function () {
  if (S.sheet) { S.busy.ask = true; S.sheet.wait = t('mv.taking'); }
  mvDo('PUT', {replace: true}, function () {
    S.mvIn = S.mv.devices;
    S.mvAs = S.mv;
    S.mvAs.later = mvLater();
    D.rev = 0;
    waitRestart(t('waitRestart'), '#move');
  });
};

// ---- From its backup -----------------------------------------------------------

A.mvPick = function () { choose1('.jsonl', function (f) { readFile(f, mvParse); }); };
A.mvBack = function () { S.mvF = S.mvErr = null; };
function mvParse(text) {
  var f = {zb: [], drv: [], hand: []}, put;
  try {
    text.split('\n').forEach(function (line) {
      if (!line) return;
      var x = JSON.parse(line);
      if (x.namibridge32 === 'import') { f.head = x; f.zb.push(line); }
      else if (x.cmd) f.zb.push(line);
      else if (x.note) f.hand.push(x);
      else if ((put = /^drivers\/([\w.-]+)$/.exec(x.put))) f.drv.push({name: put[1], text: x.text});
      else if (x.put === 'mqtt' || x.put === 'rules') f[x.put] = x.body;
    });
  } catch (e) { f.head = null; }
  S.mvF = f.head ? f : null;
  S.mvErr = f.head ? null : t('e.bad_file');
  if (f.mqtt) api('GET', '/api/mqtt').then(function (r) { f.own = r.ok && r.data.host; R(); });
}
function mvFile(f) {
  var r = f.rules || {rules: [], links: []}, rows = [[t('tab.devices'), f.head.devices], [t('tab.triggers'), r.rules.length], [t('lkHd'), r.links.length], [t('dr.title'), f.drv.length]]
    .filter(function (x, i) { return !i || x[1]; }).map(function (x) { return row(x[0], x[1]); }).join('');
  if (f.mqtt) rows += row('MQTT', f.own ? t('mv.f.own', {host: f.own}) : f.mqtt.host);
  return head(t('mv.f.title', {name: f.head.name}), t('mv.f.lead')) + card(rows, 'm16') + (S.mvErr ? alertW(S.mvErr) : '') +
    btn(t('mv.f.go'), 'mvBring', {cls: 'mt', off: S.busy.mv}) + btn(t('mv.f.other'), 'mvBack', {cls: 'b3', off: S.busy.mv}) +
    (f.hand.length ? hd(t('mv.f.hand')) + card(f.hand.map(function (n) {
      return '<div class="r"><span class="tx"><span class="t1">' + esc(n.name + (n.line ? ':' + n.line : '')) + '</span><span class="t2 mono wrap">' + esc(n.text || n.why) + '</span></span></div>';
    }).join(''), 't0') + '<p class="note">' + T('mv.f.handNote') + '</p>' : '');
}
// One after the other; what fails ends it, and starting over does no harm:
// the triggers keep their ids.
A.mvBring = function () {
  var f = S.mvF, jobs = f.drv.map(function (d) { return function () { return api('PUT', '/api/drivers/' + enc(d.name), new Blob([d.text]), {type: 'text/plain'}); }; });
  if (f.mqtt && !f.own) jobs.push(function () { return api('PUT', '/api/mqtt', f.mqtt); });
  if (f.rules) {
    jobs.push(function () {
      return api('GET', '/api/rules').then(function (r) {
        if (!r.ok) return r;
        var doc = r.data;
        ['rules', 'links'].forEach(function (k) {
          doc[k] = (doc[k] || []).filter(function (x) { return !byId(f.rules[k], x.id); }).concat(f.rules[k]);
        });
        if (f.rules.yeelights) doc.yeelights = f.rules.yeelights.concat((doc.yeelights || []).filter(function (y) { return !f.rules.yeelights.some(function (x) { return x.name === y.name; }); }));
        if (f.rules.place && !doc.place) doc.place = f.rules.place;
        return api('PUT', '/api/rules', doc).then(function (p) { if (p.ok) TR.doc = doc; return p; });
      });
    });
  }
  if (f.zb.length > 1) jobs.push(function () { return api('POST', '/api/zigbee/move/file', new Blob([f.zb.join('\n') + '\n']), {timeout: 60000}); });
  S.busy.mv = true;
  S.mvErr = null;
  (function next(r) {
    if (r && !r.ok) S.mvErr = errText(r);
    else if (jobs.length) return jobs.shift()().then(next);
    else {
      if (f.zb.length < 2) toast(t('saved')); // no devices, so nothing more to take over
      if (S.mvF === f) S.mvF = null;
    }
    S.busy.mv = false;
    return loadMv().then(R);
  })();
};
