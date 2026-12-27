// SPDX-License-Identifier: GPL-3.0-or-later
//
// The messages that came and went by MQTT: a second log beside the bridge's
// own, there while MQTT is on. The bridge says so with every answer.

ICONS.down = [16, 2, '<path d="M8 2.5v11M3.500 9 8 13.500 12.500 9"/>'];
ICONS.up = [16, 2, '<path d="M8 13.500v-11M3.500 7 8 2.500 12.500 7"/>'];
BACK.logs = cameFrom('#bridge');

function mlTabs() {
  return '<div class="seg" role="group" aria-label="' + T('ml.which') + '">' + [['sys', t('ml.sys')], ['mqtt', t('tab.mqtt')]].map(function (k) {
    return '<button type="button" data-a="mlTab" data-v="' + k[0] + '" aria-pressed="' + (S.lgOf === k[0]) + '">' + esc(k[1]) + '</button>';
  }).join('') + '</div>';
}
A.mlTab = function (v) {
  if (S.lgOf === v) return;
  S.lgOf = v;
  loadLogs().then(R);
};
// The filters say what the arrows mean.
function mlFilter() {
  return [['all', T('lf.all')], ['in', ic('down', 14) + T('ml.in')], ['out', ic('up', 14) + T('ml.out')]];
}
function mlState() {
  return !S.mlAt || S.mlAt === 'connected' ? '' : '<div class="st ' + (S.mlAt === 'connecting' ? 'warn' : 'bad') + '" role="status"><span class="dot"></span><span class="tx">' + esc(te('ms.', S.mlAt)) + '</span>' +
    '<button type="button" class="pill" data-a="nav" data-v="#mqtt">' + T('ml.set') + '</button></div>';
}
A.mlMore = function (v) { LG.mqtt.list.forEach(function (l) { if (l.seq === +v) l.open = true; }); };
// Whatever is in a message was written by somebody else.
function mlLine(l) {
  var cut = !l.open && l.msg.length > 320;
  return '<div class="ml"><div><span class="' + (l.in ? 'came' : 'went') + '">' + ic(l.in ? 'down' : 'up', 14, t(l.in ? 'ml.in' : 'ml.out')) + '</span><b>' + esc(l.topic) + '</b>' +
    (l.retained ? '<i>' + T('ml.kept') + '</i>' : '') + '<span class="q">' + esc(l.t) + '</span></div>' + (l.msg ? '<p>' + esc(cut ? l.msg.slice(0, 240) + '…' : l.msg) + '</p>' + (cut ? '<button type="button" class="pill" data-a="mlMore" data-v="' + l.seq + '">' + T('ml.more') + '</button>' : '') : '<p class="q">' + T('ml.empty') + '</p>') + '</div>';
}
function mlNone(any) { return '<div class="card empty m16">' + '<span class="hero sm">' + ic('mqtt', 32) + '</span><h2>' + T('ml.none') + '</h2><p class="lead">' + T(any ? 'ml.noneOf' : 'ml.noneLead') + '</p></div>'; }
function mlText(l) { return l.t + (l.in ? ' < ' : ' > ') + l.topic + (l.retained ? ' (retained)' : '') + ' ' + l.msg; }
// On the page of MQTT's settings.
function mlRow() { return card('<button type="button" class="r" data-a="nav" data-v="#logs/mqtt"><span class="tx t1">' + T('ml.row') + '</span>' + CHEV + '</button>', 'm16'); }
