#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The website's pictures and its headline font, which are committed. Needs
// Chrome, and cwebp for the pictures.
//
//   node tools/site_images.mjs --shots   the bridge's page with a made-up home
//   node tools/site_images.mjs --og      the pictures shown with a link
//   node tools/site_images.mjs --font    the characters of the headlines, from
//                                        Google Fonts
//
// Afterwards run tools/build_site.py, which stamps the files it links to.

import {execFileSync, spawn} from 'node:child_process';
import {mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import {fileURLToPath, pathToFileURL} from 'node:url';
import {brotliDecompressSync} from 'node:zlib';
import {browser, sleep} from '../test/web/browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '..'), SITE = join(ROOT, 'site/assets');
const TEXTS = JSON.parse(readFileSync(join(ROOT, 'i18n/site.json'), 'utf8'));
const LANGS = {en: 'en', 'zh-Hant': 'zh-TW'};
const PORT = +(process.env.PORT || 18377), HOME = `http://127.0.0.1:${PORT}`;
const what = process.argv.slice(2), tmp = mkdtempSync(join(tmpdir(), 'nami-site-'));
process.on('exit', () => rmSync(tmp, {recursive: true, force: true}));

async function mock() {
  const p = spawn('python3', ['-B', join(ROOT, 'tools/mock_server.py'), '--port', PORT, '--still', '--scenario', 'mode=normal,admin=declined,board=zbbpro,circuits=set,lamp=on'], {stdio: 'ignore'});
  process.on('exit', () => p.kill());
  for (let i = 0; i < 80; i++) { try { if ((await fetch(HOME + '/api/reach')).ok) return p; } catch { /* not yet */ } await sleep(250); }
  throw new Error('the mock server on port ' + PORT + ' does not answer');
}

// The mock's home mixes languages, as real ones do. A picture has one. The
// two lamps that don't answer are for tests: here they would lead the list.
const settle = names => `(async()=>{const N=${JSON.stringify(names)};
  const ask=async(m,p,b)=>{const r=await fetch(p,{method:m,headers:{'X-Nami':'1','Content-Type':'application/json'},body:b&&JSON.stringify(b)});if(!r.ok)throw new Error(m+' '+p+' '+r.status+' '+await r.text());return r.json().catch(()=>({}))};
  const lost=[];const n=x=>{if(!(x in N))lost.push(x);return N[x]};
  for(const d of (await ask('GET','/api/devices')).devices){
    if(['Coat rack spot','Shed lamp'].includes(d.name)){await ask('DELETE','/api/devices/'+d.ieee);continue}
    const eps={};d.eps.forEach(e=>{if(e.name)eps[e.id]=n(e.name)});
    await ask('PATCH','/api/devices/'+d.ieee,{name:n(d.name),...(Object.keys(eps).length?{eps}:{})})}
  const t=await ask('GET','/api/rules');t.links.forEach(l=>l.name=n(l.name));t.rules.forEach(r=>r.name=n(r.name));await ask('PUT','/api/rules',t);
  const g=await ask('GET','/api/groups');g.groups.forEach(x=>x.name=n(x.name));await ask('PUT','/api/groups',g);
  if(lost.length)throw new Error('no name for '+lost);return true})()`;

async function shots() {
  mkdirSync(join(SITE, 'img'), {recursive: true});
  const b = await browser();
  for (const [code, dir] of Object.entries(LANGS)) {
    const m = await mock(), gone = new Promise(r => m.on('exit', r));
    const first = await b.page({lang: dir});
    await first.open(HOME); await first.run(settle(TEXTS[code].pic_names)); await first.close();
    for (const dark of [false, true]) {
      const take = async (name, hash, width, height, top = 0, before) => {
        const p = await b.page({width, height: height + top, dark, lang: dir});
        await p.open(`${HOME}/${hash}`);
        await sleep(1500);
        if (before) { await p.run(before); await sleep(700); }
        const {data} = await p.call('Page.captureScreenshot', {format: 'png', clip: {x: 0, y: top + await p.run('scrollY'), width, height, scale: 1}});
        const png = join(tmp, 'a.png'), to = join(SITE, 'img', `${name}-${dir}-${dark ? 'dark' : 'light'}.webp`);
        writeFileSync(png, Buffer.from(data, 'base64'));
        execFileSync('cwebp', ['-quiet', '-q', '82', '-m', '6', '-sharp_yuv', png, '-o', to]);
        await p.close();
      };
      // From the switch whose lamps hang below it.
      await take('devices', '#devices', 390, 780, 0, `(()=>{const w=${JSON.stringify(TEXTS[code].pic_names['Hall switch'])};
        const e=[...document.querySelectorAll('#app *')].find(x=>!x.children.length&&x.textContent.trim()===w);scrollTo(0,scrollY+e.getBoundingClientRect().top-24)})()`);
      await take('triggers', '#triggers', 390, 560);
      if (dark) await take('map', '#map', 560, 620);
    }
    m.kill(); await gone;
  }
  await b.end();
}

async function og() {
  const b = await browser();
  const art = readFileSync(join(ROOT, 'site/parts/hero.svg'), 'utf8').replace(/<!--[\s\S]*?-->\s*/g, '');
  for (const [code, dir] of Object.entries(LANGS)) {
    const t = TEXTS[code], p = await b.page({width: 1200, height: 630});
    const file = join(tmp, dir + '.html');
    writeFileSync(file, `<!doctype html><html lang="${dir}"><meta charset="utf-8"><base href="${pathToFileURL(SITE)}/"><link rel="stylesheet" href="site.css">
<style>body{width:1200px;height:630px;overflow:hidden}.hero{height:630px;padding:0}.name{position:absolute;left:64px;top:52px;display:flex;gap:16px;align-items:center;font:400 34px/1 var(--title);color:#fff}
.hero h1{position:absolute;left:64px;top:138px;width:${code === 'en' ? 500 : 600}px;font-size:${code === 'en' ? 61 : 58}px!important}.art{position:absolute;left:556px;top:22px;width:640px;margin:0}</style>
<div class="hero"><p class="name"><img src="icon.svg" width="46" height="46" style="border-radius:11px">NamiBridge32</p><h1>${t.h1.replace('\n', '<br>')}</h1><div class="art">${art.replace(/\{k(\d)\}/g, (m, i) => t.keys[i - 1])}</div></div>`);
    await p.call('Page.navigate', {url: pathToFileURL(file).href});
    await p.until('document.readyState==="complete"'); await p.run('document.fonts.ready.then(()=>true)'); await sleep(300);
    await p.call('Emulation.setDeviceMetricsOverride', {width: 1200, height: 630, deviceScaleFactor: 1, mobile: false}); await sleep(200);
    const {data} = await p.call('Page.captureScreenshot', {format: 'jpeg', quality: 86});
    writeFileSync(join(SITE, `og-${dir}.jpg`), Buffer.from(data, 'base64'));
  }
  await b.end();
}

// Which characters a WOFF2 file really has: Google leaves out what the font
// lacks without a word.
function charsOf(woff2) {
  let at = 48, start = 0, cmap;
  const base128 = () => { let v = 0, b; do { b = woff2[at++]; v = v * 128 + (b & 127); } while (b & 128); return v; };
  for (let i = woff2.readUInt16BE(12); i--;) {
    const flags = woff2[at++], tag = flags & 63;
    if (tag === 63) at += 4;
    const version = flags >> 6, changed = tag === 10 || tag === 11 ? version === 0 : version !== 0;
    const whole = base128(), packed = changed ? base128() : whole;
    if (tag === 0) cmap = [start, whole];
    start += packed;
  }
  const t = brotliDecompressSync(woff2.subarray(at, at + woff2.readUInt32BE(20))).subarray(cmap[0], cmap[0] + cmap[1]), has = new Set();
  for (let i = 0; i < t.readUInt16BE(2); i++) {
    const o = t.readUInt32BE(8 + 8 * i), kind = t.readUInt16BE(o);
    if (kind === 12) for (let g = 0; g < t.readUInt32BE(o + 12); g++) for (let c = t.readUInt32BE(o + 16 + 12 * g); c <= t.readUInt32BE(o + 20 + 12 * g); c++) has.add(String.fromCodePoint(c));
    if (kind === 4) for (let g = 0, n = t.readUInt16BE(o + 6); g < n; g += 2) for (let c = t.readUInt16BE(o + 16 + n + g); c <= t.readUInt16BE(o + 14 + g) && c < 65535; c++) has.add(String.fromCharCode(c));
  }
  return has;
}

async function font() {
  const chars = new Set('NamiBridge320123456789');
  for (const t of Object.values(TEXTS)) for (const [k, v] of Object.entries(t)) if (/^h1$|_h[12]$/.test(k)) for (const c of v) if (c.trim()) chars.add(c);
  const text = [...chars].sort().join('');
  const css = await (await fetch('https://fonts.googleapis.com/css2?family=Zen+Antique&text=' + encodeURIComponent(text + ' '), {headers: {'User-Agent': 'Mozilla/5.0 AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36'}})).text();
  const urls = [...css.matchAll(/url\((https:\/\/fonts\.gstatic\.com\/[^)]+)\)/g)];
  if (urls.length !== 1) throw new Error('expected one file, got ' + urls.length);
  const got = Buffer.from(await (await fetch(urls[0][1])).arrayBuffer());
  if (got.subarray(0, 4).toString() !== 'wOF2') throw new Error('that is no font');
  const has = charsOf(got), lost = [...text].filter(c => !has.has(c));
  if (lost.length) throw new Error('Zen Antique has no ' + lost.join(' ') + ': word that headline another way');
  mkdirSync(join(SITE, 'font'), {recursive: true});
  writeFileSync(join(SITE, 'font/title.woff2'), got);
  writeFileSync(join(SITE, 'font/chars.txt'), text + '\n');
}

for (const [k, f] of Object.entries({'--font': font, '--shots': shots, '--og': og})) if (what.includes(k)) await f();
if (!what.length) console.log('node tools/site_images.mjs --font | --shots | --og');
process.exit(0);
