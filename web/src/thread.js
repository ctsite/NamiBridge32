// SPDX-License-Identifier: GPL-3.0-or-later
//
// Thread on the board's second radio (GET /api/thread). The bridge only leads
// Thread's packets into the home's network: whoever has the network's
// credentials adds the devices and runs them, so none of them is in this
// page's list, and handing those over is the one thing to do here.

function loadTh() { return api('GET', '/api/thread').then(function (r) { if (r.ok) S.th = r.data; }); }
function thBad(x) { return {no_firmware: 1, old_firmware: 1, new_firmware: 1, failed: 1}[x.state]; }
// It runs, but has no network for the first seconds.
function thBegins(x) { return x.state === 'starting' || x.state === 'running' && !/^(leader|router|child)$/.test(x.role); }
function thText(x) { return thBegins(x) ? t('th.s.starting') : x.state === 'running' ? t('zb.chan', {n: x.channel}) : te('th.s.', x.state); }
function thRow() {
  var x = S.th;
  return x ? radioRow('thread', 'Thread', thText(x), thBad(x) ? 'warn' : '', '#thread', sw(x.on, 'thSet', x.on ? 'off' : 'on', 'Thread', null, S.busy.th)) : '';
}

LEAVE.thread = function () { S.thErr = null; };
ENTER.thread = function () { loadTh().then(R); };
POLL.thread = [2000, loadTh];
V.thread = function () {
  var x = S.th, h = head('Thread', t('th.lead')), n = x && x.devices;
  if (!x) return h + card(skel(t('loading'), 3), 'm16');
  if (S.thUp) return h + progress(t('zb.fwUp', {f: S.thUp.file}), S.thUp.pct, T('zb.fwKeep'));
  if (S.thErr) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('zb.fwBad') + '</b>' + esc(S.thErr) + '</span></div>';
  if (/^(no|old|new)_firmware$/.test(x.state)) {
    return h + card('<span class="hero sm">' + ic('thread', 32) + '</span><h2>' + te('th.fwT.', x.state) + '</h2><p class="lead">' + T(x.state === 'new_firmware' ? 'th.fwNew' : 'th.fwLead') + '</p>' + btn(t('zb.fwPick'), 'thFw') + dropLine() + dropErr('thread') +
      '<a class="b b3" href="' + radioFiles() + '" target="_blank" rel="noopener noreferrer">' + T('zb.fwGet') + '</a>', 'empty m16 db', 'thread');
  }
  if (x.state === 'off' || x.state === 'failed') {
    return h + '<div class="card empty m16"><span class="hero sm">' + ic('thread', 32) + '</span><h2>' + T(x.state === 'off' ? 'th.offT' : 'th.failT') + '</h2><p class="lead">' + T(x.state === 'off' ? 'th.offLead' : x.error === 'memory' ? 'e.memory' : 'th.failLead') + '</p>' + btn(t(x.state === 'off' ? 'th.on' : 'th.again'), 'thSet', {v: 'on', off: S.busy.th}) + '</div>' + (x.firmware ? thRadio(x) : '');
  }
  if (x.state !== 'running') return h + alertW(t('th.s.' + (x.state === 'updating' ? 'updating' : 'starting')), 1);
  // With another border router in the network, devices may be known to that one alone.
  return h + (thBegins(x) ? alertW(t('th.s.starting'), 1) : '') +
    card((x.others ? '' : row(t('zb.dev'), n)) + row(t('th.name'), x.name) + row(t('bi.chan'), x.channel) + (x.via ? row(t('th.via'), x.via === 'ethernet' ? t('ethernet') : 'Wi-Fi') : ''), 'm16') +
    hd(t('th.add')) + card(link(t('th.cred'), 'thCred', null, '', ic('copy', 20)), 't0') + '<p class="note">' + T('th.addNote') + '</p>' +
    card(link(t('th.use'), 'thUse') + link(t('th.new'), 'thNew', null, 'bd'), 'm24') + '<p class="note">' + T('th.useNote') + '</p>' + thRadio(x);
};
function thRadio(x) {
  var v = /OPENTHREAD\/([\d.]+\d)/.exec(x.firmware);
  return card(row(t('zb.radio'), v ? 'OpenThread ' + v[1] : x.firmware) + '<button type="button" class="r lnk" data-a="thFw"><span class="tx">' + T('zb.fw') + dropLine() + '</span></button>', 'm24', 'thread') + dropErr('thread');
}

// Off and on is back where it was, so it is asked about only when devices lose
// their way meanwhile.
A.thSet = function (v) {
  var n = (S.th || {}).devices || 0;
  if (v === 'off' && n) return ask(t('th.stopT'), tn('th.stop', n), t('th.stopGo'), 'thOff');
  thPut(v === 'on');
};
A.thOff = function () { S.sheet = null; thPut(false); };
function thPut(on) {
  S.busy.th = true;
  api('PUT', '/api/thread', {on: on}).then(function (r) {
    S.busy.th = false;
    if (!r.ok) fail(r);
    loadTh().then(R);
  });
}

// Whoever has the credentials is in the network: they are read only now, and
// not kept.
A.thCred = function () {
  api('GET', '/api/thread/network').then(function (r) {
    if (S.scr !== 'thread' || S.sheet) return; // never over what somebody went on to
    if (!r.ok) return fail(r);
    S.sheet = {k: 'thCred', text: r.data.dataset};
    R();
  });
};
SHEETS.thCred = function (sh) {
  return sheetHead(t('th.credT'), t('th.credLead')) + '<textarea class="in ds" readonly id="cptext" aria-label="' + T('th.credT') + '">' + esc(sh.text) + '</textarea><p class="note">' + T('th.credHow') + '</p>' +
    '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + btn(t('th.copy'), 'thCopy') + '</div>';
};
A.thCopy = function () {
  if (copyText(S.sheet.text, 'thread')) { S.sheet = null; toast(t('copied')); }
};
A.thUse = function () {
  S.v['th-ds'] = '';
  S.sheet = {k: 'thUse'};
  S.focusId = 'th-ds';
};
SHEETS.thUse = function (sh) {
  var n = (S.th || {}).devices || 0;
  return sheetHead(t('th.useT'), t('th.useLead')) + '<form data-f="thUseGo" class="col"><label class="lbl" for="th-ds">' + T('th.credT') + '</label>' + inp('th-ds', {cls: 'in mono', max: 600, bad: !!sh.err, ac: 'off'}) +
    errLine(sh.err) + (n ? '<p class="note">' + Tn('th.lose', n) + '</p>' : '') + sheetBtns(t('th.useGo'), null, {type: 'submit', off: S.busy.ask}) + '</form>';
};
A.thUseGo = function () { thNet('PUT', '/api/thread/network', {dataset: (S.v['th-ds'] || '').replace(/\s/g, '')}, 'th.used'); };
A.thNew = function () { ask(t('th.newT'), tn('th.newLead', (S.th || {}).devices || 0), t('zb.newGo'), 'thNewGo', 1); };
A.thNewGo = function () { thNet('POST', '/api/thread/new-network', null, 'zb.newDone'); };
function thNet(m, url, b, done) {
  var sh = S.sheet;
  S.busy.ask = true;
  sh.err = null;
  api(m, url, b).then(function (r) {
    S.busy.ask = false;
    if (r.ok) { S.v['th-ds'] = ''; if (S.sheet === sh) S.sheet = null; toast(t(done)); loadTh().then(R); } else sh.err = errText(r);
    R();
  });
}

A.thFw = function () {
  S.thErr = S.dropBad = null;
  choose1('.gbl,application/octet-stream', thFwAsk);
};
function thFwAsk(f) {
  S.thErr = null;
  ask(t('th.fwQ'), t('th.fwQLead', {f: f.name}), t('zb.fwGo'), 'thFwGo');
  S.sheet.file = f;
  R();
}
A.thFwGo = function () { radioSend('/api/thread/firmware', '#thread', 'thUp', 'thErr', loadTh, {not_radio_firmware: 'th.notFw'}); };
