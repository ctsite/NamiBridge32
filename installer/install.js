// SPDX-License-Identifier: GPL-3.0-or-later
//
// The installer's screens. It runs on the building blocks of the bridge's own
// page (web/src/core.js, views.js); tools/build_installer.py puts them
// together and defines INSTALL: the version, and each board's files.
//
// The ZB-GW03 and the Bridge Pro have no USB port for data, so there are two
// ways in. Over the network, out of a running Tasmota, with the case closed: the
// page explains and hands out files, since a page from https can't talk to a
// bridge. And with the case open, over a serial adapter (board.js). The
// SLZB-MR5U has USB and takes the second way without either; its texts are the
// ones that end in U.
//
// And there is the way back (S.undo): the copy that was saved before the first
// installation, written over everything.
//
// What was chosen is in the hash (#zbbpro/save), so the browser's Back and a
// link work. Once a board is on the line its screens are state only.

var WAYS = {net: ['save', 'put', 'open'], wire: ['wire', 'board', 'writing', 'run'], undo: ['wire', 'board', 'undoing']};
var STEP_AT = {save: ['net', 1], put: ['net', 2], open: ['net', 3], wire: ['wire', 1], checking: ['wire', 2], board: ['wire', 2],
  copying: ['wire', 2], writing: ['wire', 3], run: ['wire', 4]};
// Where Back leads. Not from a screen where the board is busy.
var UP = {way: '', save: 'way', put: 'save', open: 'put', wire: 'way', board: 'wire', failed: 'wire', undo: 'way', restore: 'undo'};
var LINKS = {
  zbgw03: ['https://github.com/syssi/esphome-zb-gw03/blob/main/docs/flashing.md'],
  zbbpro: ['https://github.com/arendst/Tasmota/discussions/24483', 'https://notenoughtech.com/home-automation/tasmota-on-sonoff-zb-bridge-pro/']
};
var DRIVERS = [['CP210x (Silicon Labs)', 'https://www.silabs.com/software-and-tools/usb-to-uart-bridge-vcp-drivers'],
  ['CH34x (WCH)', 'https://www.wch-ic.com/downloads/CH341SER_ZIP.html']];
var FOLDER = 'old-bridge';

var D = {};            // what is known of the board on the line
var loader = null, ear = null;

function board() { return INSTALL.boards[S.board]; }
// The ending of a text of its own for a board with USB.
function u() { return board().usb ? 'U' : ''; }
function canSerial() { return !!navigator.serial && isSecureContext && !/Android/.test(navigator.userAgent); }

// ---- Pieces ------------------------------------------------------------------

function hero(kind, inner) { return '<div class="hero' + (kind ? ' ' + kind : '') + '">' + inner + '</div>'; }
function warn(text) { return '<div class="alert w"><span class="tx">' + esc(text) + '</span></div>'; }
function away(label, href, cls) {
  return '<a' + attrs({'class': 'b' + (cls ? ' ' + cls : ''), href: href || '#', target: '_blank', rel: 'noopener noreferrer', 'aria-disabled': href ? null : 'true', tabindex: href ? null : '-1'}) + '>' + esc(label) + '</a>';
}
function out(label, href) {
  return '<a class="r lnk" target="_blank" rel="noopener noreferrer" href="' + esc(href) + '"><span class="tx">' + esc(label) + '</span></a>';
}
function file(label, href, cls) { return '<a class="b' + (cls ? ' ' + cls : '') + '" download href="' + esc(href) + '">' + ic('fw', 20) + '<span>' + esc(label) + '</span></a>'; }
// The author's other projects, at the end of the last screen: whoever has just
// installed one may have something at home for another. Their sites have the
// default language at the top and any other in a folder, as this one's does.
function sisters() {
  var dir = S.lang === LANG_DEFAULT ? '' : LANGS[S.lang].html.replace(/-[A-Z][a-z]{3}\b/, '') + '/';
  return '<p class="note sis">' + T('sisters').replace(/KazeBridge32|ZigRouter/g, function (n) {
    return '<a target="_blank" rel="noopener noreferrer" href="https://' + n.toLowerCase() + '.ctsite.cc/' + dir + '">' + n + '</a>';
  }) + '</p>';
}
// A text with something to type in it, which no line end may cut in two.
function typed(k, p) { return T(k, p).replace(/--\w+/g, whole).replace(FOLDER, whole); }
function whole(s) { return '<span class="nw">' + s + '</span>'; }
// Steps whose content is html.
function todo(list) {
  return '<ol class="steps">' + list.map(function (s, i) { return '<li><span class="num">' + (i + 1) + '</span><div class="tx">' + s + '</div></li>'; }).join('') + '</ol>';
}
function code(text, key) {
  return '<div class="code"><code translate="no">' + text.split(' ').map(function (w) { return whole(esc(w)); }).join(' ') + '</code>' +
    '<button type="button" class="ib" data-a="copy" data-v="' + key + '" aria-label="' + T('copy') + '">' + (S.copied === key ? T('copied') : ic('copy', 20)) + '</button></div>';
}
ICONS.copy = [20, 1.8, '<rect x="7" y="7" width="10" height="10" rx="2.500"/><path d="M13 4.500A2 2 0 0 0 11 3H5a2 2 0 0 0-2 2v6a2 2 0 0 0 1.500 2"/>'];
// Something for those who need it. k: also what it is remembered by.
function disc(k, title, inner) {
  var on = !!S.open[k];
  return '<button type="button" class="disc' + (on ? ' open' : '') + '" data-a="disc" data-v="' + k + '" aria-expanded="' + on + '">' + esc(title) + CHEV + '</button>' +
    (on ? '<div class="in-disc">' + inner() + '</div>' : '');
}
function percent(part) { return Math.floor(part * 100) + ' %'; }
function bar(part) { return '<div class="prog m16" aria-hidden="true"><i style="width:' + part * 100 + '%"></i></div>'; }
function mb(n) { return t('u.mb', {n: num(n / 1048576)}); }

// The backs: a network socket and a power socket, a power socket only, or a
// network socket below two antennas.
function back(b) {
  var lan = b !== 'zbbpro';
  return '<svg class="back" width="92" height="56" viewBox="0 0 92 56" fill="none" stroke="currentColor" stroke-width="2" stroke-linejoin="round" aria-hidden="true">' +
    (b === 'mr5u' ? '<path class="here" stroke-linecap="round" d="M16 9V2M76 9V2"/>' : '') + '<rect x="3" y="9" width="86" height="38" rx="10"/>' +
    (lan ? '<path class="in1 here" d="M17 37V21h7v-4h10v4h7v16Z"/><path class="here" d="M23 37v-5M27 37v-5M31 37v-5M35 37v-5"/><rect class="in1" x="59" y="27" width="16" height="9" rx="3"/>' :
      '<rect class="in1" x="38" y="27" width="16" height="9" rx="3"/>') + '</svg>';
}
// The wires by the names on the pads, never by their places: those differ
// from board to board. off: GPIO0 let go, to start what was written.
function wires(off) {
  var pad = function (x, y, name) { return '<rect x="' + (x - 34) + '" y="' + (y - 15) + '" width="68" height="30" rx="8"/><text x="' + x + '" y="' + (y + 5) + '">' + name + '</text>'; };
  return '<svg class="wires" viewBox="0 0 340 208" role="img" aria-label="' + T(off ? 'wi.altOff' : 'wi.alt') + '">' +
    '<text class="side" x="104" y="16">' + T('wi.board') + '</text><text class="side" x="284" y="16">' + T('wi.adapter') + '</text>' +
    (off ? '<path class="was" d="M66 50H50Q34 50 34 66V78Q34 94 50 94H66"/><path class="key off" d="M58 50H50Q34 50 34 64"/>' : '<path class="key" d="M68 50H50Q34 50 34 66V78Q34 94 50 94H68"/>') +
    '<path d="M140 94H248M140 138H248M140 182H248"/>' +
    pad(104, 50, 'GPIO0') + pad(104, 94, 'GND') + pad(104, 138, 'RX') + pad(104, 182, 'TX') + pad(284, 94, 'GND') + pad(284, 138, 'TX') + pad(284, 182, 'RX') + '</svg>';
}

// The board with USB: its button and the cable to this computer. off: the
// button let go, to start what was written.
function cable(off) {
  return '<svg class="wires" viewBox="0 0 340 124" role="img" aria-label="' + T(off ? 'wi.altOffU' : 'wi.altU') + '">' +
    '<path d="M150 68H226"/><rect x="24" y="36" width="116" height="64" rx="14"/><rect x="138" y="58" width="16" height="20" rx="5"/>' +
    '<rect x="222" y="62" width="14" height="12" rx="3"/><rect x="236" y="36" width="80" height="54" rx="8"/><rect x="226" y="92" width="100" height="8" rx="4"/>' +
    '<text x="82" y="87">USB-C</text><text class="side" x="276" y="67">' + T('wi.computer') + '</text>' +
    '<circle class="press' + (off ? ' off' : '') + '" cx="82" cy="36" r="9"/><text class="side" x="82" y="17">' + T(off ? 'wi.letGo' : 'wi.press') + '</text></svg>';
}

// The page's frame, in place of the bridge's own: these steps, no tabs.
view = function () {
  var s = S.scr, at = STEP_AT[s] && S.undo && STEP_AT[s][0] === 'wire' ? ['undo', STEP_AT[s][1]] : STEP_AT[s], up = UP[s] != null && !S.busy.line, h = '<header class="top">';
  h += up ? '<button type="button" class="ib" data-a="back" aria-label="' + T('back') + '">' + ic('back', 20) + '</button>' : '<div class="sp"></div>';
  h += '<div class="stp">';
  if (at) {
    var names = WAYS[at[0]];
    h += '<div class="bar" aria-hidden="true">' + names.map(function (_, i) { return '<i' + (i < at[1] ? ' class="on"' : '') + '></i>'; }).join('') +
      '</div><span>' + T('stepOf', {n: at[1], total: names.length, name: t('step.' + names[at[1] - 1])}) + '</span>';
  }
  h += '</div><button type="button" class="ib" id="langbtn" data-a="menu" aria-haspopup="true" aria-expanded="' + S.menu + '" aria-label="' + T('langTitle') + ': ' +
    esc(LANGS[S.lang].name) + '">' + ic('globe', 20) + '<span>' + esc(LANGS[S.lang].label) + '</span></button></header>';
  return h + '<main class="main"><div class="scr" data-k="' + s + '">' + V[s]() + '</div></main>' + sheetView() + menuView() +
    '<div class="toast" role="status" aria-live="polite">' + esc(S.toast) + '</div>';
};

// ---- Which bridge, and which way -----------------------------------------------

V.start = function () {
  var one = function (b) {
    return '<button type="button" class="opt" data-a="nav" data-v="#' + b + '">' + back(b) +
      '<span class="tx"><span class="t1">' + T('b.' + b) + '</span><span class="t2">' + T('st.' + b) + '</span></span>' + CHEV + '</button>';
  };
  return hero('app', ic('hero', 48)) + head(t('st.title', {v: INSTALL.version}), t('st.lead')) +
    '<div class="radio">' + Object.keys(INSTALL.boards).map(one).join('') + '</div><p class="note">' + T('st.note') + '</p>';
};
V.way = function () {
  var one = function (to, k) {
    return '<button type="button" class="opt" data-a="nav" data-v="#' + S.board + '/' + to + '"><span class="tx"><span class="t1">' + T('way.' + k) +
      '</span><span class="t2">' + T('way.' + k + 'Sub') + '</span></span>' + CHEV + '</button>';
  };
  return head(t('way.title', {b: t('b.' + S.board)})) + '<div class="radio">' + (board().usb ? one('wire', 'maker') + one('rewire', 'ours') : one('save', 'tas') + one('wire', 'other') + one('undo', 'ours')) +
    '</div><p class="note">' + T('way.note') + '</p>';
};

// ---- Back to what was there ------------------------------------------------------

// Two kinds of copies, by how the bridge was installed.
V.undo = function () {
  var one = function (to, k) {
    return '<button type="button" class="opt" data-a="nav" data-v="#' + S.board + '/' + to + '"><span class="tx"><span class="t1">' + typed('ud.' + k, {dir: FOLDER}) +
      '</span><span class="t2">' + T('ud.' + k + 'Sub') + '</span></span>' + CHEV + '</button>';
  };
  return head(t('ud.title'), t('ud.lead')) + '<div class="radio">' + one('restore', 'net') + one('rewire', 'wire') + '</div><p class="note">' + T('ud.note') + '</p>';
};
V.restore = function () {
  return head(t('rs.title'), t('rs.lead')) + hostField(true, 'rs.host') + todo([
    typed('rs.shell', {dir: FOLDER}),
    T('rs.run') + code(command('back'), 'back'),
    T('rs.wait')
  ]) + '<p class="note">' + T('rs.pw') + '</p>' + disc('kit', t('rs.lost'), function () {
    return '<p class="note">' + T('rs.lostLead') + '</p>' + file(t('sv.kitGet', {n: mb(board().kit.size)}), './kit/' + board().kit.file, 'b2 mt');
  });
};

// ---- Out of Tasmota, over the network --------------------------------------------

// The address as it was typed, if it is one: it goes into commands to paste.
function host() {
  var h = String(S.v.host || '').trim().replace(/^https?:\/\//i, '').replace(/\/.*$/, '');
  return /^[a-z0-9]([a-z0-9.-]*[a-z0-9])?(:\d{1,5})?$/i.test(h) ? h : '';
}
function command(what) {
  var h = host() || t('sv.addr');
  return 'python3 tasmota_backup.py ' + (what === 'back' ? 'back ' + FOLDER + ' ' + h : what === 'save' ? 'save ' + h + ' --out ' + FOLDER : 'install ' + FOLDER + ' ' + h + ' ' + board().image.file);
}
// fill: commands with the address in them follow. note: what else it says.
function hostField(fill, note) {
  var bad = S.v.host && !host();
  return '<label class="lbl" for="host">' + T('sv.host') + '</label>' + inp('host', {cls: 'in', max: 80, ph: '192.168.1.20', mode: 'url', bad: bad, desc: 'host-n'}) +
    (bad ? errLine(t('sv.hostBad')) : '<p class="note" id="host-n">' + (note ? T('rs.host') : T(fill ? 'sv.hostFill' : 'sv.hostNote')) + '</p>');
}
V.save = function () {
  return head(t('sv.title'), t('sv.lead')) + (S.board === 'zbbpro' ? '' : warn(t('sv.zbgw03'))) + hostField(true) +
    todo([
      T('sv.kit') + file(t('sv.kitGet', {n: mb(board().kit.size)}), './kit/' + board().kit.file, 'b2'),
      T('sv.shell'),
      T('sv.run') + code(command('save'), 'save'),
      typed('sv.wait', {dir: FOLDER})
    ]) + '<p class="note">' + typed('sv.pw') + '</p>' +
    '<div class="ac">' + btn(t('sv.done'), 'saved') + btn(t('sv.skip'), 'skip', {cls: 'b3'}) + '</div>';
};
A.saved = function () { S.saved = true; go2('put'); };
A.skip = function () { ask(t('sk.title'), t('sk.' + S.board), t('sk.go'), 'skipped', true); };
A.skipped = function () { S.sheet = null; S.saved = false; go2('put'); };

// Its main page, not /up: since 15.4 Tasmota shows that only to somebody who
// comes from its own pages, and an empty one to all others (SetOption128).
function byPage() {
  var h = host();
  return todo([
    T('pt.get') + file(t('pt.getIt', {n: mb(board().image.size)}), './firmware/' + board().image.file, 'b2'),
    T('pt.page') + away(t('pt.pageOpen'), h && 'http://' + h + '/', 'b2'),
    T('pt.pick', {file: board().image.file}),
    T('pt.wait')
  ]);
}
V.put = function () {
  var h = host();
  if (S.saved) {
    return head(t('pt.title'), t('pt.lead')) + (h ? '' : hostField(true)) + todo([T('pt.run') + code(command('install'), 'install'), T('pt.wait')]) +
      '<div class="ac">' + btn(t('pt.done'), 'nav', {v: '#' + S.board + '/open'}) + '</div>' + disc('page', t('pt.other'), byPage);
  }
  return head(t('pt.title'), t('pt.pageLead')) + (h ? '' : hostField()) + byPage() + '<div class="ac">' + btn(t('pt.done'), 'nav', {v: '#' + S.board + '/open'}) + '</div>';
};
V.open = function () {
  var h = host(), move = S.board === 'zbbpro' && S.saved;
  return head(t('op.title'), t(h ? 'op.lead' : 'op.leadNo')) + (h ? '' : hostField()) +
    '<div class="ac">' + away(h ? t('op.go', {h: h}) : t('op.goNo'), h && 'http://' + h + '/') + '</div>' +
    (move ? hd(t('op.move')) + '<div class="box">' + typed('op.moveLead', {file: 'namibridge-import.jsonl', dir: FOLDER}) + '</div>' + away(t('op.moveGo'), h && 'http://' + h + '/#move', 'b2 mt') : '') +
    disc('lost', t('op.lost'), function () { return steps(tl('op.lostSteps')); }) + btn(t('another'), 'nav', {v: '#', cls: 'b3 mt'}) + sisters();
};

// ---- With the case open ----------------------------------------------------------

V.wire = function () {
  var ok = canSerial(), usb = board().usb;
  return head(t('wi.title' + u()), t('wi.lead' + u())) + (usb && !S.undo ? warn(t('wi.new')) : '') + '<div class="pc">' + (usb ? cable() : wires()) + '</div>' + (usb ? '' : warn(t('wi.volt'))) + steps(tl('wi.steps' + u())) +
    (usb ? '' : hd(t('wi.photos')) + card(LINKS[S.board].map(function (u) { return out(u.split('/')[2], u); }).join(''), 't0')) +
    (ok ? '<div class="ac">' + btn(t('wi.pick' + u()), 'pick') + '</div>' : warn(t(isSecureContext ? 'wi.browser' + u() : 'wi.https'))) +
    (ok ? disc('list', t('wi.none' + u()), function () {
      return steps(tl('wi.noneSteps' + u())) + (usb ? '' : card(DRIVERS.map(function (d) { return out(d[0], d[1]); }).join('')));
    }) : '') + (S.undo ? '' : disc('hand', t('wi.hand'), function () {
      var f = board().factory.file;
      return '<p class="note">' + T('wi.handLead' + u()) + '</p>' + (usb ? '<div class="mt">' + code(esptool('read-flash 0 ALL ' + S.board + '.bin'), 'read') + '</div>' : '') + file(t('wi.handGet', {n: mb(board().factory.size)}), './firmware/' + f, 'b2 mt') +
        '<div class="mt">' + code(esptool('write-flash --erase-all 0x0 ' + f), 'hand') + '</div>';
    }));
};
function esptool(does) { return 'esptool --chip ' + (board().usb ? 'esp32s3 ' : 'esp32 ') + does; }
A.pick = function () {
  if (S.busy.line) return;
  navigator.serial.requestPort().then(look, function (e) {
    // Closed without a choice, most often because the adapter isn't listed.
    if (e.name !== 'NotFoundError') return trouble(fault('portBusy'));
    if (S.scr === 'wire') S.open.list = true;
    R();
  });
};
async function hangUp() {
  var l = loader, e = ear;
  loader = ear = null;
  if (e) await e.close();
  if (l) await l.close(false);
}
// Whether installing works is counted for visitors who allowed that on the
// site's pages (site/assets/analytics.js), at the site's own relay: nothing of
// Google's is in a page that reads a board's copy.
var counting = false;
function count(did, reason) {
  var may = false;
  try { may = localStorage.getItem('nb-analytics') === 'granted'; } catch (e) { /* then not */ }
  if (S.undo || did !== 'start' && !counting) return;
  counting = did === 'start';
  if (may) fetch('/usage/install', {method: 'POST', keepalive: true, headers: {'Content-Type': 'application/json'},
    body: JSON.stringify({schema: 1, did: did, board: S.board, firmware: INSTALL.version, reason: reason || null})}).catch(function () { /* not counted then */ });
}
function trouble(e, half) {
  if (!e.known) console.error(e);
  S.busy.line = false;
  D.err = e.known ? e : fault('write', {why: String(e.message || e).slice(0, 120)});
  count('fail', D.err.code);
  D.half = half;
  go('failed');
}
async function look(port) {
  S.busy.line = true;
  go('checking');
  await hangUp();
  D = {port: port};
  count('start');
  var l = loader = new Loader(port, S.board);
  try {
    if (!S.undo) await firmware(S.board);
    D.is = await l.look();
    S.busy.line = false;
    go('board');
  } catch (e) { await hangUp(); trouble(e); }
}
V.checking = function () { return hero('', spin(40)) + head(t('ck.title'), t('ck.lead')); };

V.board = function () {
  var is = D.is, must = board().usb && !is.ours;
  var what = row(t('bd.chip'), t('bd.chipV', {c: board().chip, n: is.rev})) + row(t('bd.flash'), t('u.mb', {n: is.flash}));
  if (S.undo) {
    return head(t('ub.title'), t('ub.lead')) + card(what) + (D.bad ? '<div class="alert" role="alert"><span class="tx">' + esc(t('x.' + D.bad.code, D.bad.data)) + '</span></div>' : '') +
      '<div class="ac">' + btn(t('ub.pick'), 'copyPick') + '</div><p class="note">' + T('ub.note') + '</p>';
  }
  return head(t('bd.title'), t(must ? 'bd.leadU' : 'bd.lead')) + card(what + row(t('bd.new'), 'NamiBridge32 ' + INSTALL.version)) +
    (D.copy ? '<div class="alert g"><span class="tx">' + T('bd.saved', {file: D.copy}) + '</span></div><div class="ac">' + btn(t('bd.go'), 'write', {cls: 'bred'}) + '</div><p class="note">' + T('bd.savedNote') + '</p>' +
      disc('byhand', t('bd.byHand'), function () { return code(esptool('write-flash 0x0 ' + D.copy), 'back'); }) :
      '<div class="ac">' + btn(t('bd.copy'), 'copyAll') + (must ? '' : btn(t('bd.go'), 'writeAsk', {cls: 'b3 bd'})) + '</div><p class="note ctr">' + (board().usb ? T('bd.copyNoteU') : T('bd.copyNote', {n: Math.ceil(is.flash * 1.65)})) + '</p>');
};
// The copy to write back: looked at before anything is erased.
A.copyPick = function () {
  var f = document.createElement('input');
  f.type = 'file';
  f.accept = '.bin,application/octet-stream';
  f.onchange = function () { if (f.files[0]) copyTake(f.files[0]); };
  f.click();
};
async function copyTake(f) {
  D.bad = null;
  try {
    // One of a wrong size isn't even read.
    var size = D.is.flash * (1 << 20);
    D.back = copyOf(f.size === size ? new Uint8Array(await f.arrayBuffer()) : {length: f.size}, board().chip, size);
    var of = /-([0-9A-F]{4})-\d{4}-\d\d-\d\d/.exec(f.name);
    ask(t('ub.q'), t('ub.qLead', {file: f.name}) + (of && D.is.id && of[1] !== D.is.id ? ' ' + t('ub.qOther') : ''), t('ub.go'), 'undo', true);
  } catch (e) { D.bad = e.known ? e : fault('bkOther'); }
  R();
}
A.undo = function () {
  busy('writing', true, async function (say) {
    await loader.write(D.back, say);
    var l = loader;
    loader = null;
    await l.close(true);
  }).then(function () { D.back = null; go('undone'); }, function () {});
};
V.undone = function () {
  return hero('okc', ic('check', 40)) + head(t('ue.title'), t('ue.lead')) + steps(tl('ue.steps' + u())) + '<p class="note">' + T('ue.note') + '</p>' + btn(t('another'), 'nav', {v: '#', cls: 'b2 mt'});
};
// Only the numbers change until it ends, so nothing else is drawn.
function busy(scr, half, work) {
  S.busy.line = true;
  D.part = 0;
  go(scr);
  return work(function (stage, part) {
    var was = D.stage + percent(D.part);
    D.stage = stage;
    D.part = part;
    if (was !== stage + percent(part)) R();
  }).then(function () { S.busy.line = false; }, async function (e) { await hangUp(); trouble(e, half); throw e; });
}
// As the calendar here has it.
function today() {
  var d = new Date();
  return [d.getFullYear(), d.getMonth() + 1, d.getDate()].map(function (n) { return ('0' + n).slice(-Math.max(2, String(n).length)); }).join('-');
}
A.copyAll = function () {
  busy('copying', false, async function (say) {
    var data = await loader.copy(function (part) { say('copy', part); });
    var a = document.createElement('a'), url = URL.createObjectURL(new Blob([data], {type: 'application/octet-stream'}));
    D.copy = a.download = S.board + (D.is.id ? '-' + D.is.id : '') + '-' + today() + '.bin';
    a.href = url;
    a.click();
    setTimeout(function () { URL.revokeObjectURL(url); }, 60000);
  }).then(function () { go('board'); }, function () {});
};
V.copying = function () {
  return head(t('cp.title'), t('cp.lead' + u())) + '<div class="card"><div class="r" role="status"><span class="tx">' + T('cp.run') + '</span><span class="v" aria-live="off">' + percent(D.part) + '</span></div></div>' + bar(D.part);
};
A.writeAsk = function () { ask(t('bd.q'), t('bd.qLead'), t('bd.go'), 'write', true); };
A.write = function () {
  busy('writing', true, async function (say) {
    await loader.write(await firmware(S.board), say);
    var l = loader;
    loader = null;
    count('done');
    await l.close(true);
  }).then(listen, function () {});
};
V.writing = function () {
  var all = ['erase', 'write', 'verify'], at = all.indexOf(D.stage);
  return head(S.undo ? t('ub.run') : t('wr.title', {v: INSTALL.version}), t(S.undo || board().usb ? 'cp.lead' + u() : 'wr.lead')) + '<div class="card" role="status">' + all.map(function (s, i) {
    return '<div class="r">' + mark(i < at ? 'done' : i === at ? 'active' : 'todo') + '<span class="tx' + (i > at ? ' sub' : '') + '">' + T(S.undo && s === 'write' ? 'ub.write' : 'wr.' + s) + '</span>' +
      (s === 'write' && at === 1 ? '<span class="v" aria-live="off">' + percent(D.part) + '</span>' : '') + '</div>';
  }).join('') + '</div>' + bar(at < 1 ? 0 : D.part);
};

// Written. Now the user starts it, and it says so itself.
function listen() {
  go('run');
  ear = new Ear(D.port, function (x) {
    if (x.version || x.gone) D.held = false;
    for (var k in x) D[k] = x[k];
    // With USB the port comes back after the first lines are gone.
    if ((x.version || board().usb && (x.hotspot || x.ip)) && S.scr === 'run') { D.version = D.version || INSTALL.version; go('done'); }
    R();
  });
  ear.open();
}
V.run = function () {
  if (board().usb) {
    return head(t('rn.titleU'), t('rn.leadU')) + '<div class="pc">' + cable(true) + '</div>' + (D.held ? warn(t('rn.heldU')) : '') + steps(tl('rn.stepsU')) +
      '<div class="live hark" role="status">' + spin(18) + '<span>' + T('rn.wait') + '</span></div>' + btn(t('rn.skip'), 'heard', {cls: 'b3 mt'});
  }
  return head(t('rn.title'), t('rn.lead')) + '<div class="pc">' + wires(true) + '</div>' + (D.gone ? warn(t('rn.gone')) : D.held ? warn(t('rn.held')) : '') + steps(tl('rn.steps')) +
    '<div class="live hark" role="status">' + (D.gone ? '' : spin(18)) + '<span>' + T(D.gone ? 'rn.deaf' : 'rn.wait') + '</span></div>' + btn(t('rn.skip'), 'heard', {cls: 'b3 mt'});
};
A.heard = function () { go('done'); };
V.done = function () {
  var spot = D.hotspot || 'NamiBridge32-…', name = D.hotspot && D.hotspot.toLowerCase() + '.local';
  return hero(D.version ? 'okc' : '', ic('check', 40)) + head(t(D.version ? 'dn.title' : 'dn.maybe', {v: D.version}), t('dn.lead')) + steps(tl('dn.steps' + u(), {name: spot})) +
    (S.board !== 'zbbpro' ? '<p class="note">' + (name ? T('dn.cable', {name: name}) : T('dn.cableNo')) + '</p>' : '') +
    (D.ip ? '<div class="ac">' + away(t('op.go', {h: D.ip}), 'http://' + D.ip + '/') + '</div>' : '') + btn(t('another'), 'nav', {v: '#', cls: 'b2 mt'}) + sisters();
};
// Where the wires can be the reason. The rest says itself what helps.
var LOOSE = ['noBoard', 'stopped', 'noFlash', 'portGone', 'copy', 'verify', 'write'];
V.failed = function () {
  var e = D.err, k = 'x.' + e.code, says = board().usb && k + 'U' in BASE ? k + 'U' : k;
  return hero('badc', ic('bang', 36)) + head(t(!D.half ? 'fl.title' : S.undo ? 'fl.halfBack' : 'fl.half'), t(says, Object.assign({b: t('b.' + S.board)}, e.data))) + (D.half ? warn(t(S.undo ? 'fl.halfBackLead' : 'fl.halfLead')) : '') +
    (e.code === 'noBoard' ? '<div class="pc">' + (board().usb ? cable() : wires()) + '</div>' : '') + (LOOSE.indexOf(e.code) < 0 ? '' : steps(tl('fl.steps' + u()))) +
    '<div class="ac">' + btn(t('fl.again'), 'pick') + '</div>';
};

// ---- Where we are ------------------------------------------------------------------

function go2(scr) { A.nav('#' + S.board + (scr ? '/' + scr : '')); }
function route() {
  var p = location.hash.replace(/^#\/?/, '').split('/');
  // The browser's Back while the board is being written: stay.
  if (S.busy.line) return;
  if (ear || loader) hangUp();
  if (!INSTALL.boards[p[0]]) return go('start');
  if (S.board !== p[0]) S.saved = false;
  S.board = p[0];
  S.undo = p[1] === 'rewire';
  var has = board().usb ? ['wire'] : WAYS.net.concat('wire', 'undo', 'restore');
  go(S.undo ? 'wire' : has.indexOf(p[1]) < 0 ? 'way' : p[1]);
}
A.nav = function (h) {
  if (location.hash === h || h === '#' && !location.hash) route(); else location.hash = h;
};
A.back = function () {
  var b = UP[S.scr];
  if (S.undo) b = b === 'wire' ? 'rewire' : board().usb ? 'way' : 'undo';
  if (b === '') A.nav('#'); else go2(b === 'way' ? '' : b);
};
A.disc = function (k) { S.open[k] = !S.open[k]; };
A.copy = function (k, el) {
  var text = el.parentNode.querySelector('code').textContent;
  navigator.clipboard.writeText(text).then(function () {
    S.copied = k;
    S.copiedUntil = Date.now() + 1800;
    R();
  }, function () { copyText(text, k); });
};
A.close = function () { S.sheet = null; };
A.menu = function () {
  S.menu = !S.menu;
  if (S.menu) S.focusId = 'lm-' + S.lang;
};
A.menuClose = function () { S.menu = false; };
var KEPT = 'namibridge32-installer-language';
A.lang = function (c) {
  S.menu = false;
  S.focusId = 'langbtn';
  pickLang(c);
  try { localStorage.setItem(KEPT, c); } catch (e) { /* not kept then */ }
};
function pickLang(c) {
  applyLang(c);
  document.title = t('st.title', {v: ''}).trim();
}
I.v = function (v, el) { S.v[el.id] = v; };

function start() {
  app = document.getElementById('app');
  S.v = {};
  S.show = {};
  S.open = {};
  var kept = '';
  try { kept = localStorage.getItem(KEPT); } catch (e) { /* the browser's language then */ }
  pickLang(kept || detectLang());
  document.addEventListener('click', function (e) {
    var el = e.target.closest('[data-a]');
    if (!el || el.disabled) return;
    var a = el.getAttribute('data-a');
    if (a === 'stay' || !A[a]) return;
    tapped(el);
    A[a](el.getAttribute('data-v'), el);
    R();
  });
  document.addEventListener('input', function (e) {
    var k = e.target.getAttribute('data-i');
    if (k && I[k]) { I[k](e.target.value, e.target); draw(); }
  });
  document.addEventListener('keydown', function (e) {
    if (e.key !== 'Escape') return;
    if (S.menu) { S.menu = false; S.focusId = 'langbtn'; R(); } else if (S.sheet) { S.sheet = null; R(); }
  });
  window.addEventListener('hashchange', route);
  window.addEventListener('beforeunload', function (e) { if (S.busy.line && S.scr !== 'checking') e.preventDefault(); });
  route();
  setInterval(tick, 1000);
}
start();
