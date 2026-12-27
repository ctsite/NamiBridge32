// SPDX-License-Identifier: GPL-3.0-or-later
//
// The last starts and why each happened, for the morning after a night in
// which the bridge restarted by itself.

BACK.restarts = '#info';
TAB_OF.restarts = 'bridge';
var RS_BAD = {crash: 1, watchdog: 1, brownout: 1, rollback: 1, zigbee_silent: 1};

ENTER.restarts = function () {
  api('GET', '/api/restarts').then(function (r) { if (r.ok) { S.rs = r.data.reverse(); R(); } else fail(r); });
};
function rsWhen(x) {
  if (!x.at) return t('rs.noTime');
  var at = new Date(x.at * 1000);
  try { return at.toLocaleString(LANGS[S.lang].html, {month: 'short', day: 'numeric', hour: '2-digit', minute: '2-digit'}); } catch (e) { return at.toLocaleString(); }
}
V.restarts = function () {
  return head(t('rs.t'), t('rs.lead')) + (!S.rs ? card(skel(t('loading'), 4), 'm16') : card(S.rs.map(function (x) {
    return '<div class="r"><span class="tx"><span class="t1' + (RS_BAD[x.why] ? ' bad' : '') + '">' + esc(te('rr.', x.why)) + '</span><span class="t2">' + esc(rsWhen(x)) + '</span></span><span class="v">' + esc(x.version) + '</span></div>';
  }).join(''), 'm16'));
};
