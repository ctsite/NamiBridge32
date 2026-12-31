// SPDX-License-Identifier: GPL-3.0-or-later
//
// As a repeater the bridge's radio strengthens somebody else's network, and its
// own devices rest. What that takes is the first tab then: where it stands in
// that network, how well, and the one step when it is in none.

TAB_OF.repeater = TAB_OF.rpnear = TAB_OF.rpinfo = 'repeater';
TAB_OF.rprest = 'devices';
BACK.rpnear = BACK.rpinfo = '#repeater';
BACK.rprest = '#devices';

// ---- The way to the coordinator ----------------------------------------------------

// What is known of the link to the next device on that way: nothing isn't weak.
function rpLink(z) { return z.lqi ? lqiOf(z.lqi) : 'none'; }
function rpSignal(v) { return '<span class="sg ' + lqiCls(v) + '">' + lqiBars(v) + '<b>' + esc(lqiPct(v)) + '</b></span>'; }
// The coordinator at one end and this one at the other, with the line between
// them as the network map draws it. How well the first part goes when another
// device is in between isn't known here.
function rpWay(z) {
  var on = z.state === 'online', q = rpLink(z), hunt = z.state === 'searching', cut = z.state === 'no_network' && z.error === 'removed';
  var node = function (cls, inner) { return '<span class="wn ' + cls + '">' + inner + '</span>'; }, line = function (cls) { return '<span class="wl' + (cls || '') + '"></span>'; };
  var me = node('me' + (on || hunt ? ' on' : ''), hunt ? '<b>0:' + ('0' + (z.left || 0)).slice(-2) + '</b>' : z.state === 'joining' ? spin(34) : ic('d.relay', 34)), co = ic('bridge', 26);
  return '<div class="way ' + (on ? q : cut ? 'cut' : 'out') + '" aria-hidden="true">' + (on ? node('co', co) + (z.direct ? '' : line(' u') + node('mid', '')) + line(' q') :
    cut ? node('gone', co) + line() + '<span class="wx">' + ic('cross', 16) + '</span>' + line() : node('slot', '') + line()) + me + '</div>' +
    '<div class="wcap"><span>' + T(on || cut ? 'rp.co' : 'rp.noCo') + '</span><span>' + (!on ? '' : !z.lqi ? T('rp.noLqi') : '<span class="sg ' + lqiCls(z.lqi) + '">' + lqiBars(z.lqi) + '<b>' + esc(t('lq.' + q) + ' ' + lqiPct(z.lqi)) + '</b></span>') +
    '</span><span>' + T('rp.me') + '</span></div>';
}
// Once it has joined while somebody looks, the line grows from there to here.
AFTER.repeater = function () {
  var z = S.zb, was = S.rpWas, line = app.querySelector('.way .wl.q');
  if (!z) return;
  S.rpWas = z.state;
  if (z.state === 'online' && was && was !== 'online' && line && line.animate && !S.sheet && !still()) line.animate([{transform: 'scaleX(0)'}, {transform: 'none'}], {duration: 500, easing: 'ease-out'});
};
LEAVE.repeater = function () { S.rpWas = ''; };

// Which bridge the coordinator is, as far as the Wi-Fi path or the names
// of its devices tell: it is asked for its name once, and anything else than an
// answer changes nothing.
var RPC = {ip: '', name: '', product: ''};
function rnHas(z) { return !!z && !!z.names && z.names.count != null; }
function rpHost(z) {
  var ip = z.carrier && z.carrier.bridge || rnHas(z) && z.names.host || '';
  if (ip === RPC.ip) return;
  RPC = {ip: ip, name: '', product: ''};
  if (ip) reach('http://' + ip).then(function (d) {
    if (RPC.ip === ip && d && typeof d.name === 'string') { RPC.name = d.name.slice(0, 40); RPC.product = typeof d.product === 'string' ? d.product.slice(0, 40) : ''; R(); }
  });
}
// Who comes next on the way, for people: its name, or what it is.
function rpNext(z) { return z.direct ? RPC.name || t('rp.co') : z.via_name || (z.lqi ? t('rp.other') : '—'); }
function rpNextRow(z) {
  var v = rpNext(z), k = '<span class="k sh">' + T('rp.next') + '</span><span class="v hn"' + langAttr(v) + '>' + esc(v) + '</span>';
  return z.direct && RPC.name ? '<a class="r" href="http://' + esc(RPC.ip) + '/" target="_blank" rel="noopener noreferrer">' + k + CHEV + '</a>' : '<div class="r">' + k + '</div>';
}

// ---- The tab -------------------------------------------------------------------------

function rpLoad() {
  return loadZb().then(function () {
    var z = S.zb;
    if (!z) return;
    rpHost(z);
    // Names that are missing or old are read by themselves while somebody looks.
    if (z.names && z.names.due && !S.busy.rn && !document.hidden && Date.now() >= RN.next) rnRead({auto: true}).then(function (r) { if (!r.ok) RN.next = Date.now() + 60000; });
  });
}
ENTER.repeater = function () { rpLoad().then(R); };
// Every second only while something goes on: the radio looks every 15.
POLL.repeater = [function () { return S.zb && {online: 1, no_network: 1, disabled: 1}[S.zb.state] ? 5000 : 1000; }, rpLoad];
// For the first minutes the radio often goes by the first device it heard,
// however faint, until it knows a better way: nobody has to move anything yet.
function rpFresh(z) { return !z.direct && z.online_s < 180 && rpLink(z) === 'weak'; }
V.repeater = function () {
  var z = S.zb, h = '', q;
  if (!z) return '<h1 class="big">' + T('tab.repeater') + '</h1>' + card(skel(t('loading'), 3), 'm16');
  if (z.state === 'disabled') return rpWay(z) + head(t('rp.t.paused'), t('rp.l.paused')) + btn(t('rp.goOn') + '…', 'rpGoOn', {cls: 'mt'}) + rpExits(z);
  if (z.state === 'old_firmware') return '<h1 class="big">' + T('tab.repeater') + '</h1>' + radioFirst() + rpExits(z);
  if (z.state === 'online') {
    q = rpLink(z);
    h = rpWay(z) + (rpFresh(z) ? head(t('rp.t.on'), t('rp.s.fresh')) : head(t(q === 'weak' ? 'rp.t.weak' : 'rp.t.on'), te('rp.s.', q)));
    h += card(rpNextRow(z) + navRow(t('rp.near'), z.near, '#rpnear') + row(t('rp.kids'), z.children || t('rp.noKids')) + navRow(t('tab.map'), ' ', '#map'), 'm16') + '<p class="note">' + T('rp.onNote') + '</p>';
    if (can('relay')) h += rlCarry(z.carrier);
    return h + card(navRow(t('rp.info'), ' ', '#rpinfo'), 'm24') + rpExits(z);
  }
  var k = {searching: 'look', joining: 'join', choosing: 'pick', no_network: z.error || 'new'}[z.state];
  // The radio starts, is written anew, or says nothing.
  if (!k) return rpWay(z) + head(t('tab.repeater')) + radioAlert(z.state) + rpExits(z);
  h = rpWay(z) + (k === 'new' ? head(t('rp.t.new')) + steps(tl('rp.steps')) : head(te('rp.t.', k), te('rp.l.', k)) + (k === 'removed' ? steps(tl('rp.again')) : ''));
  if (z.networks) h += card(z.networks.map(function (n) {
    return '<button type="button" class="r" data-a="rpDo" data-v="' + esc(n.pan) + '"' + dis(S.busy.rp) + '><span class="tx"><span class="t1">' + T('zb.chan', {n: n.channel}) + '</span><span class="t2">PAN ID ' + esc(n.pan) + '</span></span>' + rpSignal(n.lqi) + CHEV + '</button>';
  }).join(''), 'm16');
  if (k === 'look' || k === 'join') return h + rpExits(z);
  h += btn(t(z.networks ? 'lm.again' : 'rp.find'), 'rpDo', {cls: z.networks ? 'b2 mt' : 'mt', off: S.busy.rp});
  // Whoever took it off may have wanted it to be a bridge again.
  return k === 'removed' ? h + btn(t('rp.back') + '…', 'rpBack', {cls: 'b2'}) + '<p class="note ctr">' + Tn('rp.rest', z.devices) + '</p>' : h + rpExits(z);
};
function rpExits(z) {
  return card((z.state === 'online' ? link(t('rp.leave'), 'rpLeave') : '') + link(t('rp.back'), 'rpBack'), 'm24') + '<p class="note">' + Tn('rp.rest', z.devices) + '</p>';
}

function rpSend(body) {
  var sh = S.sheet;
  S.busy.rp = true;
  return api('POST', '/api/zigbee/repeater', body).then(function (r) {
    if (!r.ok) fail(r);
    return new Promise(function (go) { setTimeout(go, 300); }); // the radio's turn
  }).then(loadZb).then(function () { S.busy.rp = false; if (S.sheet === sh) S.sheet = null; R(); }); // not one that was opened meanwhile
}
// Searches, or joins the one that was picked.
A.rpDo = function (pan) { rpSend(pan ? {'do': 'join', pan: pan} : {'do': 'search'}); };
A.rpLeave = function () { ask(t('rp.leaveQ'), t('rp.leaveLead'), t('rp.leave'), 'rpLeaveGo'); };
A.rpLeaveGo = function () { rpSend({'do': 'leave'}); };
// Each of these restarts the bridge, and the page goes on at the first tab it has then.
function rpTurn(title, lead, label, put) {
  ask(title, lead, label, 'zbSetGo');
  S.sheet.put = put;
  S.sheet.to = put.repeater === false ? '#devices' : '#repeater';
}
A.rpAsk = function () { rpTurn(t('rp.q'), tn('rp.qLead', S.zb.devices), t('rp.go'), {repeater: true}); };
// Its own network comes back with it, whether or not Zigbee was off meanwhile;
// but not one that was taken over while its old bridge may still run.
A.rpBack = function () { rpTurn(t('rp.backQ'), t('rp.backLead'), t('rp.back'), S.zb && S.zb.after ? {repeater: false} : {on: true, repeater: false}); };
A.rpGoOn = function () { rpTurn(t('rp.goOnQ'), t('zbo.onLead'), t('rp.goOn'), {on: true}); };

// ---- Whom it hears -------------------------------------------------------------------

function loadNear() { return api('GET', '/api/zigbee/near').then(function (r) { S.rpn = r.ok ? r.data : r.error === 'offline' ? {devices: []} : S.rpn; }); }
ENTER.rpnear = function () { S.rpn = null; Promise.all([rpLoad(), loadNear()]).then(R); };
POLL.rpnear = [5000, function () { return Promise.all([rpLoad(), loadNear()]); }];
V.rpnear = function () {
  var h = head(t('rp.nearT'), t('rp.nearL')), z = S.zb || {};
  if (!S.rpn) return h + card(skel(t('loading'), 4), 'm16');
  // One that sleeps behind this one has no signal of its own to tell: last.
  var l = S.rpn.devices.slice().sort(function (a, b) { return (a.lqi || 999) - (b.lqi || 999); });
  if (!l.length) return h + '<p class="wait">' + T('rp.nobody') + '</p>';
  return h + card(l.map(function (n) {
    var co = n.type === 'coordinator', nm = co ? RPC.name || t('rp.co') : n.name || n.node, is = t(co ? 'rp.co' : n.type === 'end' ? 'rp.end' : 'rp.router');
    return '<div class="r"><span class="tile dv">' + ic(co ? 'bridge' : n.type === 'end' ? 'd.other' : 'd.relay', 24) + '</span><span class="tx"><span class="t1 el2"' + langAttr(nm) + '>' + esc(nm) + '</span><span class="t2">' +
      esc(nm === is ? '' : n.name ? n.node + t('sep') + is.charAt(0).toLowerCase() + is.slice(1) : is) + (n.node === z.via ? ' <span class="bdg">' + T('rp.next') + '</span>' : '') + '</span></span>' + (n.lqi ? rpSignal(n.lqi) : '') + '</div>';
  }).join(''), 'm16') + rnCard(z);
};

// ---- On the network map -------------------------------------------------------------------

// Those in this network, as map.js wants devices. Their short address is what
// they go by: the bridge's own devices rest, and theirs are of another network.
function rmDevs(m) {
  return (m.nodes || []).filter(function (n) { return n[0]; }).map(function (n) {
    var end = n[1] !== 'router';
    return {node: n[0], ieee: '0x' + hex4(n[0]), name: n[2], type: end ? 'end' : 'router', sleepy: end, kind: end ? 'other' : 'relay', eps: [], far: 1, me: n[0] === m.self};
  });
}
function rmName(o) {
  if (o.n) return o.d.me ? t('rp.me') : o.d.name || o.d.ieee;
  return RPC.name || ((M.data.nodes || []).filter(function (n) { return !n[0]; })[0] || [])[2] || t('rp.co');
}
// What it is, below its name: this one under its own, others with their address.
function rmSub(o) {
  if (!o.n) return '<p class="t2">' + T('rp.co') + (RPC.product ? T('sep') + esc(RPC.product) : '') + '</p>';
  var is = t(o.d.sleepy ? 'rp.batt' : 'rp.router');
  return '<p class="t2">' + esc(o.d.me ? bridgeName() : o.d.name ? o.d.ieee + t('sep') + is.charAt(0).toLowerCase() + is.slice(1) : is) + '</p>' + (o.silent ? '<p>' + T('rp.mute') + '</p>' : '');
}
// Which way this one sends, and how well, is what its tab says now, not what it
// was when the map was drawn: the radio finds a better way in its first minutes.
// Not when that one goes by this one on the map, or they would lead to each other.
function rmOwn(m, up, q) {
  var z = S.zb, v = z && z.state === 'online' && z.via ? parseInt(z.via, 16) : -1, at = v, n = 0;
  if (!(m.nodes || []).some(function (x) { return x[0] === v; })) return;
  while (at && at !== m.self && up[at] != null && n++ < 40) at = up[at];
  if (at === m.self) return;
  up[m.self] = v;
  if (z.lqi) q[pair(m.self, v)] = z.lqi;
}
// Whose way to the coordinator goes by this one, as far as they said so.
function rmKids() {
  return M.list.filter(function (o) {
    var c = chain(o), i;
    for (i = 0; i < c.length - 1 && !c[i].guess; i++) if (c[i + 1].n === M.data.self) return true;
    return false;
  });
}
function rmThru() {
  var k = rmKids().map(mapName), more = k.length > 3 ? k.length - 2 : 0;
  if (more) k.length = 2;
  return '<p>' + (k.length ? T('rp.thruL', {names: more ? t('rp.others', {a: k.join(t('sep')), n: more}) : k.join(t('sep'))}) : Tn('rp.thru', 0)) + '</p>';
}
// The coordinator's radio may count signals on another scale: a CC2652's numbers
// are far below the others'. What both ends say of the same links tells.
function rmScale(m) {
  var said = {}, r = [];
  (m ? m.links : []).forEach(function (l) { said[l[0] + '/' + l[1]] = l[2]; });
  (m ? m.links : []).forEach(function (l) { var o = said[l[1] + '/0']; if (!l[0] && l[2] && o) r.push(o / l[2]); });
  r.sort(function (a, b) { return a - b; });
  return r.length < 3 ? 1 : Math.max(1, Math.min(3, r[r.length >> 1]));
}

// ---- What they are called ----------------------------------------------------------------

// The names are at the coordinator. The bridge finds it by itself when it is a
// NamiBridge32, and is told where it is otherwise. A password is used once.
var RN = {next: 0};
function rnCard(z) {
  var n = z.names, has = rnHas(z), h = '', note, co = has && (RPC.ip === n.host && RPC.name || n.host);
  if (!n) return '<p class="note">' + T('rp.nearNote') + '</p>';
  if (has) h = '<a class="r" href="http://' + esc(n.host) + '/" target="_blank" rel="noopener noreferrer"><span class="tile dv">' + ic('bridge', 24) + '</span><span class="tx"><span class="t1 el2"' + langAttr(co) + '>' + esc(co) +
    '</span><span class="t2">' + esc(tn('rp.n.got', n.named) + (n.age == null ? '' : n.age < 90 ? t('rp.n.now') : t('rp.n.when', {t: agoOf(n.age)}))) + '</span></span>' + CHEV + '</a>';
  if (n.running || S.busy.rn) h += '<div class="r" role="status">' + spin(20) + '<span class="tx">' + T('rp.n.run') + '</span></div>';
  else {
    if (n.locked) h += link(t('rp.n.pw'), 'rnAsk');
    else h += link(t(has ? 'rp.n.again' : 'rp.n.find'), 'rnGo') + (n.error ? link(t('rp.n.at'), 'rnAsk') : '');
    note = n.error ? te('rp.n.e.', n.error) + (has ? ' ' + t('rp.n.kept') : '') : t(has ? 'rp.n.note' : 'rp.nearNote');
  }
  return hd(t('rp.n.hd')) + card(h, 't0') + (note ? '<p class="note">' + esc(note) + '</p>' : '');
}
// Asks, and waits until that is through. What came of it is in S.zb then.
function rnRead(body) {
  var left = 120;
  function more() {
    return new Promise(function (go) { setTimeout(go, 700); }).then(loadZb).then(function () { return S.zb && S.zb.names && S.zb.names.running && --left ? more() : null; });
  }
  S.busy.rn = true;
  return api('POST', '/api/zigbee/near/names', body).then(function (r) {
    if (r.ok) return more().then(function () { if (S.zb) rpHost(S.zb); return S.scr === 'rpnear' ? loadNear() : S.scr === 'map' ? loadMap() : null; }).then(function () { return r; });
    return r;
  }).then(function (r) { S.busy.rn = false; R(); return r; });
}
A.rnGo = function () { rnRead({}).then(function (r) { if (!r.ok) fail(r); }); };
A.rnAsk = function () {
  var n = S.zb.names, at = S.zb.carrier && S.zb.carrier.bridge || n.host;
  if (at) S.v['rn-host'] = at;
  S.v['rn-pw'] = '';
  S.sheet = {k: 'rpNames', lead: n.locked ? 'rp.n.pwLead' : 'rp.n.lead'};
  S.focusId = n.locked ? 'rn-pw' : 'rn-host';
};
SHEETS.rpNames = function (sh) {
  var run = S.busy.rn;
  return sheetHead(t('rp.n.title'), t(sh.lead)) + '<form data-f="rnSend" class="col"><label class="lbl" for="rn-host">' + T('rp.n.host') + '</label>' + inp('rn-host', {cls: 'in', max: 71, bad: sh.err && sh.err !== 'password'}) +
    '<label class="lbl" for="rn-pw">' + T('nt.pw') + '</label>' + inp('rn-pw', {cls: 'in', max: 64, pw: 1, bad: sh.err === 'password'}) + errLine(sh.err && !run ? sh.err === 'password' ? t('nt.e.password') : te(('rp.n.e.' + sh.err) in BASE ? 'rp.n.e.' : 'e.', sh.err) : '') +
    sheetBtns(t(run ? 'rp.n.run' : 'nt.go'), null, {type: 'submit', off: run}) + '</form>';
};
A.rnSend = function () {
  var sh = S.sheet;
  rnRead({host: hostOf('rn-host'), password: S.v['rn-pw'] || ''}).then(function (r) {
    sh.err = r.ok ? S.zb && S.zb.names && S.zb.names.error : r.error || 'no_answer';
    if (!sh.err) S.v['rn-pw'] = '';
    if (!sh.err && S.sheet === sh) S.sheet = null;
    R();
  });
};

// ---- The connection in detail -----------------------------------------------------------

ENTER.rpinfo = function () { rpLoad().then(R); };
POLL.rpinfo = [function () { return rpTests() ? 1000 : 5000; }, rpLoad];
function rpTests() { return !!(S.zb && S.zb.test && S.zb.test.running) || S.busy.rpt; }
V.rpinfo = function () {
  var z = S.zb, h = head(t('rp.info')), x = z && z.test, on = z && z.state === 'online';
  if (!z) return h + card(skel(t('loading'), 4), 'm16');
  if (!on) return h + '<p class="lead">' + T('rp.noCo') + '</p>';
  var sig = z.lqi ? 'LQI ' + z.lqi + (z.rssi ? t('sep') + z.rssi + ' dBm' : '') : t('rp.noLqi');
  h += hd(t('rp.net')) + card(row(t('bi.chan'), z.channel) + row('PAN ID', z.pan) + row(t('rp.node'), z.node) + macRow(t('rp.ieee'), z.ieee), 't0');
  h += hd(t('rp.toNext')) + card(row(t('rp.next'), [rpNext(z), z.via].filter(function (s) { return s && s !== '—'; }).join(t('sep'))) + row(t('rp.sig'), sig, lqiCls(z.lqi || null)) +
    row(t('rp.said'), z.silent_s == null ? t('rp.never') : agoOf(z.silent_s)) + '<button type="button" class="r lnk" data-a="rpTest"' + dis(rpTests() || !z.via) + '><span class="tx">' + T(rpTests() ? 'rp.testing' : 'rp.test') + '</span></button>', 't0');
  h += '<p class="note" role="status">' + (!x || rpTests() ? T('rp.testNote') : !x.answered ? T('rp.t0') : esc(t(x.answered < x.sent ? 'rp.tSome' : 'rp.tAll', {n: x.answered, of: x.sent, avg: x.avg, min: x.min, max: x.max}))) + '</p>';
  return h + hd(t('zb.radio')) + card(row(t('tab.fw'), z.firmware) + row(t('rp.power'), z.power == null ? '' : z.power + ' dBm'), 't0') + btn(copyLabel('rpinfo', T('copyInfo')), 'rpCopy', {cls: 'b2 mt', html: 1});
};
// Four questions to the next device on the way. Nothing is switched by them.
A.rpTest = function () {
  S.busy.rpt = true;
  api('POST', '/api/zigbee/repeater', {'do': 'test'}).then(function (r) {
    if (!r.ok) fail(r);
    return new Promise(function (go) { setTimeout(go, 300); });
  }).then(loadZb).then(function () { S.busy.rpt = false; R(); });
};
// For a report of a fault: without what says whose network it is.
function rpFacts() { return JSON.parse(JSON.stringify(S.zb || {}, function (k, v) { return /^(pan|ieee|networks|bridge|after|names|via_name)$/.test(k) ? undefined : v; })); }
A.rpCopy = function () { copyText(JSON.stringify(rpFacts(), null, 2), 'rpinfo'); };

// ---- On the other tabs -----------------------------------------------------------------

// The bridge's own Zigbee devices, in one row: none of them can be used now.
function rpRestRow(n) {
  return n ? card('<button type="button" class="r" data-a="nav" data-v="#rprest"><span class="tile dv">' + ic('d.relay', 24) + '</span><span class="tx"><span class="t1">' + Tn('rp.sleep', n) + '</span><span class="t2">' + T('rp.sleepBack') + '</span></span>' + CHEV + '</button>', 'm16') : '';
}
ENTER.rprest = function () { loadDevices().then(R); };
POLL.rprest = [10000, loadDevices];
V.rprest = function () {
  var l = D.list.filter(dvOff);
  if (!D.ok) return head(t('rp.restT')) + card(skel(t('loading'), 4), 'm16');
  return head(t('rp.restT'), tn('rp.rest', l.length)) + (l.length ? '<div class="card rest m16">' + l.map(restRow).join('') + '</div>' : '') + card(link(t('rp.back'), 'rpBack'), 'm24');
};
// Whether a trigger or a link needs one of them.
function rpRests(x) {
  return (x.members || []).concat(x.when || [], x['if'] || [], x['do'] || []).some(function (i) { return i.group != null || D.by[i.dev] && dvOff(D.by[i.dev]); });
}
