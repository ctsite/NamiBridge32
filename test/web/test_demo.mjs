#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website's demo: the bridge's page with the bridge of site/assets/demo.js.
//
//   node test/web/test_demo.mjs [--shots folder]

import {execFileSync} from 'node:child_process';
import {existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync} from 'node:fs';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {dirname, extname, join, normalize} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..');
const at = process.argv.indexOf('--shots'), shots = at > 0 && process.argv[at + 1];
if (shots) mkdirSync(shots, {recursive: true});
const tmp = mkdtempSync(join(tmpdir(), 'nami-demo-test-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));
execFileSync('python3', ['-B', join(ROOT, 'tools/build_site.py'), '--out', tmp], {stdio: ['ignore', 'pipe', 'inherit']});
let checks = 0;
const ok = (what, name) => { checks++; if (!what) throw new Error(name); };

const TYPES = {'.html': 'text/html', '.css': 'text/css', '.js': 'text/javascript', '.svg': 'image/svg+xml', '.webp': 'image/webp', '.png': 'image/png', '.woff2': 'font/woff2'}, asked = [];
const server = createServer((q, r) => {
  const path = new URL(q.url, 'http://x').pathname; let f = join(tmp, normalize(path));
  asked.push(path);
  if (path.endsWith('/')) f = join(f, 'index.html');
  if (!existsSync(f)) { r.writeHead(404); return r.end(); }
  r.writeHead(200, {'Content-Type': TYPES[extname(f)] || 'application/octet-stream'}); r.end(readFileSync(f));
});
await new Promise(r => server.listen(0, '127.0.0.1', r));
const HOST = `http://127.0.0.1:${server.address().port}`, b = await browser();

// What the page asks a bridge for, from its source.
const DEVICE = '00124B0000000001', LEFT = /^\/api\/(usage$|home$|home\/|thread|bluetooth\/keys|zigbee\/(repeater|near)|devices\/\w+\/(firmware|relay)|relays$)/;     // what this bridge doesn't have
const requests = readdirSync(join(ROOT, 'web/src')).filter(f => f.endsWith('.js')).flatMap(f =>
  [...readFileSync(join(ROOT, 'web/src', f), 'utf8').matchAll(/(?:api|open)\('([A-Z]+)', '(\/api\/[^'?]*)[^']*'(?: \+ [\w.()[\]]+)?(?: \+ '(\/\w+)')?/g)]
    .map(([, method, path, end]) => [method, path + (path.endsWith('drivers/') ? 'X.zb' : path.endsWith('/') ? DEVICE : '') + (end || '')])).filter(([, p]) => !LEFT.test(p));

try {
  // Each language in three browsers at once: every page, what one can do, and
  // the demo as the website shows it.
  await Promise.all([['en', 'en-US'], ['zh-Hant', 'zh-TW']].flatMap(l => ['walk', 'use', 'site'].map(part => [...l, part])).map(async ([code, lang, part]) => {
    const T = JSON.parse(readFileSync(join(ROOT, 'i18n/site.json'), 'utf8'))[code], U = JSON.parse(readFileSync(join(ROOT, `i18n/ui/${code}.json`), 'utf8')), N = T.pic_names;
    if (part !== 'site') {
    const p = await b.page({width: 390, lang, dark: code !== 'en'}), url = `${HOST}/demo/?l=${code}`;
    const has = x => p.run(`document.querySelector('.scr').innerText.includes(${JSON.stringify(x)})`), shows = (x, ms) => p.until(`document.querySelector('.scr').innerText.includes(${JSON.stringify(x)})`, `${code}: ${x}`, ms);
    const tap = s => p.run(`(()=>{const e=document.querySelector(${JSON.stringify(s)});if(!e)throw new Error(${JSON.stringify('nothing to tap: ' + s)});e.click()})()`);
    const api = (path, method = 'GET', body) => p.run(`fetch(${JSON.stringify('/api/' + path)},{method:'${method}',body:${JSON.stringify(body ? JSON.stringify(body) : undefined)}}).then(r=>r.json())`);
    const open = async hash => { await p.run(`location.hash=${JSON.stringify(hash)}`); await sleep(120); await p.until(`!document.querySelector('.sk,.skel')`, `${code}: ${hash} is loaded`); };
    await p.call('Page.navigate', {url}); await p.until(`!!document.querySelector('.tabs')`, 'the demo starts');
    await shows(U['tab.devices']);

    ok(requests.length > 60, 'the requests were found in the source: ' + requests.length);
    const unknown = await p.run(`${JSON.stringify(requests)}.filter(([m,p])=>!NB_DEMO.knows(m,p)).map(x=>x.join(' '))`);
    ok(!unknown.length, 'the demo has no answer for ' + unknown);

    // It says what it is, in the visitor's language, and leads back.
    const bar = await p.run(`(()=>{const b=document.getElementById('demo-bar'),r=b.getBoundingClientRect();return {text:b.innerText,href:b.querySelector('a').href,h:r.height,small:[...b.querySelectorAll('a,button')].filter(e=>e.getBoundingClientRect().height<44).length}})()`);
    ok(bar.text.includes(T.demo_bar) && bar.href === `${HOST}/${code === 'en' ? '' : 'zh-TW/'}#demo` && !bar.small && bar.h < 90, `${code}: the bar ${JSON.stringify(bar)}`);
    ok(await p.run('document.querySelector("meta[name=robots]").content') === 'noindex', 'not for search engines');

    const all = (await api('devices')).devices, rules = await api('rules'), groups = await api('groups');
    ok(all.length > 18 && all.every(d => Object.values(N).includes(d.name)), `${code}: the names are in one language`);
    if (part === 'walk') {     // every page, and everything in it
    const pages = ['#devices', '#groups', '#triggers', '#bridge', '#map', '#net', '#info', '#logs', '#mqtt', '#fw', '#zigbee', '#drivers', '#time', '#restarts', '#move', '#around', ...all.flatMap(d => ['#device/' + d.ieee, '#topics/' + d.ieee]),
      ...all.filter(d => d.settings).map(d => '#tuya/' + d.ieee), ...all.filter(d => d.sleepy).map(d => '#wake/' + d.ieee), ...rules.rules.map(r => '#trigger/' + r.id), ...rules.links.map(l => '#link/' + l.id), ...groups.groups.map(g => '#group/' + g.id)];
    for (const h of pages) {
      await open(h);
      const r = await p.run(`({n:document.querySelector('.scr').innerText.trim().length,wide:document.documentElement.scrollWidth-innerWidth,toast:document.querySelector('.toast').innerText,text:document.querySelector('.scr').innerText})`);
      ok(r.n > 10 && r.wide <= 0 && !r.toast && !/undefined|NaN|\{\w+\}/.test(r.text) && !r.text.includes(U.offTitle), `${code}: ${h} ${JSON.stringify(r)}`);
    }

    } else {     // the things the website tells people to try, and more
    const find = n => all.find(d => d.name === N[n]).ieee, hall = find('Hall switch'), now = async id => (await api('devices')).devices.find(d => d.ieee === id);
    const lamps = all.filter(d => d.fed && d.fed.dev === hall), key = lamps.find(l => !l.power).fed.ep, lamp = lamps.find(l => l.fed.ep === key).ieee;
    await open('#devices'); await tap(`[data-a=key][data-v="${hall}/${key}"]`);
    await p.until(`fetch('/api/devices').then(r=>r.json()).then(r=>r.devices.find(d=>d.ieee==='${lamp}').power==='off')`, 'the lamp loses its power');
    await tap(`[data-a=key][data-v="${lamp}/1"]`);
    await p.until(`fetch('/api/devices').then(r=>r.json()).then(r=>{const d=x=>r.devices.find(d=>d.ieee===x);return !d('${lamp}').power&&d('${lamp}').eps[0].values.Power===1&&d('${hall}').eps.find(e=>e.id===${key}).values.Power===1})`, 'turned on, it brings its key along', 8000);
    if (shots) await p.shot(join(shots, `demo-${code}-devices.png`));

    // One that sleeps wakes while somebody watches.
    const air = all.find(d => d.sleepy && d.eps.some(e => (e.values || {}).Temperature != null)).ieee;
    await open('#wake/' + air); await tap('[data-a=wkPick]');
    await p.until(`!document.querySelector('form[data-f=wkGo] [type=submit]').disabled`, 'one is chosen'); await tap('form[data-f=wkGo] [type=submit]');
    await p.until(`document.querySelectorAll('.talk li').length&&!document.querySelector('.talk li.its')`, 'it sleeps', 8000);
    await p.until(`!!document.querySelector('.talk li.its')&&document.querySelector('.scr').innerText.includes(${JSON.stringify(U['wk.done'])})`, 'then it wakes and answers', 16000);

    const night = rules.rules.find(r => r.name === N['Night light']).id;
    await open('#trigger/' + night); await tap('[data-a=trRun]'); await p.until(`fetch('/api/rules/status').then(r=>r.json()).then(s=>s['${night}'].last>Date.now()/1000-5)`, 'a trigger runs');
    await open('#triggers'); const on = await p.run(`fetch('/api/rules').then(r=>r.json()).then(r=>r.rules[0].on)`);
    await tap(`[data-a=trOn][data-v$="${night}"]`); await p.until(`fetch('/api/rules').then(r=>r.json()).then(r=>r.rules[0].on===${!on})`, 'a trigger is switched');

    await open('#logs'); ok(await has('NamiBridge32'), `${code}: the log`);
    ok((await p.run(`fetch('/api/logs?of=mqtt').then(r=>r.json()).then(r=>r.lines.map(l=>l.topic).join())`)).includes('SENSOR'), 'MQTT has said it');

    await open('#map'); await p.until(`!!document.querySelector('canvas')`, 'the map'); if (shots) { await sleep(900); await p.shot(join(shots, `demo-${code}-map.png`)); }
    await api('map/scan', 'POST'); ok((await api('map?live=1')).running, 'a scan of the map begins');

    // What a browser can't do is said, and nothing else happens.
    await open('#fw'); await tap('[data-a=fwCheck]'); await shows(U.fwLatest.split('{')[0].trim());
    await p.run(`(()=>{const d=new DataTransfer();d.items.add(new File(['x'],'namibridge32.bin'));const f=document.getElementById('f-bin');f.files=d.files;f.dispatchEvent(new Event('change',{bubbles:true}))})()`); await shows(T.demo_no);

    // A restart, as a bridge does it: away for a while, then back.
    await open('#bridge'); await tap('[data-a=restartAsk]'); await p.until(`!!document.querySelector('.sheet')`); await tap('.sheet [data-a=restartGo]');
    await p.until(`!document.querySelector('.tabs')`, 'it restarts'); await p.until(`!!document.querySelector('.tabs')`, 'and is back', 15000);

    // Pairing: two devices come by themselves.
    await open('#add'); await p.until(`fetch('/api/devices').then(r=>r.json()).then(r=>r.devices.length===${all.length + 2}&&r.devices.at(-1).ready)`, 'two devices join', 30000); await sleep(4000); ok((await api('devices')).devices.length === all.length + 2, 'and no more than two');
    if (shots) await p.shot(join(shots, `demo-${code}-add.png`));
    if (code === 'en') await p.until(`fetch('/api/map').then(r=>r.json()).then(m=>!m.running&&m.at>Date.now()/1000-60)`, 'the scan of the map ends', 40000);

    // Another language is the page's own switch; loading it anew begins again.
    await p.run(`document.querySelector('#demo-bar button').click()`); await sleep(300); await p.until(`!!document.querySelector('.tabs')`, 'again from the start');
    ok((await api('devices')).devices.length === all.length && (await now(lamp)).power === lamps.find(l => l.ieee === lamp).power, 'everything is as it was');
    }
    // Only what is for a bridge is caught.
    ok(await p.run(`(async()=>{const x=new XMLHttpRequest();x.open('GET','/robots.txt');const a=await new Promise(r=>{x.onload=()=>r(x.status+x.responseText);x.send()});return a+(await fetch('/robots.txt')).status})()`) === '200' + readFileSync(join(tmp, 'robots.txt'), 'utf8') + '200', 'other requests go their own way');
    ok(!p.errors.length, `${code}: ${p.errors}`);
    ok(await p.run(`performance.getEntriesByType('resource').every(e=>e.name.startsWith(location.origin))`) && !asked.some(a => a.startsWith('/api')), 'nothing leaves the browser: ' + asked.filter(a => a.startsWith('/api')));
    await p.close(); return;
    }

    // In the website it is in a frame, without the bar, and a button begins anew.
    const q = await b.page({width: 1280, height: 900, lang}); await q.call('Page.navigate', {url: `${HOST}/${code === 'en' ? '' : 'zh-TW/'}`}); await sleep(200);
    const inside = js => q.run(`(d=>${js})(document.querySelector('.phone iframe').contentDocument)`);
    ok(!await q.run(`performance.getEntriesByType('resource').some(e=>e.name.includes('/demo/'))`), 'it is loaded only when somebody comes near');
    await q.run(`document.getElementById('demo').scrollIntoView();1`); await q.until(`!!document.querySelector('.phone iframe').contentDocument.querySelector('.tabs')`, 'the frame');
    ok(await inside(`!d.getElementById('demo-bar')&&d.documentElement.lang.startsWith('${lang.slice(0, 2)}')`), `${code}: in its frame`);
    await inside(`d.querySelector('.tabs [data-v="#triggers"]').click()`); await q.until(`document.querySelector('.phone iframe').contentWindow.location.hash==='#triggers'`);
    await q.run(`document.querySelector('[data-reset]').click()`); await q.until(`(f=>f.contentWindow.location.hash===''&&!!f.contentDocument.querySelector('.tabs [data-v="#devices"][aria-current]')||f.contentWindow.location.hash==='#devices')(document.querySelector('.phone iframe'))`, 'it begins anew');
    ok(!q.errors.length, `${code}: ${q.errors}`); await q.close();
    // On a phone it opens by itself.
    const m = await b.page({width: 390, lang}); await m.call('Page.navigate', {url: `${HOST}/${code === 'en' ? '' : 'zh-TW/'}`}); await sleep(300);
    ok(await m.run(`document.querySelector('.phone').offsetHeight===0&&document.querySelector('[data-reset]').offsetHeight===0`), 'no phone in a phone');
    await m.run(`document.querySelector('#demo .btn').click()`); await m.until(`location.pathname==='/demo/'&&!!document.querySelector('.tabs')`, 'the demo'); await m.close();
  }));
  console.log(`the demo: ${checks} checks`);
} catch (e) {
  console.error('FAILED: ' + e.message); process.exitCode = 1;
} finally { await b.end(); server.close(); }
process.exit();
