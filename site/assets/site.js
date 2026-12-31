// SPDX-License-Identifier: GPL-3.0-or-later
// The keys on the drawing, the film's player, the door and the key of the way
// over Wi-Fi, the demo's way back, which language was chosen, and what is
// counted for a visitor who allowed it. Everything else on the page works
// without this.
(() => {
  // Not there without a yes (analytics.js).
  const track = (name, params) => window.nbTrack?.(name, params);
  // Someone who picks a language gets it the next time as well.
  document.querySelectorAll('a[data-lang]').forEach(a => a.addEventListener('click', () => {
    try { localStorage.setItem('lang', a.dataset.lang); } catch { /* private window */ }
    track('lang_switch', {to_lang: a.dataset.lang});
    if (location.hash) a.hash = location.hash;
  }));

  // The demo begins anew when its frame does. A new frame asks nobody whether
  // what was being written may go, as the old one's page would.
  const again = document.querySelector('[data-reset]');
  if (again) {
    again.hidden = false;
    again.addEventListener('click', () => {
      const old = document.querySelector('.phone iframe'), one = old.cloneNode();
      one.removeAttribute('loading');
      old.replaceWith(one);
    });
  }

  // Which kind of place a link leads to, never the address.
  const PROJECT = 'https://github.com/ctsite/NamiBridge32', OUT = {'tasict.bobaboba.me': 'boba', 'paypal.me': 'paypal'}, KIN = /^(kazebridge32|zigrouter)\.ctsite\.cc$/;
  const target = a => {
    const kin = KIN.exec(a.hostname);
    if (kin) return {target: 'family', item: kin[1]};
    if (OUT[a.hostname]) return {target: OUT[a.hostname]};
    if (a.hostname === location.hostname) { const own = /\/(install|demo)\/$/.exec(a.pathname); return own && {target: own[1]}; }
    if (!a.href.startsWith(PROJECT)) return null;
    const m = /^\/(releases|issues)|^\/(?:blob|tree)\/[^/]+\/(docs)/.exec(a.href.slice(PROJECT.length));
    return {target: m ? m[1] || m[2] : 'github'};
  };
  for (const type of ['click', 'auxclick']) document.addEventListener(type, e => {
    const a = e.button < 2 && e.target.closest('a[href]'), to = a && target(a);
    if (to) track('link_click', to);
  });
  // That somebody tried the demo, once, not what they did there. A frame that
  // begins anew is another one, so the place it is in is watched.
  const phone = document.querySelector('.phone');
  if (phone) {
    let used = false;
    phone.addEventListener('load', e => e.target.contentWindow.addEventListener('pointerdown', () => { if (!used) track('demo_use'); used = true; }), true);
  }

  // The film: the player takes the place of its first picture, in the shape
  // that fits the screen. Without this the link opens the video itself.
  document.querySelectorAll('.film-play').forEach(a => a.addEventListener('click', e => {
    if (e.metaKey || e.ctrlKey || e.shiftKey) return;
    e.preventDefault();
    const v = document.createElement('video'), still = a.querySelector('img');
    v.src = matchMedia('(max-width: 640px)').matches ? a.dataset.tall : a.href;
    v.width = still.naturalWidth; v.height = still.naturalHeight;
    v.controls = v.playsInline = true;
    v.poster = still.currentSrc;
    v.setAttribute('aria-label', a.dataset.title);
    a.replaceWith(v);
    v.focus({preventScroll: true});
    v.play().catch(() => { /* its controls start it */ });
  }));

  const calm = matchMedia('(prefers-reduced-motion: reduce)');
  // A message on its way: a dot along a line of a drawing, then what follows.
  const glide = (dot, way, ms, done) => {
    if (calm.matches) { dot.remove(); return done(); }
    const long = way.getTotalLength(), t0 = performance.now();
    dot.removeAttribute('hidden');
    const step = now => {
      const k = Math.min(1, (now - t0) / ms), at = way.getPointAtLength(long * k);
      dot.setAttribute('cx', at.x); dot.setAttribute('cy', at.y);
      if (k < 1) return requestAnimationFrame(step);
      dot.remove(); done();
    };
    requestAnimationFrame(step);
  };

  // The way over Wi-Fi. The bridge tries Zigbee until a message didn't arrive,
  // then goes by the ZigRouter at once, until the door is open again.
  const path = document.querySelector('.path-art');
  if (path) {
    const draw = path.querySelector('svg'), told = path.querySelector('[role=status]'), key = path.querySelector('.pkey'), door = path.querySelector('[data-gate]');
    const lamp = draw.querySelector('.lamp'), spot = draw.querySelector('.pulse');
    let on = true, shut = true, failed = true, turn = 0;
    const go = (name, done) => {
      const dot = spot.cloneNode(), way = draw.querySelector(`[data-way="${name}"]`);
      spot.before(dot);
      glide(dot, way, way.getTotalLength() / .8, done);
    };
    key.setAttribute('role', 'switch');
    key.setAttribute('aria-checked', on);
    path.querySelector('.try').hidden = false;
    key.addEventListener('click', () => {
      const mine = ++turn;
      on = !on;
      key.classList.toggle('on', on);
      key.setAttribute('aria-checked', on);
      const there = by => () => { if (mine === turn) { lamp.classList.toggle('on', on); told.textContent = path.dataset[by]; } };
      if (!shut) go('zigbee', there('zigbee'));
      else if (failed) go('wifi', there('wifi'));
      else go('stop', () => {
        if (mine !== turn) return;
        failed = true;
        path.classList.add('by-wifi');
        go('wifi', there('first'));
      });
    });
    door.addEventListener('click', () => {
      turn++;
      shut = !shut; failed = false;
      path.classList.toggle('shut', shut);
      path.classList.remove('by-wifi');
      lamp.classList.toggle('on', on);
      door.textContent = shut ? path.dataset.open : path.dataset.close;
      told.textContent = shut ? path.dataset.shut : path.dataset.opened;
    });
  }

  const art = document.querySelector('.art'), svg = art?.querySelector('svg');
  if (!svg) return;
  const says = art.querySelector('[role=status]'), pulse = svg.querySelector('.pulse'), hint = svg.querySelector('.hint');
  svg.setAttribute('role', 'group');
  hint.removeAttribute('hidden');
  hint.setAttribute('aria-hidden', 'true');

  // The message goes from drop to drop, and the lamp answers when it is there.
  const send = (way, done) => {
    const dot = pulse.cloneNode();
    svg.querySelector('.drops').after(dot);
    glide(dot, way, 520, done);
  };

  svg.querySelectorAll('.key').forEach(key => {
    const n = key.dataset.key, name = key.dataset.name;
    const lamp = svg.querySelector(`[data-lamp="${n}"]`), way = svg.querySelector(`[data-way="${n}"]`);
    let on = key.classList.contains('on');
    for (const [k, v] of Object.entries({role: 'switch', tabindex: 0, 'aria-label': name, 'aria-checked': on})) key.setAttribute(k, v);
    const press = () => {
      on = !on;
      key.classList.toggle('on', on);
      key.setAttribute('aria-checked', on);
      hint.setAttribute('hidden', '');
      send(way, () => {
        lamp.classList.toggle('on', on);
        says.textContent = (on ? art.dataset.on : art.dataset.off).replace('{name}', name);
      });
    };
    key.addEventListener('click', press);
    key.addEventListener('keydown', e => { if (e.key === ' ' || e.key === 'Enter') { e.preventDefault(); if (!e.repeat) press(); } });
  });
})();
