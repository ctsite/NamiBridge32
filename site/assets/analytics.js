// SPDX-License-Identifier: GPL-3.0-or-later
// The question about Google Analytics, and all that follows a yes. Until a
// visitor chooses Allow, nothing is loaded from Google, no cookie is set and
// window.nbTrack, to which site.js tells events, isn't there. The privacy page
// (pv_* in i18n/site.json) lists what is recorded: a new event goes there in
// the same change. The web installer goes by the same answer (KEY).
(() => {
  const own = document.currentScript.dataset;
  // The site's own address only: no preview, no fork, no saved copy.
  if (location.hostname !== own.host) return;
  const ID = own.id, KEY = 'nb-analytics', root = document.documentElement;
  let answer = null;      // 'granted', 'denied' or null
  let loaded = false, viewed = false, bar = null, opener = null;
  const stored = () => { try { return localStorage.getItem(KEY); } catch { return answer; } };      // blocked: this page only
  const store = v => {
    answer = v;
    try { if (v) localStorage.setItem(KEY, v); else localStorage.removeItem(KEY); } catch { /* the same */ }
  };

  function start() {
    window['ga-disable-' + ID] = false;
    window.dataLayer = window.dataLayer || [];
    // gtag.js wants the arguments object itself, so this is no arrow function.
    window.gtag = window.gtag || function () { window.dataLayer.push(arguments); };
    if (loaded) window.gtag('consent', 'update', {analytics_storage: 'granted'});
    else {
      loaded = true;
      window.gtag('consent', 'default', {analytics_storage: 'granted', ad_storage: 'denied', ad_user_data: 'denied', ad_personalization: 'denied'});
      // Cookies for this host alone, so that stop() can delete them. gtag.js
      // takes settings only before 'js'; later, or with 'config', they go
      // unnoticed. The language and the kind of page therefore go with every
      // event by name.
      window.gtag('set', {cookie_domain: own.host, allow_google_signals: false, allow_ad_personalization_signals: false, send_page_view: false});
      window.gtag('js', new Date());
      window.gtag('config', ID);
      const s = document.createElement('script');
      s.async = true;
      s.src = 'https://www.googletagmanager.com/gtag/js?id=' + ID;
      document.head.append(s);
    }
    window.nbTrack = (name, params) => window.gtag('event', name, {site_lang: own.lang, page_type: own.page, ...params});
    if (!viewed) window.nbTrack('page_view');
    viewed = true;
  }

  // A changed mind: what is loaded sends nothing more, and its cookies go.
  function stop() {
    delete window.nbTrack;
    window['ga-disable-' + ID] = true;
    if (loaded) window.gtag('consent', 'update', {analytics_storage: 'denied'});
    for (const c of document.cookie.split('; ')) {
      const name = c.split('=')[0];
      if (/^_ga(_|$)/.test(name)) document.cookie = name + '=; Max-Age=0; path=/; domain=' + own.host;
    }
  }

  // The question lies over the bottom of the window. The page gets that much
  // more room at its end, so that everything can be scrolled clear of it.
  const size = new ResizeObserver(() => { if (bar) root.style.setProperty('--consent', innerHeight - bar.getBoundingClientRect().top + 'px'); });
  function hide() {
    if (!bar) return;
    size.disconnect();
    bar.remove();
    bar = null;
    root.classList.remove('asks');
    root.style.removeProperty('--consent');
    opener?.focus();
    opener = null;
  }
  function show() {
    if (bar) return;
    const copy = document.getElementById('consent-bar').content.cloneNode(true);
    bar = copy.firstElementChild;
    document.querySelector('.skip').after(copy);
    root.classList.add('asks');
    size.observe(bar);
    bar.addEventListener('click', e => {
      const b = e.target.closest('[data-consent]');
      if (!b) return;
      store(b.dataset.consent);
      if (answer === 'granted') start();
      hide();
    });
  }

  // It may have been answered in another tab, or while this page waited behind
  // the browser's Back.
  function follow() {
    const now = stored();
    if (now === answer) return;
    answer = now;
    opener = null;
    if (answer === 'granted') { hide(); return start(); }
    stop();
    if (answer === 'denied') hide(); else show();
  }
  addEventListener('storage', e => { if (e.key === KEY || e.key === null) follow(); });
  addEventListener('pageshow', e => { if (e.persisted) follow(); });

  answer = stored();
  if (answer === 'granted') start(); else if (answer !== 'denied') show();
  document.querySelectorAll('[data-consent-reset]').forEach(b => {
    b.hidden = false;
    b.addEventListener('click', () => {
      stop();
      store(null);
      show();
      opener = b;
      bar.querySelector('button').focus();
    });
  });
})();
