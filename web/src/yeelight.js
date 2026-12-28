// SPDX-License-Identifier: GPL-3.0-or-later
//
// Yeelight lamps on the home's network, Xiaomi's desk lamp among them. The
// bridge calls for them when the page opens. Some routers keep that call from
// the lamps, so an address can be given instead, and that one alone is asked.

// With a lamp's address behind it when that one is looked for anew.
BACK.yeelight = function () { return S.arg ? '#device/' + S.arg : '#add'; };

var YL = {on: false, found: [], asked: '', err: '', keeps: ''};

// Under Add, beside what comes over Bluetooth.
function ylRow() {
  return hd(t('yl.by')) + card('<button type="button" class="r" data-a="nav" data-v="#yeelight"><span class="tile dv">' + ic('d.lamp', 24) + '</span><span class="tx"><span class="t1">' + T('yl.t') + '</span><span class="t2">' + T('yl.sub') + '</span></span>' + CHEV + '</button>', 't0');
}
// Where a lamp's signal would be on its own page.
function ylPart(d) {
  var h = heard(d);
  return hd(t('yl.by')) + card(row(t('yl.ip'), d.lan) + row(t('heardAt'), h == null ? '—' : h < 90 ? t('justNow') : t('agoT', {t: dur(h)})) +
    (mute(d) ? navRow(t('yl.again'), ' ', '#yeelight/' + d.ieee) : ''), 't0');
}
function ylKind(model) { return te('yl.m.', /desk/.test(model) ? 'desk' : /ceil/.test(model) ? 'ceil' : /strip/.test(model) ? 'strip' : /bslamp/.test(model) ? 'bed' : 'bulb'); }

function ylGet() {
  return api('GET', '/api/yeelight').then(function (r) {
    if (r.ok) { YL.on = r.data.searching; YL.found = r.data.found; }
    R();
  });
}
A.ylFind = function () {
  var host = fv('yl-ip');
  YL.err = '';
  YL.asked = host;
  YL.on = true;
  YL.found = [];
  YL.seen = {};
  return api('POST', '/api/yeelight', host ? {host: host} : {}).then(function (r) {
    YL.on = r.ok; // also when something from before was heard meanwhile
    if (!r.ok) { YL.err = errText(r); S.focusId = 'yl-ip'; }
    R();
  });
};
A.ylKeep = function (id) {
  YL.keeps = id;
  api('PUT', '/api/yeelight', {id: id}).then(function (r) {
    if (!r.ok) { YL.keeps = ''; fail(r); R(); return; }
    S.unnamed = id;
    loadDevices().then(function () { YL.keeps = ''; nav('#device/' + id); });
  });
};
ENTER.yeelight = function () {
  S.v['yl-ip'] = '';
  A.ylFind();
};
POLL.yeelight = [function () { return YL.on ? 700 : 60000; }, ylGet];

AFTER.yeelight = function () { comesIn(document.getElementById('yl-f'), YL.seen); };

V.yeelight = function () {
  var h = head(t('yl.t'), t('yl.lead')), l = YL.found.slice().sort(function (a, b) { return a.id < b.id ? -1 : 1; });
  if (l.length) {
    h += hd(t('yl.got')) + '<div class="card t0" id="yl-f" aria-live="polite">' + l.map(function (x) {
      var d = x.known && D.by[x.id];
      return '<div class="r" data-k="' + x.id + '"><span class="tile dv">' + ic('d.lamp', 24) + '</span><span class="tx"><span class="t1 el">' + esc(d ? devName(d) : ylKind(x.model)) + '</span><span class="t2">' + esc(x.host) + '</span></span>' +
        (x.known ? '<span class="bdg">' + T('yl.known') + '</span>' : '<button type="button" class="pill pri" data-a="ylKeep" data-v="' + x.id + '"' + dis(YL.keeps) + '>' + T('yl.keep') + '</button>') + '</div>';
    }).join('') + '</div>';
  } else if (YL.on) h += wait(YL.asked ? t('yl.ask', {host: YL.asked}) : t('yl.wait'));
  else if (!YL.err) h += '<div class="alert w m16" role="status"><span class="warn">' + ic('bang', 22) + '</span><span class="tx"><b>' + esc(YL.asked ? t('yl.noneAt', {host: YL.asked}) : t('yl.none')) + '</b>' + T(YL.asked ? 'yl.tipAt' : 'yl.tip') + '</span></div>';
  h += '<form data-f="ylFind">' + hd(t('yl.other')) + card(mqField('yl-ip', t('yl.ip'), {ph: '192.168.1.20', mode: 'decimal', max: 15, bad: !!YL.err}), 't0') + errLine(YL.err) + '<p class="note">' + T('yl.ipNote') + '</p>';
  var one = fv('yl-ip');
  return h + btn(t(one ? 'yl.at' : 'yl.find'), null, {type: 'submit', cls: (l.some(function (x) { return !x.known; }) ? 'b2 ' : '') + 'mt', off: YL.on && YL.asked === one}) + '</form>';
};

// In a trigger: a lamp by its address, whether it is among the devices or not.
FORMS.yeelight = {
  set: function (x) { S.v['fo-host'] = x.host || ''; S.v['fo-yv'] = x.v || 'toggle'; S.v['fo-br'] = x.bright ? String(x.bright) : ''; },
  view: function () { return card(mqField('fo-host', t('fo.host'), {ph: '192.168.', max: 63}) + segWide('fo-yv', t('fo.do'), [['on', t('do.on')], ['off', t('do.off')], ['toggle', t('do.flip')], ['$', t('fo.same')]]) + (yeeOn() ? mqField('fo-br', t('fo.bright'), {mode: 'numeric', flt: 'd3', ph: t('fo.asWas')}) : '')) + '<p class="note">' + T('fo.yeeNote') + '</p>'; },
  get: function () {
    var b = yeeOn() ? +S.v['fo-br'] || 0 : 0, x = {a: 'yeelight', host: fv('fo-host'), v: S.v['fo-yv']};
    if (b) x.bright = b;
    return x.host && b <= 100 ? x : null;
  }
};
function yeeOn() { return S.v['fo-yv'] === 'on' || S.v['fo-yv'] === '$'; }
