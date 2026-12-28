#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website, built and opened in a browser as visitors get it, in a folder
// of its server, so that an address that begins at the top is found out.
//
//   node test/web/test_site.mjs [--shots folder]

import {execFileSync} from 'node:child_process';
import {existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, statSync, writeFileSync} from 'node:fs';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, extname, join, normalize} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..');
const at = process.argv.indexOf('--shots'), shots = at > 0 && process.argv[at + 1];
if (shots) mkdirSync(shots, {recursive: true});
const tmp = mkdtempSync(join(tmpdir(), 'nami-site-test-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));
let checks = 0;
const ok = (what, name) => { checks++; if (!what) throw new Error(name); };
const build = (...a) => execFileSync('python3', ['-B', join(ROOT, 'tools/build_site.py'), ...a], {stdio: ['ignore', 'pipe', 'pipe']});
const fails = (...a) => { try { build(...a); return false; } catch { return true; } };

// ---- what is built ----

build('--check');
const T = JSON.parse(readFileSync(join(ROOT, 'i18n/site.json'), 'utf8'));
const STATES = {none: [], beta: ['--beta', '1.2.0-beta.3'], stable: ['--version', '1.1.0'], both: ['--version', '1.1.0', '--beta', '1.2.0-beta.3']};
for (const [name, args] of Object.entries(STATES)) {
  const out = join(tmp, name);
  if (args.includes('--version')) {   // what tools/pages.py put there before
    mkdirSync(join(out, 'install'), {recursive: true}); mkdirSync(join(out, 'firmware'));
    writeFileSync(join(out, 'install/index.html'), '<!doctype html><title>installer</title><h1>The installer</h1>');
    writeFileSync(join(out, 'firmware/release.json'), '{}');
  }
  build('--out', out, ...args);
}
for (const s of ['stable', 'both']) {
  ok(readFileSync(join(tmp, s, 'install/index.html'), 'utf8').includes('The installer'), 'the installer stays');
  ok(readFileSync(join(tmp, s, 'firmware/release.json'), 'utf8') === '{}', 'the firmware stays');
  ok(!existsSync(join(tmp, s, 'zh-TW/install')), 'one installer for both languages');
}
ok(fails('--out', join(tmp, 'x'), '--version', 'v1'), 'a version that is none is refused');
ok(fails('--version', '1.0.0'), 'the committed pages name no release');

// Every tag is closed where it was opened.
const VOID = new Set(['meta', 'link', 'img', 'br', 'source', 'wbr']);
function balanced(html, name) {
  const open = [];
  for (const m of html.replace(/<!--[\s\S]*?-->/g, '').replace(/(<script[^>]*>)[\s\S]*?<\/script>/g, '$1</script>').matchAll(/<(\/?)([a-zA-Z][\w-]*)((?:"[^"]*"|[^">])*)>/g)) {
    if (VOID.has(m[2]) || m[3].endsWith('/')) continue;
    if (!m[1]) open.push(m[2]); else ok(open.pop() === m[2], `${name}: </${m[2]}> closes another tag`);
  }
  ok(!open.length, `${name}: ${open} stays open`);
}

// ---- in the browser ----

const TYPES = {'.html': 'text/html', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml', '.webp': 'image/webp', '.jpg': 'image/jpeg', '.png': 'image/png', '.woff2': 'font/woff2', '.xml': 'text/xml', '.txt': 'text/plain'};
const lost = [];
const server = createServer((q, r) => {
  const path = decodeURIComponent(new URL(q.url, 'http://x').pathname), m = /^\/(\w+)(\/.*)$/.exec(path);
  // "ask" is the site at its own address, where analytics.js does its work.
  const ask = m?.[1] === 'ask';
  let f = m && (ask || m[1] in STATES) && join(tmp, ask ? 'none' : m[1], normalize(m[2]));
  if (f && existsSync(f) && statSync(f).isDirectory()) f = join(f, 'index.html');
  if (!f || !existsSync(f)) { if (path !== '/favicon.ico') lost.push(path); r.writeHead(404); return r.end(); }
  r.writeHead(200, {'Content-Type': TYPES[extname(f)] || 'application/octet-stream'});
  r.end(ask && f.endsWith('.html') ? readFileSync(f, 'utf8').replace('data-host="namibridge32.ctsite.cc"', 'data-host="127.0.0.1"') : readFileSync(f));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const HOST = `http://127.0.0.1:${server.address().port}`;
const b = await browser();
const go = async (p, path) => { await p.call('Page.navigate', {url: HOST + path}); await sleep(150); await p.until('document.readyState==="complete"'); await p.run('document.fonts.ready.then(()=>true)'); };

// Addresses here have to be there, those of the repository in the repository.
async function leads(links, name) {
  for (const href of links) {
    const u = new URL(href), repo = /^\/ctsite\/NamiBridge32\/(?:blob|tree)\/main\/(.+)$/.exec(u.pathname);
    if (u.origin === HOST) {
      const s = await fetch(u); ok(s.ok, `${name}: ${href}`);
      if (u.hash) ok(new RegExp(` id="${u.hash.slice(1)}"`).test(await s.text()), `${name}: ${href}`);
    } else if (repo) ok(existsSync(join(ROOT, repo[1])), `${name}: ${href} isn't in the repository`);
    else ok(u.protocol === 'https:', `${name}: ${href}`);
  }
}

const PAY = [...readFileSync(join(ROOT, '.github/FUNDING.yml'), 'utf8').matchAll(/https:\S+/g)].map(m => m[0]);     // the same as GitHub's button
const LANGS = {'': ['en', 'en-US'], 'zh-TW/': ['zh-Hant', 'zh-TW']};
try {
  for (const [dir, [code, lang]] of Object.entries(LANGS)) {
    const t = T[code];
    for (const state of Object.keys(STATES)) {
      for (const page of ['', 'install/', 'privacy/']) {
        const f = join(tmp, state, dir, page, 'index.html');
        if (existsSync(f)) balanced(readFileSync(f, 'utf8'), `${state}/${dir}${page}`);
      }
    }

    // The narrowest once more with wide letters: every system has its own font.
    for (const [dark, width, font] of [...[320, 390, 768, 1000, 1280].flatMap(w => [[false, w], [true, w]]), [false, 320, 'Verdana, "DejaVu Sans"']]) {
      const p = await b.page({width, height: 844, dark, lang}), name = `${dir || 'en/'} ${width} ${dark ? 'dark' : 'light'}${font ? ' ' + font : ''}`;
      await go(p, `/none/${dir}`);
      if (font) await p.run(`document.body.style.fontFamily=${JSON.stringify(font)};1`);
      await p.run('document.querySelectorAll("img").forEach(i=>i.loading="eager")');
      await p.until('[...document.images].every(i=>i.complete)');
      const r = await p.run(`(()=>{const W=document.documentElement.clientWidth,seen=e=>e.getClientRects().length;
        const say=document.querySelector('.say').getBoundingClientRect(),end=document.querySelector('.rel').getBoundingClientRect().bottom,art=document.querySelector('.art svg').getBoundingClientRect();
        return {lang:document.documentElement.lang,title:document.title,wide:document.documentElement.scrollWidth-W,
        out:[...document.querySelectorAll('main *,footer *,header *')].filter(e=>!e.closest('svg,.art,thead')&&seen(e)&&(e.getBoundingClientRect().right>W+1||e.getBoundingClientRect().left<-1)).map(e=>e.tagName+'.'+e.className),
        heads:[...document.querySelectorAll('h1,h2,h3')].map(h=>+h.tagName[1]),
        ids:[...document.querySelectorAll('[id]')].map(e=>e.id),refs:[...document.querySelectorAll('[aria-labelledby]')].map(e=>e.getAttribute('aria-labelledby')),
        imgs:[...document.images].map(i=>({src:i.currentSrc,alt:i.getAttribute('alt'),in:!!i.closest('.shot'),w:i.naturalWidth,size:i.hasAttribute('width')&&i.hasAttribute('height')})),
        foreign:performance.getEntriesByType('resource').map(e=>e.name).filter(u=>!u.startsWith(location.origin)),
        mast:document.querySelector('.mast').offsetHeight,links:[...document.querySelectorAll('a')].map(a=>({href:a.href,text:a.textContent.trim(),h:seen(a)?a.getBoundingClientRect().height:99,btn:a.matches('.btn,nav a')})),
        gh:(g=>({href:g.href,right:Math.round(W-g.getBoundingClientRect().right),last:g===[...document.querySelectorAll('.mast a')].at(-1),say:g.getAttribute('aria-label')}))(document.querySelector('.mast .gh')),
        kin:[...document.querySelectorAll('#family .grid>div')].map(d=>({name:d.querySelector('h3').textContent,img:d.querySelector('img').currentSrc,href:[...d.querySelectorAll('a')].map(a=>a.href).join(),h:d.querySelector('a').getBoundingClientRect().height,top:d.getBoundingClientRect().top})),
        late:[...document.querySelectorAll('main>section')].slice(-3).map(s=>s.id).join(),
        pay:[...document.querySelectorAll('#support a')].map(a=>a.href),low:document.getElementById('support')===document.querySelector('main').lastElementChild,phone:document.querySelector('.phone').offsetHeight,demo:document.querySelector('#demo a.btn').href,
        over:${width > 820}&&end>art.top+art.height*.8?1:0,font:document.fonts.check('20px "Nami Title"')}})()`);
      ok(r.mast < 90 && !r.over, `${name}: the top runs into itself (${r.mast} px, ${r.over})`);
      ok(r.lang.startsWith(lang.slice(0, 2)) && r.title === t.title, `${name}: language and title`);
      ok(r.wide <= 0 && !r.out.length, `${name}: ${r.wide} px too wide, ${r.out}`);
      ok(r.heads[0] === 1 && r.heads.filter(h => h === 1).length === 1 && r.heads.every((h, i) => !i || h <= r.heads[i - 1] + 1), `${name}: headings ${r.heads}`);
      ok(new Set(r.ids).size === r.ids.length && r.refs.every(x => r.ids.includes(x)), `${name}: ids`);
      ok(r.imgs.every(i => i.w && i.size && i.alt !== null && (!i.in || i.alt.length > 20)), `${name}: pictures ${JSON.stringify(r.imgs.filter(i => !i.w || !i.alt))}`);
      ok(r.imgs.filter(i => i.in).every(i => i.src.includes(dark || i.src.includes('/map-') ? '-dark' : '-light')), `${name}: pictures of the other theme`);
      ok(!r.foreign.length, `${name}: asks ${r.foreign}`);
      ok(r.font, `${name}: the headline font`);
      ok(r.gh.href === 'https://github.com/ctsite/NamiBridge32' && r.gh.last && r.gh.say.includes('GitHub') && r.gh.right <= Math.max(24, (width - 1120) / 2 + 1), `${name}: the project at the upper right ${JSON.stringify(r.gh)}`);
      ok(r.low && PAY.every(u => r.pay.some(a => a.startsWith(u))), `${name}: ways to support it at the end: ${r.pay}`);
      ok(r.late === 'docs,family,support' && r.kin.map(k => k.href).join() === ['kazebridge32', 'zigrouter'].map(s => `https://${s}.ctsite.cc/${dir}`).join()
        && r.kin.every(k => k.img.includes(`/family/${k.name.toLowerCase()}.svg`) && k.h >= 44) && (r.kin[0].top === r.kin[1].top) === (width > 820), `${name}: the sister projects after everything else ${r.late} ${JSON.stringify(r.kin)}`);
      ok(r.demo === `${HOST}/none/demo/?l=${code}` && (r.phone > 0) === (width > 820), `${name}: the demo ${r.demo}, ${r.phone} px`);
      ok(r.links.every(l => l.text && (!l.btn || l.h >= 44)), `${name}: a link without words, or a small button`);
      if (width === 320) await leads(r.links.map(l => l.href), name);
      if (shots && (width === 390 || width === 1280)) await p.shot(join(shots, `site-${lang}-${width}-${dark ? 'dark' : 'light'}.png`), true);
      ok(!p.errors.length, `${name}: ${p.errors}`);
      await p.close();
    }

    // The privacy page, to which the bridge's page and the question lead.
    const ui = JSON.parse(readFileSync(join(ROOT, `i18n/ui/${code}.json`), 'utf8'));
    ok(ui['us.url'] === `https://namibridge32.ctsite.cc/${dir}privacy/`, `the bridge's page leads to ${ui['us.url']}`);
    for (const [width, dark] of [[320, true], [390, false], [1280, false], [1280, true]]) {
      const p = await b.page({width, dark, lang}), name = `${dir}privacy/ ${width}`; await go(p, `/none/${dir}privacy/`);
      const r = await p.run(`(()=>{const W=document.documentElement.clientWidth;return {title:document.title,wide:document.documentElement.scrollWidth-W,heads:[...document.querySelectorAll('h1,h2,h3')].map(h=>+h.tagName[1]).join(''),
        ids:['bridge','statistics','website'].filter(i=>!document.getElementById(i)),raw:/[{}]|\\*|\0/.exec(document.querySelector('main').innerText)?.[0],other:document.querySelector('a[data-lang]').href,links:[...document.querySelectorAll('a')].map(a=>a.href),
        says:[${JSON.stringify(ui['us.what'])},${JSON.stringify(ui['us.sw'])},${JSON.stringify(ui['us.yes'])},'14','Cloudflare','_ga'].filter(x=>!document.querySelector('main').innerText.includes(x)),foreign:performance.getEntriesByType('resource').map(e=>e.name).filter(u=>!u.startsWith(location.origin))}})()`);
      ok(r.title === t.pv_title && r.wide <= 0 && r.heads === '12322' && !r.ids.length && !r.raw && !r.says.length && !r.foreign.length, `${name}: ${JSON.stringify({...r, links: 0})}`);
      ok(r.other === `${HOST}/none/${dir ? '' : 'zh-TW/'}privacy/`, `${name}: the other language is ${r.other}`);
      if (width === 320) await leads(r.links, name);
      if (shots) await p.shot(join(shots, `site-${lang}-privacy-${width}-${dark ? 'dark' : 'light'}.png`), true);
      ok(!p.errors.length, `${name}: ${p.errors}`); await p.close();
    }

    // The question about Google Analytics. Google is played here.
    for (const [width, dark] of [[320, true], [390, false], [1280, false]]) {
      const p = await b.page({width, dark, lang, height: 700}), name = `${dir || 'en/'} the question ${width}`, asked = [];
      await p.serve('https://www.googletagmanager.com', u => { asked.push(u); return {body: ''}; });
      const seen = () => p.run(`({bar:!!document.querySelector('.consent'),track:typeof window.nbTrack,said:[...(window.dataLayer||[])].map(a=>[...a]).filter(a=>a[0]!=='js'),kept:localStorage.getItem('nb-analytics'),cookie:document.cookie,off:window['ga-disable-G-4CPXP3PELD'],focus:document.activeElement?.textContent})`);
      const answer = v => p.run(`document.querySelector('[data-consent=${v}]').click()`);
      await go(p, `/ask/${dir}`);
      let r = await seen();
      ok(r.bar && !r.said.length && r.track === 'undefined' && !r.kept && !r.cookie && !asked.length, `${name}: nothing before the answer ${JSON.stringify(r)}`);
      const bar = await p.run(`(async()=>{const c=document.querySelector('.consent'),r=c.getBoundingClientRect(),bs=[...c.querySelectorAll('button')].map(b=>b.getBoundingClientRect());document.documentElement.style.scrollBehavior='auto';scrollTo(0,1e6);await new Promise(f=>setTimeout(f,150));
        const end=document.querySelector('.foot').lastElementChild.getBoundingClientRect().bottom;const at=c.getBoundingClientRect().top;scrollTo(0,0);
        return {in:r.left>=0&&r.right<=innerWidth&&r.bottom<=innerHeight,same:Math.abs(bs[0].width-bs[1].width)<1,h:Math.min(...bs.map(b=>b.height)),clear:end<=at,share:r.height/innerHeight,first:document.querySelector('.skip').nextElementSibling===c,href:c.querySelector('a').href}})()`);
      ok(bar.in && bar.same && bar.h >= 44 && bar.clear && bar.first && bar.share < .42 && bar.href === `${HOST}/ask/${dir}privacy/#website`, `${name}: ${JSON.stringify(bar)}`);
      if (shots) await p.shot(join(shots, `site-${lang}-question-${width}.png`));
      await answer('denied'); r = await seen();
      ok(!r.bar && r.kept === 'denied' && r.track === 'undefined' && !asked.length, `${name}: a no ${JSON.stringify(r)}`);
      await go(p, `/ask/${dir}privacy/`); r = await seen(); ok(!r.bar && !asked.length, `${name}: a no is kept`);
      // Asked again from the page's foot, and allowed.
      await p.run(`document.querySelector('.foot [data-consent-reset]').click()`); r = await seen(); ok(r.bar && !r.kept && r.focus === t.ga_no, `${name}: asked again ${JSON.stringify(r)}`);
      await answer('granted'); r = await seen();
      ok(!r.bar && r.kept === 'granted' && r.focus === t.foot_analytics && asked.length === 1 && asked[0].endsWith('?id=G-4CPXP3PELD'), `${name}: a yes ${JSON.stringify(r)} ${asked}`);
      ok(JSON.stringify(r.said) === JSON.stringify([['consent', 'default', {analytics_storage: 'granted', ad_storage: 'denied', ad_user_data: 'denied', ad_personalization: 'denied'}],
        ['set', {cookie_domain: '127.0.0.1', allow_google_signals: false, allow_ad_personalization_signals: false, send_page_view: false}], ['config', 'G-4CPXP3PELD'], ['event', 'page_view', {site_lang: LANGS[dir][1] === 'en-US' ? 'en' : lang, page_type: 'privacy'}]]),
        `${name}: what Google is told ${JSON.stringify(r.said)}`);
      // On the next page at once, and there what is clicked, never an address.
      await go(p, `/ask/${dir}`); ok(!(await seen()).bar && asked.length === 2, `${name}: a yes is kept`);
      const said = await p.run(`(()=>{addEventListener('click',e=>e.preventDefault());const n=dataLayer.length;
        for (const q of ['a[href$="install/"]','a.btn[href*="demo/?"]','.mast .gh','.docs a','a[href*="bobaboba"]','a[href*="paypal"]','#family .grid a','.foot a[href$="/issues"]','.foot a[href$="/releases"]','.foot a[href$="privacy/"]','a[data-lang]']) document.querySelector(q).click();
        return dataLayer.slice(n).map(a=>[...a]).map(([,name,{site_lang,page_type,...x}])=>[name,page_type,...Object.values(x)].join(' '))})()`);
      ok(said.join() === ['install', 'demo', 'github', 'docs', 'boba', 'paypal', 'family kazebridge32', 'issues', 'releases'].map(x => 'link_click home ' + x).concat(`lang_switch home ${dir ? 'en' : 'zh-TW'}`).join(), `${name}: ${said}`);
      // A changed mind: Google's cookies go, and nothing more is said.
      await p.run(`document.cookie='_ga=GA1.1.1;path=/;domain=127.0.0.1';document.cookie='_ga_4CPXP3PELD=x;path=/;domain=127.0.0.1';document.cookie='other=1;path=/';document.querySelector('.foot [data-consent-reset]').click()`);
      r = await seen(); ok(r.bar && r.track === 'undefined' && r.off === true && !r.kept && r.cookie === 'other=1' && r.said.at(-1).join().startsWith('consent,update'), `${name}: taken back ${JSON.stringify(r)}`);
      // Answered in another tab.
      await p.run(`localStorage.setItem('nb-analytics','granted');dispatchEvent(new StorageEvent('storage',{key:'nb-analytics'}))`); r = await seen(); ok(!r.bar && r.track === 'function' && r.off === false, `${name}: a yes elsewhere`);
      await p.run(`localStorage.setItem('nb-analytics','denied');dispatchEvent(new StorageEvent('storage',{key:'nb-analytics'}))`); r = await seen(); ok(!r.bar && r.track === 'undefined' && r.off === true, `${name}: a no elsewhere`);
      ok(!p.errors.length, `${name}: ${p.errors}`); await p.close();
    }
    { // The demo, which counts once however often it begins anew.
      const p = await b.page({width: 1280, lang}); await p.serve('https://www.googletagmanager.com', () => ({body: ''}));
      await go(p, `/ask/${dir}`); await p.run(`document.querySelector('[data-consent=granted]').click();document.querySelector('.phone').scrollIntoView()`);
      const poke = `(()=>{const w=document.querySelector('.phone iframe').contentWindow;if(!w.document.querySelector('#app .scr'))return false;w.document.body.dispatchEvent(new w.PointerEvent('pointerdown',{bubbles:true}));return true})()`;
      const used = `dataLayer.filter(a=>a[1]==='demo_use').length`;
      await p.until(poke, 'the demo'); await p.run(`document.querySelector('[data-reset]').click()`); await sleep(200); await p.until(poke, 'the demo again');
      ok(await p.run(used) === 1, `the demo counts ${await p.run(used)} times`); await p.close();
    }

    // What it says of releases, and where "Install" leads.
    for (const [state, args] of Object.entries(STATES)) {
      const p = await b.page({width: 390, lang}); await go(p, `/${state}/${dir}`);
      const rel = await p.run('document.querySelector(".rel").innerText+" "+(document.querySelector(".rel a")?.href||"")');
      const want = state === 'none' ? ['#building'] : state === 'beta' ? ['1.2.0-beta.3', '/releases/tag/1.2.0-beta.3'] : ['1.1.0', '/releases/tag/1.1.0'];
      ok(want.every(w => rel.includes(w)), `${state}: ${rel}`);
      await p.run('document.querySelector(".act .btn").click()'); await sleep(300); await p.until('document.readyState==="complete"');
      const h = await p.run('document.querySelector("h1").innerText+" "+location.pathname+" "+document.body.innerHTML.includes("1.2.0-beta.3")');
      ok(args.includes('--version') ? h.startsWith('The installer') : h.startsWith(t.in_h1) && h.endsWith(String(state === 'beta')), `${state}: install says ${h}`);
      ok(!args.includes('--version') ? h.includes(`/${state}/${dir}install/`) : h.includes(`/${state}/install/`), `${state}: install is at ${h}`);
      ok(await p.run('document.documentElement.scrollWidth<=document.documentElement.clientWidth'), `${state}: install is too wide`);
      await leads(await p.run('[...document.querySelectorAll("a")].map(a=>a.href)'), `${state}: install`);
      if (shots) await p.shot(join(shots, `site-${lang}-install-${state}.png`));
      await p.close();
    }

    // The keys of the drawing, by hand, by the keyboard, and without motion.
    for (const calm of [false, true]) {
      const p = await b.page({width: 1280, lang, calm}); await go(p, `/none/${dir}`);
      const say = '[...document.querySelectorAll(".key")].map(k=>k.getAttribute("role")+k.getAttribute("aria-checked")+k.getAttribute("aria-label")).join()';
      ok(await p.run(say) === t.keys.map((k, i) => 'switch' + !i + k).join(), 'the keys say what they are');
      await p.run('document.querySelector("[data-key=\\"2\\"]").dispatchEvent(new MouseEvent("click",{bubbles:true}))');
      await p.until('document.querySelector("[data-lamp=\\"2\\"].on")', 'the lamp');
      ok(await p.run('document.querySelector("[role=status]").textContent') === t.art_on.replace('{name}', t.keys[1]), 'it is told');
      await p.run('document.querySelector("[data-key=\\"1\\"]").focus()');
      for (const type of ['keyDown', 'keyUp']) await p.call('Input.dispatchKeyEvent', {type, key: ' ', code: 'Space', text: type === 'keyDown' ? ' ' : undefined, windowsVirtualKeyCode: 32});
      await p.until('!document.querySelector("[data-lamp=\\"1\\"].on")', 'the first lamp to go out');
      ok(await p.run('scrollY') === 0, 'the space bar presses the key only');
      ok(!await p.run('document.querySelectorAll(".pulse:not([hidden])").length'), 'nothing is left behind');
      ok(!p.errors.length, String(p.errors)); await p.close();
    }
  }

  for (const [lang, to] of [['en-GB,zh-TW', ''], ['de-DE,zh-HK,en', 'zh-TW/'], ['zh-CN', ''], ['fr', '']]) {
    const p = await b.page({lang}); await go(p, '/none/?a=1#map'); await sleep(300);
    ok(await p.run('location.pathname+location.search+location.hash') === `/none/${to}?a=1#map`, `a browser in ${lang}`); await p.close();
  }

  // The language of the browser counts once; what somebody picks stays.
  const p = await b.page({lang: 'zh-TW'}); await go(p, '/none/'); await sleep(300);
  ok(await p.run('location.pathname') === '/none/zh-TW/', 'the first visit goes to Chinese');
  await p.run('document.querySelector("a[data-lang]").click()'); await sleep(500);
  ok(await p.run('location.pathname') === '/none/', 'English stays when it is picked');
  await go(p, '/none/'); await sleep(300);
  ok(await p.run('location.pathname') === '/none/', 'also the next time'); await p.close();

  ok(!lost.length, 'not there: ' + lost);
  const map = readFileSync(join(tmp, 'none/sitemap.xml'), 'utf8');
  ok((map.match(/<loc>/g) || []).length === 4 && map.includes('<loc>https://namibridge32.ctsite.cc/zh-TW/privacy/</loc>'), 'the privacy pages are in the site map');
  // Without an ID the site asks nothing.
  const none = execFileSync('python3', ['-B', '-c', `import sys; sys.path.insert(0, ${JSON.stringify(join(ROOT, 'tools'))}); import build_site as b; b.GA_ID = ""; print("".join(b.pages({}).values()))`], {encoding: 'utf8'});
  ok(!/analytics\.js|consent|G-[A-Z0-9]{8}/.test(none) && none.includes('id="statistics"'), 'a site without analytics');
  for (const dir of Object.keys(LANGS)) {
    const s = readFileSync(join(tmp, 'none', dir, 'index.html'), 'utf8'), base = 'https://namibridge32.ctsite.cc/';
    ok(s.includes(`<link rel="canonical" href="${base}${dir}">`) && map.includes(`<loc>${base}${dir}</loc>`), 'its own address');
    const og = new RegExp(`og:image" content="${base}([^"?]+)`).exec(s)[1], j = readFileSync(join(tmp, 'none', og));
    let i = 2; while (![0xC0, 0xC2].includes(j[i + 1])) i += 2 + j.readUInt16BE(i + 2);
    ok(j.readUInt16BE(i + 7) === 1200 && j.readUInt16BE(i + 5) === 630, 'the size of the picture for links');
  }
  console.log(`the website: ${checks} checks`);
} catch (e) {
  console.error('FAILED: ' + e.message); process.exitCode = 1;
} finally { await b.end(); server.close(); }
process.exit();
