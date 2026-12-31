// SPDX-License-Identifier: GPL-3.0-or-later
//
// Adding the page to a phone's home screen: which phones and browsers get the
// mark beside the language, and the steps in the words of each. A page can't
// add itself: over plain http no browser offers it a way to ask.

// Where the page is open: 'ios' (iPadOS too), 'android', or '' where there is
// nothing to add. That is a computer, the page started from the home screen,
// the browsers inside other apps, and the website's demo.
function hsKind() {
  var n = navigator, ua = n.userAgent, touch = n.maxTouchPoints > 1, is = function (q) { return matchMedia(q).matches; };
  if (S.info.demo || window.top !== window || n.standalone || is('(display-mode: standalone)')) return '';
  if (/\bLine\/|FBA[NV]|Instagram|MicroMessenger|GSA\/|; wv\)/.test(ua)) return '';
  // An iPad says that it is a Mac.
  if (/iPhone|iPad|iPod/.test(ua) || /Macintosh/.test(ua) && touch) return /Safari\//.test(ua) ? 'ios' : '';
  // A tablet's Chrome asks for desktop pages and says only Linux.
  return /Android/.test(ua) || /Linux/.test(ua) && touch && is('(hover: none)') ? 'android' : '';
}
// On the first tab alone, so that the icon opens there: a phone keeps the
// address as it is when the page is added.
function hsBtn(s) {
  return '#' + s === firstTab() && !S.wait && S.info.mode === 'normal' && S.info.via === 'home' && hsKind() ?
    '<button type="button" class="ib" id="hsbtn" data-a="hs" aria-haspopup="dialog" aria-label="' + T('hs.title') + '">' + ic('phone', 22) + '</button>' : '';
}
// The bridge's name on the network when the page is open at another address,
// which the router may change. Browsers write names small.
function hsHost() {
  var h = String(S.info.hostname || '').toLowerCase().replace(/\.local$/, '') + '.local';
  return h !== '.local' && h !== location.hostname ? h : '';
}
// The steps, as string keys and what this browser's menu looks like.
function hsSteps() {
  var ua = navigator.userAgent, v = +(/Version\/(\d+)/.exec(ua) || [])[1];
  if (hsKind() === 'android') return /Chrome\//.test(ua) && !/SamsungBrowser|EdgA|OPR\//.test(ua) ? [['hs.and1', 'dots'], ['hs.and2']] : [['hs.any1'], ['hs.any2']];
  // Safari on an iPhone keeps Share in a menu since version 26: three dots at
  // first, lines beside the address since 27.
  return [/iPhone|iPod/.test(ua) && v > 25 ? ['hs.menu', v > 26 ? 'lines' : 'more'] : ['hs.share'], ['hs.add'], ['hs.ok']];
}
SHEETS.hs = function (sh) {
  var host = hsHost();
  return sheetHead(t('hs.title'), t(hsKind() === 'ios' ? 'hs.lead' : 'hs.leadTab')) +
    (host ? card('<div class="r"><span class="tx t2">' + T('hs.ip', {ip: location.hostname}) + '</span></div>' +
      '<button type="button" class="r lnk" id="hsuse" data-a="hsUse"' + dis(sh.busy) + '><span class="tx">' +
      (sh.busy ? T('hs.busy') : T('hs.use', {host: host})) + '</span></button>', 'mt') + errLine(sh.err) : '') +
    '<ol class="steps">' + hsSteps().map(function (s, i) {
      // {share}, {add} and {menu}, the last as this browser draws it.
      var mark = function (m, n) { return '<span class="gl">' + ic(n === 'menu' ? s[1] : n, 20) + '</span>'; };
      return '<li><span class="num">' + (i + 1) + '</span><span>' + T(s[0]).replace(/\{(\w+)\}/g, mark) + '</span></li>';
    }).join('') + '</ol><div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};
A.hs = function () { S.sheet = {k: 'hs'}; };
// Moves to the address that stays, if this phone finds it, and goes on with
// the steps there.
A.hsUse = function () {
  var sh = S.sheet, host = hsHost();
  sh.busy = true;
  sh.err = null;
  reach('http://' + host).then(function (d) {
    if (S.sheet !== sh) return;
    sh.busy = false;
    if (d && d.via === 'home') location.href = 'http://' + host + '/#devices/homescreen';
    else sh.err = t('hs.noHost', {host: host});
    R();
  });
};
