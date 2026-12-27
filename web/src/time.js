// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where and when the bridge is: its clock, its time zone with daylight
// saving, and its place, which give it sunrise and sunset. The bridge works
// them out itself, and this page shows what it answers, so a wrong zone or
// place is seen here before a trigger runs at the wrong hour.

BACK.time = '#bridge';
TAB_OF.time = 'bridge';

function loadTz() { return api('GET', '/api/timezone').then(function (r) { if (r.ok) { S.tz = r.data; S.tz.rx = Date.now(); } }); }
function tzForm() {
  var z = S.tz, p = z.place;
  S.v.tza = z.auto;
  S.v.tzz = z.name || tzHere();
  S.v['pl-lat'] = p ? String(p.lat) : '';
  S.v['pl-lon'] = p ? String(p.lon) : '';
  S.zl = null;
  S.tmWas = tmNow();
}
function tmNow() { var v = S.v; return [v.tza, v.tza ? '' : v.tzz, v['pl-lat'], v['pl-lon']].join(); }
// Something is typed or chosen, and not saved.
function tmDirty() { return !!S.tz && tmNow() !== S.tmWas; }
ENTER.time = function () { S.tz = null; loadTz().then(function () { if (S.tz) tzForm(); R(); }); };
// The fields stay as they are; only what the bridge says is read again.
POLL.time = [30000, loadTz];

function hm(min) { min = (Math.round(min) % 1440 + 1440) % 1440; return two(min / 60 | 0) + ':' + two(min % 60); }
// The bridge's local time as a date whose UTC fields are the local ones.
function tzNow() { var z = S.tz; return z && z.now ? new Date((z.now + z.offset_min * 60) * 1000 + Date.now() - z.rx) : null; }
function tzMin(d) { return d.getUTCHours() * 60 + d.getUTCMinutes(); }
function tzDay(d, week) {
  var o = {timeZone: 'UTC', month: 'long', day: 'numeric'};
  if (week) o.weekday = 'long';
  try { return d.toLocaleDateString(LANGS[S.lang].html, o); } catch (e) { return (d.getUTCMonth() + 1) + '/' + d.getUTCDate(); }
}

// The sun's way through today, over the water: the height is the cosine of
// the hour, and the horizon lies where the day is as long as it is. Up it is
// a disc, down a ring.
function sunView(z, now) {
  if (z.sunrise == null) return '';
  var len = (z.sunset - z.sunrise + 1440) % 1440, mid = z.sunrise + len / 2, at = tzMin(now), top = 12, low = 96;
  var y = function (m) { return top + (low - top) * (1 - Math.cos((m - mid) * Math.PI / 720)) / 2; };
  var sea = y(z.sunrise).toFixed(1), up = (at - z.sunrise + 1440) % 1440 < len, d = '', m;
  for (m = 0; m <= 1440; m += 30) d += (m ? 'L' : 'M') + m / 4 + ' ' + y(m).toFixed(1);
  // The two times stand under the points they belong to, but never on each other.
  var a = z.sunrise / 14.4, b = z.sunset / 14.4;
  if (b > a) { a = Math.min(a, 36); b = Math.max(b, 64); }
  var mark = function (x, k, v) { return '<span style="left:' + Math.max(12, Math.min(88, x)).toFixed(1) + '%"><b>' + hm(v) + '</b>' + T(k) + '</span>'; };
  return '<div class="sun"><svg viewBox="0 0 360 108" aria-hidden="true"><rect y="' + sea + '" width="360" height="' + (108 - sea) + '"/><path d="' + d + '"/>' +
    '<circle' + (up ? ' class="up"' : '') + ' cx="' + (at / 4).toFixed(1) + '" cy="' + y(at).toFixed(1) + '" r="7"/></svg><div>' + mark(a, 'tm.rise', z.sunrise) + mark(b, 'tm.set', z.sunset) + '</div></div>';
}
// In words, where there is nothing to draw, or something looks wrong.
function sunNote(z, now) {
  if (!z.place) return '<p class="note">' + T('tm.ask') + '</p>';
  if (z.sunrise == null) return '<p class="note">' + T((z.place.lat > 0) === (now.getUTCMonth() > 2 && now.getUTCMonth() < 9) ? 'tm.up' : 'tm.down') + '</p>';
  var noon = (z.sunrise + ((z.sunset - z.sunrise + 1440) % 1440) / 2) % 1440;
  return Math.abs(noon - 720) > 240 ? alertW(t('tm.odd', {t: hm(noon)})) : '';
}
// What the triggers will go by, where one of them asks for the sun.
function sunToday() { var z = S.tz; return z && z.sunrise != null ? '<p class="note">' + T('tm.today', {a: hm(z.sunrise), b: hm(z.sunset)}) + '</p>' : ''; }

function plInputs() {
  return '<div class="card t0">' + mqField('pl-lat', t('plLat'), {mode: 'text', flt: 'geo', ph: '25.0'}) + mqField('pl-lon', t('plLon'), {mode: 'text', flt: 'geo', ph: '121.5'}) + '</div>' +
    '<p class="note">' + T('plNote') + '</p><p class="note">' + T('tm.paste') + '</p>';
}
// Maps give both numbers at once: pasted into either field, they fill both.
// Typed one character at a time they don't: "52,5" is somebody's 52.5.
function geoPair(v, was) {
  var m = v.length - (was || '').length > 1 && /^\s*\(?\s*(-?\d+(?:\.\d+)?)\s*[,\uFF0C;\s]\s*(-?\d+(?:\.\d+)?)\s*\)?\s*$/.exec(v);
  if (!m) return v;
  [['pl-lat', m[1]], ['pl-lon', m[2]]].forEach(function (f) { S.v[f[0]] = f[1]; var e = document.getElementById(f[0]); if (e) e.value = f[1]; });
}
// The fields' place, null while they are empty, undefined for what is none.
function plTyped() {
  var a = (S.v['pl-lat'] || '').trim(), o = (S.v['pl-lon'] || '').trim();
  if (!a && !o) return null;
  return a && o && Math.abs(+a) <= 90 && Math.abs(+o) <= 180 ? {lat: +a, lon: +o} : undefined;
}

function zoneName(z) { return String(z || '').replace(/_/g, ' '); }
function dstText(z) {
  var c = z.change;
  if (!c) return t('tm.none');
  var d = new Date((c.at + z.offset_min * 60) * 1000);
  return t(c.offset_min > z.offset_min ? 'tm.on' : 'tm.off', {t: tzDay(d) + ' ' + hm(tzMin(d))});
}
V.time = function () {
  var z = S.tz, v = S.v, now = tzNow(), h = head(t('tm.t'));
  if (!z) return h + card(skel(t('loading'), 3), 'm16');
  h += '<div class="card ck m16">' + (now ? '<p><b>' + hm(tzMin(now)) + '</b><span>' + esc(tzDay(now, 1)) + '</span></p>' + sunView(z, now) : '<p><span>' + T('tm.unset') + '</span></p>') + '</div>';
  if (now) h += sunNote(z, now);
  var typed = plTyped(), p = z.place, moved = typed && !(p && p.lat === typed.lat && p.lon === typed.lon), other = v.tza !== z.auto || !v.tza && v.tzz !== z.name;
  h += hd(t('tm.zone')) + '<div class="card t0"><div class="f"><label for="tza">' + T('tm.auto') + '</label>' + sw(v.tza, 'tzA', null, null, 'tza') + '</div>' +
    (v.tza ? row(t('tm.zone'), (zoneName(z.name) + ' ' + utc(z.offset_min)).trim()) : '<div class="f"><label class="vh" for="tzz">' + T('tm.zone') + '</label><select class="w" id="tzz" data-i="v">' + zones() + '</select></div>') +
    (other ? '' : row(t('tm.dst'), z.now ? dstText(z) : null)) + '</div><p class="note">' + T('tm.autoNote') + '</p>';
  h += hd(t('plHd')) + plInputs();
  return h + btn(t(S.busy.tz ? 'saving' : 'save'), 'tzSave', {cls: 'mt', off: S.busy.tz || typed === undefined || p && !typed || !(moved || other)});
};
A.tzA = function () { S.v.tza = !S.v.tza; };
// Automatic takes this browser's zone at once.
A.tzSave = function () {
  var v = S.v, z = S.tz, b = {}, p = plTyped();
  if (v.tza !== z.auto || !v.tza && v.tzz !== z.name) {
    b.auto = v.tza;
    if (!b.auto) { b.name = v.tzz; b.rule = tzRule(v.tzz); }
  }
  if (p) b.place = p;
  var form = function () { return [S.v.tza, S.v.tzz, S.v['pl-lat'], S.v['pl-lon']].join(); }, sent = form(); // what is changed while it saves, stays
  S.busy.tz = true;
  api('PUT', '/api/timezone', b).then(function (r) {
    if (!r.ok) return fail(r);
    toast(t('mqPwSaved'));
    if (TR.doc && p) TR.doc.place = p;
    return (b.auto ? sendTime() : Promise.resolve()).then(loadTz).then(function () { if (S.scr === 'time' && sent === form()) tzForm(); });
  }).then(function () { S.busy.tz = false; R(); });
};

// Time zones to pick from, the saved one and this browser's first, each with
// its offset now: built once, as the page redraws every second.
function utc(o) { var a = Math.abs(o); return 'UTC' + (o < 0 ? '−' : '+') + two(a / 60 | 0) + ':' + two(a % 60); }
function zones() {
  if (!S.zl) {
    var l = [S.v.tzz, tzHere()], ms = Date.now();
    try { l = l.concat(Intl.supportedValuesOf('timeZone')); } catch (e) { /* only this browser's own */ }
    S.zl = l.filter(function (z, i) { return z && l.indexOf(z) === i; }).map(function (z) {
      var o = '';
      try { o = utc(tzOff(z, ms)) + ' '; } catch (e) { return ''; /* one this browser doesn't know */ }
      return '<option value="' + esc(z) + '">' + o + esc(zoneName(z)) + '</option>';
    }).join('');
  }
  return S.zl.replace('"' + esc(S.v.tzz) + '"', '$& selected');
}

// The clock, the UTC offset and, for a bridge whose time zone is automatic,
// this browser's zone and its rule.
function sendTime() {
  var b = {tz_offset_min: -new Date().getTimezoneOffset(), now: Math.floor(Date.now() / 1000)}, z = tzHere();
  try { if (z) { b.tz_rule = tzRule(z); b.tz_name = z; } } catch (e) { /* no zone data */ }
  return api('PUT', '/api/time', b, {quiet: 1});
}

// The bridge gets a zone as a POSIX TZ rule, made here from the browser's
// own zone data, so it needs no table of zones (docs/http-api.md).
// Zone z's UTC offset at time ms, in minutes east. The calendar and digits
// are pinned, so the phone's language can't change the numbers.
function tzOff(z, ms) {
  var p = {}, n = 'numeric';
  new Intl.DateTimeFormat(undefined, {timeZone: z, hourCycle: 'h23', calendar: 'gregory', numberingSystem: 'latn',
    year: n, month: n, day: n, hour: n, minute: n}).formatToParts(ms).forEach(function (x) { p[x.type] = +x.value; });
  return Math.round((Date.UTC(p.year, p.month - 1, p.day, p.hour % 24, p.minute) - Math.floor(ms / 6e4) * 6e4) / 6e4);
}
function two(n) { return (n < 10 ? '0' : '') + n; }
// <+01>, <-0330>; and the POSIX offset, west positive: -1, 3:30.
function tzAbbr(o) { var a = Math.abs(o); return '<' + (o < 0 ? '-' : '+') + two(a / 60 | 0) + (a % 60 ? two(a % 60) : '') + '>'; }
function tzP(o) { var a = Math.abs(o); return (o > 0 ? '-' : '') + (a / 60 | 0) + (a % 60 ? ':' + two(a % 60) : ''); }
// A change at time t, as Mm.w.d/time on the wall clock just before it
// (offset o). Week 5 is the month's last; /2 is the default time.
function tzM(t, o) {
  var d = new Date(t + o * 6e4), dd = d.getUTCDate(), m = d.getUTCMonth(), h = d.getUTCHours() * 60 + d.getUTCMinutes();
  return 'M' + (m + 1) + '.' + (dd + 7 > new Date(Date.UTC(d.getUTCFullYear(), m + 1, 0)).getUTCDate() ? 5 : Math.ceil(dd / 7)) + '.' +
    d.getUTCDay() + (h === 120 ? '' : '/' + (h / 60 | 0) + (h % 60 ? ':' + two(h % 60) : ''));
}
// The rule for zone z: this year's offsets, sampled weekly, each change
// found to the minute. A year without exactly two changes keeps the
// current offset all year.
function tzRule(z) {
  var y = new Date().getFullYear(), t = Date.UTC(y, 0, 1), e = Date.UTC(y + 1, 0, 1), o = tzOff(z, t), ch = [], n, u, lo, hi, mid;
  for (; t < e; t = u) {
    u = Math.min(t + 6048e5, e);
    if ((n = tzOff(z, u)) === o) continue;
    for (lo = t, hi = u; hi - lo > 6e4;) {
      mid = lo + Math.floor((hi - lo) / 12e4) * 6e4;
      if (tzOff(z, mid) === o) lo = mid; else hi = mid;
    }
    ch.push([hi, o, n]);
    o = n;
  }
  if (ch.length !== 2) return tzAbbr(o = tzOff(z, Date.now())) + tzP(o);
  // Daylight saving is the larger offset, whichever change comes first.
  var on = ch[0][2] > ch[0][1] ? ch[0] : ch[1], off = on === ch[0] ? ch[1] : ch[0], s = on[1], d = on[2];
  return tzAbbr(s) + tzP(s) + tzAbbr(d) + (d - s === 60 ? '' : tzP(d)) + ',' + tzM(on[0], s) + ',' + tzM(off[0], d);
}
// The browser's zone, or '' where Intl lacks time zones.
function tzHere() { try { return Intl.DateTimeFormat().resolvedOptions().timeZone || ''; } catch (e) { return ''; } }
