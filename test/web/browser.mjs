// SPDX-License-Identifier: GPL-3.0-or-later
//
// A headless Chrome over its debugging protocol, with a profile of its own
// that is gone afterwards. Node 22 or newer; no packages.

import {spawn} from 'node:child_process';
import {mkdtempSync, rmSync, writeFileSync} from 'node:fs';
import {tmpdir} from 'node:os';
import {join} from 'node:path';

const CHROME = process.env.CHROME || '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
export const sleep = ms => new Promise(r => setTimeout(r, ms));

export async function browser() {
  const profile = mkdtempSync(join(tmpdir(), 'nami-web-'));
  const p = spawn(CHROME, ['--headless=new', '--remote-debugging-port=0', '--user-data-dir=' + profile, '--no-first-run', '--no-default-browser-check',
    '--disable-extensions', '--disable-features=IsolateSandboxedIframes', '--disable-background-networking', '--disable-renderer-backgrounding',
    '--disable-backgrounding-occluded-windows', '--disable-background-timer-throttling', '--force-device-scale-factor=1',
    // A mouse, also where the computer has none, such as at GitHub.
    '--blink-settings=primaryHoverType=2,availableHoverTypes=2,primaryPointerType=4,availablePointerTypes=4', '--hide-scrollbars', 'about:blank'], {stdio: ['ignore', 'ignore', 'pipe']});
  // A test that ends early doesn't leave its browser behind.
  process.on('exit', () => p.kill());
  const url = await new Promise((ok, no) => {
    let s = '';
    p.stderr.on('data', d => { s += d; const m = /ws:\/\/\S+/.exec(s); if (m) ok(m[0]); });
    p.on('exit', () => no(new Error('Chrome ended: ' + s.slice(-400))));
  });
  const ws = new WebSocket(url), wait = new Map(), on = [];
  await new Promise((ok, no) => { ws.onopen = ok; ws.onerror = no; });
  let n = 0;
  const call = (method, params = {}, sessionId) => new Promise((ok, no) => { wait.set(++n, {ok, no}); ws.send(JSON.stringify({id: n, method, params, sessionId})); });
  ws.onmessage = e => {
    const m = JSON.parse(e.data);
    if (m.id) { const w = wait.get(m.id); wait.delete(m.id); m.error ? w.no(new Error(m.error.message)) : w.ok(m.result); } else on.forEach(f => f(m));
  };
  return {
    async page({width = 390, height = 844, dark = false, lang = 'en-US', calm = false} = {}) {
      const ctx = await call('Target.createBrowserContext');
      const {targetId} = await call('Target.createTarget', {url: 'about:blank', browserContextId: ctx.browserContextId, newWindow: true});
      const {sessionId} = await call('Target.attachToTarget', {targetId, flatten: true});
      const c = (m, a) => call(m, a, sessionId), errors = [];
      on.push(m => {
        if (m.sessionId !== sessionId) return;
        if (m.method === 'Runtime.exceptionThrown') errors.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
        if (m.method === 'Runtime.consoleAPICalled' && m.params.type === 'error') errors.push(m.params.args.map(a => a.value).join(' '));
      });
      await c('Runtime.enable'); await c('Page.enable');
      await c('Emulation.setFocusEmulationEnabled', {enabled: true});
      await c('Emulation.setDeviceMetricsOverride', {width, height, deviceScaleFactor: 2, mobile: width < 600});
      await c('Emulation.setTouchEmulationEnabled', {enabled: width < 600});
      await c('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}, {name: 'prefers-reduced-motion', value: calm ? 'reduce' : 'no-preference'}]});
      await c('Emulation.setLocaleOverride', {locale: lang}).catch(() => {});
      await c('Emulation.setUserAgentOverride', {userAgent: 'nami-web-test', acceptLanguage: lang});
      const page = {
        errors, call: c,
        async run(js) {
          const r = await c('Runtime.evaluate', {expression: js, awaitPromise: true, returnByValue: true});
          if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
          return r.result.value;
        },
        async until(js, what, ms = 8000) {
          const end = Date.now() + ms;
          for (;;) {
            if (await page.run(js).catch(() => false)) return;
            if (Date.now() > end) throw new Error('waited for ' + (what || js) + '; the page says: ' + (await page.run('document.body.innerText').catch(() => '')).slice(0, 500));
            await sleep(80);
          }
        },
        async open(u) { await c('Page.navigate', {url: u}); await page.until('document.readyState==="complete" && !!document.querySelector("#app .scr")'); },
        async shot(file, whole) {
          const h = whole ? await page.run('Math.max(document.documentElement.scrollHeight, innerHeight)') : height;
          if (whole) { await c('Emulation.setDeviceMetricsOverride', {width, height: h, deviceScaleFactor: 1.5, mobile: width < 600}); await sleep(150); }
          const {data} = await c('Page.captureScreenshot', {format: 'png'});
          writeFileSync(file, Buffer.from(data, 'base64'));
          if (whole) await c('Emulation.setDeviceMetricsOverride', {width, height, deviceScaleFactor: 2, mobile: width < 600});
        },
        // In place of a server outside the home: answer(url, request) gives
        // {body}, or nothing where there is no connection. It may take a while.
        async serve(prefix, answer) {
          on.push(async m => {
            if (m.sessionId !== sessionId || m.method !== 'Fetch.requestPaused') return;
            const {requestId, request} = m.params, a = await answer(request.url, request);
            if (a) c('Fetch.fulfillRequest', {requestId, responseCode: a.status || 200, responseHeaders: [{name: 'Access-Control-Allow-Origin', value: '*'}, ...(a.type ? [{name: 'Content-Type', value: a.type}] : [])], body: Buffer.from(a.body).toString('base64')});
            else c('Fetch.failRequest', {requestId, errorReason: 'InternetDisconnected'});
          });
          await c('Fetch.enable', {patterns: [{urlPattern: prefix + '*'}]});
        },
        // The first button or link whose text or label contains text, once
        // there is one: the page draws a moment after what it answers to.
        async tap(text) {
          for (let i = 0; ; i++) {
            try { return await page.tapNow(text); } catch (e) { if (i > 40) throw e; }
            await sleep(80);
          }
        },
        tapNow: text => page.run(`(()=>{const w=${JSON.stringify(text)};const b=[...document.querySelectorAll('button,a,[role=switch]')].filter(e=>!e.disabled);
          const top=document.querySelector('.sheet');const all=top?b.filter(e=>top.contains(e)):b;
          const e=all.find(x=>x.innerText.trim()===w||x.getAttribute('aria-label')===w)||all.find(x=>x.innerText.includes(w)||(x.getAttribute('aria-label')||'').includes(w));
          if(!e)throw new Error('nothing to tap: '+w+' in '+all.map(x=>x.innerText.trim().replace(/\\s+/g,' ')).join(' | ').slice(0,600));e.click();return true})()`),
        type: (id, text) => page.run(`(()=>{const e=document.getElementById(${JSON.stringify(id)});e.value=${JSON.stringify(text)};e.dispatchEvent(new Event('input',{bubbles:true}));return true})()`),
        close: () => call('Target.closeTarget', {targetId})
      };
      return page;
    },
    async end() { ws.close(); p.kill(); await sleep(200); for (let i = 0; i < 10; i++) { try { rmSync(profile, {recursive: true, force: true}); break; } catch { await sleep(200); } } }
  };
}
