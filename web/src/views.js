// SPDX-License-Identifier: GPL-3.0-or-later
//
// Shared view pieces: icons, rows, buttons, the header, the tab bar, sheets
// and the language menu. Helpers that take text escape it themselves;
// helpers that take html say so.

// [viewBox size, stroke width, inner SVG]
var ICONS = {
  back: [20, 2.4, '<path d="M13 3 6 10l7 7"/>'],
  globe: [20, 1.6, '<circle cx="10" cy="10" r="8"/><path d="M2 10h16M10 2c2.4 2.4 2.4 13.6 0 16M10 2c-2.4 2.4-2.4 13.6 0 16"/>'],
  chev: [14, 2, '<path d="m5 1.5 5 5.5-5 5.5"/>'],
  // Nami: a wave about to break, over the swell that carries it.
  hero: [48, 3, '<path d="M4 33.5C14 33.5 14.5 11 29 11c8.5 0 13 5.600 13 11.500 0 5-3.600 8-7.400 8-3.400 0-5.600-2.300-5.600-5 0-2.500 1.900-4.200 4-4.200"/><path d="M4 41c6.500 0 8-3.500 14-3.500S26.500 41 32 41s6.500-2.500 12-2.500"/>'],
  plus: [20, 2.2, '<path d="M10 4v12M4 10h12"/>'],
  minus: [20, 2.2, '<path d="M4 10h12"/>'],
  copy: [24, 2, '<rect x="8.5" y="8.5" width="12" height="12" rx="2.5"/><path d="M15.5 5V4a1.5 1.5 0 0 0-1.5-1.5H5A1.5 1.5 0 0 0 3.5 4v9A1.5 1.5 0 0 0 5 14.5"/>'],
  cross: [18, 2, '<path d="m4 4 10 10M14 4 4 14"/>'],
  find: [20, 2, '<circle cx="8.500" cy="8.500" r="5.500"/><path d="m13 13 4 4"/>'],
  home: [20, 1.8, '<path d="M4 10a6 6 0 1 0 2-4.500M4 3.500V7h3.500"/>'],
  mesh: [20, 1.7, '<circle cx="10" cy="4" r="1.800"/><circle cx="4" cy="15" r="1.800"/><circle cx="16" cy="15" r="1.800"/><path d="M9 5.600 5 13.300M11 5.600l4 7.700M6 15h8"/>'],
  power: [24, 2.2, '<path d="M12 3.500v8M7 6.700a7.500 7.500 0 1 0 10 0"/>'],
  group: [24, 2, '<rect x="3.500" y="3.500" width="12.500" height="12.500" rx="3.500"/><path d="M19.300 8.700a3 3 0 0 1 1.200 2.400v5.400a4 4 0 0 1-4 4h-5.400a3 3 0 0 1-2.400-1.200"/>'],
  devices: [24, 2, '<rect x="4" y="4" width="16" height="16" rx="3.500"/><path d="M12 4v16M7.200 8.500h1.600M15.200 8.500h1.600"/>'],
  triggers: [24, 2, '<path d="M13 3 5.500 13.500H11L10 21l8-11h-5.700L13 3Z"/>'],
  map: [24, 2, '<path d="M8 12.400c-3 .7-5 2-5 3.600 0 2.500 4 4.500 9 4.500s9-2 9-4.500c0-1.600-2-2.900-5-3.600"/><circle cx="12" cy="15.500" r="1.200"/><path d="M12 11.500v-1"/><circle cx="12" cy="5.800" r="2.300"/>'],
  bridge: [24, 2, '<path d="M3 16.500c4.500 0 4.700-10.500 11.500-10.500 4 0 6 2.600 6 5.400 0 2.400-1.700 3.800-3.400 3.800-1.600 0-2.600-1-2.600-2.300"/><path d="M3 20.500c3 0 3.800-1.500 6.500-1.500s4 1.500 6.500 1.500 3-1 5-1"/>'],
  drivers: [24, 2, '<path d="M13.500 3H7a2 2 0 0 0-2 2v14a2 2 0 0 0 2 2h10a2 2 0 0 0 2-2V8.500L13.500 3Z"/><path d="M13 3v6h6M9 13.500h6M9 17h4"/>'],
  clock: [24, 2, '<circle cx="12" cy="12" r="8.500"/><path d="M12 7.500V12l3 2"/>'],
  sun: [24, 2, '<circle cx="12" cy="12" r="3.800"/><path d="M12 3v2M12 19v2M3 12h2M19 12h2M5.600 5.600 7 7M17 17l1.400 1.400M5.600 18.400 7 17M17 7l1.400-1.400"/>'],
  moon: [24, 2, '<path d="M19.500 14.500A8 8 0 0 1 9.500 4.500a8 8 0 1 0 10 10Z"/>'],
  globe2: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3c3 2.800 3 15.200 0 18M12 3c-3 2.800-3 15.200 0 18"/>'],
  // Devices, by kind.
  'd.switch': [24, 2, '<rect x="4" y="4" width="16" height="16" rx="3.500"/><path d="M12 4v16M7.200 8.500h1.600M15.200 8.500h1.600"/>'],
  'd.plug': [24, 2, '<rect x="4" y="4" width="16" height="16" rx="5"/><path d="M9.500 10.500v3M14.500 10.500v3"/>'],
  'd.lamp': [24, 2, '<path d="M9.500 18h5M10.500 21h3M12 3a6.200 6.200 0 0 0-3.700 11.200c.8.6 1.200 1.300 1.200 2.300h5c0-1 .4-1.700 1.200-2.300A6.200 6.200 0 0 0 12 3Z"/>'],
  'd.remote': [24, 2, '<rect x="7" y="2.500" width="10" height="19" rx="3"/><circle cx="12" cy="8" r="1.800"/><path d="M12 13.500h.01M12 17h.01"/>'],
  'd.curtain': [24, 2, '<path d="M3.500 4h17M5 4v15.500c3-1.500 4.500-6.500 5-15.500M19 4v15.500c-3-1.500-4.500-6.500-5-15.500"/>'],
  'd.lock': [24, 2, '<rect x="5" y="10.500" width="14" height="10" rx="2.500"/><path d="M8 10.500V7.500a4 4 0 0 1 8 0v3"/>'],
  'd.heat': [24, 2, '<path d="M12 3c.5 3.500 5 5.500 5 10.500a5 5 0 0 1-10 0c0-2 1-3.500 2-4.500.3 1.500 1 2.300 2 2.500C11 8.500 11 5.500 12 3Z"/>'],
  'd.climate': [24, 2, '<path d="M10 5a2 2 0 0 1 4 0v8.600a4 4 0 1 1-4 0Z"/><path d="M12 9.500V17"/>'],
  'd.plant': [24, 2, '<path d="M12 20.500v-9M12 14.500c-4.500 0-7-2.500-7-7 4.500 0 7 2.500 7 7ZM12 11.500c0-4 2.500-7 7-7 0 4.500-2.500 7-7 7ZM8.500 20.500h7"/>'],
  bt: [24, 2, '<path d="M7 7.500 16.500 16.500 12 20.500V3.500l4.500 4L7 16.500"/>'],
  'd.door': [24, 2, '<path d="M6.500 20.500V4.500a1 1 0 0 1 1-1h9a1 1 0 0 1 1 1v16M3.500 20.500h17M14 12.500h.01"/>'],
  'd.motion': [24, 2, '<circle cx="12" cy="12" r="1.500"/><path d="M8.500 8.500a5 5 0 0 0 0 7M15.500 8.500a5 5 0 0 1 0 7M5.500 5.500a9.200 9.200 0 0 0 0 13M18.500 5.500a9.200 9.200 0 0 1 0 13"/>'],
  'd.water': [24, 2, '<path d="M12 3.500s6 6.300 6 10.700a6 6 0 0 1-12 0C6 9.800 12 3.500 12 3.500Z"/>'],
  'd.alarm': [24, 2, '<path d="M6 17V11a6 6 0 0 1 12 0v6l1.500 1.500h-15L6 17ZM10.500 21h3"/>'],
  'd.light': [24, 2, '<circle cx="12" cy="12" r="3.800"/><path d="M12 3v2M12 19v2M3 12h2M19 12h2M5.600 5.600 7 7M17 17l1.400 1.400M5.600 18.400 7 17M17 7l1.400-1.400"/>'],
  'd.relay': [24, 2, '<path d="M12 14v6.500M8.600 10.200a4.800 4.800 0 0 1 6.800 0M5.600 7.200a9 9 0 0 1 12.800 0"/><circle cx="12" cy="13" r="1"/>'],
  thread: [24, 2, '<circle cx="6" cy="6.500" r="2.300"/><circle cx="18" cy="6.500" r="2.300"/><circle cx="12" cy="18" r="2.300"/><path d="M8.300 6.500h7.400M7.100 8.500l3.800 7.400M16.900 8.500l-3.800 7.400"/>'],
  'd.scale': [24, 2, '<rect x="3.500" y="4" width="17" height="16" rx="4"/><path d="M8 10.500a5.600 5.600 0 0 1 8 0l-2 1.800h-4ZM12 12.300l1.200-2.600"/>'],
  'd.brush': [24, 2, '<path d="M9.500 21.500V9.500M9.500 9.500h4.500M9.500 3.500v6M14 3.500v6M9.500 3.500H14M11.700 3.500v6"/>'],
  'd.other': [24, 2, '<rect x="5" y="5" width="14" height="14" rx="4"/><circle cx="12" cy="12" r="2"/>'],
  check: [40, 4, '<path d="m10 21 7 7 14-15"/>'],
  tick: [16, 2.2, '<path d="m3 8.5 3.2 3.2L13 4.8"/>'],
  moon: [24, 2, '<path d="M20 14.200A8.200 8.200 0 0 1 9.800 4 8.200 8.200 0 1 0 20 14.200Z"/>'],
  bang: [36, 3.4, '<path d="M18 9v11M18 26.5h.01"/>'],
  lock: [24, 2, '<rect x="4.5" y="10.5" width="15" height="10" rx="2.5"/><path d="M8 10.5V7.5a4 4 0 0 1 8 0v3"/>'],
  logs: [24, 2, '<path d="M8 6h12M8 12h12M8 18h12M4 6h.01M4 12h.01M4 18h.01"/>'],
  wifi: [24, 2, '<path d="M3.500 9.500a12.500 12.500 0 0 1 17 0M6.800 13.200a7.800 7.800 0 0 1 10.400 0M10 16.700a3 3 0 0 1 4 0M12 19.500h.01"/>'],
  cable: [24, 2, '<path d="M6.500 3.500h11v9.500h-11zM10 3.500v3M14 3.500v3M9.500 13v3.500h5V13M12 16.500v5"/>'],
  mqtt: [24, 2, '<path d="M4 18a14 14 0 0 1 14-14M4 12a8 8 0 0 1 8-8M4 6a2 2 0 0 1 2-2M20 6a14 14 0 0 1-14 14M20 12a8 8 0 0 1-8 8M20 18a2 2 0 0 1-2 2"/>'],
  fw: [24, 2, '<path d="M12 4v11M7.5 10.5 12 15l4.5-4.5M4 16v2.5A1.5 1.5 0 0 0 5.5 20h13a1.5 1.5 0 0 0 1.5-1.5V16"/>'],
  eye: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/>'],
  eyeOff: [22, 1.8, '<path d="M1 11s3.6-6.5 10-6.5S21 11 21 11s-3.6 6.5-10 6.5S1 11 1 11Z"/><circle cx="11" cy="11" r="3"/><path d="M3 19 19 3"/>'],
  info: [24, 2, '<circle cx="12" cy="12" r="9"/><path d="M12 11v5.5M12 7.5h.01"/>'],
  // Adding the page to a home screen, and what the browsers' own marks look
  // like: Share, the entry to tap, and the menus.
  phone: [24, 2, '<rect x="6" y="2.5" width="12" height="19" rx="3"/><path d="M12 8.5v6M9 11.5h6"/>'],
  share: [24, 2, '<path d="M8.5 9.5H7A1.5 1.5 0 0 0 5.5 11v8A1.5 1.5 0 0 0 7 20.5h10a1.5 1.5 0 0 0 1.5-1.5v-8A1.5 1.5 0 0 0 17 9.5h-1.5M12 14.5V3M8.5 6.5 12 3l3.5 3.5"/>'],
  add: [24, 2, '<rect x="4" y="4" width="16" height="16" rx="4"/><path d="M12 8.5v7M8.5 12h7"/>'],
  lines: [24, 2, '<path d="M4 7h16M4 12h16M4 17h9"/>'],
  more: [24, 3, '<path d="M5 12h.01M12 12h.01M19 12h.01"/>'],
  dots: [24, 3, '<path d="M12 5v.01M12 12v.01M12 19v.01"/>'],
};

// An icon. With a label it is announced; without, hidden from readers.
function ic(name, size, label) {
  var d = ICONS[name];
  return '<svg width="' + size + '" height="' + size + '" viewBox="0 0 ' + d[0] + ' ' + d[0] +
    '" fill="none" stroke="currentColor" stroke-width="' + d[1] + '" stroke-linecap="round" stroke-linejoin="round"' +
    (label ? ' role="img" aria-label="' + esc(label) + '"' : ' aria-hidden="true"') + '>' + d[2] + '</svg>';
}
function spin(n) {
  return '<svg class="spin" width="' + n + '" height="' + n + '" viewBox="0 0 26 26" aria-hidden="true">' +
    '<circle cx="13" cy="13" r="10" fill="none" stroke="var(--fill)" stroke-width="3"/>' +
    '<path d="M13 3a10 10 0 0 1 10 10" fill="none" stroke="var(--accent)" stroke-width="3" stroke-linecap="round"/></svg>';
}
// Progress row marks: done, failed, in progress, not started.
function mark(kind) {
  var lbl = ' role="img" aria-label="' + T('mk.' + kind) + '"';
  if (kind === 'active') return spin(22).replace('aria-hidden="true"', lbl.slice(1));
  if (kind === 'todo') return '<svg width="22" height="22" viewBox="0 0 22 22"' + lbl + '><circle cx="11" cy="11" r="9" fill="none" stroke="var(--sep)" stroke-width="2"/></svg>';
  var ok = kind === 'done';
  return '<svg width="26" height="26" viewBox="0 0 26 26"' + lbl + '><circle cx="13" cy="13" r="12" fill="var(--' + (ok ? 'ok' : 'bad') + ')"/>' +
    '<path d="' + (ok ? 'm8 13.5 3.4 3.4L18.5 9.5' : 'm9 9 8 8M17 9l-8 8') + '" class="mkp" fill="none" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/></svg>';
}
var CHEV = '<span class="chev">' + ic('chev', 14) + '</span>';

function dis(off) { return off ? ' disabled' : ''; }
function attrs(o) {
  var h = '';
  for (var k in o) if (o[k] != null && o[k] !== false) h += ' ' + k + '="' + esc(o[k]) + '"';
  return h;
}
// A button. o: {cls, v (data-v), off (disabled), type, html (label is html)}
function btn(label, act, o) {
  o = o || {};
  return '<button' + attrs({type: o.type || 'button', 'class': 'b' + (o.cls ? ' ' + o.cls : ''), 'data-a': act, 'data-v': o.v}) +
    dis(o.off) + '>' + (o.html ? label : esc(label)) + '</button>';
}
function head(title, lead) {
  return '<h1>' + esc(title) + '</h1>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
function hd(text) { return '<div class="hd">' + esc(text) + '</div>'; }
// html: the card's rows
// drop: the file it takes, one of TAKES.
function card(html, cls, drop) { return '<div class="card' + (cls ? ' ' + cls : '') + (drop ? dropCls(drop) + '" data-drop="' + drop : '') + '">' + html + '</div>'; }
// A key/value row. cls colours the value.
function row(k, v, cls) {
  return '<div class="r"><span class="k">' + esc(k) + '</span><span class="v' + (cls ? ' ' + cls : '') + '">' + esc(v == null || v === '' ? '—' : v) + '</span></div>';
}
// Beside a MAC address: copies the address alone. name: whose it is, where a
// page has several; the address itself when it has no name.
function copyMac(mac, name) {
  return '<button type="button" class="ib cp" data-a="copyMac" data-v="' + esc(mac) + '" aria-label="' + esc(!name ? t('copyMac') : name === mac ? t('copyThis', {mac: mac}) : t('copyOf', {name: name})) + '">' + ic('copy', 22) + '</button>';
}
// Too long for one line, it breaks in its middle.
function macText(s) { return esc(s).replace(/((?:[0-9a-f]{2}:){3})(?=[0-9a-f]{2}:)/i, '$1<wbr>'); }
function macRow(k, mac) {
  return mac ? '<div class="r"><span class="k">' + esc(k) + '</span><span class="v' + (/:/.test(mac) ? '' : ' mono') + '">' + macText(mac) + '</span>' + copyMac(mac) + '</div>' : row(k, mac);
}
A.copyMac = function (v) { if (copyText(v, 'mac')) toast(t('copied')); };
// A topic or what goes to it, as it has to stand on the other side, and what
// it is. ready: false while the page doesn't know all of it yet. Too long for
// one line, it breaks between its parts.
function mqRow(text, what, ready) {
  return '<div class="r"><span class="tx"><span class="t1 mono tpc" translate="no">' + esc(text).replace(/[/,:]/g, '$&<wbr>') + '</span>' + (what ? '<span class="t2">' + esc(what) + '</span>' : '') + '</span>' + (ready === false ? '' : copyMac(text, text)) + '</div>';
}
// A key/value row that opens a page (hash).
function navRow(k, v, hash, cls) {
  return '<button type="button" class="r" data-a="nav" data-v="' + esc(hash) + '"><span class="k">' + esc(k) + '</span>' +
    '<span class="v' + (cls ? ' ' + cls : '') + '">' + esc(v == null || v === '' ? '—' : v) + '</span>' + CHEV + '</button>';
}
// A tappable row that opens something. icon: html. An action that asks first
// ends with an ellipsis.
var ASKS = {dvRm: 1, grRm: 1, trRm: 1, pwRmAsk: 1, restartAsk: 1, erAsk: 1, zbNew: 1, zbSet: 1, rpAsk: 1, rpLeave: 1, rpBack: 1, thNew: 1, thUse: 1};
function link(label, act, v, cls, icon) {
  if (ASKS[act]) label += '…';
  return '<button' + attrs({type: 'button', 'class': 'r lnk' + (cls ? ' ' + cls : ''), 'data-a': act, 'data-v': v}) + '>' +
    (icon || '') + '<span class="tx">' + esc(label) + '</span></button>';
}
function sw(on, act, v, label, id, off) {
  return '<button' + attrs({type: 'button', 'class': 'sw', role: 'switch', 'aria-checked': on ? 'true' : 'false',
    'data-a': act, 'data-v': v, 'aria-label': label, id: id}) + dis(off) + '><i></i></button>';
}
function wait(text) { return '<div class="wait">' + spin(26) + '<span>' + esc(text) + '</span></div>'; }
// A numbered list. list: texts; cur: the step to highlight (0-based), if any.
function steps(list, cur) {
  var h = '<ol class="steps">';
  list.forEach(function (s, i) {
    h += '<li' + (cur === i ? ' class="cur"' : cur > i ? ' class="past"' : '') + '><span class="num">' + (i + 1) + '</span><span>' + esc(s) + '</span></li>';
  });
  return h + '</ol>';
}
// A list string table entry with placeholders filled.
function tl(k, v) {
  var a = t(k);
  return (Array.isArray(a) ? a : [a]).map(function (s) {
    return s.replace(/\{(\w+)\}/g, function (m, n) { return v && v[n] != null ? v[n] : m; });
  });
}
// Skeleton rows in a list's own shape, while it loads.
function skel(label, n) {
  var r = '<div class="r sk" aria-hidden="true"><span class="tile"></span><span class="tx"><i></i><i></i></span></div>', h = '';
  for (var i = 0; i < (n || 2); i++) h += r;
  return '<div role="status" aria-label="' + esc(label) + '">' + h + '</div>';
}

// A text input bound to S.v[id]. o: {type, ac (autocomplete), flt (filter),
// mode (inputmode), ph (placeholder), max, cls, bad, pw, desc}. pw: a
// password, with a button that shows it.
function inp(id, o) {
  o = o || {};
  if (o.pw) {
    var shown = !!S.show[id];
    var c = {};
    for (var k in o) c[k] = o[k];
    c.pw = 0;
    c.type = shown ? 'text' : 'password';
    return '<span class="pwi">' + inp(id, c) + eyeBtn(id, shown) + '</span>';
  }
  return '<input' + attrs({id: id, 'data-i': 'v', type: o.type || 'text', value: S.v[id] || '', autocomplete: o.ac || 'off',
    autocapitalize: 'off', autocorrect: 'off', spellcheck: 'false', 'data-flt': o.flt, inputmode: o.mode,
    placeholder: o.ph, maxlength: o.max, 'class': (o.cls || '') + (o.bad ? ' badb' : '') || null,
    'aria-invalid': o.bad ? 'true' : null, 'aria-describedby': o.desc}) + '>';
}
function eyeBtn(id, shown) {
  return '<button type="button" class="ib" data-a="eye" data-v="' + id + '" aria-pressed="' + shown + '" aria-label="' +
    T(shown ? 'hidePw' : 'showPw') + '">' + ic(shown ? 'eyeOff' : 'eye', 22) + '</button>';
}
// A password field with a show/hide button, in a card.
function pwField(id, label, ac, ph) {
  var shown = !!S.show[id];
  return '<div class="pw"><label for="' + id + '">' + esc(label) + '</label>' +
    inp(id, {type: shown ? 'text' : 'password', ac: ac, ph: ph || t('pwPh'), max: 64}) + eyeBtn(id, shown) + '</div>';
}
function errLine(msg, id) { return msg ? '<p' + attrs({'class': 'fe', id: id, role: 'alert'}) + '>' + esc(msg) + '</p>' : ''; }

// ---- Page frame ----------------------------------------------------------

// Setup's two steps (Wi-Fi, Password), shown as a bar captioned with the
// step's name. Only in setup mode.
var STEP = {wifi: 1, pw: 1, connecting: 1, error: 1, joined: 1, protect: 2, login: 2};
// The pages one went through since the last tab, with the present one last.
// A device, a group and the map open each other, so Back follows this; a page
// that is in it already shortens it, so nobody goes round.
var PATH = [];
function trail(h) {
  var i = PATH.indexOf(h), page = function (x) { return x.split('/')[0]; };
  trail.back = i >= 0;
  if (i >= 0) PATH.length = i + 1;
  else if (tabsNow().some(function (b) { return '#' + b[0] === h; })) PATH = [h];
  else if (PATH.length && page(PATH[PATH.length - 1]) === page(h)) PATH[PATH.length - 1] = h;
  else PATH.push(h);
}
function cameFrom(tab) { return function () { return PATH[PATH.length - 2] || tab; }; }
// Where Back goes: a screen, a hash, or a function giving one.
var BACK = {wifi: 'welcome', pw: 'wifi', error: 'pw', setpw: '#net', add: '#devices', lamp: '#add', trigger: cameFrom('#triggers'), link: cameFrom('#triggers'),
  device: cameFrom('#devices'), group: cameFrom('#groups'), net: '#bridge', info: '#bridge', logs: cameFrom('#bridge'), mqtt: '#bridge', fw: '#bridge', zigbee: cameFrom('#bridge'), move: cameFrom('#zigbee'), drivers: '#bridge'};
var TABS = [['devices', 'devices'], ['groups', 'group'], ['triggers', 'triggers'], ['bridge', 'bridge']];
// While it strengthens another network (repeater.js), which is told by
// /api/info and changes with a restart only: groups are of its own devices.
var RP_TABS = [['repeater', 'd.relay'], ['devices', 'devices'], ['triggers', 'triggers'], ['bridge', 'bridge']];
function rpMode() { return S.info.role === 'repeater'; }
function tabsNow() { return rpMode() ? RP_TABS : TABS; }
function firstTab() { return '#' + tabsNow()[0][0]; }
// Pages that only one of the two has.
var RP_ONLY = {repeater: 1, rpnear: 1, rpinfo: 1, rprest: 1}, RP_NOT = {groups: 1, group: 1, drivers: 1};
function notNow(s) { return !!(rpMode() ? RP_NOT : RP_ONLY)[s]; }
// Screens without an entry are one task to finish or leave: no tabs there.
var TAB_OF = {devices: 'devices', device: 'devices', groups: 'groups', triggers: 'triggers', map: 'bridge', bridge: 'bridge', net: 'bridge', info: 'bridge', logs: 'bridge', mqtt: 'bridge',
  fw: 'bridge', zigbee: 'bridge', drivers: 'bridge'};
// The map belongs to the tab it was opened from, and what Bluetooth hears to
// the Bridge tab only when it was opened there: else it is part of adding.
function tabOf(s) {
  var first = (PATH[0] || '').slice(1);
  if (s === 'map' && TAB_OF[first] === first) return first;
  if (s === 'map' && rpMode()) return 'repeater';
  return s === 'around' && first === 'bridge' ? first : TAB_OF[s];
}
var SHEETS = {};

function backOf(s) { var b = BACK[s]; return typeof b === 'function' ? b() : b; }

function view() {
  var s = S.wait ? 'wait' : S.scr, tab = !S.wait && S.info.mode === 'normal' && signedIn() && tabOf(s);
  var body = S.wait ? waitView() : V[s] ? V[s]() : '';
  return header(s) + '<main class="main' + (tab ? ' tabbed' : '') + '"><div class="scr" data-k="' + esc(s === 'map' ? s : s + (S.arg || '')) + '">' +
    body + '</div></main>' + (tab ? tabs(tab) : '') + sheetView() + menuView() +
    '<div class="toast" role="status" aria-live="polite">' + esc(S.toast) + '</div>';
}

function header(s) {
  var setup = S.info.mode === 'setup', step = setup && !S.wait ? STEP[s] : null, h = '<header class="top">';
  // Outside setup, Wi-Fi is chosen again after the network was lost, with
  // nothing to go back to, or from Change Network, back to its page.
  var back = backOf(s) && !S.wait && (setup || s !== 'wifi' || S.chg);
  h += back ? '<button type="button" class="ib" data-a="back" aria-label="' + T('back') + '">' + ic('back', 20) + '</button>' : '<div class="sp"></div>';
  h += '<div class="stp">';
  if (step) {
    var names = tl('stepNames');
    h += '<div class="bar" aria-hidden="true">';
    for (var i = 1; i <= names.length; i++) h += '<i' + (i <= step ? ' class="on"' : '') + '></i>';
    h += '</div><span>' + T('stepOf', {n: step, total: names.length, name: names[step - 1]}) + '</span>';
  }
  h += '</div>';
  // A page built with one language has nothing to choose.
  var hs = hsBtn(s);
  if (Object.keys(LANGS).length < 2) return h + (hs || '<div class="sp"></div>') + '</header>';
  return h + hs + '<button type="button" class="ib" id="langbtn" data-a="menu" aria-haspopup="true" aria-expanded="' + S.menu +
    '" aria-label="' + T('langTitle') + ': ' + esc(LANGS[S.lang].name) + '">' + ic('globe', 20) + '<span>' + esc(LANGS[S.lang].label) + '</span></button></header>';
}

function tabs(cur) {
  var h = '<nav class="tabs" aria-label="' + T('settingsNav') + '">';
  tabsNow().forEach(function (b) {
    // A new version shows on every page, at the tab that leads to it.
    var nd = S.upd && b[0] === TAB_OF.fw;
    h += '<button type="button" data-a="nav" data-v="#' + b[0] + '"' + (cur === b[0] ? ' aria-current="page"' : '') + (nd ? ' aria-label="' + T('tabNew', {tab: t('tab.' + b[0])}) + '"' : '') + '>' +
      ic(b[1], 24) + (nd ? '<i class="nd"></i>' : '') + '<span>' + T('tab.' + b[0]) + '</span></button>';
  });
  return h + '</nav>';
}

function sheetView() {
  var sh = S.sheet;
  if (!sh || !SHEETS[sh.k]) return '';
  var h = SHEETS[sh.k](sh);
  if (!h) { S.sheet = null; return ''; } // what it was about is gone
  return '<div class="scrim" data-a="close" data-k="sh-' + sh.k + '"><div class="sheet" role="dialog" aria-modal="true" aria-labelledby="sh-t" data-a="stay">' + h + '</div></div>';
}
// Title and lead of a sheet.
function sheetHead(title, lead) {
  return '<h2 id="sh-t">' + esc(title) + '</h2>' + (lead ? '<p class="lead">' + esc(lead) + '</p>' : '');
}
// Cancel plus a primary button. o as in btn().
function sheetBtns(label, act, o) {
  return '<div class="row2">' + btn(t('cancel'), 'close', {cls: 'b2'}) + btn(label, act, o) + '</div>';
}

// Text that couldn't be copied automatically, to copy by hand.
SHEETS.text = function (sh) {
  return sheetHead(t('cpTitle'), t('cpLead')) + '<textarea class="in" readonly id="cptext">' + esc(sh.text) + '</textarea>' +
    '<div class="row2">' + btn(t('closeBtn'), 'close', {cls: 'b2'}) + '</div>';
};

// A yes/no question: sh = {k: 'ask', title, lead, label, act, red}, and with
// warn: [heading, text] what has to be read before the answer.
SHEETS.ask = function (sh) {
  return sheetHead(sh.title, sh.lead) + (sh.warn ? '<div class="alert"><span class="bad">' + ic('bang', 22) + '</span><span><b>' + esc(sh.warn[0]) + '</b>' + esc(sh.warn[1]) + '</span></div>' : '') + errLine(sh.err) + (sh.wait && S.busy.ask ? wait(sh.wait) : '') +
    '<div class="row2">' + btn(t('cancel'), 'close', {cls: 'b2', off: S.busy.ask}) + btn(sh.label, sh.act, {cls: sh.red ? 'bred' : '', off: S.busy.ask}) + '</div>';
};
function ask(title, lead, label, act, red) {
  S.sheet = {k: 'ask', title: title, lead: lead, label: label, act: act, red: red};
}

function menuView() {
  if (!S.menu) return '';
  var h = '<div class="menu-bg" data-a="menuClose"></div><div class="menu" role="menu" aria-label="' + T('langTitle') + '"><div class="h">' + T('langTitle') + '</div>';
  Object.keys(LANGS).forEach(function (c) {
    var on = S.lang === c;
    h += '<button type="button" role="menuitemradio" id="lm-' + c + '" aria-checked="' + on + '" lang="' + LANGS[c].html + '" data-a="lang" data-v="' + c + '"><span>' +
      esc(LANGS[c].name) + '</span>' + (on ? ic('tick', 16) : '') + '</button>';
  });
  return h + '</div>';
}

// A restart, or a move to another address (url), named as the title.
function waitView() {
  var w = S.wait;
  return '<div class="hero">' + spin(40) + '</div><h1>' + (w.url ? esc(w.url.replace(/^https?:\/\//, '')) : T('waitTitle')) + '</h1><p class="lead">' + esc(w.msg) + '</p>' +
    (Date.now() - w.from > 60000 ? alertW(t('offLead')) : '');
}
