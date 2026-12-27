// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Bridge tab: what is set once. The Zigbee network with its keys, and
// drivers for devices; the other pages behind it are in settings.js.

function loadBridge() {
  var no = S.hnNo;     // see refreshInfo()
  return api('GET', '/api/bridge').then(function (r) { if (r.ok && no === S.hnNo) { S.bi = r.data; S.bi.rx = Date.now(); } });
}
function loadZb() { return api('GET', '/api/zigbee').then(function (r) { if (r.ok) S.zb = r.data; }); }
// What was brought over from a Tasmota bridge and has no device here yet.
function loadNames() {
  return api('GET', '/api/zigbee/names').then(function (r) {
    if (!r.ok) return;
    S.nms = r.data;
    if (!S.nms.waiting) S.old = [];
    else if (S.nms.waiting !== (S.old || []).length) return api('GET', '/api/zigbee/names?list=1').then(function (l) { if (l.ok) S.old = l.data.names; });
  });
}
function loadDrivers() { return api('GET', '/api/drivers').then(function (r) {
  if (!r.ok) return;
  S.drvOwn = r.data.builtin || [];
  S.drv = r.data.drivers;
  S.drv.forEach(function (d) { d.name = d.name.replace(/\.zb$/, ''); });
}); }
// "Ethernet" or the Wi-Fi network's name: how the bridge is reached now.
function routeText(w) { return w.route === 'ethernet' ? t('ethernet') : w.ssid || t('nw.none'); }
// The MQTT state in words, with what went wrong, and its colour.
function mqText(st, err) { return te('ms.', st || 'off') + (st === 'error' && err ? t('sep') + te('mqErr.', err) : ''); }
function mqCls(st) { return {connecting: 'warn', error: 'bad'}[st] || ''; }
// What this board's firmware can do (GET /api/info).
function can(f) { return (S.info.features || []).indexOf(f) >= 0; }
function zbText(z) {
  if (z.repeater && z.state === 'online') return t('rp.s.on', {n: z.channel});
  if (z.repeater && rpOut(z)) return t('rp.s.out');
  return z.state === 'online' ? t('zb.chan', {n: z.channel}) : t({disabled: 'zbo.off', old_firmware: 'zb.old'}[z.state] || (RADIO_BAD[z.state] ? 'zb.down' : 'zb.wait'));
}

ENTER.bridge = function () { loadBridge().then(R); loadZb().then(R); loadDrivers().then(R); loadBt().then(R); loadTz().then(R); };
POLL.bridge = [5000, function () { return Promise.all([loadBridge(), loadZb(), loadBt()]); }];
V.bridge = function () {
  var b = S.bi || {}, w = b.network || {}, m = b.mqtt || {}, go2 = function (icon, k, v, h, cls, more) {
    return '<button type="button" class="r" data-a="nav" data-v="' + h + '"><span class="mg">' + ic(icon, 22) + '</span><span class="tx' + (more ? '"><span class="t1">' : ' t1">') + esc(k) + (more ? '</span><span class="t2 ok">' + esc(more) + '</span>' : '') + '</span><span class="v fx' + (cls ? ' ' + cls : '') + '">' + esc(v || '') + '</span>' + CHEV + '</button>';
  };
  return '<h1 class="big">' + T('tab.bridge') + '</h1>' + card(go2('map', t('tab.map'), '', '#map'), 'm16') + card(go2('wifi', t('nt.title'), S.bi ? routeText(w) : '', '#net') + go2('mqtt', t('tab.mqtt'), S.bi ? te('ms.', m.state || 'off') : '', '#mqtt', mqCls(m.state)) +
    go2('clock', t('tm.t'), tzNow() ? hm(tzMin(tzNow())) : '', '#time'), 'm16') +
    radiosCard() + card(go2('drivers', t('dr.title'), S.drv && S.drv.length ? String(S.drv.length) : '', '#drivers') + go2('fw', t('tab.fw'), b.version, '#fw', '', S.upd && t('fwAvail', {v: S.upd})) + go2('logs', t('tab.logs'), '', '#logs') + go2('info', t('infoTitle'), '', '#info'), 'm16') +
    card(link(t('restart'), 'restartAsk') + (adm() === 'set' ? link(t('signOut'), 'logout') : ''), 'm16');
};
// The two radios side by side: over Wi-Fi some boards have room for only one
// of them. Without Bluetooth Zigbee's switch is there for moving to another bridge. A switch shows what runs, not what was asked for.
function btRuns(b) { return b.on && b.state !== 'cable'; }
function radioRow(icon, name, sub, cls, to, s) {
  var x = '<span class="mg">' + ic(icon, 22) + '</span><span class="tx"><span class="t1">' + esc(name) + '</span><span class="t2' + (cls ? ' ' + cls : '') + '">' + esc(sub) + '</span></span>';
  return '<div class="r lr">' + (to ? '<button type="button" class="lrb" data-a="nav" data-v="' + to + '">' + x + CHEV + '</button>' : '<div class="lrb">' + x + '</div>') + s + '</div>';
}
function radiosCard() {
  var z = S.zb, b = S.bt;
  if (!z || !b) return card(skel(t('loading'), 2), 'm16');
  var both = b.state !== 'none', run = btRuns(b), ar = can('around') && btOn(), odd = {restart: 'bl.later', failed: 'bl.not', memory: 'bl.not'}[b.state];
  return card(radioRow('d.relay', 'Zigbee', zbText(z), z.state === 'old_firmware' || rpOut(z) ? 'warn' : RADIO_BAD[z.state] ? 'bad' : '', '#zigbee', sw(z.on, 'zbSet', z.on ? 'off' : 'on', 'Zigbee')) +
    (both ? radioRow('bt', t('bl.name'), ar ? arNear() : t(!run ? 'zbo.off' : odd || 'bl.on'), odd && run ? 'warn' : '', ar && '#around', sw(run, 'btSet', null, t('bl.name'), null, S.busy.bt)) : ''), 'm16') +
    (!both ? '' : odd && run ? btNote() : b.one_radio ? '<p class="note">' + T('zbo.one') + '</p>' : run ? '<p class="note">' + esc(btHears()) + '</p>' : '');
}
A.btSet = function () {
  var b = S.bt, on = !btRuns(b);
  if (on && b.one_radio && S.zb.on) return A.zbSet('off', true);
  b.on = on;
  S.busy.bt = true;
  api('PUT', '/api/bluetooth', {on: on}).then(function (r) {
    S.busy.bt = false;
    if (!r.ok) fail(r);
    loadBt().then(R);
  });
};
// Zigbee's switch takes a restart. Where only one radio fits, the other one
// changes with it, and the question says so. A press comes with its button as
// the second argument, which is no wish for Bluetooth.
A.zbSet = function (v, swap) {
  swap = swap === true;
  Promise.all([loadBt(), loadZb()]).then(function () {
    var b = S.bt || {}, z = S.zb || {}, n = !z.repeater && z.devices || 0, on = v === 'on';
    // The old bridge first: nothing else keeps the two from running at once.
    if (on && z.after) ask(t('zbo.afterT'), t('zbo.after', {host: z.after}), t('zbo.afterGo'), 'zbSetGo');
    else if (on && b.one_radio && btRuns(b)) ask(t('zbo.toZb'), t('zbo.toZbLead'), t('zbo.toZbGo'), 'zbSetGo');
    else if (on) ask(t('zbo.onT'), t('zbo.onLead'), t('zbo.on'), 'zbSetGo');
    else if (b.one_radio && (swap || b.on)) ask(t('zbo.toBt'), tn('zbo.toBtLead', n), t('zbo.toBtGo'), 'zbSetGo');
    else ask(t('zbo.offT'), tn('zbo.offLead', n), t('zbo.offGo'), 'zbSetGo');
    S.sheet.put = on && z.after ? {on: on, after: z.after} : {on: on}; // which one they say is unplugged
    S.sheet.bt = swap && !b.on;
    R();
  });
};
A.zbSetGo = function () {
  var sh = S.sheet;
  S.busy.ask = true;
  sh.err = null;
  (sh.bt ? api('PUT', '/api/bluetooth', {on: true}) : Promise.resolve({ok: true})).then(function (r) {
    return r.ok ? api('PUT', '/api/zigbee', sh.put) : r;
  }).then(function (r) {
    S.busy.ask = false;
    if (!r.ok) sh.err = errText(r);
    else if (r.data.restart) waitRestart(t('waitRestart'), location.hash);
    else S.sheet = null;
    R();
  });
};

// ---- The Zigbee network ----------------------------------------------------------

LEAVE.zigbee = function () { S.zbErr = null; };
ENTER.zigbee = function () { loadZb().then(R); loadNames().then(R); if (can('move')) loadMv().then(R); };
POLL.zigbee = [function () { return S.zb && S.zb.repeater ? 1000 : 2000; }, function () { return Promise.all([loadZb(), loadNames(), can('move') && loadMv()]); }];
V.zigbee = function () {
  var z = S.zb, h = head(t('zb.title'), t('zb.lead'));
  if (!z) return h + card(skel(t('loading'), 3), 'm16');
  if (S.zbUp) return h + progress(t('zb.fwUp', {f: S.zbUp.file}), S.zbUp.pct, T('zb.fwKeep'));
  if (S.zbErr) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('zb.fwBad') + '</b>' + esc(S.zbErr) + '</span></div>';
  if (z.state === 'disabled') return h + (z.after ? alertW(t('zbo.after', {host: z.after})) : '') + zbOffCard() + (can('move') ? card(mvRow(), 'm24') : '');
  if (z.repeater && z.state !== 'old_firmware') return repeaterView(z);
  if (z.state === 'old_firmware') return h + radioFirst() + card(row(t('zb.radio'), z.firmware), 'm16') + oldNames();
  h += radioAlert(z.state) + card(row(t('zb.dev'), z.devices) + row(t('bi.chan'), z.channel) + row('PAN ID', z.pan) + row(t('zb.radio'), z.firmware) + (z.firmware_file ? radioFwRow() : ''), 'm16', z.firmware_file && 'radio') + dropErr('radio');
  h += hd(t('zb.bk')) + card(link(t('zb.save'), 'zbSave', null, '', ic('fw', 20)) + link(t('zb.load'), 'zbLoad'), 't0') + '<p class="note">' + T('zb.bkNote') + '</p>';
  h += oldNames();
  if (can('repeater')) h += card(link(t('rp.go'), 'rpAsk', null, '', ic('d.relay', 20)), 'm24') + '<p class="note">' + T('rp.goNote') + '</p>';
  return h + card(link(t('zb.new'), 'zbNew', null, 'bd'), 'm24');
};

// ---- As a repeater ---------------------------------------------------------------

// The radio strengthens somebody else's network and the bridge's own rests.
// Out of a network there is one step, search; what went wrong last time is
// said in its place, with what to do about it.
function rpOut(z) { return z.repeater && {no_network: 1, choosing: 1, searching: 1, joining: 1}[z.state]; }
function repeaterView(z) {
  var on = z.state === 'online', hunt = z.state === 'searching', q = lqiOf(z.lqi),
    k = {online: 'on', searching: 'look', joining: 'join', choosing: 'pick'}[z.state] || z.error || 'new';
  if (!on && !rpOut(z)) return head(t('rp.title')) + radioAlert(z.state) + rpOwn(z);
  var h = '<div class="hero' + (hunt || on ? ' ripple' : '') + (hunt ? ' on' : '') + '">' + (hunt ? '<b>0:' + ('0' + z.left).slice(-2) + '</b>' : z.state === 'joining' ? spin(36) : ic('d.relay', 36)) + '</div>' + head(te('rp.t.', k), te('rp.l.', k));
  if (on) {
    h += (z.lqi && q === 'weak' ? alertW(t('rp.weak')) : '') + card(row(t('bi.chan'), z.channel) + row('PAN ID', z.pan) + row(t('rp.way'), z.lqi ? t(z.direct ? 'rp.direct' : 'rp.via', {q: t('lq.' + q)}) : '—', z.lqi ? lqiCls(z.lqi) : '') +
      row(t('rp.kids'), z.children) + link(t('rp.leave'), 'rpLeave'), 'm16');
  } else if (z.networks) h += card(z.networks.map(function (n) {
    return '<button type="button" class="r" data-a="rpDo" data-v="' + esc(n.pan) + '"><span class="tx"><span class="t1">' + T('zb.chan', {n: n.channel}) + '</span><span class="t2">PAN ID ' + esc(n.pan) + '</span></span><span class="v fx ' + lqiCls(n.lqi) + '">' + T('lq.' + lqiOf(n.lqi)) + '</span>' + CHEV + '</button>';
  }).join(''), 'm16');
  if (z.state === 'no_network' || z.networks) h += btn(t(z.networks ? 'lm.again' : 'rp.find'), 'rpDo', {cls: z.networks ? 'b2 mt' : 'mt', off: S.busy.rp});
  return h + rpOwn(z);
}
function rpOwn(z) {
  return hd(t('rp.own')) + card(link(t('rp.back'), 'rpBack'), 't0') + '<p class="note">' + Tn('rp.rest', z.devices) + '</p>' +
    card(row(t('zb.radio'), z.firmware) + radioFwRow(), 'm24', 'radio') + dropErr('radio');
}
function rpSend(body) {
  S.busy.rp = true;
  return api('POST', '/api/zigbee/repeater', body).then(function (r) {
    if (!r.ok) fail(r);
    return new Promise(function (go) { setTimeout(go, 300); }); // the radio's turn
  }).then(loadZb).then(function () { S.busy.rp = false; S.sheet = null; R(); });
}
// Searches, or joins the one that was picked.
A.rpDo = function (pan) { rpSend(pan ? {'do': 'join', pan: pan} : {'do': 'search'}); };
A.rpLeave = function () { ask(t('rp.leaveQ'), t('rp.leaveLead'), t('rp.leave'), 'rpLeaveGo'); };
A.rpLeaveGo = function () { rpSend({'do': 'leave'}); };
A.rpAsk = function () {
  ask(t('rp.q'), tn('rp.qLead', S.zb.devices), t('rp.go'), 'zbSetGo');
  S.sheet.put = {repeater: true};
};
A.rpBack = function () {
  ask(t('rp.backQ'), t('rp.backLead'), t('rp.back'), 'zbSetGo');
  S.sheet.put = {repeater: false};
};
// Names from the bridge this one takes over from.
function oldNames() {
  var n = S.nms;
  if (!n) return '';
  var h = hd(t('nt.hd'));
  if (n.running) return h + progress(t('nt.run'), n.total ? Math.floor(n.done * 100 / n.total) : null, T('nt.note'));
  if (n.error) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('nt.bad') + '</b>' + esc(te('nt.e.', n.error)) + '</span></div>';
  return h + card((n.waiting ? '<button type="button" class="r" data-a="oldList"><span class="k">' + T('nt.wait') + '</span><span class="v">' + n.waiting + '</span>' + CHEV + '</button>' : '') + (can('move') ? mvRow() : link(t('nt.get'), 'ntAsk')), 't0') + '<p class="note">' + T(can('move') ? 'mv.rowNote' : 'nt.note') + '</p>';
}
function oldRow(n) { return '<div class="r"><span class="tx el"' + langAttr(n) + '>' + esc(n) + '</span></div>'; }
A.oldList = function () { S.sheet = {k: 'oldList'}; };
SHEETS.oldList = function () {
  var l = S.old || [];
  return sheetHead(t('nt.wait'), t('nt.waitLead')) + '<div class="card t0">' + l.map(oldRow).join('') + '</div>' + btn(t('adDone'), 'close', {cls: 'mt'}) + (l.length ? btn(t('nt.drop'), 'ntDrop', {cls: 'b3 bad', off: S.busy.nt}) : '');
};
A.ntDrop = function () {
  api('DELETE', '/api/zigbee/names').then(function (r) {
    if (!r.ok) return fail(r);
    S.sheet = null;
    loadNames().then(R);
  });
};
A.ntAsk = function () {
  S.v['nt-pw'] = '';
  S.sheet = {k: 'oldNames'};
  S.focusId = 'nt-host';
};
SHEETS.oldNames = function (sh) {
  return sheetHead(t('nt.title'), t('nt.lead')) + '<form data-f="ntGo" class="col"><label class="lbl" for="nt-host">' + T('nt.host') + '</label>' + inp('nt-host', {cls: 'in', max: 71, bad: !!sh.err}) +
    '<label class="lbl" for="nt-pw">' + T('nt.pw') + '</label>' + inp('nt-pw', {cls: 'in', max: 64, pw: 1}) + errLine(sh.err) + sheetBtns(t('nt.go'), null, {type: 'submit', off: S.busy.nt}) + '</form>';
};
function hostOf(id) { return (S.v[id] || '').trim().replace(/^https?:\/\//, '').replace(/\/.*$/, ''); }
A.ntGo = function () {
  var sh = S.sheet, host = hostOf('nt-host');
  S.busy.nt = true;
  api('POST', '/api/zigbee/names', {host: host, password: S.v['nt-pw'] || ''}).then(function (r) {
    S.busy.nt = false;
    if (r.ok) { S.sheet = null; if (location.hash !== '#zigbee') location.hash = '#zigbee'; loadNames().then(R); } else sh.err = errText(r);
    R();
  });
};
// New firmware for the radio. The bridge passes the file straight on to the
// radio's bootloader, so the upload's progress is the update's.
A.zbFw = function () {
  S.zbErr = S.dropBad = null;
  choose1(can('znp') ? '.hex' : '.gbl,.ota,application/octet-stream', radioAsk);
};
function radioAsk(f) {
  S.zbErr = null;
  ask(t('zb.fwTitle'), t('zb.fwLead' + radioKind(), {f: f.name}), t('zb.fwGo'), 'zbFwGo');
  S.sheet.file = f;
  R();
}
// The row that begins it, in a card that takes the file as well.
function radioFwRow() {
  return '<button type="button" class="r lnk" data-a="zbFw"><span class="tx">' + T('zb.fw') + dropLine() + '</span></button>';
}
A.zbFwGo = function () {
  var f = S.sheet.file, x = new XMLHttpRequest();
  S.sheet = null;
  S.zbUp = {file: f.name, pct: 0};
  if (location.hash !== '#zigbee') location.hash = '#zigbee'; // its progress is there
  x.open('POST', '/api/zigbee/firmware');
  x.setRequestHeader('X-Nami', '1');
  x.setRequestHeader('Content-Type', 'application/octet-stream');
  x.upload.onprogress = function (e) { if (e.lengthComputable && S.zbUp) { S.zbUp.pct = Math.min(99, Math.floor(e.loaded * 100 / e.total)); R(); } };
  x.onloadend = function () {
    var d = null;
    try { d = JSON.parse(x.responseText); } catch (e) { d = null; }
    S.zbUp = null;
    if (x.status === 401) needLogin();
    else if (x.status >= 200 && x.status < 300) toast(t('zb.fwDone'));
    else { S.zbErr = te('e.', d && d.error || 'network'); if (S.scr !== 'zigbee') toast(t('zb.fwBad')); }
    loadZb().then(R);
    R();
  };
  x.send(f);
};
A.zbSave = function () {
  api('GET', '/api/zigbee/network').then(function (r) {
    if (!r.ok) return fail(r);
    var a = document.createElement('a'), text = JSON.stringify(r.data, null, 2);
    a.href = URL.createObjectURL(new Blob([text], {type: 'application/json'}));
    a.download = 'namibridge32-' + (S.info.bridge_id || '') + '-zigbee.json';
    document.body.appendChild(a);
    a.click();
    document.body.removeChild(a);
    toast(t('zb.saved'));
  });
};
// Opens the file chooser; use(file) gets what was picked.
function choose1(accept, use) {
  var f = document.getElementById('f-any');
  f.accept = accept;
  S.fileFor = use;
  f.click();
}
// ---- Files that are dragged onto the page ----

// The places that take one (data-drop): what its name has to end with, which
// a drop doesn't learn from an input's accept, and what happens with it. That
// is the same as after choosing it, and choosing stays the way without a mouse.
var TAKES = {
  fw: {ends: function () { return ['.bin']; }, use: function (f) { fwUpload(f); }},
  radio: {ends: function () { return can('znp') ? ['.hex'] : ['.ota', '.gbl']; }, use: radioAsk}
};
// S.drag: the place the file is over, '-' elsewhere on the page.
function dropCls(k) { return ' dz' + (S.drag ? S.drag === k ? ' aw ov' : ' aw' : ''); }
function dropLine() { return '<span class="dh">' + T(S.drag ? 'dropNow' : 'dropHint') + '</span>'; }
function dropErr(k) { return S.dropBad && S.dropBad.k === k ? errLine(S.dropBad.t) : ''; }
function dropped(k, files) {
  var f = files[0], ends = TAKES[k].ends();
  if (!f) return;
  S.dropBad = null;
  if (files.length > 1) S.dropBad = {k: k, t: t('dropOne')};
  else if (!ends.some(function (e) { return f.name.slice(-e.length).toLowerCase() === e; })) S.dropBad = {k: k, t: t('dropType', {f: f.name, x: ends.join(t('dropOr'))})};
  else TAKES[k].use(f);
}
function dragging(e) {
  // Text that is dragged into a field is none of this.
  if (!e.dataTransfer || [].indexOf.call(e.dataTransfer.types, 'Files') < 0) return;
  var n = e.target.closest ? e.target : e.target.parentElement, el = n && n.closest('[data-drop]'), k = el && el.getAttribute('data-drop');
  // Always, or a file that misses its place is opened instead of this page.
  e.preventDefault();
  clearTimeout(S.dragT);
  if (e.type === 'drop') {
    S.drag = null;
    if (k) dropped(k, e.dataTransfer.files);
    R();
    return;
  }
  e.dataTransfer.dropEffect = k ? 'copy' : 'none';
  // Leaving the window isn't told alike everywhere, but while a file is held
  // over it this comes several times a second.
  S.dragT = setTimeout(function () { S.drag = null; R(); }, 700);
  k = k || (S.sheet ? null : '-');
  if (S.drag !== k) { S.drag = k; R(); }
}
function readFile(f, then) {
  var r = new FileReader();
  r.onload = function () { then(String(r.result)); R(); };
  r.onerror = function () { toast(t('fileBad')); };
  r.readAsText(f);
}
A.zbLoad = function () {
  choose1('.json,application/json', function (f) {
    readFile(f, function (text) {
      var d = null;
      try { d = JSON.parse(text); } catch (e) { d = null; }
      if (!d || d.type !== 'namibridge32-zigbee') { toast(t('e.bad_backup')); return; }
      ask(t('zb.loadTitle'), t('zb.loadLead', {n: d.channel}), t('zb.loadGo'), 'zbLoadGo', true);
      S.sheet.d = d;
    });
  });
};
function zbDo(method, path, body, done) {
  S.busy.ask = true;
  api(method, path, body).then(function (r) {
    S.busy.ask = false;
    S.sheet = null;
    if (r.ok) { D.rev = 0; toast(t(done)); loadZb().then(R); } else fail(r);
    R();
  });
}
A.zbLoadGo = function () { zbDo('PUT', '/api/zigbee/network', S.sheet.d, 'zb.loaded'); };
A.zbNew = function () { ask(t('zb.newTitle'), t('zb.newLead'), t('zb.newGo'), 'zbNewGo', true); };
A.zbNewGo = function () { zbDo('POST', '/api/zigbee/new-network', undefined, 'zb.newDone'); };

// ---- Drivers -----------------------------------------------------------------------

ENTER.drivers = function () { S.drErr = null; loadDrivers().then(R); };
V.drivers = function () {
  var l = S.drv, h = head(t('dr.title'), t('dr.lead'));
  if (!l) return h + card(skel(t('loading'), 2), 'm16');
  if (S.drErr) h += '<div class="alert" role="alert"><span class="bad">' + ic('bang', 22) + '</span><span class="tx"><b>' + T('dr.bad', {f: S.drErr.f}) + '</b>' + esc(S.drErr.t) + '</span></div>';
  if (l.length) h += card(l.map(function (d) {
    return '<div class="r"><span class="tx"><span class="t1 mono">' + esc(d.name) + '.zb</span>' + drUsed(d) + '</span><button type="button" class="ib" data-a="drRm" data-v="' + esc(d.name) + '" aria-label="' + T('mbRm', {name: d.name}) + '">' + ic('cross', 18) + '</button></div>';
  }).join(''), 'm16');
  h += btn(t('dr.add'), 'drAdd', {cls: 'mt'}) + '<p class="note">' + T('dr.note') + '</p>';
  return h + (S.drvOwn.length ? hd(t('dr.own')) + card(S.drvOwn.map(function (d) {
    var k = DR_KIND[d.manuf] || DR_KIND[d.model] || 'other';
    return '<div class="r"><span class="tile dv">' + ic('d.' + k, 24) + '</span><span class="tx"><span class="t1">' + T('kind.' + k) + '</span><span class="t2">' + esc([d.model, d.manuf].join(t('sep'))) + '</span>' +
      (d.devices ? '<span class="t2">' + Tn('dr.used', d.devices) + '</span>' : '') + '</span></div>';
  }).join(''), 't0') + '<p class="note">' + T('dr.ownNote') + (can('tuya_devices') ? ' ' + T('dr.tuya') : '') + '</p>' : '');
};
// What the devices of zb_builtin.c are, by maker or model.
var DR_KIND = {_TZE200_68nvbio9: 'curtain', _TZ3000_ywagc4rj: 'climate', _TZ3000_k4ej3ww2: 'water', 'SNZB-06P': 'motion', ZBMicro: 'switch'};
// While Zigbee rests the bridge doesn't say how many devices it fits.
function drUsed(d) {
  return [d.builtin !== 'same' && d.devices != null ? tn('dr.used', d.devices) : '', d.builtin ? t(d.builtin === 'same' ? 'dr.same' : 'dr.other') : ''].map(function (x) {
    return x && '<span class="t2">' + esc(x) + '</span>';
  }).join('');
}
A.drAdd = function () {
  S.drErr = null;
  choose1('.zb,text/plain', function (f) {
    if (f.size > 16384) { S.drErr = {f: f.name, t: t('e.too_large')}; R(); return; }
    var own = f.name.replace(/\.zb$/i, ''), name = own.replace(/[^A-Za-z0-9_.-]/g, '_').slice(0, 24), sum = 0;
    if (own.length > 24 || /[^ -~]/.test(own)) {
      // Names in Chinese would all become the same line, and one file take the
      // other's place: a number of its own for each, the same one every time.
      for (var i = 0; i < own.length; i++) sum = (sum * 31 + own.charCodeAt(i)) % 65521;
      name = (name.replace(/^_+|_+$/g, '').slice(0, 18) || 'driver') + '-' + sum;
    }
    api('PUT', '/api/drivers/' + enc(name) + '.zb', f, {type: 'text/plain'}).then(function (r) {
      if (r.ok) { toast(t('dr.added')); loadDrivers().then(R); } else S.drErr = {f: f.name, t: (r.data && r.data.line ? t('dr.line', {n: r.data.line}) + ' ' : '') + errText(r)};
      R();
    });
  });
};
A.drRm = function (v) { ask(t('dr.rmTitle', {name: v + '.zb'}), t('dr.rmLead'), t('remove'), 'drRmGo', true); S.sheet.name = v; };
A.drRmGo = function () {
  api('DELETE', '/api/drivers/' + enc(S.sheet.name) + '.zb').then(function (r) { if (r.ok) toast(t('removed')); else fail(r); loadDrivers().then(R); });
  S.sheet = null;
};
