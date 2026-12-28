// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage statistics (docs/usage-statistics.md): the question on the first
// visit, the card that keeps it, the switch on the Information page and what a
// report holds. The bridge sends the reports; this page only asks it.

var US_BOARD = {zbgw03: 'ZB-GW03', zbbpro: 'Zigbee Bridge Pro', mr5u: 'SLZB-MR5U'};

// The choice, when this page may show anything about it: after setup, from the
// home network.
function usInfo() {
  var i = S.info, u = i.usage;
  return u && u.ready !== false && i.mode === 'normal' && i.via === 'home' ? u : null;
}

// Asks once, on the first visit to one of the main pages. Right after a start,
// such as the one that ends an update, the bridge is still finding out whose
// version it runs, so the page looks again a few times.
var usTries = 0, usTimer = 0;
function usAuto() {
  var u = S.info.usage;
  if (u && u.ready === false && !usTimer && usTries < 6) {
    usTries++;
    usTimer = setTimeout(function () {
      api('GET', '/api/info', undefined, {quiet: 1}).then(function (r) {
        usTimer = 0;
        if (r.ok) S.info.usage = r.data.usage;
        usAuto();
        R();
      });
    }, 10000);
  }
  u = usInfo();
  if (!u || u.share !== null || u.seen || !usFree()) return;
  A.usAsk();
  u.seen = true;
  api('PUT', '/api/usage', {seen: true}, {quiet: 1});
  R();
}
// Never over something the person opened, nor over an update.
function usFree() {
  return TAB_OF[S.scr] === S.scr && !S.sheet && !S.menu && !S.wait && !S.up && !S.upl && !S.zbUp && !S.fwInst && !S.busy.inst && !S.busy.mv;
}

// What the sheet shows of the report. The question doesn't wait for it.
function usRead(sh) {
  api('GET', '/api/usage', undefined, {quiet: 1}).then(function (r) {
    if (r.ok) {
      sh.d = r.data;
      // Somebody else has answered meanwhile.
      if (r.data.share !== null) {
        S.info.usage = {share: r.data.share, seen: r.data.seen};
        if (sh.k === 'usAsk' && S.sheet === sh) S.sheet = null;
      }
    } else if (sh.k === 'usWhat') sh.err = errText(r);
    R();
  });
}
function usPrivacy() {
  var u = t('us.url');
  return '<a class="r lnk" href="' + esc(u) + '#statistics" target="_blank" rel="noopener"><span class="tx">' + T('us.priv') +
    '<span class="t2">' + esc(u.replace(/^https:\/\/|\/$/g, '')) + '</span></span></a>';
}

A.usAsk = function () { usRead(S.sheet = {k: 'usAsk', at: Date.now()}); };
// Two layers: what it is for, in a few words, with both answers; and behind
// Details what this bridge would send, down to the last number.
SHEETS.usAsk = function (sh) {
  var off = S.busy.us;
  return sheetHead(t('us.t'), t('us.lead')) + '<div class="tips"><div>' + T('us.none') + '</div><div>' + T('us.to') + '</div></div>' +
    card('<button type="button" class="r" data-a="usWhat"><span class="tx t1">' + T('us.more') + '</span>' + CHEV + '</button>', 'm16') + errLine(sh.err) +
    '<div class="row2">' + btn(t('us.no'), 'usNo', {cls: 'b2', off: off}) + btn(t('us.yes'), 'usYes', {off: off}) + '</div>';
};
// The report in words, with this bridge's own numbers.
function usRows(r) {
  var names = [];
  r.models.forEach(function (m) { if (m.via === 'zigbee' && names.indexOf(m.model) < 0 && !/^(unknown|other)$/.test(m.model)) names.push(m.model); });
  return row(t('us.dev'), r.devices) + (names[0] ? row(t('us.models'), names[1] ? t('us.others', {a: names[0], n: names.length - 1}) : names[0]) : '') +
    row(t('us.fw'), r.firmware + t('sep') + (US_BOARD[r.board] || t('kind.other'))) + row(t('bk.up'), t('u.h', {n: r.uptime_h})) + row(t('us.rst'), t('us.rstNow'));
}
// Only these two answer. Closing the sheet leaves the question open: nothing
// is sent, and the card above the devices keeps it.
function usAnswer(on) {
  var sh = S.sheet;
  // Back is in the same place: the second of a double tap is no answer.
  if (Date.now() - sh.at < 400) return;
  sh.err = null;
  usPut(on).then(function (r) {
    if (r.ok) {
      if (S.sheet === sh) S.sheet = null;
      toast(t(on ? 'us.onToast' : 'us.offToast'));
    } else sh.err = errText(r);
    R();
  });
}
A.usYes = function () { usAnswer(true); };
A.usNo = function () { usAnswer(false); };
function usPut(on) {
  S.busy.us = true;
  return api('PUT', '/api/usage', {share: on}).then(function (r) {
    S.busy.us = false;
    if (r.ok) S.info.usage = {share: on, seen: true};
    return r;
  });
}

// Above the devices, while the question has no answer.
function usCard() {
  var u = usInfo();
  if (!u || u.share !== null || !u.seen) return '';
  return card('<div class="r wr"><span class="tile">' + ic('info', 24) + '</span><span class="tx"><span class="t1">' + T('us.sw') + '</span><span class="t2">' +
    T('us.cardSub') + '</span></span><button type="button" class="pill" data-a="usAsk">' + T('us.choose') + '</button></div>', 'm16');
}

// On the Information page: at once, like every switch outside a form. Whoever
// hasn't answered yet sees the question first.
function usSettings() {
  var u = usInfo();
  if (!u) return '';
  return hd(t('us.hd')) + card('<div class="r"><label class="tx" for="us-sw"><span class="t1">' + T('us.sw') + '</span><span class="t2">' +
    T(u.share ? 'us.on' : 'us.off') + '</span></label>' + sw(u.share === true, 'usSw', null, null, 'us-sw', S.busy.us) + '</div>' + link(t('us.what'), 'usWhat'), 't0');
}
A.usSw = function () {
  var u = S.info.usage, was = u.share;
  if (was === null) return A.usAsk();
  u.share = !was;
  S.toast = ''; // what the last answer said
  usPut(u.share).then(function (r) {
    if (!r.ok) { u.share = was; fail(r); }
    R();
  });
};

// The report itself, as the bridge would send it now.
A.usWhat = function () {
  var from = S.sheet;
  S.sheet = {k: 'usWhat', d: from && from.d, back: from};
  if (!S.sheet.d) usRead(S.sheet);
};
A.usBack = function () { S.sheet = S.sheet.back; S.sheet.at = Date.now(); };
SHEETS.usWhat = function (sh) {
  var d = sh.d, h = sheetHead(t('us.what'), t('us.whatLead'));
  if (d) {
    h += card(usRows(d.report), 't0') + hd(t('us.whole')) + '<textarea class="in" readonly id="us-rep" aria-label="' + T('us.whole') + '">' +
      esc(JSON.stringify(d.report, function (k, v) { return k === 'id' && v === null ? t('us.idNone') : v; }, 1)) + '</textarea>' +
      '<div class="tips">' + ['via', 'ip', 'id', 'model'].concat(d.report.crash_at ? 'at' : []).map(function (k) { return '<div>' + T('us.tip.' + k) + '</div>'; }).join('') + '</div>' +
      card(row(t('us.last'), d.last_sent ? when(d.last_sent) : t('us.notYet')) + usPrivacy(), 'mt');
  } else h += sh.err ? errLine(sh.err) : card(skel(t('loading'), 3), 't0');
  return h + '<div class="row2">' + (sh.back ? btn(t('back'), 'usBack', {cls: 'b2'}) : btn(t('closeBtn'), 'close', {cls: 'b2'})) + '</div>';
};
