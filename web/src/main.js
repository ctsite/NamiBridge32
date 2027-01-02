// SPDX-License-Identifier: GPL-3.0-or-later
//
// Start-up: where the page begins, the URL hash, and the DOM event wiring.

// Screens reachable through the hash (#devices, #device/<address>, ...).
var SET = {devices: 1, device: 1, circuit: 1, add: 1, lamp: 1, around: 1, keys: 1, topics: 1, tuya: 1, wake: 1, devfw: 1, yeelight: 1, restarts: 1, groups: 1, group: 1, triggers: 1, trigger: 1, link: 1, map: 1, bridge: 1, repeater: 1, rpnear: 1, rpinfo: 1, rprest: 1, time: 1, net: 1, info: 1, logs: 1, mqtt: 1, fw: 1, zigbee: 1, thread: 1, smart: 1, shown: 1, pairing: 1, move: 1, drivers: 1};

V.boot = function () { return wait(t('loading')); };
V.offline = function () {
  return '<div class="hero badc">' + ic('bang', 36) + '</div><h1>' + T('offTitle') + '</h1><p class="lead">' + T('offLead') + '</p>' +
    '<div class="live mid">' + spin(16) + '<span>' + T('retrying') + '</span></div>';
};
POLL.offline = [3000, function () { return boot(); }];

function setInfo(d) {
  S.info = d || {};
  applyLang(S.picked || S.info.lang || detectLang());
  // Which of several bridges it is can be told by the browser's tab. One named like the product isn't named twice.
  var p = productName(), n = givenName() || S.info.bridge_id || '';
  document.title = n && n.toLowerCase() !== p.toLowerCase() ? p + ' - ' + n : p;
  // Under an icon on a phone's home screen there is room for one of the two.
  document.querySelectorAll('.hsn').forEach(function (m) { m.content = givenName() || p; });
}

function boot() {
  return api('GET', '/api/info', undefined, {quiet: 1, timeout: 6000}).then(function (r) {
    if (!r.ok) { if (S.scr !== 'offline') go('offline'); return; }
    setInfo(r.data);
    // A restart or a new session: the log numbers may have started over.
    LG.sys.ok = LG.mqtt.ok = false;
    route();
  });
}

// Where the page starts, from /api/info:
//
//   mode    via      start
//   setup   hotspot  welcome, or connecting/joined when a join is running or done
//   setup   home     protect (no password decided yet), login, then done
//   normal  hotspot  create or login, then joined when the bridge is on the
//                    home network, else Wi-Fi to join it again
//   normal  home     create password, login, or the settings page in the hash
function route() {
  var i = S.info;
  // The end of an installation: whoever opens the page now must not take the
  // bridge that goes away for one that hangs.
  if (i.finishing) { waitRestart(t('bh.finish')); return; }
  if (i.mode === 'setup' && i.via === 'hotspot') { wifiRoute('welcome'); return; }
  if (!signedIn()) { go(adm() === 'set' ? 'login' : i.mode === 'setup' ? 'protect' : 'create'); return; }
  syncBridge();
  if (i.mode === 'setup') go('done');
  else if (i.via === 'hotspot') wifiRoute('wifi');
  else hashRoute();
}
// On the hotspot: follow a join that is running or done, else start at
// first.
function wifiRoute(first) {
  api('GET', '/api/wifi/status').then(function (r) {
    var w = r.ok ? r.data || {} : {};
    S.wifi = w;
    if (w.phase === 'joined' && w.ip) { S.ssid = w.ssid || ''; go('joined'); }
    else if (w.phase === 'joining') { S.ssid = w.ssid || ''; S.secure = true; go('connecting', 1); }
    else go(first);
  });
}

// A language picked on the login screen, where saving it wasn't allowed
// yet, is stored once the API is open to this page. The clock and the time
// zone go with it, once.
function syncBridge() {
  if (!S.timeSent) { S.timeSent = true; sendTime(); }
  if (S.picked && S.picked !== S.info.lang) {
    S.info.lang = S.picked;
    api('PUT', '/api/lang', {lang: S.picked}, {quiet: 1});
  }
}

// h: where Back leads, while the browser is still on its way there.
function hashRoute(h) {
  if (!h) inStep();
  h = h || location.hash;
  var p = h.replace(/^#\/?/, '').split('/');
  if (!SET[p[0]] || !V[p[0]] || p[0] === 'lamp' && !can('lamps') || notNow(p[0])) {
    // No such page: the address says what is shown.
    history.replaceState(null, '', h = firstTab());
    markHist();
    p = [h.slice(1)];
  }
  if (S.at) SPOT[S.at] = window.pageYOffset;
  S.from = S.at;
  // From the bridge's other address, to go on adding it to a home screen.
  var hs = p[1] === 'homescreen' && p[0] === 'devices';
  if (hs) {
    history.replaceState(null, '', h = firstTab());
    markHist();
    p = [h.slice(1)];
  }
  S.at = h;
  trail(h);
  S.spot = trail.back || TAB_OF[p[0]] === p[0] ? SPOT[h] || 0 : 0;
  S.chg = false;
  go(p[0], p[1] ? decodeURIComponent(p[1]) : null);
  if (hs && hsBtn(p[0])) A.hs();
  if (S.info.usage) usAuto();
}

// ---- One history for the page's Back and the browser's ---------------------
//
// Every entry of the browser's history knows its place (n) and the pages up to
// it (p). So the page's own Back goes back in it instead of adding an entry,
// also after the page was loaded anew.
var HS = {n: -1, p: [], due: 0}, SPOT = {};
function markHist() {
  HS.p.length = HS.n;
  HS.p[HS.n] = location.hash;
  history.replaceState({n: HS.n, p: HS.p.slice(-12)}, '');
}
// Where the browser is, also after a while in which nobody kept count: at the
// start, or on the login screen.
function inStep() {
  var st = history.state;
  if (st && st.p) {
    st.p.forEach(function (h, i) { HS.p[st.n - st.p.length + 1 + i] = h; });
    HS.n = st.n;
  } else {
    HS.n++;
    markHist();
  }
}
function inUse() { return S.info.mode === 'normal' && signedIn() && !S.wait && S.scr !== 'erased' && !LOGIN_SCREENS[S.scr]; }
// On to another page. At once: the browser tells of a new hash only after the
// page was drawn, and the one that was left would show for a moment.
function nav(h) {
  // The browser is still on its way back: after that.
  if (HS.due && Date.now() - HS.due < 1000) { setTimeout(nav, 30, h); return; }
  if (location.hash === h) { hashRoute(); window.scrollTo(0, 0); return; } // the tab one is on: to its top
  if (inUse() && leaving(h)) return;
  location.hash = h;
  if (inUse()) hashRoute();
}
// Back to a page. One that was never passed takes the place of this one.
function up(h) {
  if (leaving(h, true)) return;
  for (var i = HS.n - 1; i >= 0 && HS.p[i] !== h;) i--;
  if (i < 0) { history.replaceState(null, '', h); markHist(); hashRoute(); return; }
  var by = i - HS.n;
  HS.n = i;
  HS.due = Date.now();
  history.go(by);
  hashRoute(h);
}
window.addEventListener('hashchange', moved);
function moved() {
  var to = location.hash, st = history.state, n = st ? st.n : null, stay = function () {
    HS.due = Date.now();
    history.go(n == null ? -1 : HS.n - n);
    R();
  };
  if (to === S.at && (SET[S.scr] || !S.scr)) { HS.due = 0; return; } // nav() or up() was here first
  if (HS.due && Date.now() - HS.due < 1000 && n !== HS.n || !inUse()) return;
  // The browser's own Back closes what lies on top, then asks for a draft.
  if (n != null && S.sheet) { if (mayClose() && !S.sheet.typed) S.sheet = null; stay(); return; }
  if (S.at && leaving(to, n != null && n < HS.n)) { stay(); return; }
  hashRoute();
}
// Not when the page goes by itself, to the bridge's new name.
window.addEventListener('beforeunload', function (e) { if (!S.wait && unsaved()) { e.preventDefault(); e.returnValue = ''; } });
// Pages with something to save, and whether it differs from what is stored.
var DRAFTS = {trigger: drDirty, link: drDirty, group: drDirty, mqtt: function () { return S.mq && !S.busy.mq && mqNow() !== S.mqWas; }, time: tmDirty,
  net: function () { return S.hnSet && !S.busy.hn && S.v.hn !== S.hnWas; }, shown: function () { return hmDirty(); }};

// ---- Actions shared by every screen ----------------------------------------

A.back = function () {
  // Set Password opens from another page, which the hash still names.
  var b = S.chg && S.scr === 'wifi' ? '#net' : S.scr === 'setpw' && location.hash ? location.hash : backOf(S.scr);
  if (!b) return;
  if (b.charAt(0) === '#') up(b);
  else if (b === 'pw' && !S.secure) go('wifi');
  else go(b);
};
A.nav = function (h) { nav(h); };
// What was already asked of the bridge isn't taken back by closing the question.
function mayClose() { return S.sheet && !(S.sheet.k === 'ask' && S.busy.ask); }
A.close = function () { if (mayClose()) S.sheet = null; };
A.eye = function (id) { S.show[id] = !S.show[id]; };
A.menu = function () {
  S.menu = !S.menu;
  if (S.menu) S.focusId = 'lm-' + S.lang;
};
A.menuClose = function () { S.menu = false; };
// A manual choice is saved on the bridge for every visitor. Before login
// after setup the bridge refuses it; the page still switches.
A.lang = function (code) {
  S.menu = false;
  S.picked = code;
  applyLang(code);
  S.focusId = 'langbtn';
  api('PUT', '/api/lang', {lang: code}, {quiet: 1}).then(function (r) { if (r.ok) S.info.lang = code; });
};

// Generic text input: the value lives in S.v[id]. data-flt="d5" keeps up
// to 5 digits, "pfx" the characters
// of an MQTT topic level (noting in S.dropped that it took some out).
I.v = function (v, el) {
  var f = el.getAttribute('data-flt'), x = v;
  if (f && f.charAt(0) === 'd') x = v.replace(/\D/g, '').slice(0, +f.slice(1) || 99);
  else if (f === 'pfx') { x = v.replace(/[^A-Za-z0-9_-]/g, ''); S.dropped = x !== v; }
  else if (f === 'geo' && (x = geoPair(v, S.v[el.id])) == null) return;
  if (x !== v) el.value = x;
  S.v[el.id] = x;
  S.err = S.mqErr = S.hnErr = null;
  if (S.sheet) { S.sheet.err = null; S.sheet.typed = el.id !== 'pk-q' || S.sheet.picks.length > 0; } // a tap beside it doesn't throw that away
};

// ---- A bridge that doesn't answer ------------------------------------------------

// Pages that ask for what they show only as they open: they open anew while it
// is missing. The others ask all the time.
var AGAIN = {trigger: 1, link: 1, group: 1, triggers: 1, drivers: 1, restarts: 1, mqtt: 1, time: 1, fw: 1, move: 1};
function again() {
  var t0 = Date.now(), w = t('lost');
  // It takes one thing at a time: while a file goes up, nothing else is answered.
  if (S.up || S.zbUp || S.upl || S.busy.mv) S.lostAt = 0;
  if (S.lostAt && t0 - S.lostAt > 5000 && SET[S.scr] && !S.wait) toast(w);
  else if (!S.lostAt && S.toast === w) S.toast = '';
  // A page that asks for nothing by itself would never hear that it is back.
  if (S.lostAt && !S.open && !S.wait && !document.hidden && t0 - (S.asked || 0) > 4000) {
    S.asked = t0;
    api('GET', '/api/info', undefined, {quiet: 1});
  }
  if (AGAIN[S.scr] && !S.open && !raf && !S.wait && t0 - S.entered > 2000 && app.querySelector('.sk')) {
    S.entered = t0;
    ENTER[S.scr](S.arg, S.scr);
  }
}

// ---- Wiring ----------------------------------------------------------------

function start() {
  app = document.getElementById('app');
  S.v = {};
  S.show = {};
  S.nets = [];
  S.wifi = {};
  S.lgOf = 'sys';
  applyLang(detectLang());

  var down = null;
  document.addEventListener('pointerdown', function (e) { down = e.target; });
  document.addEventListener('click', function (e) {
    var el = e.target.closest ? e.target.closest('[data-a]') : null, from = down;
    down = null;
    // A press that began in the sheet, such as selecting text, ends there.
    if (el && el.className === 'scrim' && (from && from !== el || S.sheet && S.sheet.typed)) return;
    if (!el || el.disabled || el.getAttribute('aria-disabled') === 'true') return;
    var a = el.getAttribute('data-a');
    if (a === 'stay' || !A[a]) return;
    if (el.tagName === 'A') e.preventDefault();
    if (raf) {
      // Something changed that isn't drawn yet, by the last tap or by news from
      // the bridge: what was tapped may be gone, or be in another place.
      var v = el.getAttribute('data-v'), same = function (x) {
        return x.getAttribute('data-a') === a && x.getAttribute('data-v') === v && !x.disabled && x.getAttribute('aria-disabled') !== 'true' && !x.closest('[inert]');
      };
      draw();
      if (!app.contains(el) || !same(el)) el = [].filter.call(app.querySelectorAll('[data-a]'), same)[0];
      if (!el) return;
    }
    if (S.sheet && !S.sheet.opts && Date.now() - S.sheet.moved < 400 && /^pk(?!Go)/.test(a)) return; // the list moved under the finger
    if (S.scr === 'add' && adHold(el)) return;
    tapped(el);
    A[a](el.getAttribute('data-v'), el);
    R();
  });
  document.addEventListener('input', function (e) {
    var el = e.target, k = el.getAttribute && el.getAttribute('data-i');
    // Drawn at once, not on the next frame: Enter right after typing (or
    // autofill) must find the submit button already enabled.
    if (k && I[k]) { I[k](el.value, el); S.typed = S.typed || !LOGIN_SCREENS[S.scr]; draw(); }
  });
  // Back in front: what it shows is up to a minute old.
  document.addEventListener('visibilitychange', function () { if (!document.hidden) { S.lastPoll = 0; tick(); } });
  document.addEventListener('submit', function (e) {
    var f = e.target, a = f.getAttribute('data-f'), b = f.querySelector('[type=submit]');
    e.preventDefault();
    if (a && A[a] && !(b && b.disabled)) { A[a](null, f); R(); }
  });
  document.addEventListener('keydown', function (e) {
    if (e.key !== 'Escape' && e.key !== 'Esc') return;
    if (S.menu) { S.menu = false; S.focusId = 'langbtn'; R(); } else if (mayClose()) { S.sheet = null; R(); }
  });
  ['dragenter', 'dragover', 'drop'].forEach(function (k) { document.addEventListener(k, dragging); });
  document.getElementById('f-any').addEventListener('change', function () {
    var f = this.files && this.files[0];
    this.value = '';
    if (f && S.fileFor) S.fileFor(f);
  });
  document.getElementById('f-bin').addEventListener('change', function () {
    var f = this.files && this.files[0];
    this.value = '';
    if (f) fwUpload(f, S.fwOther);
    S.fwOther = false;
  });

  // An update that made this page load anew (renew) still tells how it went.
  try {
    if (sessionStorage.fw) S.fwAfter = {from: sessionStorage.fw};
    sessionStorage.removeItem('fw');
  } catch (e) { /* no storage */ }
  try { history.scrollRestoration = 'manual'; } catch (e) { /* the browser's way, then */ }
  R();
  boot();
  setInterval(function () { again(); tick(); }, 1000);
}
start();
