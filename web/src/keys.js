// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keys of sensors that encrypt their readings, out of the Xiaomi account
// they were added with. Its owner signs in on Xiaomi's own page: with a phone
// that scans the code, or right here when this is the phone. The bridge does
// the rest by itself, so this page only shows how far it is.
//
// The code is as good as the sign-in, so the bridge shows it to the page that
// asked for it alone. That page is known by a name it made up.

function kyView() {
  var v = S.kyV;
  try { v = v || sessionStorage.ky; } catch (e) { /* no storage */ }
  if (!v) {
    v = '';
    Array.prototype.forEach.call(crypto.getRandomValues(new Uint8Array(12)), function (b) { v += ('0' + b.toString(16)).slice(-2); });
    try { sessionStorage.ky = v; } catch (e) { /* no storage */ }
  }
  return S.kyV = v;
}
function loadKy() {
  return api('GET', '/api/bluetooth/keys?view=' + kyView()).then(function (r) {
    if (!r.ok) return;
    if (r.data.state === 'fetch') S.kySaw = true;
    S.ky = r.data;
  });
}
function kyOpen() { return !!S.ky && (S.ky.state === 'start' || S.ky.state === 'wait'); }

BACK.keys = function () { return S.kyFrom || '#add'; };
ENTER.keys = function (arg, from) {
  if (from === 'add') S.kyFrom = '#add';
  S.kyErr = S.kyBad = S.kySaw = null;
  Promise.all([loadKy().then(loadBt), loadDevices()]).then(R);
};
// A code nobody looks at any more isn't left lying about.
LEAVE.keys = function (to) { if (to !== 'login' && to !== 'offline' && kyOpen()) api('DELETE', '/api/bluetooth/keys'); };
POLL.keys = [function () { return !S.ky ? 0 : S.ky.state === 'wait' ? 1500 : kyOpen() || S.ky.state === 'fetch' ? 700 : 3000; },
  // What was heard comes after the keys, which let the bridge read it.
  function () { return Promise.all([loadKy().then(loadBt), loadDevices()]); }];
AFTER.keys = function () {
  var i = document.querySelector('.qr img');
  if (i) i.onerror = function () { S.kyBad = true; R(); };
};

// The way here from Add.
function kyRow() {
  return '<button type="button" class="r" data-a="nav" data-v="#keys"><span class="tile dv">' + ic('d.lock', 24) + '</span><span class="tx"><span class="t1">' + T('ky.row') + '</span><span class="t2">' + T('ky.sub') + '</span></span>' + CHEV + '</button>';
}
// On the page of a device whose key doesn't fit any more, or is gone.
function kyWord(d) { return t(d.key === 'wrong' ? 'ky.trW' : 'ky.tr'); }
function kyAlert(d) {
  return '<div class="alert" role="status"><span class="bad">' + ic('d.lock', 22) + '</span><span class="tx"><b>' + esc(kyWord(d)) + '</b>' + T(d.key === 'wrong' ? 'ky.trNew' : 'ky.trNone') + '</span></div>' + btn(t('ky.get'), 'kyOf', {v: d.ieee, cls: 'mt'});
}
A.kyOf = function (id) { S.kyFrom = '#device/' + id; nav('#keys'); };
function kyErr(code) { return ('ky.e.' + code) in BASE ? t('ky.e.' + code) : errText({status: 1, error: code}); }

V.keys = function () {
  var k = S.ky, left;
  if (S.bt && !btOn()) return head(t('ky.t')) + btNote();
  if (!k || !S.bt) return head(t('ky.t'), t('ky.lead')) + card(skel(t('loading'), 2), 'm16');
  if (k.state === 'start') return head(t('ky.t')) + wait(t('ky.ask')) + btn(t('cancel'), 'kyStop', {cls: 'b3'});
  if (k.state === 'wait') {
    if (!k.link) return head(t('ky.else'), t('ky.elseLead')) + btn(t('ky.stop'), 'kyStop', {cls: 'mt', off: S.busy.ky});
    left = '<p class="note ctr">' + T('ky.left', {t: Math.floor(k.left / 60) + ':' + ('0' + k.left % 60).slice(-2)}) + '</p>';
    var phone = !!window.matchMedia && matchMedia('(pointer: coarse)').matches || S.kyBad;
    var code = S.kyBad ? '' : '<div class="qr"><img alt="' + T('ky.alt') + '" referrerpolicy="no-referrer" src="' + esc(k.qr) + '"></div>';
    var open = '<a class="b' + (phone ? ' mt' : ' b3') + '" href="' + esc(k.link) + '" target="_blank" rel="noopener noreferrer">' + T(phone ? 'ky.here' : 'ky.hereToo') + '</a>';
    return (phone ? head(t('ky.phone'), t('ky.phoneLead')) + open + left + (code && hd(t('ky.other')) + code) :
      '<div class="ctr">' + head(t('ky.scan'), t('ky.scanLead')) + '</div>' + code + left + open) + btn(t('cancel'), 'kyStop', {cls: 'b3', off: S.busy.ky});
  }
  if (k.state === 'fetch') {
    return '<div class="hero ripple on" role="status"><b>' + k.found + '</b></div>' + head(t('ky.run')) + progress(t('ky.reg', {n: Math.max(1, k.region), all: k.regions}), Math.round(100 * (Math.max(1, k.region) - 0.5) / k.regions), T('ky.runNote'));
  }
  if (k.state === 'done' && (S.kySaw || k.devices.length)) return kyDone(k);
  // Nothing is under way: the start, with what went wrong before.
  var err = S.kyErr || k.state === 'failed' && k.error, shut = kyShut();
  return head(t('ky.t'), t('ky.lead')) + (err ? alertW(kyErr(err)) : '') + btn(t(err ? 'ky.again' : 'ky.go'), 'kyGo', {cls: 'mt', off: S.busy.ky}) +
    '<p class="note">' + T('ky.safe') + '</p><p class="note">' + T('ky.lan') + '</p>' +
    (shut.length ? hd(t('ky.hand')) + card(shut.map(function (x) {
      return '<button type="button" class="r" data-a="kyType" data-v="' + esc(x.id) + '"><span class="tx"><span class="t1 el"' + langAttr(x.name) + '>' + esc(x.name) + '</span></span>' + CHEV + '</button>';
    }).join(''), 't0') + '<p class="note">' + T('ky.handNote') + '</p>' : '');
};
// Those that can't be read: heard ones, and devices of the bridge.
function kyShut() {
  return D.list.filter(function (d) { return d.key; }).map(function (d) { return {id: d.ieee, name: devName(d), kept: true}; })
    .concat(S.bt.heard.filter(function (x) { return x.key; }).map(function (x) { return {id: x.id, name: (x.name || x.model) + ' ' + x.id.slice(-4)}; }));
}
function kyDone(k) {
  var by = {}, now = [], later = [];
  S.bt.heard.forEach(function (x) { by[x.id] = x; });
  k.devices.forEach(function (x) { if (!D.by[x.id]) (by[x.id] && !by[x.id].encrypted ? now : later).push(x); });
  var name = function (x, more, end) {
    var mac = x.name ? '' : x.id.slice(4).match(/../g).join(':');
    return '<div class="r"><span class="tx"><span class="t1 el"' + langAttr(x.name) + '>' + esc(x.name || mac) + '</span>' + (more ? '<span class="t2">' + esc(more) + '</span>' : '') + '</span>' + (mac && copyMac(mac, mac)) + (end || '') + '</div>';
  };
  return (k.found ? '<div class="hero okc">' + ic('check', 40) + '</div>' + head(tn('ky.got', k.found), now.length || later.length ? '' : t('ky.all')) : head(t('ky.zero'), t('ky.zeroLead'))) +
    (now.length ? hd(t('ky.now')) + card(now.map(function (x) {
      var v = by[x.id].values;
      return name(x, READINGS.filter(function (a) { return v[a] != null; }).slice(0, 2).map(function (a) { return said(a, v[a]); }).join(t('sep')), '<button type="button" class="pill pri" data-a="btKeep" data-v="' + esc(x.id) + '"' + dis(S.busy.bt) + '>' + T('bl.keep') + '</button>');
    }).join(''), 't0') : '') +
    (later.length ? hd(t('ky.later')) + card(later.map(function (x) { return name(x, (by[x.id] || {}).key === 'wrong' && t('ky.misfit')); }).join(''), 't0') + '<p class="note">' + T('ky.laterNote') + '</p>' : '') +
    '<div class="grow"></div>' + btn(t('adDone'), 'nav', {v: '#devices', cls: 'mt'}) + btn(t(k.found && (now.length || later.length) ? 'ky.drop' : 'ky.again'), k.found && (now.length || later.length) ? 'kyStop' : 'kyGo', {cls: 'b3', off: S.busy.ky});
}

function kyDo(method, body) {
  S.busy.ky = true;
  S.kyErr = S.kyBad = S.kySaw = null;
  api(method, '/api/bluetooth/keys', body).then(function (r) {
    if (!r.ok && r.status !== 401) S.kyErr = r.error;
    return loadKy().then(loadBt);
  }).then(function () { S.busy.ky = false; R(); });
}
A.kyGo = function () { kyDo('POST', {view: kyView(), locale: t('ky.loc')}); };
A.kyStop = function () { kyDo('DELETE'); };

// One typed in. The bridge tries it on what it heard last, so a wrong one is
// told here; the right one of a new sensor adds it as well.
A.kyType = function (id) {
  S.v['ky-key'] = '';
  S.sheet = {k: 'key', of: kyShut().filter(function (x) { return x.id === id; })[0]};
  S.focusId = 'ky-key';
};
SHEETS.key = function (sh) {
  return sheetHead(t('ky.type', {name: sh.of.name}), t('ky.typeLead')) + '<form data-f="kySave" class="col"><label class="lbl" for="ky-key">' + T('ky.key') + '</label>' + inp('ky-key', {cls: 'in mono', max: 48, bad: !!sh.err}) + errLine(sh.err) +
    sheetBtns(t(sh.of.kept ? 'save' : 'bl.keep'), null, {type: 'submit', off: S.busy.ky || !S.v['ky-key']}) + '</form>';
};
A.kySave = function () {
  var sh = S.sheet;
  S.busy.ky = true;
  api('PUT', '/api/bluetooth/keys', {id: sh.of.id, key: S.v['ky-key'].replace(/[\s:-]/g, '')}).then(function (r) {
    S.busy.ky = false;
    if (!r.ok) { sh.err = kyErr(r.error); R(); return; }
    S.v['ky-key'] = '';
    S.sheet = null;
    if (!sh.of.kept) A.btKeep(sh.of.id);
    else Promise.all([loadDevices(), loadBt()]).then(function () { toast(t('ky.fits')); });
  });
};
