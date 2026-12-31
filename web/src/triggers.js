// SPDX-License-Identifier: GPL-3.0-or-later
//
// Triggers: switches that work together, and "when … only if … then …".
// The document is docs/triggers.md; every item of it reads as a phrase
// here, and is chosen in a sheet that listens for the device being used.

var TR = {doc: null, st: {}, want: {}};
function loadRules() {
  return api('GET', '/api/rules').then(function (r) { TR.ok = r.ok; TR.at = Date.now(); if (r.ok && !TR.put) TR.doc = r.data; return loadRuns(); });
}
function loadRuns() { return api('GET', '/api/rules/status').then(function (r) { if (r.ok) TR.st = r.data || {}; }); }
function rulesOf() { return TR.doc && TR.doc.rules || []; }
function linksOf() { return TR.doc && TR.doc.links || []; }
function byId(list, id) { return list.filter(function (x) { return x.id === id; })[0]; }
function freeId(list, p) { for (var i = 1; byId(list, p + i);) i++; return p + i; }
function copy(o) { return JSON.parse(JSON.stringify(o)); }

// ---- In words ------------------------------------------------------------------

// The first letter as a capital, for languages that have them.
function cap(s) { return s.charAt(0).toUpperCase() + s.slice(1); }
var DAYS = [1, 2, 3, 4, 5, 6, 7];
function daysText(l) {
  if (!l || !l.length || l.length === 7) return '';
  var s = l.join('');
  return ' ' + (s === '12345' ? t('dy.work') : s === '67' ? t('dy.end') : l.map(function (d) { return t('dy.' + d); }).join(t('sep')));
}
function span(s) { return s >= 3600 && !(s % 3600) ? tn('hr', s / 3600) : s >= 60 && !(s % 60) ? tn('mi', s / 60) : tn('se', s); }
// A value to wait for (p 'bt.': "opens") or to find (p 'bc.': "is open").
function valueText(p, w) {
  var key = fullName(w.dev, w.ep), id = w.attr + w.v, v = {key: key, what: attrName(w.attr), v: said(w.attr, w.v)};
  var k = p === 'bt.' ? 'bt.' + id : 'bc.' + id;
  if (w.op !== '=' || !(k in BASE)) k = p === 'bt.' ? 'w.' + OPS[w.op] : 'c.' + OPS[w.op];
  k = t(k, v);
  // Copied with every report, and not only when it is another one.
  return w.each ? t('w.each', {w: w.op === 'changes' ? t('w.says', v) : k}) : k;
}
// Whether what sets it off can be one message: all of one device.
// All of a message is wanted with every message anyway.
function once(w) { w = copy(w); delete w.each; return w; }
function oneMsg(r) {
  var l = r.when || [];
  return l.length > 1 && l.every(function (w) { return (w.t === 'press' || w.t === 'value') && w.dev === l[0].dev; });
}
var OPS = {'=': 'eq', '!=': 'ne', '<': 'lt', '>': 'gt', changes: 'chg'};
function sunText(w) {
  var n = w.offset || 0, k = (w.at === 'sunset' ? 'w.set' : 'w.rise') + (n < 0 ? 'Before' : n > 0 ? 'After' : '');
  return t(k, {t: span(Math.abs(n) * 60)});
}
function whenText(w) {
  if (w.t === 'press') return t('w.press', {key: fullName(w.dev, w.ep), press: te('pr.', w.press)});
  if (w.t === 'value') return valueText('bt.', w);
  if (w.t === 'time') return t('w.time', {at: w.at}) + daysText(w.days);
  if (w.t === 'sun') return sunText(w) + daysText(w.days);
  if (w.t === 'event') return t('w.event', {name: w.name});
  return w.t === 'start' ? t('w.start') : String(w.t);
}
function ifText(c) {
  if (c.c === 'value') return valueText('bc.', c);
  if (c.c === 'time') return t('c.time', {from: c.from, to: c.to}) + daysText(c.days);
  return c.c === 'night' ? t('c.night') : c.c === 'day' ? t('c.day') : String(c.c);
}
function doText(a) {
  var v = a.v || [], key = a.a === 'group' ? groupName(a.group) : a.dev ? fullName(a.dev, a.ep) : '';
  if (a.a === 'set' || a.a === 'group') {
    if (v[0] === '$') return t(a.cmd === 'Power' ? 'a.same' : a.cmd === 'DimmerStepUp' ? 'a.kUp' : a.cmd === 'DimmerStepDown' ? 'a.kDown' : 'a.sameV', {key: key, cmd: a.cmd});
    if (a.cmd === 'Power') return t(v[0] === 'alt' || v[0] === 2 ? 'a.flip' : v[0] ? 'a.on' : 'a.off', {key: key});
    if (a.cmd === 'PowerOnTimer') return t('a.timer', {key: key, t: span(Math.round((v[1] || 0) / 10))});
    if (a.cmd === 'Dimmer') return t('a.dim', {key: key, n: pct(v[0] || 0)});
    if (a.cmd === 'CT') return t('a.ct', {key: key, n: Math.round(1e4 / (v[0] || 300)) * 100});
    if (a.cmd === 'ShutterOpen' || a.cmd === 'ShutterClose' || a.cmd === 'ShutterStop') return t('a.' + a.cmd, {key: key});
    if (a.cmd === 'ShutterLift') return t('a.lift', {key: key, n: 100 - (v[0] || 0)});
    return t('a.cmd', {key: key, cmd: a.cmd + (v.length ? ' ' + v.join(',') : '')});
  }
  if (a.a === 'web') return t('a.web', {host: (a.url || '').replace(/^https?:\/\//, '').split(/[/?]/)[0]});
  if (a.a === 'mqtt') return t('a.mqtt', {topic: a.topic});
  if (a.a === 'yeelight') return t(a.v === 'on' ? 'a.on' : a.v === 'off' ? 'a.off' : a.v === '$' ? 'a.same' : 'a.flip', {key: 'Yeelight ' + a.host});
  if (a.a === 'event') return t('a.event', {name: a.name});
  return a.a === 'wait' ? t('a.wait', {t: span(a.s)}) : String(a.a);
}
function sentence(r) {
  var i = (r['if'] || []).map(ifText);
  return t('rl.s', {w: r.all ? t('rl.all', {w: r.when.map(once).map(whenText).join(t('rl.and'))}) : (r.when || []).map(whenText).join(t('rl.or')), i: i.length ? t('rl.i', {i: i.join(t('rl.and'))}) : '', d: (r['do'] || []).map(doText).join(t('rl.then'))});
}
function linkText(l) { return l.members.map(function (m) { return fullName(m.dev, m.ep); }).join(t('sep')); }
// Where a device is used: triggers and links.
function usesOf(ieee) {
  var mine = function (x) { return x.dev === ieee; }, out = [];
  linksOf().forEach(function (l) { if (l.members.some(mine)) out.push({to: '#link/' + l.id, name: l.name || t('lkOne'), text: linkText(l)}); });
  rulesOf().forEach(function (r) {
    if ((r.when || []).concat(r['if'] || [], r['do'] || []).some(mine)) out.push({to: '#trigger/' + r.id, name: r.name || t('trOne'), text: sentence(r)});
  });
  return out;
}

// ---- The list ------------------------------------------------------------------

// What to add: a tile, a name and a line for each.
function kinds(list) {
  return '<div class="radio">' + list.map(function (k) {
    return '<button type="button" class="opt" data-a="nav" data-v="' + k[0] + '"><span class="plt">' + k[1] + '</span><span class="tx"><span class="t1">' + T('nw.' + k[2]) + '</span><span class="t2">' + T('nw.' + k[2] + 'Sub') + '</span></span>' + CHEV + '</button>';
  }).join('') + '</div>';
}
function loadAll() { return Promise.all([loadDevices(), loadRules(), loadGroups(), loadTz()]); }
ENTER.triggers = function () { loadAll().then(R); };
// Somebody else may change them, too: the list is read again now and then.
POLL.triggers = [5000, function () { return Promise.all([Date.now() - TR.at > 30000 ? loadRules() : loadRuns(), loadDevices()]); }];
function trRow(x, to, name, text, extra, rests) {
  return '<div class="r lr' + (rests ? ' idle' : '') + '"><button type="button" class="lrb" data-a="nav" data-v="#' + to + '/' + esc(x.id) + '"><span class="tx"><span class="t1"' + langAttr(name) + '>' + esc(name) + '</span><span class="t2">' + esc(text) + '</span>' +
    (extra || '') + '</span>' + CHEV + '</button>' + sw(x.on !== false, 'trOn', to + '/' + x.id, name) + '</div>';
}
function ranText(id) {
  var s = TR.st[id];
  if (!s) return '';
  if (s.loop) return '<span class="t3 bad">' + T('trLoop') + '</span>';
  return s.last ? '<span class="t3">' + T('trRan', {t: dur(Math.max(0, S.now / 1000 - s.last))}) + '</span>' : '';
}
V.triggers = function () {
  var h = titled(t('tab.triggers'), t('add'), 'trNew'), rs = rulesOf(), ls = linksOf();
  if (!TR.doc || !D.ok) return h + card(skel(t('loading'), 3), 'm16');
  if (!rs.length && !ls.length) {
    return h + '<p class="lead">' + T('trNoneLead') + '</p>' + trKinds();
  }
  var some = D.list.some(function (d) { return dvOff(d) && usesOf(d.ieee).length; }), idle = function (x) { return rpMode() && rpRests(x) ? '<span class="t3">' + T('rp.rests') + '</span>' : ''; };
  if (some && !rpMode()) h += alertW(t('zbo.trig'));
  if (ls.length) h += hd(t('lkHd')) + card(ls.map(function (l) { return trRow(l, 'link', l.name || t('lkOne'), linkText(l), idle(l) || ranText('link/' + l.id), idle(l)); }).join(''), 't0');
  if (rs.length) h += hd(t('trHd')) + card(rs.map(function (r) { return trRow(r, 'trigger', r.name || t('trOne'), sentence(r), idle(r) || ranText(r.id), idle(r)); }).join(''), 't0');
  return h + (some && rpMode() ? '<p class="note">' + T('rp.trig') + '</p>' : '');
};
function trKinds() {
  return kinds([['#link/new', plate([1, 0], 42), 'link'], ['#trigger/new', '<span class="tile dv">' + ic('triggers', 24) + '</span>', 'trigger']]);
}
A.trNew = function () { S.sheet = {k: 'trNew'}; };
SHEETS.trNew = function () { return sheetHead(t('nwTitle')) + trKinds() + '<div class="row2">' + btn(t('cancel'), 'close', {cls: 'b2'}) + '</div>'; };

// The document goes whole, so each change is made to what the bridge has at
// that moment: another phone may have added a trigger since this page asked.
// One at a time, or one answer would undo what was switched after it. Should
// another phone store in between, the bridge says so, and it is made again.
function putRules(change, done, scr, id) {
  var dr = change && S.dr, want = TR.want;
  scr = scr || S.scr;
  id = id || S.arg;
  TR.want = {};
  S.busy.dr = TR.put = true;
  var go = function (tries) {
    return api('GET', '/api/rules').then(function (g) {
      if (!g.ok) return g;
      if (change) change(g.data);
      switched(g.data, want);
      return api('PUT', '/api/rules', g.data).then(function (r) {
        if (r.ok) TR.doc = switched(g.data, TR.want);
        return !r.ok && r.error === 'changed' && tries ? go(tries - 1) : r;
      });
    });
  };
  return TR.p = go(3).then(function (r) {
    S.busy.dr = TR.put = false;
    // Who has gone on to another page meanwhile stays there, with what is written there.
    if (r.ok) { if (done) toast(t(done)); if (done && !left(scr, id)) { S.dr = null; up(backOf(scr)); } }
    else if (dr && S.dr === dr) dr.err = errText(r); else { TR.want = {}; fail(r); return loadRules().then(R); }
    R();
    return Object.keys(TR.want).length && putRules();
  });
}
function ruleOf(doc, v) { var p = v.split('/'); return byId((p[0] === 'link' ? doc.links : doc.rules) || [], p[1]); }
function switched(doc, want) {
  for (var v in want) { var x = ruleOf(doc, v); if (x) x.on = want[v]; }
  return doc;
}
// Shown at once; what is switched while the bridge stores waits in TR.want.
A.trOn = function (v) {
  var x = ruleOf(TR.doc, v);
  if (!x) return;
  TR.want[v] = x.on = x.on === false;
  if (!TR.put) putRules();
};

// ---- Switches that work together ------------------------------------------------

ENTER.link = function (id) {
  S.dr = null;
  S.miss = false;
  var pre = S.preset;
  S.preset = null;
  loadAll().then(function () {
    if (left('link', id) || S.dr) return;
    if (!TR.ok) { S.preset = pre; return; } // asked again, see AGAIN
    var l = byId(linksOf(), id);
    if (id === 'new' || l) draft('link', id, l || {name: '', on: true, members: []});
    else S.miss = true;
    if (id === 'new' && S.dr) {
      var ks = pre && D.by[pre] ? keysOf(D.by[pre]) : [];
      if (ks.length === 1) { S.dr.o.members.push({dev: pre, ep: ks[0].id}); S.dr.was = drText(S.dr.o); } // nobody wrote anything yet
      else { A.mbAdd(); if (ks.length) S.v['pk-q'] = devName(D.by[pre]); }
    }
    R();
  });
};
POLL.link = [whileListening, function () { return S.sheet && S.sheet.listen ? loadDevices() : Promise.all([loadDevices(), loadRuns()]); }];
V.link = function () {
  var dr = S.dr, h = head(t(S.arg === 'new' ? 'nw.link' : 'lkOne'), t('lkLead'));
  if (S.miss) return goneV('triggers');
  if (!dr) return h + card(skel(t('loading'), 2), 'm16');
  var n = dr.o.members.length;
  if ((TR.st['link/' + S.arg] || {}).loop) h += alertW(t('lkLoop'));
  h += hd(t('lkMem')) + card(memberRows(dr.o.members) + link(t(n ? 'mbAddMore' : 'mbAdd'), 'mbAdd', null, '', ic('plus', 20)), 't0') + nameField(t('nameLabel'), t('lkPh')) + errLine(dr.err);
  h += n < 2 ? btn(t(n ? 'mbAddMore' : 'mbAdd'), 'mbAdd', {cls: 'mt'}) : btn(t(S.busy.dr ? 'saving' : 'save'), 'lkSave', {cls: 'mt', off: S.busy.dr || !drDirty()});
  return h + (n > 1 ? '<p class="note">' + T('lkNote') + '</p>' : '') + (S.arg === 'new' ? '' : card(link(t('lkRm'), 'trRm', null, 'bd'), 'm24'));
};
function saveDraft(list) {
  drDirty();
  var dr = S.dr, o = dr.o, isNew = S.arg === 'new';
  putRules(function (doc) {
    var l = doc[list] = doc[list] || [], was = !isNew && byId(l, o.id);
    if (dr.place) doc.place = dr.place;
    if (isNew) o.id = freeId(l, list.charAt(0));
    // Whether it is on is set in the list, maybe by somebody else since.
    if (was) { if ('on' in was) o.on = was.on; else delete o.on; }
    if (was) l[l.indexOf(was)] = o; else l.push(o);
  }, 'saved');
}
A.lkSave = function () { saveDraft('links'); };
A.linkWith = function (v) { S.preset = v; nav('#link/new'); };
A.trigWith = function (v) { S.preset = v; nav('#trigger/new'); };
A.trRm = function () { ask(t(S.scr === 'link' ? 'lkRmTitle' : 'trRmTitle'), t('trRmLead'), t('remove'), 'trRmGo', true); };
A.trRmGo = function () {
  var scr = S.scr, id = S.arg, k = scr === 'link' ? 'links' : 'rules';
  S.sheet = null;
  // After what is still being stored.
  Promise.resolve(TR.p).then(function () {
    putRules(function (doc) { doc[k] = (doc[k] || []).filter(function (x) { return x.id !== id; }); }, 'removed', scr, id);
  });
};

// ---- When … only if … then … -----------------------------------------------------

ENTER.trigger = function (id) {
  S.dr = null;
  S.miss = false;
  var pre = S.preset;
  S.preset = null;
  loadAll().then(function () {
    if (left('trigger', id) || S.dr) return;
    if (!TR.ok) { S.preset = pre; return; } // asked again, see AGAIN
    var r = byId(rulesOf(), id);
    if (id === 'new' || r) draft('trigger', id, r || {name: '', on: true, when: [], 'if': [], 'do': []});
    else S.miss = true;
    if (id === 'new' && S.dr) {
      A.trAdd('when');
      if (D.by[pre]) {
        var d = D.by[pre], ks = keysOf(d);
        if (ks.length > 1) S.v['pk-q'] = devName(d); else A.pkDev(pre + '/' + (ks[0] ? ks[0].id : (d.eps[0] || {}).id));
      }
    }
    R();
  });
};
POLL.trigger = [whileListening, function () { return S.sheet && S.sheet.listen ? loadDevices() : Promise.all([loadDevices(), loadRuns()]); }];
var PARTS = {when: whenText, 'if': ifText, 'do': doText};
function markOf(x) {
  var d = x.dev && D.by[x.dev];
  if (d) return devMark(d);
  return '<span class="tile dv">' + ic({time: 'clock', sun: 'sun', night: 'moon', day: 'sun', wait: 'clock', web: 'globe2', mqtt: 'mqtt', event: 'mqtt', group: 'd.lamp', yeelight: 'd.lamp', start: 'triggers'}[x.t || x.c || x.a] || 'd.other', 24) + '</span>';
}
function part(p, items) {
  var all = p === 'when' && S.dr.o.all && oneMsg(S.dr.o);
  var h = hd(t('tr.' + p) + (p !== 'if' && items.length > 1 ? t(all ? 'tr.whenAll' : 'tr.' + p + 'Many') : '')) + '<div class="card t0">';
  items.forEach(function (x, i) {
    h += '<div class="r lr"><button type="button" class="lrb" data-a="trEdit" data-v="' + p + '/' + i + '">' + markOf(x) + '<span class="tx"><span class="t1">' + esc(cap(PARTS[p](all ? once(x) : x))) + '</span></span></button><button type="button" class="ib" data-a="trDel" data-v="' + p + '/' + i + '" aria-label="' +
      T('mbRm', {name: PARTS[p](x)}) + '">' + ic('cross', 18) + '</button></div>';
  });
  // One message may have to say it all: "somebody is there" and "it is dark".
  if (p === 'when' && can('messages') && oneMsg(S.dr.o)) {
    S.v['tr-all'] = all ? 'all' : 'any';
    h += segField('tr-all', t('tr.need'), [['any', t('tr.any')], ['all', t('tr.all')]]);
  }
  return h + link(t(all ? 'tr.whenAnd' : 'tr.' + p + (items.length ? 'More' : 'Add')), 'trAdd', p, '', ic('plus', 20)) + '</div>' + (all ? '<p class="note">' + T('tr.allNote') + '</p>' : '');
}
V.trigger = function () {
  var dr = S.dr, isNew = S.arg === 'new', h = head(isNew ? t('nw.trigger') : S.v['dr-name'] || t('trOne'));
  if (S.miss) return goneV('triggers');
  if (!dr) return h + card(skel(t('loading'), 3), 'm16');
  var o = dr.o, st = TR.st[S.arg] || {}, ready = o.when.length && o['do'].length;
  if (st.loop) h += '<div class="alert w" role="status"><span class="warn">' + ic('bang', 22) + '</span><span class="tx">' + T('trLoopLead') + '</span></div>';
  h += part('when', o.when) + part('if', o['if'] || []) + part('do', o['do']) + nameField(t('nameLabel'), t('trPh')) + errLine(dr.err);
  // The one next step: what is still missing, then saving.
  h += !o.when.length ? btn(t('tr.whenAdd'), 'trAdd', {v: 'when', cls: 'mt'}) : !o['do'].length ? btn(t('tr.doAdd'), 'trAdd', {v: 'do', cls: 'mt'}) :
    btn(t(S.busy.dr ? 'saving' : 'save'), 'trSave', {cls: 'mt', off: S.busy.dr || !drDirty()});
  if (!isNew) {
    h += btn(t('trRun'), 'trRun', {cls: 'b3', off: drDirty()}) + '<p class="note ctr">' + (st.count ? Tn('trCount', st.count) + t('gap') + T('trRan', {t: dur(Math.max(0, S.now / 1000 - st.last))}) : T('trNever')) + '</p>' + card(link(t('trRm'), 'trRm', null, 'bd'), 'm24');
  } else if (ready) h += '<p class="note">' + esc(sentence(o)) + '</p>';
  return h;
};
A.trSave = function () {
  var o = S.dr.o;
  if (!oneMsg(o)) delete o.all;
  if (o.all) o.when = o.when.map(once);
  saveDraft('rules');
};
A.trDel = function (v) { var p = v.split('/'); S.dr.o[p[0]].splice(+p[1], 1); };
A.trRun = function () { api('POST', '/api/rules/run', {id: S.arg}).then(function (r) { if (r.ok) toast(t('trRunOk')); else fail(r); }); };
A.trAdd = function (p) { S.dr.o[p] = S.dr.o[p] || []; pick(p, t('pk.' + p), t('pk.' + p + 'Lead')); };
A.trEdit = function (v) {
  var p = v.split('/'), x = S.dr.o[p[0]][+p[1]];
  pick(p[0], t('pk.' + p[0]), t('pk.' + p[0] + 'Lead'));
  S.sheet.at = +p[1];
  if (x.dev && D.by[x.dev] || x.a === 'group') toChoices(x.a === 'group' ? null : x.dev, x.a === 'group' ? x.group : x.ep, x);
  else { var f = x.t || x.c || x.a; if (!FORMS[f]) return; S.sheet.form = f; FORMS[f].set(x); }
};

// ---- The picker ------------------------------------------------------------------

// Asks for a device by letting someone use it: whatever is pressed,
// opened or switched while the sheet is open comes first, filled in.
// what: when, if, do, or member (a key of a link or group).
function pick(what, title, lead) {
  S.v['pk-q'] = '';
  S.sheet = {k: 'pick', what: what, title: title, lead: lead, listen: 1, from: Date.now(), at: -1, picks: []};
}
function pickable(d, e, what) {
  var k = kindOf(d);
  if (!d.known || k === 'relay' || rpMode() && dvOff(d)) return false; // one that rests stays where it already is
  if (what === 'member' && S.dr.kind === 'group' && own(d)) return false; // groups are Zigbee's
  if (what !== 'do' && what !== 'member') return (what === 'when' || k !== 'remote') && !!choices(what, d, e.id).length;
  return k !== 'remote' && (takes(e, 6) || what === 'do' && takes(e, 258));
}
function placesOf(what) {
  var out = [];
  D.list.forEach(function (d) {
    if (!d.known) return;
    var ks = keysOf(d);
    if (!ks.length) ks = d.eps.slice(0, 1);
    ks.forEach(function (e) { if (pickable(d, e, what)) out.push({d: d, e: e}); });
  });
  return out;
}
// Several are ticked and then used together: 'device/key', or 'g/number' for a
// group. As many as nb_rules.c takes.
var ROOM = {when: 8, 'if': 8, 'do': 12, member: 8};
function pkLeft(w) { return w === 'member' && S.dr.kind === 'group' ? 1 / 0 : ROOM[w] - (w === 'member' ? S.dr.o.members : S.dr.o[w]).length; }
function pkName(v) { var p = v.split('/'); return p[0] === 'g' ? groupName(p[1]) : fullName(p[0], +p[1]); }
function optsOf(what, v) { var p = v.split('/'); return p[0] === 'g' ? choices(what, null, +p[1]) : D.by[p[0]] ? choices(what, D.by[p[0]], +p[1]) : []; }
function optKey(x, n) { return JSON.stringify([x.press, x.attr, x.op, x.cmd, n ? 0 : x.v]).replace('"alt"', 2); }
// What all of them can do or tell, with the item of each in `of`.
function shared(what, picks) {
  var ls = picks.map(function (v) { return optsOf(what, v); });
  return (ls[0] || []).filter(function (o) {
    o.of = [];
    ls.forEach(function (l) { l.some(function (y) { return optKey(y.x, y.n) === optKey(o.x, o.n) && o.of.push(y.x); }); });
    return o.of.length === ls.length;
  });
}
function pkFull() { return S.sheet.at < 0 && S.sheet.picks.length >= pkLeft(S.sheet.what); }
// Why one can't be added, or not ticked beside those that are.
function pkWhyNot(v, act) {
  var sh = S.sheet, w = sh.what;
  if (pkFull()) return t('pkFull', {n: ROOM[w]});
  return !act && w !== 'member' && sh.picks.length && !optsOf(w, v).some(function (o) { return sh.both.indexOf(optKey(o.x, o.n)) >= 0; }) ? t('pkNotWith') : '';
}
// act: what a tap does; without it the row is ticked.
function pkRow(mark, name, line, v, act) {
  var on = S.sheet.picks.indexOf(v) >= 0, why = on ? '' : pkWhyNot(v, act);
  return '<button type="button" class="r' + (why ? ' no' : '') + '"' + (act ? '' : ' role="checkbox" aria-checked="' + on + '"') + ' data-a="' + (act || 'pkTick') + '" data-v="' + esc(v) + '"' + dis(why) + '>' + mark + '<span class="tx"><span class="t1 el">' + esc(name) + '</span><span class="t2' + (v.charAt(1) === '/' ? ' el2' : '') + '">' +
    esc(why || line) + '</span></span>' + (act ? CHEV : '<span class="tck">' + ic('tick', 16) + '</span>') + '</button>';
}
function pkDevRow(d, ep, act, v, line) {
  var k = keyName(d, ep);
  return pkRow(devMark(d), k || devName(d), line || (k ? devName(d) : t('kind.' + kindOf(d))), v, act);
}
var OTHERS = {when: ['time', 'sun', 'event', 'start'], 'if': ['window', 'night', 'day'], 'do': ['wait', 'web', 'mqtt', 'yeelight', 'raise']};
SHEETS.pick = function (sh) {
  if (sh.form) return formView(sh);
  if (sh.opts) return choiceView(sh);
  var q = S.v['pk-q'] || '', w = sh.what, seen = {}, one = sh.at >= 0 ? 'pkDev' : '', n = sh.picks.length, both = n && w !== 'member' ? shared(w, sh.picks) : [];
  var has = function (dev, ep) { return w === 'member' && S.dr.o.members.some(function (m) { return m.dev === dev && m.ep === ep; }); };
  sh.both = both.map(function (o) { return optKey(o.x, o.n); });
  var h = sheetHead(sh.title, sh.lead) + '<div class="listen"><span class="live"><span class="dot on"></span>' + T(w === 'when' ? 'pkHearWhen' : 'pkHear') + '</span>';
  var ev = D.ev.filter(function (e) {
    var d = D.by[e.dev], ep = d && epOf(d, e.ep), key = e.dev + e.ep;
    if (e.at < sh.from - 1500 || !ep || seen[key] || has(e.dev, e.ep) || w !== 'when' && !(e.attr && pickable(d, ep, w))) return false;
    seen[key] = 1;
    return true;
  });
  // Another one moves the list: what is tapped just then was meant for what was there before.
  var now = ev.map(function (e) { return [e.dev, e.ep, e.press, e.attr, e.v]; }).join();
  if (now !== sh.heard) { if (sh.heard != null) sh.moved = Date.now(); sh.heard = now; }
  h += ev.length ? card(ev.slice(0, 3).map(function (e) {
    return w === 'when' ? pkDevRow(D.by[e.dev], e.ep, 'pkEv', String(D.ev.indexOf(e)), cap(whenText(heardItem(e)))) : pkDevRow(D.by[e.dev], e.ep, one, e.dev + '/' + e.ep);
  }).join(''), 'm16') : '';
  h += '</div>';
  if (OTHERS[w]) h += hd(t('pkOther')) + '<div class="pills lft">' + OTHERS[w].filter(function (o) { return o !== 'yeelight' || can(o); }).map(function (o) { return '<button type="button" class="pill" data-a="pkOther" data-v="' + o + '"' + dis(pkFull()) + '>' + T('ot.' + o) + '</button>'; }).join('') + '</div>';
  h += finder('pk-q', t('findDev'));
  if (w === 'do') {
    var gs = rpMode() ? [] : groupsOf().filter(function (g) { return groupFound(g, q); });
    if (gs.length) h += hd(t('seg.groups')) + card(gs.map(function (g) { return pkRow(groupTile(), groupName(g.id), groupLine(g), 'g/' + g.id, one); }).join(''), 't0');
  }
  var list = placesOf(w).filter(function (p) { return found(p.d, q) && !has(p.d.ieee, p.e.id); });
  h += hd(t('seg.devices')) + (list.length ? card(list.map(function (p) { return pkDevRow(p.d, p.e.id, one, p.d.ieee + '/' + p.e.id); }).join(''), 't0') : '<p class="wait">' + (q ? T('findNone', {q: q}) : T('pkNone')) + '</p>');
  return h + '<div class="row2">' + btn(t('cancel'), 'close', {cls: 'b2'}) + (one ? '' : btn(!n ? t('pkOne') : tn(w === 'member' ? 'pkAdd' : 'pkNext', n), 'pkGo', {off: !n || w !== 'member' && !both.length})) + '</div>';
};
// What was just heard, as an item of a trigger.
function heardItem(e) { return e.press ? {t: 'press', dev: e.dev, ep: e.ep, press: e.press} : {t: 'value', dev: e.dev, ep: e.ep, attr: e.attr, op: '=', v: e.v}; }
// x: an item, or one for each that was ticked. Something else that is added
// meanwhile leaves the ticks as they are.
function useItem(x, ticked) {
  var sh = S.sheet, o = S.dr.o;
  if (sh.at >= 0) o[sh.what][sh.at] = x; else o[sh.what] = o[sh.what].concat(x);
  if (ticked || !sh.picks.length) { S.sheet = null; return; }
  sh.form = null;
  sh.from = Date.now() + 1500; // what was heard until now is done with
  toast(cap(PARTS[sh.what](x)));
}
A.pkEv = function (i) { useItem(heardItem(D.ev[+i])); };
A.pkTick = function (v) {
  var sh = S.sheet, i = sh.picks.indexOf(v);
  if (i >= 0) sh.picks.splice(i, 1); else sh.picks.push(v);
  sh.typed = sh.picks.length > 0; // a tap beside it doesn't throw them away
};
A.pkGo = function () {
  var sh = S.sheet;
  if (sh.what === 'member') {
    sh.picks.forEach(function (v) { var p = v.split('/'); S.dr.o.members.push({dev: p[0], ep: +p[1]}); });
    S.sheet = null;
    return;
  }
  sh.opts = shared(sh.what, sh.picks);
  sh.next = Date.now();
  S.v['pk-each'] = '';
  A.pkSel(0);
};
// One alone, at once: a trigger begun on its page, or another one for an item.
A.pkDev = function (v) {
  var sh = S.sheet, p = v.split('/');
  if (sh.at < 0) { sh.picks = [v]; A.pkGo(); } else if (p[0] === 'g') toChoices(null, +p[1]); else toChoices(p[0], +p[1]);
};
A.pkOther = function (o) {
  if (o === 'start') return useItem({t: 'start'});
  if ((o === 'night' || o === 'day') && place()) return useItem({c: o});
  S.sheet.form = o === 'window' ? 'time' : o === 'raise' ? 'event' : o;
  FORMS[S.sheet.form].set({});
};
A.pkBack = function () { var sh = S.sheet; sh.form = sh.opts = null; sh.err = null; };

// ---- What about it ---------------------------------------------------------------

// Two states of a reading, in the order they are offered; other readings
// are numbers.
var STATES = {Power: [1, 0], Contact: [1, 0], Occupancy: [1, 0], Water: [1, 0], Fire: [1, 0], CO: [1, 0], Movement: [1, 0], LockState: [2, 1], Brushing: [1, 0], Active: [1, 0], Light: [1, 0]};
var BY_CLUSTER = [[6, 'Power'], [1026, 'Temperature'], [1029, 'Humidity'], [1030, 'Occupancy'], [1024, 'Illuminance']];
var BY_ZONE = {motion: 'Occupancy', door: 'Contact', water: 'Water', lock: 'LockState', brush: 'Brushing', 40: 'Fire', 43: 'CO', 45: 'Movement'};
var PRESSES = ['single', 'double', 'triple', 'hold', 'release', 'turn_up', 'turn_down', 'press_turn_up', 'press_turn_down', 'hold_up', 'hold_down', 'on', 'off', 'toggle', 'shake', 'scene', 'any'];
function attrsOf(d, ep) {
  var e = epOf(d, ep) || {}, out = [], add = function (a) { if (a && out.indexOf(a) < 0) out.push(a); };
  BY_CLUSTER.forEach(function (c) { if (takes(e, c[0])) add(c[1]); });
  if (takes(e, 1280)) add(BY_ZONE[ZONES[d.zone]] || BY_ZONE[d.zone]);
  READINGS.forEach(function (a) { if (e.values && e.values[a] != null) add(a); });
  if (d.battery != null) add('BatteryPercentage');
  return out;
}
// Everything that can be asked of a key, sensor or group, as
// {l: label, x: the item, n: a number to fill in}.
function choices(what, d, ep) {
  var out = [], o = {dev: d && d.ieee, ep: ep};
  var put = function (l, x, n) { for (var k in o) if (o[k] != null && x[k] == null) x[k] = o[k]; out.push({l: l, x: x, n: n}); };
  if (what === 'do') {
    var group = !d, e = d ? epOf(d, ep) : null, a = group ? 'group' : 'set';
    if (group) o = {group: ep};
    var c = function (l, cmd, v, n) { put(t('do.' + l), {a: a, cmd: cmd, v: v}, n); };
    if (group || takes(e, 6)) {
      c('on', 'Power', [1]); c('off', 'Power', [0]); c('flip', 'Power', [group ? 'alt' : 2]); c('same', 'Power', ['$']);
      c('timer', 'PowerOnTimer', [0, 3000, 0], {u: t('minU'), get: function (x) { return x.v[1] / 600; }, set: function (x, n) { x.v = [0, Math.round(n * 600), 0]; }, min: 0.1, max: 109});
    }
    if (group || takes(e, 8)) {
      c('dim', 'Dimmer', [127], {u: '%', get: function (x) { return pct(x.v[0]); }, set: function (x, n) { x.v = [Math.round(n * 2.54)]; }, min: 1, max: 100});
      c('kUp', 'DimmerStepUp', ['$']); c('kDown', 'DimmerStepDown', ['$']);
    }
    if (group || takes(e, 768)) c('ct', 'CT', [333], {u: 'K', get: function (x) { return Math.round(1e4 / x.v[0]) * 100; }, set: function (x, n) { x.v = [Math.round(1e6 / n)]; }, min: 2000, max: 6500, some: WHITES.map(function (w) { return [String(Math.round(1e4 / w[1]) * 100), t('wh.' + w[0])]; })});
    if (d && takes(e, 258)) {
      c('ShutterOpen', 'ShutterOpen', []); c('ShutterClose', 'ShutterClose', []); c('ShutterStop', 'ShutterStop', []);
      c('lift', 'ShutterLift', [50], {u: '%', get: function (x) { return 100 - x.v[0]; }, set: function (x, n) { x.v = [100 - n]; }, min: 0, max: 100});
    }
    return out;
  }
  if (what === 'when' && kindOf(d) === 'remote') PRESSES.forEach(function (p) { put(cap(t('pr.' + p)), {t: 'press', press: p}); });
  attrsOf(d, ep).forEach(function (at) {
    var base = function (op, v) { var x = what === 'when' ? {t: 'value', attr: at, op: op} : {c: 'value', attr: at, op: op}; if (v != null) x.v = v; return x; };
    if (STATES[at]) {
      STATES[at].forEach(function (v) { var k = what === 'when' ? 'be.' + at + v : 'bi.' + at + v; put(t(k), base('=', v)); });
      if (what === 'when') put(t('be.chg'), base('changes'));
    } else {
      ['>', '<'].forEach(function (op) {
        put(t(op === '>' ? 'be.gt' : 'be.lt', {what: attrName(at)}), base(op, at === 'Temperature' ? 26 : at === 'BatteryPercentage' ? 20 : 50), {u: UNITS[at] || '', get: function (x) { return x.v; }, set: function (x, n) { x.v = n; }});
      });
      if (what === 'when' && can('messages') && at !== 'BatteryPercentage') put(t('be.new', {what: attrName(at)}), base('changes'));
    }
  });
  return out;
}
function toChoices(dev, ep, x) {
  var sh = S.sheet;
  sh.dev = dev;
  sh.ep = ep;
  sh.opts = choices(sh.what, dev ? D.by[dev] : null, ep);
  sh.sel = x ? -1 : 0;
  S.v['pk-each'] = x && x.each ? '1' : '';
  if (x) {
    sh.opts.forEach(function (o, i) { if (sh.sel < 0 && optKey(o.x, o.n) === optKey(x, o.n)) { sh.sel = i; o.x = copy(x); } });
    if (sh.sel < 0) { sh.opts.push({l: cap(PARTS[sh.what](x)), x: copy(x)}); sh.sel = sh.opts.length - 1; }
  }
  A.pkSel(sh.sel);
}
A.pkSel = function (i) {
  var sh = S.sheet, o = sh.opts[+i];
  sh.sel = +i;
  if (o && o.n) S.v['pk-n'] = String(o.n.get(o.x));
};
function choiceView(sh) {
  var n = sh.at < 0 ? sh.picks.length : 1, h = n > 1 ? sheetHead(t('ch.' + sh.what), sh.picks.map(pkName).join(t('sep'))) : sheetHead(sh.at < 0 ? pkName(sh.picks[0]) : sh.dev ? fullName(sh.dev, sh.ep) : groupName(sh.ep), t('ch.' + sh.what));
  h += '<form data-f="pkUse" class="col"><div class="card" role="radiogroup" aria-labelledby="sh-t">' + sh.opts.map(function (o, i) {
    var on = i === sh.sel;
    return '<button type="button" class="r" role="radio" aria-checked="' + on + '" data-a="pkSel" data-v="' + i + '"><span class="tx">' + esc(o.l) + '</span><span class="ring"></span></button>' +
      (on && o.n ? '<div class="f"><label for="pk-n">' + T('howMuch') + '</label>' + inp('pk-n', {mode: 'decimal', max: 7}) + '<span class="sfx">' + esc(o.n.u) + '</span></div>' + (o.n.some ? '<div class="cs">' + segs('pk-n', t('warmth'), o.n.some) + '</div>' : '') : '');
  }).join('') + '</div>';
  if (sh.what === 'when' && can('messages') && sh.sel >= 0 && sh.opts[sh.sel].x.t === 'value') {
    var each = S.v['pk-each'] === '1';
    h += card(swField('pk-each', t('ch.each')), 'm16') + '<p class="note">' + T(each ? 'ch.eachOn' : 'ch.eachOff') + '</p>';
  }
  var o = sh.opts[sh.sel], v = +String(S.v['pk-n'] || '').replace(',', '.'), bad = !o || o.n && (S.v['pk-n'] === '' || isNaN(v) || v < o.n.min || v > o.n.max);
  return h + '<div class="row2">' + btn(t('back'), 'pkBack', {cls: 'b2'}) + btn(t('use'), null, {type: 'submit', off: bad}) + '</div></form>';
}
A.pkUse = function () {
  var sh = S.sheet, o = sh.opts[sh.sel];
  if (Date.now() - sh.next < 400) return; // the second of a double tap on Next, which is in the same place
  (o.of || [o.x]).forEach(function (x) {
    if (o.n) o.n.set(x, +String(S.v['pk-n']).replace(',', '.'));
    if (x.t === 'value') { if (S.v['pk-each'] === '1') x.each = true; else delete x.each; }
  });
  useItem(o.of || o.x, true);
};

// ---- Things that aren't devices ----------------------------------------------------

function place() { return S.dr && S.dr.place || TR.doc && TR.doc.place; }
function placeFields() {
  if (place() && !S.sheet.place) return sunToday();
  S.sheet.place = 1;
  return hd(t('plHd')) + plInputs();
}
function readPlace() {
  if (!S.sheet.place) return true;
  var p = plTyped();
  if (!p) return false;
  S.dr.place = p;
  return true;
}
function dayPills() {
  return '<div class="cs"><div class="fh"><span class="cap">' + T('dy.on') + '</span></div><div class="days" role="group" aria-label="' + T('dy.on') + '">' + DAYS.map(function (d) {
    return '<button type="button" class="pill" data-a="day" data-v="' + d + '" aria-pressed="' + (S.days.indexOf(d) >= 0) + '" aria-label="' + T('dy.' + d) + '">' + T('ds.' + d) + '</button>';
  }).join('') + '</div></div>';
}
A.day = function (d) { var i = S.days.indexOf(+d); if (i >= 0) S.days.splice(i, 1); else S.days.push(+d); S.days.sort(); };
function setDays(x) { S.days = x.days && x.days.length ? x.days.slice() : DAYS.slice(); }
function withDays(x) { if (S.days.length && S.days.length < 7) x.days = S.days.slice(); return x; }
function timeField(id, label) { return '<div class="f"><label for="' + id + '">' + esc(label) + '</label>' + inp(id, {type: 'time'}) + '</div>'; }
function segs(id, label, list) {
  return '<div class="seg" role="group" aria-label="' + esc(label) + '">' + list.map(function (o) {
    return '<button type="button" data-a="fseg" data-v="' + id + '/' + o[0] + '" aria-pressed="' + (S.v[id] === o[0]) + '">' + esc(o[1]) + '</button>';
  }).join('') + '</div>';
}
function segField(id, label, list) { return '<div class="f"><span>' + esc(label) + '</span>' + segs(id, label, list) + '</div>'; }
// With more to choose from than fits beside its label.
function segWide(id, label, list) { return '<div class="cs"><div class="fh"><span class="cap">' + esc(label) + '</span></div>' + segs(id, label, list) + '</div>'; }
A.fseg = function (v) {
  var i = v.indexOf('/'), id = v.slice(0, i);
  S.v[id] = v.slice(i + 1);
  if (id === 'tr-all') { if (S.v[id] === 'all') S.dr.o.all = true; else delete S.dr.o.all; }
};
function swField(id, label) { return '<div class="f"><label for="' + id + '">' + esc(label) + '</label>' + sw(S.v[id] === '1', 'fsw', id, null, id) + '</div>'; }
A.fsw = function (id) { S.v[id] = S.v[id] === '1' ? '' : '1'; };
function fv(id) { return (S.v[id] || '').trim(); }

// Each: set fills the fields from an item, view shows them, get reads them
// back, or gives null while something is missing.
var FORMS = {
  time: {
    set: function (x) { S.v['fo-at'] = x.at || x.from || (S.sheet.what === 'if' ? '18:00' : '07:00'); S.v['fo-to'] = x.to || '23:00'; setDays(x); },
    view: function () { return card((S.sheet.what === 'if' ? timeField('fo-at', t('fo.from')) + timeField('fo-to', t('fo.to')) : timeField('fo-at', t('fo.at'))) + dayPills()); },
    get: function () { var a = fv('fo-at'), b = fv('fo-to'); return !a || !b || !S.days.length ? null : withDays(S.sheet.what === 'if' ? {c: 'time', from: a, to: b} : {t: 'time', at: a}); }
  },
  sun: {
    set: function (x) { var n = x.offset || 0; S.v['fo-sun'] = x.at || 'sunset'; S.v['fo-off'] = String(Math.abs(n)); S.v['fo-side'] = n < 0 ? 'before' : 'after'; setDays(x); },
    view: function () {
      return card(segField('fo-sun', t('fo.sun'), [['sunrise', t('fo.rise')], ['sunset', t('fo.set')]]) + mqField('fo-off', t('fo.off'), {mode: 'numeric', flt: 'd3'}) + (+S.v['fo-off'] ? segField('fo-side', t('fo.side'), [['before', t('fo.before')], ['after', t('fo.after')]]) : '') + dayPills()) + placeFields();
    },
    get: function () { var n = +S.v['fo-off'] || 0, x = {t: 'sun', at: S.v['fo-sun']}; if (n) x.offset = S.v['fo-side'] === 'before' ? -n : n; return S.days.length && n <= 180 && readPlace() ? withDays(x) : null; }
  },
  night: {set: function () {}, view: placeFields, get: function () { return readPlace() ? {c: 'night'} : null; }},
  day: {set: function () {}, view: placeFields, get: function () { return readPlace() ? {c: 'day'} : null; }},
  event: {
    set: function (x) { S.v['fo-name'] = x.name || ''; S.v['fo-val'] = x.v == null ? '' : String(x.v); },
    view: function () {
      var act = S.sheet.what === 'do';
      return card(mqField('fo-name', t('fo.name'), {max: 32}) + (act ? mqField('fo-val', t('fo.val'), {max: 32}) : '')) + '<p class="note">' + (act ? T('fo.evDo') : T('fo.evWhen', {topic: 'cmnd/…/Event', msg: (fv('fo-name') || 'name') + '=1'})) + '</p>' + (act && can('messages') ? '<p class="note">' + T('fo.alt') + '</p>' : '');
    },
    get: function () { var n = fv('fo-name'), v = fv('fo-val'), x = S.sheet.what === 'do' ? {a: 'event', name: n} : {t: 'event', name: n}; if (S.sheet.what === 'do' && v) x.v = isNaN(+v) ? v : +v; return n ? x : null; }
  },
  wait: {
    set: function (x) { S.v['fo-s'] = String(x.s || 5); },
    view: function () { return card(mqField('fo-s', t('fo.secs'), {mode: 'decimal', max: 6})) + '<p class="note">' + T('fo.waitNote') + '</p>'; },
    get: function () { var s = parseFloat(S.v['fo-s']); return s > 0 && s <= 86400 ? {a: 'wait', s: s} : null; }
  },
  web: {
    set: function (x) { S.v['fo-url'] = x.url || ''; S.v['fo-any'] = x.any_cert ? '1' : ''; },
    view: function () { return card(mqField('fo-url', t('fo.url'), {ph: 'http://', max: 400, mode: 'url'}) + (/^https:/.test(fv('fo-url')) ? swField('fo-any', t('fo.any')) : '')) + '<p class="note">' + T('fo.webNote') + '</p>'; },
    get: function () { var u = fv('fo-url'), x = {a: 'web', url: u}; if (S.v['fo-any'] === '1') x.any_cert = true; return /^https?:\/\/[^/ ]+/.test(u) ? x : null; }
  },
  mqtt: {
    set: function (x) { S.v['fo-top'] = x.topic || ''; S.v['fo-pay'] = x.payload || ''; S.v['fo-ret'] = x.retain ? '1' : ''; },
    view: function () { return card(mqField('fo-top', t('mf.topic'), {max: 128}) + mqField('fo-pay', t('fo.pay'), {max: 400}) + swField('fo-ret', t('fo.retain'))) + '<p class="note">' + T('fo.webNote') + '</p>'; },
    get: function () { var x = {a: 'mqtt', topic: fv('fo-top'), payload: S.v['fo-pay'] || ''}; if (S.v['fo-ret'] === '1') x.retain = true; return x.topic && !/[#+]/.test(x.topic) ? x : null; }
  }
};
function formView(sh) {
  var f = FORMS[sh.form];
  return sheetHead(t('ot.' + (sh.form === 'time' && sh.what === 'if' ? 'window' : sh.form === 'event' && sh.what === 'do' ? 'raise' : sh.form))) + '<form data-f="foUse" class="col">' + f.view() + errLine(sh.err) + '<div class="row2">' + btn(t('back'), 'pkBack', {cls: 'b2'}) +
    btn(t('use'), null, {type: 'submit'}) + '</div></form>';
}
A.foUse = function () {
  var x = FORMS[S.sheet.form].get();
  if (x) useItem(x); else S.sheet.err = t('fo.bad');
};
