// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Bluetooth devices that are heard but can't be added. Most are the
// phones, earphones and televisions of the house and its neighbours, nameless
// and by the dozen, so the one somebody looks for is found by carrying it to
// the bridge: what is right beside it stands on top, one by one, and what is
// farther away and has no name is only counted by its maker. Apple's are most
// of them and none can be told from another, so they are one row at the end,
// with a page of its own (#around/apple).
//
// While this page asks, the bridge asks the devices for their names.

BACK.around = function () { return S.arg ? '#around' : S.arFrom || '#devices'; };

// The Bluetooth SIG's numbers of makers whose devices are found in homes, and
// of services that tell the maker. Makers of chips are left out: their number
// says nothing about the device.
var MAKERS = {
  0x004C: 'Apple', 0x0006: 'Microsoft', 0x0075: 'Samsung', 0x00E0: 'Google', 0x038F: 'Xiaomi', 0x027D: 'Huawei', 0x012D: 'Sony',
  0x00C4: 'LG', 0x0087: 'Garmin', 0x009E: 'Bose', 0x060F: 'Philips Hue', 0x07D0: 'Tuya', 0x0969: 'SwitchBot', 0x01DA: 'Logitech',
  0x06A8: 'Midea', 0x0157: 'Amazfit', 0x0171: 'Amazon', 0x0499: 'Ruuvi', 0x0A12: 'Dyson', 0x0057: 'Harman', 0x0103: 'Bang & Olufsen',
  0x05A7: 'Sonos', 0x0600: 'iRobot', 0x003A: 'Panasonic', 0x072F: 'OnePlus', 0x079A: 'Oppo', 0x0494: 'Sennheiser', 0x0CC2: 'Anker',
  0x0BA9: 'Shelly', 0x067C: 'Tile'
}, MAKER_BY = {
  0xFE95: 'Xiaomi', 0xFCC0: 'Xiaomi', 0xFDCD: 'Qingping', 0xFD3D: 'SwitchBot', 0xFE2C: 'Google', 0xFEF3: 'Google', 0xFCF1: 'Google',
  0xFE9F: 'Google', 0xFD6F: 'Apple', 0xFCB2: 'Apple', 0xFD5A: 'Samsung', 0xFD69: 'Samsung', 0xFFF6: 'Matter', 0xFD50: 'Tuya',
  0xFD84: 'Tile', 0xFEED: 'Tile', 0xFEEC: 'Tile', 0xFE07: 'Sonos', 0xFE61: 'Logitech', 0xFCF8: 'Honor', 0xFE78: 'HP', 0xFDF7: 'HP',
  0xFE0F: 'Philips Hue', 0xFDEE: 'Huawei', 0xFE35: 'Huawei', 0xFE36: 'Huawei', 0xFE03: 'Amazon', 0xFE00: 'Amazon', 0xFD5F: 'Meta'
};
function makerOf(x) { return MAKERS[x.company] || MAKER_BY[x.service] || ''; }

// The ways here: from Add, for somebody who looks for a sensor; from the
// switch on the Bridge tab; and from the list of devices, as long as none of
// them is a Bluetooth one, since nothing else there tells that it listens.
function arRow(title, sub, to) {
  return '<button type="button" class="r" data-a="nav" data-v="' + (to || '#around') + '"><span class="tile dv">' + ic('bt', 24) + '</span><span class="tx"><span class="t1">' + esc(title || t('ar.row')) + '</span><span class="t2">' + esc(sub || t('ar.sub')) + '</span></span>' + CHEV + '</button>';
}
function arNear() { return S.bt.around > 1 ? t('ar.near', {n: S.bt.around}) : t('bl.on'); }
function arHome() {
  if (!btOn() || D.list.some(function (d) { return d.ble && !d.lan; })) return '';
  var n = S.bt.heard.filter(function (x) { return !x.encrypted; }).length;
  return card(n ? arRow(t('ar.home'), tn('ar.can', n), '#add') : arRow(t('ar.home'), arNear()), 'm16');
}
function arPoll() { return Promise.all([loadDevices(), (S.arN = (S.arN || 0) + 1) % 5 ? 0 : loadBt()]); }
function loadAr() { return api('GET', '/api/bluetooth/around').then(function (r) { 
  if (!r.ok || !S.ar) return;
  // Of those that change their address, the old ones aren't kept.
  var at = {};
  S.ar.list = r.data.devices;
  S.ar.list.forEach(function (x) { if (S.ar.at[x.mac] != null) at[x.mac] = S.ar.at[x.mac]; });
  S.ar.at = at;
}); }
ENTER.around = function (arg, from) {
  if (from === 'around' && S.ar) return; // to Apple's and back, with what is known
  if (TAB_OF[from] || from === 'add') S.arFrom = '#' + from;
  S.ar = {list: [], at: {}, since: Date.now()};
  loadBt().then(R);
  loadAr().then(R);
};
POLL.around = [2000, function () { return Promise.all([loadBt(), loadAr()]); }];

// 0 to 2, right beside to far away. Who stands at an edge stays where it is.
function arStep(x) {
  var was = S.ar.at[x.mac], more = function (step) { return was <= step ? 5 : 0; };
  return S.ar.at[x.mac] = x.rssi >= -55 - more(0) ? 0 : x.rssi >= -75 - more(1) ? 1 : 2;
}
function arOne(x) {
  var maker = makerOf(x), code = x.product && !x.model ? x.product : maker ? 0 : x.company || x.service, own = [maker, x.model].filter(Boolean).join(' ');
  var says = [x.name && own, code && t(x.product ? 'ar.model' : x.company ? 'ar.code' : 'ar.serv', {n: '0x' + hex4(code)}), x.product ? t('ar.quiet') : '', x.fixed ? x.mac : t('ar.moves')].filter(Boolean);
  return arBar(x, x.name || own || t('ar.anon'), says.join(t('sep')), x.fixed);
}
// mac: its address is there to read, so it can be copied.
function arBar(x, name, says, mac) {
  return '<div class="r"><span class="tx"><span class="t1 el">' + esc(name) + '</span>' + (says ? '<span class="t2">' + macText(says) + '</span>' : '') + '</span>' + (mac ? copyMac(x.mac, name) : '') +
    '<span class="prog near" aria-hidden="true"><i style="width:' + Math.max(6, Math.min(100, Math.round((x.rssi + 95) * 1.8))) + '%"></i></span></div>';
}
V.around = function () {
  if (S.bt && !btOn()) return head(t('ar.t')) + btNote();
  var own = S.arg === 'apple', h = own ? head('Apple', t('ar.apLead')) : head(t('ar.t'), t('ar.lead')), at = [[], [], []];
  var apple = S.ar.list.filter(function (x) { return makerOf(x) === 'Apple'; });
  if (own && !apple.length) return h + wait(t('ar.wait'));
  if (!S.ar.list.length) return h + wait(t(Date.now() - S.ar.since > 20000 ? 'ar.none' : 'ar.wait'));
  // In an order that stays, so that rows move only from step to step.
  S.ar.list.slice().sort(function (a, b) { return a.mac < b.mac ? -1 : 1; }).forEach(function (x) { if (own === apple.indexOf(x) >= 0) at[arStep(x)].push(x); });
  if (own) return h + at.map(function (l, step) { return l.length ? hd(t('ar.r' + step)) + card(l.map(function (x) { return arBar(x, x.name || x.mac, x.name && x.mac, true); }).join('')) : ''; }).join('');
  at.forEach(function (l, step) {
    var many = {}, one = l.filter(function (x) {
      if (!step || x.name || x.product) return true;
      var m = makerOf(x);
      many[m] = (many[m] || 0) + 1;
    });
    var rows = one.map(arOne).join('') + Object.keys(many).sort(function (a, b) { return !a - !b || (a < b ? -1 : 1); }).map(function (m) { return row(m || t('ar.anon'), tn('ar.n', many[m])); }).join('');
    if (rows || !step) h += hd(t('ar.r' + step)) + card(rows || '<p class="r">' + T('ar.bring') + '</p>');
  });
  if (apple.length) h += card('<button type="button" class="r" data-a="nav" data-v="#around/apple"><span class="tx"><span class="t1">Apple</span><span class="t2">' + T('ar.apple') + '</span></span><span class="v fx">' + Tn('ar.n', apple.length) + '</span>' + CHEV + '</button>', 'm24');
  return h + '<p class="note">' + T('ar.note') + '</p>';
};
