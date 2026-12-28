// SPDX-License-Identifier: GPL-3.0-or-later
//
// The web installer in a headless Chrome:
//
//     node test/web/test_installer.mjs [--shots folder] [one of FLOWS…]
//     node test/web/test_installer.mjs --qemu [--pace] [one of QEMUS…]
//
// The first has a pretended adapter and a pretended esptool-js, for every
// screen and everything that goes wrong. The second has the real esptool-js
// write the emulator's build into Espressif's QEMU and start it from there
// (ESP-IDF's environment, and tools/build.sh for the emulator and both boards first). The adapter is
// pretended in both: what real wires, drivers and power supplies add isn't
// in here. And QEMU's ESP32 doesn't run the second generation of the program
// that esptool puts into the chip, not from esptool itself either, so there it
// gets the first one, out of ESP-IDF's esptool. QEMU takes what is sent no faster
// than the line's 115200, two minutes for the whole file as on a board, so the
// line is made faster behind the page's back; --pace leaves it as it is.

import {execFileSync, spawn} from 'node:child_process';
import {createHash} from 'node:crypto';
import {existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {createServer as web} from 'node:http';
import {connect, createServer} from 'node:net';
import {homedir, tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';
import relay from '../../relay/usage/worker.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..'), TOOLS = join(ROOT, 'tools');
const args = process.argv.slice(2), QEMU = args.includes('--qemu'), PACE = args.includes('--pace'), at = args.indexOf('--shots'), SHOTS = at >= 0 ? args.splice(at, 2)[1] : null;
if (SHOTS) mkdirSync(SHOTS, {recursive: true});
const BUILDS = process.env.NB_BUILD_ROOT || join(homedir(), 'esp/build/namibridge32');
const tmp = mkdtempSync(join(tmpdir(), 'nami-installer-')), site = join(tmp, 'site'), kids = new Set();
process.on('exit', () => { for (const k of kids) k.kill('SIGKILL'); rmSync(tmp, {recursive: true, force: true, maxRetries: 5}); });
const VERSION = readFileSync(join(ROOT, 'version.txt'), 'utf8').trim(), MB = 1 << 20;
let checks = 0, failed = 0;
const ok = (c, what, more) => { checks++; if (!c) { failed++; console.log('FAILED: ' + what + (more === undefined ? '' : ': ' + JSON.stringify(more))); } };
const python = code => execFileSync('python3', ['-B', '-c', `import sys\nsys.path.insert(0, ${JSON.stringify(TOOLS)})\nfrom pathlib import Path\n` + code], {encoding: 'utf8'});
const freePort = () => new Promise(r => { const s = createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });

// The site, what a test puts in place of a file, and the emulated board's
// serial line: POST /line sends to it, GET /line is what it says.
async function serve(swap = {}, line = null) {
  const told = [];
  const s = web((q, r) => {
    const path = new URL(q.url, 'http://x').pathname.replace(/\/$/, '/index.html');
    if (path.startsWith('/usage/')) {
      const all = [];
      q.on('data', d => all.push(d)).on('end', () => { told.push({path, method: q.method, headers: q.headers, body: Buffer.concat(all).toString()}); r.writeHead(204); r.end(); });
      return;
    }
    if (path === '/line' && line) {
      if (q.method === 'GET') { r.writeHead(200, {'Content-Type': 'application/octet-stream'}); r.flushHeaders(); return line.listen(r); }
      const all = [];
      q.on('data', d => all.push(d)).on('end', () => { line.write(Buffer.concat(all)); r.end(); });
      return;
    }
    // The chip's own sums, from something that isn't the page's.
    if (path === '/md5') { const h = createHash('md5'); return q.on('data', d => h.update(d)).on('end', () => r.end(h.digest('hex'))); }
    let b = null;
    try { b = path in swap ? swap[path] : readFileSync(join(site, path)); } catch (e) { /* not there */ }
    r.writeHead(b === null ? 404 : 200, {'Content-Type': path.endsWith('.js') ? 'text/javascript' : path.endsWith('.html') ? 'text/html' : 'application/octet-stream', 'Cache-Control': 'no-store'});
    r.end(b || '');
  });
  await new Promise(r => s.listen(0, '127.0.0.1', r));
  return {base: 'http://localhost:' + s.address().port, swap, told, stop: () => { s.closeAllConnections(); s.close(); }};
}

// navigator.serial as Chrome has it: streams that lock, a new one after an
// error on the line, none once it is unplugged or closed.
const SERIAL = `(() => {
  const lost = n => new DOMException(n, n), serial = new EventTarget();
  class Port {
    constructor(remote) { this.remote = remote; this.connected = true; }
    getInfo() { return {}; }
    async open(o) {
      if (this.is) throw lost('InvalidStateError');
      if (!this.connected || fake.busy) throw lost('NetworkError');
      this.is = true;
      fake.opened.push(o.baudRate);
      if (this.remote) {
        this.stop = new AbortController();
        const from = (await fetch('/line', {signal: this.stop.signal})).body.getReader();
        (async () => { try { for (;;) { const {value, done} = await from.read(); if (done) break; this.rx(value); } } catch (e) {} })();
      }
    }
    get readable() { return this.is ? this.r = this.r || new ReadableStream({start: c => { this.c = c; }, cancel: () => { this.r = null; }}) : null; }
    get writable() { return this.is ? this.w = this.w || new WritableStream({write: async b => { if (!this.is) throw lost('NetworkError'); if (this.remote) await fetch('/line', {method: 'POST', body: b}); }}) : null; }
    async setSignals(s) { if (!this.is) throw lost('InvalidStateError'); fake.signals.push(s); }
    async close() {
      if (!this.is) throw lost('InvalidStateError');
      if (this.r && this.r.locked || this.w && this.w.locked) throw new TypeError('Cannot close a locked stream');
      if (this.stop) this.stop.abort();
      this.is = false; this.r = this.w = null;
    }
    rx(b) { if (this.is && this.readable) this.c.enqueue(typeof b === 'string' ? new TextEncoder().encode(b) : b); }
    error(n) { const c = this.c; this.r = null; if (c) c.error(lost(n)); }
    unplug() { this.connected = this.is = false; this.w = null; if (this.stop) this.stop.abort(); this.error('NetworkError'); this.tell('disconnect'); }
    replug() { this.connected = true; this.tell('connect'); }
    tell(what) { const e = new Event(what); Object.defineProperty(e, 'target', {value: this}); serial.dispatchEvent(e); }
  }
  serial.getPorts = async () => [fake.port];
  serial.requestPort = async () => { if (!fake.pick) throw lost('NotFoundError'); return fake.port; };
  const fake = window.fake = {pick: true, opened: [], signals: [], did: [], chip: {name: 'ESP32', rev: 3, flash: '4MB'}, Port, port: new Port(__REMOTE__)};
  Object.defineProperty(navigator, 'serial', {value: serial, configurable: true});
  window.refused = [];
  Object.defineProperty(navigator, 'clipboard', {value: {writeText: async s => { window.clip = s; }}, configurable: true});
  document.addEventListener('securitypolicyviolation', e => refused.push(e.violatedDirective + ' ' + e.blockedURI));
  // A download is told, not made.
  window.saved = [];
  const click = HTMLAnchorElement.prototype.click, make = URL.createObjectURL, hold = new Map();
  URL.createObjectURL = b => { const u = make.call(URL, b); hold.set(u, b); return u; };
  HTMLAnchorElement.prototype.click = function () {
    if (!this.download || window.realClick) return click.call(this);
    const b = hold.get(this.href), s = {name: this.download, size: b.size};
    saved.push(s);
    b.arrayBuffer().then(a => crypto.subtle.digest('SHA-256', a)).then(h => { s.sha = [...new Uint8Array(h)].map(x => x.toString(16).padStart(2, '0')).join(''); });
  };
})()`;
// The parts of esptool-js that the page uses, for a chip as fake.chip says.
const TOOL = `const fake = window.fake, nap = ms => new Promise(r => setTimeout(r, ms));
export class UnexpectedChipIdError extends Error {}
export class UnexpectedChipMagicError extends Error {}
export class Transport {
  constructor(p) { this.device = p; }
  async setRTS(s) { await this.device.setSignals({requestToSend: s}); }
  async read() { const d = fake.md5 ? fake.md5(fake.last) : fake.sums ? await (await fetch('/md5', {method: 'POST', body: fake.last})).text() : null; return Uint8Array.from(d.match(/../g), (x, i) => parseInt(x, 16) ^ (fake.chip.badCopy && !i ? 1 : 0)); }
  async disconnect() { fake.did.push('let go'); await this.device.close(); }
}
export class ESPLoader {
  constructor(o) { this.o = o; }
  async main() { await this.o.transport.device.open({baudRate: this.o.baudrate}); await this.detectChip('default_reset'); if (fake.chip.dies) throw new Error('Failed to start stub'); fake.did.push('stub'); }
  async detectChip() {
    await nap(fake.chip.slow || 30);
    if (fake.chip.silent) throw new Error('Failed to connect with the device');
    if (fake.chip.other) throw new UnexpectedChipMagicError('?');
    this.chip = {CHIP_NAME: fake.chip.name, getChipRevision: async () => fake.chip.rev, getMajorChipVersion: async () => Math.floor(fake.chip.rev), getMinorChipVersion: async () => Math.round(fake.chip.rev % 1 * 100), readMac: async () => '02:00:00:00:be:ef'};
  }
  async detectFlashSize() { return fake.chip.flash; }
  async readFlash(at, n, say) { const b = new Uint8Array(n).fill(at >> 16); if (fake.chip.ours === at) b.set(new TextEncoder().encode('namibridge32'), 80); fake.reads = (fake.reads || 0) + 1; fake.last = b; for (let i = 4096; i <= n; i += 4096) say(b.subarray(i - 4096, i), i, n); await nap(n > 4096 ? fake.nap ?? 20 : 1); return b; }
  async eraseFlash() { fake.did.push('erase'); await nap(120); }
  async writeFlash(o) {
    const f = o.fileArray[0]; fake.md5 = o.calculateMD5Hash; fake.options = {...o, fileArray: null}; fake.did.push('write ' + f.address);
    for (let i = 0; i <= 20; i++) { if (fake.chip.stopAt === i) { fake.port.unplug(); await nap(1e6); } if (fake.chip.tears) throw new Error('No serial data received.'); o.reportProgress(0, i, 20); await nap(70); }
    await nap(120);
    if (fake.chip.badMd5) throw new Error('MD5 of file does not match data in flash!');
    fake.sha = [...new Uint8Array(await crypto.subtle.digest('SHA-256', f.data))].map(x => x.toString(16).padStart(2, '0')).join('');
  }
  async after() { fake.did.push('reset'); }
}`;

const FIRST = `window.fake || ${SERIAL}`;
async function visit(b, s, hash, o = {}) {
  const p = await b.page({width: 390, height: 844, ...o});
  if (!o.bare) await p.call('Page.addScriptToEvaluateOnNewDocument', {source: FIRST.replace('__REMOTE__', !!o.remote)});
  await p.open(s.base + '/' + (hash || ''));
  p.has = (x, ms) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, x, ms);
  p.text = () => p.run('document.body.innerText');
  // A click as soon as there is something to click, and a moment for what it does.
  p.act = async (a, v) => {
    const it = `[...document.querySelectorAll('[data-a="${a}"]')].filter(e=>!e.disabled&&(${JSON.stringify(v ?? null)}===null||e.dataset.v===${JSON.stringify(v ?? null)})).pop()`;
    await p.until('!!' + it, `something to press: ${a} ${v ?? ''}`);
    await p.run(`(${it}.click(),new Promise(r=>setTimeout(r,60)))`);
  };
  p.pic = async name => { if (!SHOTS) return; await sleep(400); await p.shot(join(SHOTS, name + '.png'), true); };
  // Nothing wider than the screen, nothing refused, nothing thrown.
  p.sound = async what => {
    const wide = await p.run(`[...document.querySelectorAll('#app *')].filter(e=>{const r=e.getBoundingClientRect();return r.width&&(r.right>innerWidth+1||r.left<-1)&&!e.closest('svg')}).map(e=>e.className||e.tagName).slice(0,4)`);
    ok(!wide.length, what + ': wider than the screen', wide);
    const raw = await p.run(`(document.body.innerText.match(/\\{\\w+\\}|\\b(?:sv|pt|op|wi|bd|cp|wr|rn|dn|fl|x|sk|st|way|step|ud|rs|ub|ue)\\.[a-z]\\w*/g)||[]).filter(x=>!/^x\\.\\d/.test(x))`);
    ok(!raw.length, what + ': a key or a gap instead of a text', raw);
    const two = await p.run(`[...document.querySelectorAll('#app .b')].filter(e=>{const r=document.createRange();r.selectNodeContents(e.querySelector('span')||e);return new Set([...r.getClientRects()].map(x=>Math.round(x.top))).size>1}).map(e=>e.innerText)`);
    ok(!two.length, what + ': a button on two lines', two);
  };
  p.over = async () => {
    ok(!p.errors.length, 'errors on the page', p.errors);
    const far = await p.run(`performance.getEntriesByType('resource').map(e=>e.name).filter(u=>!u.startsWith(location.origin+'/')&&!/^(data|blob):/.test(u))`);
    ok(!far.length, 'asked somebody else', far);
    ok(o.bare || !(await p.run('refused')).length, 'the policy refused something', o.bare ? '' : await p.run('refused'));
    await p.close();
  };
  return p;
}
const LANGS = [['en-US', 'en'], ['zh-TW', 'zh']];
// Every pair of the two, side by side.
const each = (as, bs, f) => Promise.all(as.flatMap(a => bs.map(b => f(a, b))));
const facts = () => JSON.parse(/var INSTALL=(\{.*?\});\n/.exec(readFileSync(join(site, 'index.html'), 'utf8'))[1]);
// A line as the firmware's log has it.
const log = (tag, text) => `I (1234) ${tag}: ${text}\r\n`;

// The dialog for a file is the browser's; the page gets the file from here.
const PICK = `(async()=>{const c=HTMLInputElement.prototype.click;HTMLInputElement.prototype.click=function(){if(this.type!=='file')return c.call(this);const [k,n]=fake.file;fetch('/made/'+k).then(r=>r.arrayBuffer()).then(b=>{const t=new DataTransfer();t.items.add(new File([b],n));this.files=t.files;this.dispatchEvent(new Event('change'))})}})()`;

// The sister projects end the last screen, each in the language of this page.
async function kin(p, l) {
  const r = await p.run(`[...document.querySelector('.scr').lastElementChild.querySelectorAll('a')].map(a=>a.href).join()`);
  ok(r === ['kazebridge32', 'zigrouter'].map(s => `https://${s}.ctsite.cc/${l === 'zh' ? 'zh-TW/' : ''}`).join(), 'the sister projects at the very end', r);
}

const FLOWS = {
  // Out of Tasmota, with a backup and without.
  async net(b) {
    const s = await serve(), f = facts();
    await each(LANGS, [false, true], async ([lang, l], dark) => {
      const p = await visit(b, s, '', {lang, dark}), n = `net-${l}${dark ? '-dark' : ''}-`;
      await p.sound('start'); await p.pic(n + '1-start');
      ok((await p.run(`document.title`)).includes('NamiBridge32'), 'a title');
      await p.act('nav', '#zbbpro'); await p.until(`location.hash==='#zbbpro'`); await p.has('Tasmota'); await p.sound('way'); await p.pic(n + '2-way');
      await p.act('nav', '#zbbpro/save'); await p.until(`!!document.getElementById('host')`);
      ok(!(await p.text()).includes(l === 'en' ? 'come along' : '逐一重新配對'), 'its devices do come along');
      await p.type('host', 'http://192.168.7.9/up?x=1');
      ok((await p.text()).includes('python3 tasmota_backup.py save 192.168.7.9 --out old-bridge'), 'the command has the address', await p.text());
      for (const bad of ['1.2.3.4; rm -rf ~', '$(id)', 'a b', '`x`', '-x']) {
        await p.type('host', bad);
        ok(!(await p.run(`document.querySelector('code').textContent`)).includes(bad), 'nothing but an address gets into a command', bad);
      }
      ok(await p.run(`!!document.querySelector('.fe')`), 'and the page says so');
      await p.type('host', '192.168.7.9'); await p.sound('save'); await p.pic(n + '3-save');
      const kit = await p.run(`document.querySelector('a[download]').getAttribute('href')`);
      ok(kit === './kit/' + f.boards.zbbpro.kit.file, 'the kit of this board', kit);
      ok(await p.run(`(getSelection().selectAllChildren(document.querySelector('code')),getSelection().toString().trim())`) === 'python3 tasmota_backup.py save 192.168.7.9 --out old-bridge', 'a command marked by hand is one line');
      ok(await p.run(`/Menlo|mono/.test(getComputedStyle(document.querySelector('code span')).fontFamily)`), 'in letters of one width');
      await p.act('copy', 'save'); await p.until(`/Copied|已複製/.test(document.body.innerText)`, 'copied'); ok(await p.run('clip') === 'python3 tasmota_backup.py save 192.168.7.9 --out old-bridge', 'what was copied');
      await p.act('saved'); await p.until(`location.hash==='#zbbpro/put'`);
      await p.has(`python3 tasmota_backup.py install old-bridge 192.168.7.9 ${f.boards.zbbpro.image.file}`);
      await p.act('disc', 'page'); await p.until(`!!document.querySelector('a[href="http://192.168.7.9/"]')`); ok(!await p.run(`!!document.querySelector('a[href$="/up"]')`), 'not the page that Tasmota shows to its own only'); await p.sound('put'); await p.pic(n + '4-put');
      await p.act('nav', '#zbbpro/open'); await p.until(`!!document.querySelector('a[href="http://192.168.7.9/#move"]')`, 'where the devices move in');
      await p.act('disc', 'lost'); await kin(p, l); await p.sound('open'); await p.pic(n + '5-open');
      ok(await p.run(`[...document.querySelectorAll('a[target=_blank]')].every(a=>a.rel.includes('noopener'))`), 'links that open elsewhere');
      // The browser's own Back.
      await p.run('history.back()'); await p.until(`location.hash==='#zbbpro/put'`); await p.act('back'); await p.until(`location.hash==='#zbbpro/save'&&!!document.getElementById('host')`);
      ok(await p.run(`document.getElementById('host').value`) === '192.168.7.9', 'the address stays');
      // The other board, without a backup.
      await p.act('back'); await p.act('back'); await p.until(`location.hash===''`); await p.act('nav', '#zbgw03'); await sleep(60); await p.act('nav', '#zbgw03/save');
      await p.has(l === 'en' ? 'Paired devices don\'t come along' : '不會一起搬過來'); await p.pic(n + '6-save-gw03');
      await p.act('skip'); await p.until(`!!document.querySelector('.sheet')`); await p.sound('question'); await p.pic(n + '7-question');
      await p.act('skipped'); await p.until(`location.hash==='#zbgw03/put'&&!document.querySelector('.sheet')`);
      ok(await p.run(`document.querySelector('a[download]').getAttribute('href')`) === './firmware/' + f.boards.zbgw03.image.file && !(await p.text()).includes('tasmota_backup'), 'the file for it, and no tool');
      await p.pic(n + '8-put-gw03');
      await p.act('nav', '#zbgw03/open'); await sleep(80); ok(!(await p.text()).includes('namibridge-import'), 'nothing to move in');
      await p.over();
    });
    // A language once chosen stays, and a link leads right there.
    const p = await visit(b, s, '#zbbpro/wire', {lang: 'en-US'});
    await p.act('menu'); await p.run(`[...document.querySelectorAll('[data-a=lang]')].pop().click()`); await p.has('接上轉接器');
    await p.call('Page.reload'); await sleep(300); await p.has('接上轉接器'); await p.over(); s.stop();
  },
  // The whole way over the adapter.
  async wire(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), f = facts();
    await each(LANGS, [false, true], async ([lang, l], dark) => {
      const p = await visit(b, s, '#zbbpro/wire', {lang, dark}), n = `wire-${l}${dark ? '-dark' : ''}-`, copy = l === 'en';
      await p.act('disc', 'hand'); await sleep(60); ok((await p.text()).includes('write-flash --erase-all 0x0 ' + f.boards.zbbpro.factory.file), 'the command by hand');
      await p.sound('wire'); await p.pic(n + '1-wire');
      await p.run('fake.pick=false'); await p.act('pick'); await p.has(l === 'en' ? 'serial monitor' : '序列埠監看'); await p.pic(n + '2-none');
      await p.run('fake.pick=true;fake.chip.slow=700'); await p.act('pick'); await p.until(`!!document.querySelector('.hero .spin')`); await p.pic(n + '3-checking');
      await p.until(`!!document.querySelector('[data-a=copyAll]')`); await p.sound('board'); await p.pic(n + '4-board');
      ok(!(await p.run('fake.did')).includes('erase'), 'nothing written yet');
      if (copy) {
        // The pretended chip's sums need the page's own MD5, which it has after a writing.
        await p.run(`fake.md5=null`);
        await p.act('copyAll'); await p.until(`document.querySelector('h1').innerText.length>0`);
      }
      if (!copy) { await p.act('writeAsk'); await p.until(`!!document.querySelector('.sheet')`); await p.pic(n + '5-question'); await p.act('write'); }
      else { await p.until(`!!document.querySelector('.hero.badc')`, 'a sum that is missing isn\'t passed over'); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`); await p.act('writeAsk'); await p.until(`!!document.querySelector('.sheet')`); await p.act('write'); }
      await p.until(`/[1-9]\\d %/.test(document.body.innerText)`, 'a share'); await p.run(`location.hash='#zbgw03'`); await sleep(120); ok(await p.run(`!document.querySelector('.opt')`), 'the browser\'s Back leads nowhere while it writes');
      await p.sound('writing'); await p.pic(n + '6-writing');
      await p.until(`!!document.querySelector('.wires .off')`, 'the wire comes off'); await p.sound('run'); await p.pic(n + '7-run');
      const did = await p.run('fake.did');
      ok(did.lastIndexOf('erase') >= 0 && did.lastIndexOf('erase') < did.lastIndexOf('write 0') && did.lastIndexOf('reset') > did.lastIndexOf('write 0'), 'erased, written, let go', did);
      ok(await p.run('fake.sha') === f.boards.zbbpro.factory.sha256, 'the whole file');
      ok((await p.run('fake.opened')).every(x => x === 115200), 'one speed', await p.run('fake.opened'));
      const o = await p.run('fake.options'); ok(o.flashSize === 'keep' && o.flashMode === 'keep' && o.flashFreq === 'keep' && o.compress === true, 'the image as it is', o);
      for (const len of [0, 1, 55, 56, 63, 64, 65, 4096, 100003]) {
        const d = Uint8Array.from({length: len}, (_, i) => i * 7 + 3 & 255);
        ok(await p.run(`fake.md5(Uint8Array.from({length:${len}},(_,i)=>i*7+3&255))`) === createHash('md5').update(d).digest('hex'), 'MD5 of ' + len);
      }
      // Off and on again. The line breaks without power, and the wire was forgotten.
      await p.until('fake.port.is'); await p.run(`fake.port.error('BreakError')`); await sleep(80);
      await p.run(`fake.port.rx('ets Jul 29 2019 12:21:46\\r\\n\\r\\nrst:0x1 (POWERON_RESET),boot:0x3 (DOWNLOAD_BOOT(UART0/UART1/SDIO_REI_REO_V2))\\r\\nwaiting for down');fake.port.rx('load\\r\\n')`);
      await p.has(l === 'en' ? 'GPIO0 is still on GND' : 'GPIO0 還接著 GND'); await p.sound('held'); await p.pic(n + '8-held');
      await p.run('fake.port.unplug()'); await p.has(l === 'en' ? 'The adapter is unplugged' : '轉接器被拔掉了'); await p.pic(n + '9-gone');
      await p.run('fake.port.replug()'); await p.until(`!document.querySelector('.alert')||!/unplugged|拔掉了/.test(document.querySelector('.alert').innerText)`);
      await p.until('fake.port.is'); await p.run(`fake.port.rx(${JSON.stringify(log('boot', `NamiBridge32 ${VERSION} on ESP32-D0WD, start 1, restart reason power`))})`);
      await p.has(l === 'en' ? `NamiBridge32 ${VERSION} Runs` : `NamiBridge32 ${VERSION} 已啟動`);
      await p.run(`fake.port.rx(${JSON.stringify(log('net', 'Setup hotspot NamiBridge32-BEEF is on'))})`); await p.has('NamiBridge32-BEEF'); await kin(p, l); await p.sound('done'); await p.pic(n + '10-done');
      await p.run(`fake.port.rx(${JSON.stringify(log('net', 'Connected to "x", address 8.8.8.8') + log('net', 'Address 192.168.7.300.1.2') + log('net', 'Address 10.1'))})`); await sleep(100);
      ok(!await p.run(`!!document.querySelector('a[href^="http://"]')`), 'only an address at home becomes a link');
      await p.run(`fake.port.rx(${JSON.stringify(log('eth', 'Address 192.168.7.20; preferred over Wi-Fi'))})`); await p.until(`!!document.querySelector('a[href="http://192.168.7.20/"]')`);
      // Again, for another bridge; and now the copy, whose sums can be made.
      await p.act('nav', '#'); await p.until(`document.querySelectorAll('.opt').length===3`); await p.until('!fake.port.is', 'the port is let go');
      if (copy) {
        await p.act('nav', '#zbgw03'); await sleep(60); await p.act('nav', '#zbgw03/wire'); await p.until(`!!document.querySelector('[data-a=pick]')`); await p.act('pick');
        await p.until(`!!document.querySelector('[data-a=copyAll]')`); await p.act('copyAll'); await p.until(`/\\d %/.test(document.body.innerText)`); await p.pic(n + '11-copying');
        await p.until(`!!document.querySelector('.alert.g')`, 'saved', 60000); await sleep(200);
        const saved = await p.run('saved'); const d = new Date(), day = [d.getFullYear(), d.getMonth() + 1, d.getDate()].map(x => String(x).padStart(2, '0')).join('-');
        ok(saved.length === 1 && saved[0].size === 4 * MB && saved[0].name === `zbgw03-BEEF-${day}.bin`, 'a copy of all of it', saved);
        await p.act('disc', 'byhand'); await p.has('esptool --chip esp32 write-flash 0x0 ' + saved[0].name); await p.sound('saved'); await p.pic(n + '12-saved');
        await p.act('write'); await p.until(`!!document.querySelector('.wires .off')`, 'the wire', 20000); await p.act('heard'); await p.has('namibridge32-…'); await p.pic(n + '13-not-heard');
        ok(await p.run('fake.sha') === f.boards.zbgw03.factory.sha256, 'this board\'s file');
      }
      await p.over();
    });
    s.stop();
  },
  // What the site may count, once somebody allowed it there: the relay takes
  // every word of it. Without that, and for a copy written back, nothing.
  async counted(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), said = () => s.told.map(x => { const v = JSON.parse(x.body); return [v.did, v.board, v.reason].join(); });
    const through = async p => {
      await p.run(`fake.chip.silent=true`); await p.act('pick'); await p.until(`!!document.querySelector('.hero.badc')`, 'no board', 20000);
      await p.run(`fake.chip.silent=false`); await p.act('pick'); await p.act('writeAsk'); await p.until(`!!document.querySelector('.sheet')`); await p.act('write');
      await p.until(`!!document.querySelector('.wires .off')`, 'written', 20000); await p.act('heard'); await sleep(100);
    };
    for (const [answer, want] of [[null, ''], ['denied', ''], ['granted', 'start,zbgw03, fail,zbgw03,noBoard start,zbgw03, done,zbgw03,']]) {
      const p = await visit(b, s, '#zbgw03/wire', {lang: 'en-US'});
      if (answer) await p.run(`localStorage.setItem('nb-analytics','${answer}')`);
      await through(p);
      ok(said().join(' ') === want, `what is told after ${answer}`, said());
      if (answer === 'granted') {
        await p.run(`location.hash='#zbgw03/rewire'`); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=copyPick]')`);
        await p.run(`fake.chip.silent=true`); await sleep(100);
      }
      await p.over();
    }
    ok(s.told.length === 4, 'a copy that goes back is nobody\'s business', said());
    const events = [], real = globalThis.fetch;
    globalThis.fetch = async (u, o) => { events.push(...JSON.parse(o.body).events); return new Response(null, {status: 204}); };
    for (const x of s.told) {
      ok(x.method === 'POST' && !x.headers.cookie && !x.headers.referer, 'nothing goes along', x.headers);
      const r = await relay.fetch(new Request('https://x.invalid' + x.path, {method: 'POST', headers: {'Content-Type': x.headers['content-type'], 'Content-Length': x.headers['content-length']}, body: x.body}),
        {GA_MEASUREMENT_ID: 'x', GA_API_SECRET: 'x'}, {waitUntil() {}});
      ok(r.status === 204, 'the relay takes it', await r.text());
    }
    globalThis.fetch = real;
    ok(events.map(e => e.name).join() === 'install_start,install_fail,install_start,install_done' && events.every(e => e.params.fw_version === VERSION && e.params.board === 'zbgw03'), 'and passes it on', events);
    s.stop();
  },
  // The board with USB: a copy first, whatever happens, and no wires.
  async usb(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), f = facts();
    ok(f.boards.mr5u.usb && !f.boards.mr5u.kit && f.boards.mr5u.chip === 'ESP32-S3', 'no kit for what never ran Tasmota', f.boards.mr5u);
    await each(LANGS, [false, true], async ([lang, l], dark) => {
      const p = await visit(b, s, '#mr5u', {lang, dark}), n = `usb-${l}${dark ? '-dark' : ''}-`;
      await p.run(`fake.sums=true;fake.nap=0;fake.chip={name:'ESP32-S3',rev:0.02,flash:'16MB'}`);
      await p.sound('way'); await p.pic(n + '1-way'); await p.act('nav', '#mr5u/wire'); await p.until(`!!document.querySelector('.wires .press')`); await p.act('disc', 'hand'); await sleep(60);
      const said = await p.text(); ok(!/GPIO0|3\.3 V/.test(said) && said.includes('esptool --chip esp32s3 write-flash --erase-all 0x0 ' + f.boards.mr5u.factory.file) && said.includes('read-flash 0 ALL mr5u.bin'), 'no wires, and by hand for this chip', said);
      await p.sound('wire'); await p.pic(n + '2-wire');
      await p.act('pick'); await p.until(`!!document.querySelector('[data-a=copyAll]')`); await p.sound('board'); await p.pic(n + '3-board');
      ok(!await p.run(`!!document.querySelector('[data-a=writeAsk],[data-a=write]')`), 'not without a copy');
      await p.act('copyAll'); await p.until(`!!document.querySelector('.alert.g')`, 'saved', 60000); await p.until('saved[0].sha');
      ok(await p.run(`saved[0].size===16*1048576&&/^mr5u-BEEF-.*\\.bin$/.test(saved[0].name)`), 'all 16 MB', await p.run('saved')); await p.sound('saved'); await p.pic(n + '4-saved');
      await p.act('write'); await p.until(`!!document.querySelector('.wires .press.off')`, 'written', 20000); await p.sound('run'); await p.pic(n + '5-run');
      ok(await p.run('fake.sha') === f.boards.mr5u.factory.sha256, 'this board\'s file');
      // Unplugged as it is told to, which is no fault here, with the button down
      // the first time. The first lines are over before the port is back.
      await p.until('fake.port.is'); await p.run('fake.port.unplug()'); await sleep(100); ok(!await p.run(`!!document.querySelector('.alert')`), 'pulling the cable is part of it');
      await p.run('fake.port.replug()'); await p.until('fake.port.is'); await p.run(`fake.port.rx('rst:0x15 (USB_UART_CHIP_RESET),boot:0x0 (DOWNLOAD(USB/UART0))\\r\\nwaiting for download\\r\\n')`);
      await p.has(l === 'en' ? 'the button was down' : '按鍵是按著的'); await p.sound('held'); await p.pic(n + '6-held');
      await p.run('fake.port.unplug();fake.port.replug()'); await p.until('fake.port.is'); await p.run(`fake.port.rx(${JSON.stringify(log('net', 'Setup hotspot NamiBridge32-BEEF is on'))})`);
      await p.has(l === 'en' ? `NamiBridge32 ${VERSION} Runs` : `NamiBridge32 ${VERSION} 已啟動`); await p.has('NamiBridge32-BEEF'); await p.sound('done'); await p.pic(n + '7-done');
      // One that has NamiBridge32 already, in either slot, needs no other copy.
      await p.act('nav', '#'); await p.run(`fake.chip.ours=0x420000;location.hash='#mr5u/wire'`); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`, 'its own version is no loss'); await p.act('back'); await p.until('!fake.port.is');
      // And the ESP32 of the others isn't taken for it.
      await p.run(`fake.chip={name:'ESP32',rev:3,flash:'4MB'}`); await p.act('pick'); await p.has(l === 'en' ? 'Go back and choose the right bridge' : '改選正確的橋接器'); await p.sound('chip');
      await p.over();
    });
    s.stop();
  },
  // The way back: over the network, and the copy written over everything.
  async undo(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), MADE = (size, at, id) => { const d = Buffer.alloc(size, 0x5a); d[at] = 0xe9; d.writeUInt16LE(id, at + 12); return d; };
    const files = {good: MADE(4 * MB, 0x1000, 0), short: MADE(4 * MB - 4096, 0x1000, 0), other: MADE(4 * MB, 0x1000, 9), noise: Buffer.alloc(4 * MB, 7), big: MADE(16 * MB, 0, 9)};
    for (const [k, d] of Object.entries(files)) s.swap['/made/' + k] = d;
    await each(LANGS, [false, true], async ([lang, l], dark) => {
      const p = await visit(b, s, '#zbbpro', {lang, dark}), n = `undo-${l}${dark ? '-dark' : ''}-`; await p.run(PICK);
      const give = async (k, name) => { await p.run(`fake.file=${JSON.stringify([k, name])}`); await p.act('copyPick'); };
      await p.act('nav', '#zbbpro/undo'); await p.until(`location.hash==='#zbbpro/undo'`); await p.sound('undo'); await p.pic(n + '1-undo');
      await p.act('nav', '#zbbpro/restore'); await p.until(`!!document.getElementById('host')`); await p.type('host', '192.168.7.9'); await p.has('python3 tasmota_backup.py back old-bridge 192.168.7.9'); await p.act('disc', 'kit'); await p.sound('restore'); await p.pic(n + '2-restore');
      await p.act('back'); await p.until(`location.hash==='#zbbpro/undo'`); await p.act('nav', '#zbbpro/rewire'); await p.until(`!!document.querySelector('.wires')`); ok(!await p.run(`!!document.querySelector('[data-v=hand]')`), 'nothing about installing'); await p.sound('rewire'); await p.pic(n + '3-wire');
      await p.act('pick'); await p.until(`!!document.querySelector('[data-a=copyPick]')`); await p.sound('board'); await p.pic(n + '4-board');
      // What isn't a copy of this kind of board.
      await give('short', 'a.bin'); await p.has(l === 'en' ? 'A copy of this board has 4 MB' : '應該是 4 MB'); await give('big', 'a.bin'); await p.has('16 MB'); await p.pic(n + '5-size');
      for (const k of ['other', 'noise']) { await give(k, 'a.bin'); await p.has(l === 'en' ? 'isn\'t a copy of such a board' : '不是這種板子的備份'); }
      ok(!await p.run(`!!document.querySelector('.sheet')`) && !(await p.run('fake.did')).includes('erase'), 'and nothing is erased'); await p.sound('refused');
      await give('good', 'zbbpro-CAFE-2026-12-26.bin'); await p.has(l === 'en' ? 'from another bridge' : '另一台橋接器'); await p.sound('question'); await p.pic(n + '6-question'); await p.act('close');
      await p.until(`!document.querySelector('.sheet')`); await give('good', 'zbbpro-BEEF-2026-12-26.bin'); await p.until(`!!document.querySelector('.sheet')`); ok(!(await p.text()).includes(l === 'en' ? 'from another bridge' : '另一台橋接器'), 'its own');
      await p.act('undo'); await p.until(`/[1-9]\\d %/.test(document.body.innerText)`, 'a share'); await p.sound('writing'); await p.pic(n + '7-writing');
      await p.until(`!!document.querySelector('.hero.okc')`, 'the end', 20000); await p.sound('undone'); await p.pic(n + '8-undone');
      ok(await p.run('fake.sha') === createHash('sha256').update(files.good).digest('hex'), 'written as it was'); ok(await p.run('!fake.port.is'), 'the port is free');
      await p.over();
    });
    // Halfway, and with the other board.
    const p = await visit(b, s, '#mr5u/rewire'); await p.run(PICK); await p.run(`fake.sums=true;fake.chip={name:'ESP32-S3',rev:0.02,flash:'16MB',badMd5:true};fake.file=['big','x.bin']`);
    await p.act('pick'); await p.act('copyPick'); await p.until(`!!document.querySelector('.sheet')`); await p.act('undo'); await p.has('The Copy Isn\'t Back Yet', 20000); await p.has('Another USB cable may help'); await p.sound('halfway'); await p.pic('undo-halfway');
    await p.run('fake.chip.badMd5=false'); await p.act('pick'); await p.act('copyPick'); await p.until(`!!document.querySelector('.sheet')`); await p.act('undo'); await p.has('Leave the button alone', 20000);
    ok(await p.run('fake.sha') === createHash('sha256').update(files.big).digest('hex'), 'all 16 MB'); p.errors.length = 0; await p.over(); s.stop();
  },
  // Everything that goes wrong, and what is said about it.
  async wrong(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), f = facts();
    const p = await visit(b, s, '#zbbpro/wire'), chip = async o => { await p.run(`fake.chip={name:'ESP32',rev:3,flash:'4MB',...${JSON.stringify(o)}};fake.did=[];fake.sha=null`); };
    const fails = async (o, says, pic) => { await chip(o); await p.act('pick'); await p.has(says); ok(!(await p.run('fake.did')).some(x => /erase|write/.test(x)), 'nothing written: ' + says); ok(!await p.run('fake.port.is'), 'the port is free again'); await p.sound(says); if (pic) await p.pic('wrong-' + pic); };
    await fails({silent: true}, 'The board doesn\'t answer', 'silent');
    await fails({name: 'ESP8266'}, 'has an ESP8266, and the Sonoff Zigbee Bridge Pro has an ESP32', 'chip'); ok(!await p.run(`!!document.querySelector('ol.steps')`), 'no wires to check for another chip'); ok(!(await p.run('fake.did')).includes('stub'), 'no program goes into it');
    await fails({other: true}, 'a chip NamiBridge32 can\'t run on');
    await fails({rev: 1}, 'revision 1', 'revision');
    await fails({flash: '2MB'}, 'only 2 MB');
    await fails({flash: undefined, silent: false, ...{flash: ''}}, 'flash doesn\'t answer');
    await chip({dies: true}); await p.act('pick'); await p.has('answered and then stopped'); ok(!await p.run('fake.port.is'), 'the port is free after that, too');
    await p.run('fake.busy=true'); await fails({}, 'Another program', 'busy'); await p.run('fake.busy=false');
    // The page's files: gone, or of another build. Each board's is fetched once.
    const other = await visit(b, s, '#zbgw03/wire'), path = '/firmware/' + f.boards.zbgw03.factory.file;
    s.swap[path] = null; await other.act('pick'); await other.has('couldn\'t be downloaded');
    const wrong = readFileSync(join(site, path)); wrong[70000] ^= 1; s.swap[path] = wrong; await other.act('pick'); await other.has('isn\'t the one that belongs to this page');
    delete s.swap[path]; await other.run('fake.chip.rev=1'); await other.act('pick'); await other.until(`!!document.querySelector('[data-a=copyAll]')`, 'an older chip will do for this board'); await other.over();
    // Halfway. Then the board doesn't start, and the page says so.
    const half = async (o, says, pic) => { await chip(o); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`); await p.act('writeAsk'); await sleep(80); await p.act('write'); await p.has(says, 20000); await p.has('Isn\'t Finished'); await p.pic('wrong-' + pic); };
    await half({stopAt: 9}, 'The adapter was unplugged', 'unplugged'); await p.run('fake.port.connected=true');
    await half({badMd5: true}, 'isn\'t what was sent', 'verify');
    await half({tears: true}, 'Writing stopped', 'torn');
    // A copy that isn't right is none.
    await chip({badCopy: true}); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=copyAll]')`); await p.act('copyAll'); await p.has('none was saved'); ok(!(await p.run('saved')).length, 'no file'); await p.pic('wrong-copy');
    // And after all that it still goes.
    await chip({}); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`); await p.act('back'); await p.until(`location.hash==='#zbbpro/wire'&&!!document.querySelector('[data-a=pick]')`); await p.until('!fake.port.is', 'Back lets go of the port');
    await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`); await p.act('writeAsk'); await sleep(80); await p.act('write'); await p.until(`!!document.querySelector('.wires .off')`, 'the end', 20000);
    ok(await p.run('fake.sha') === f.boards.zbbpro.factory.sha256, 'written in the end');
    p.errors.length = 0; await p.over(); s.stop();
  },
  // What is downloaded, as files on the disk: nothing is told here.
  async files(b) {
    const s = await serve({'/esptool-js-0.7.1/bundle.js': TOOL}), f = facts(), to = join(tmp, 'downloads'), p = await visit(b, s, '#zbbpro/save');
    mkdirSync(to); await p.call('Page.setDownloadBehavior', {behavior: 'allow', downloadPath: to});
    const come = async (name, size) => { for (let i = 0; i < 100; i++) { try { const d = readFileSync(join(to, name)); if (d.length === size) return d; } catch (e) { /* not yet */ } await sleep(100); } return null; };
    const same = (d, path) => !!d && d.equals(readFileSync(join(site, path)));
    await p.run('realClick=true;document.querySelector("a[download]").click()'); ok(same(await come(f.boards.zbbpro.kit.file, f.boards.zbbpro.kit.size), 'kit/' + f.boards.zbbpro.kit.file), 'the kit');
    await p.act('saved'); await p.act('disc', 'page'); await p.run('document.querySelector("a[download]").click()'); ok(same(await come(f.boards.zbbpro.image.file, f.boards.zbbpro.image.size), 'firmware/' + f.boards.zbbpro.image.file), 'the firmware');
    await p.run(`location.hash='#zbbpro/wire'`); await p.act('pick'); await p.until(`!!document.querySelector('[data-a=writeAsk]')`); await p.act('writeAsk'); await p.act('write'); await p.until(`!!document.querySelector('.wires .off')`, 'the end', 20000);
    await p.act('heard'); await p.act('nav', '#'); await p.run(`location.hash='#zbbpro/wire'`); await p.act('pick'); await p.act('copyAll'); await p.until(`!!document.querySelector('.alert.g')`, 'the copy', 20000);
    const want = Buffer.alloc(4 * MB); for (let i = 0; i < 64; i++) want.fill(i, i << 16, i + 1 << 16);
    const name = await p.run(`document.querySelector('.alert.g').innerText.match(/zbbpro-.*\\.bin/)[0]`), got = await come(name, want.length); ok(!!got && got.equals(want), 'the copy of the board, on the disk', name);
    await p.over(); s.stop();
  },
  // Browsers without a serial port still have everything else, on any width.
  async plain(b) {
    const s = await serve();
    await each(LANGS, [320, 1100], async ([lang, l], width) => {
      const p = await visit(b, s, '#zbgw03/wire', {lang, width, bare: true});
      await p.run(`Object.defineProperty(Navigator.prototype,'serial',{value:undefined,configurable:true});location.hash='#zbgw03'`); await sleep(100); await p.run(`location.hash='#zbgw03/wire'`); await sleep(150);
      ok(await p.run(`!document.querySelector('[data-a=pick]')&&/Chrome/.test(document.body.innerText)&&!!document.querySelector('[data-v=hand]')`), 'which browser, and by hand', await p.text());
      for (const h of ['', '#zbgw03', '#zbgw03/save', '#zbbpro/put', '#zbbpro/open', '#zbgw03/wire', '#zbbpro/undo', '#zbbpro/restore', '#zbbpro/rewire', '#mr5u', '#mr5u/wire', '#mr5u/rewire', '#mr5u/save', '#nonsense/x']) { await p.run(`location.hash=${JSON.stringify(h)}`); await sleep(120); await p.sound(`${width} ${h}`); if (h !== '#nonsense/x') await p.pic(`plain-${l}-${width}-${h.replace(/[#/]/g, '') || 'start'}`); }
      ok(await p.run(`document.querySelectorAll('.opt').length===3`), 'a link that means nothing starts at the start');
      await p.run(`location.hash='#mr5u/save'`); await sleep(120); ok(await p.run(`document.querySelectorAll('.opt').length===2&&!!document.querySelector('[data-v="#mr5u/rewire"]')`), 'there is no Tasmota to leave on the MR5U'); await p.over();
    });
    s.stop();
  }
};

// ---- The real esptool-js, and a chip in QEMU ----------------------------------------

// esptool-js with the first generation of its program for the ESP32.
function firstStub() {
  const js = readFileSync(join(site, 'esptool-js-0.7.1/bundle.js'), 'utf8');
  const old = JSON.parse(execFileSync('python3', ['-c', `import esptool, pathlib; print((pathlib.Path(esptool.__file__).parent / "targets/stub_flasher/1/esp32.json").read_text())`], {encoding: 'utf8'}));
  const text = /=(\d+),(\w+)="[^"]+",\w+=1074429952,/.exec(js)[2], all = new RegExp(`=\\{entry:\\w+,text:${text},[^{}]*\\}`, 'g');
  if (js.match(all).length !== 1) throw new Error('the program for the ESP32 isn\'t where it was');
  return js.replace(all, () => '=' + JSON.stringify(old));
}
// A board of its own for each test: noise is everywhere in its flash, as on a
// bridge that was used. on(true) is with the wire on GPIO0.
const NOISE = Buffer.alloc(16 * MB);
for (let i = 0, x = 1; i < NOISE.length; i++) { x = x * 1103515245 + 12345 & 0x7fffffff; NOISE[i] = x >> 16; }
async function bench(b, name, chip = 'esp32', way = chip === 'esp32' ? '#zbgw03/wire' : '#mr5u/wire') {
  const flash = join(tmp, name + '.bin'), serial = await freePort(), www = await freePort(), opcodes = new Set();
  const was = chip === 'esp32' ? NOISE.subarray(0, 4 * MB) : Buffer.from(NOISE);
  if (chip !== 'esp32') was.write('namibridge32', 0x20050); // or a copy of 16 MB would have to come first
  writeFileSync(flash, was);
  const starts = JSON.parse(python(`import emulator, json
nic = "user,model=open_eth,hostfwd=tcp:127.0.0.1:${www}-:80"
print(json.dumps([emulator.command(Path(${JSON.stringify(flash)}), ["-display", "none", "-monitor", "none", "-serial", "tcp:127.0.0.1:${serial},server=on,wait=on,nodelay=on"], nic, d, ${JSON.stringify(chip)}) for d in (False, True)]))`));
  let qemu = null, socket = null, ear = null, said = 0, asked = false, waiting = null, heard = Buffer.alloc(0);
  // Once the program in the chip has said hello: 921600 from now on. The
  // page's next command waits for that, and never sees the answer.
  const HELLO = Buffer.from('c04f484149c0', 'hex'), FASTER = Buffer.alloc(18);
  FASTER.set([0xc0, 0, 0x0f, 8]); FASTER.writeUInt32LE(921600, 9); FASTER.writeUInt32LE(115200, 13); FASTER[17] = 0xc0;
  const hurry = d => {
    if (PACE) return d;
    if (waiting) {
      heard = Buffer.concat([heard, d]);
      const from = heard.indexOf(0xc0), to = heard.indexOf(0xc0, from + 1);
      if (from < 0 || to < 0) return null;
      const more = waiting; waiting = null; const rest = heard.subarray(to + 1); heard = Buffer.alloc(0);
      setTimeout(() => more.forEach(x => socket && socket.write(x)), 50);
      return rest.length ? rest : null;
    }
    heard = Buffer.concat([heard, d]).subarray(-64);
    if (heard.includes(HELLO)) { heard = Buffer.alloc(0); waiting = []; socket.write(FASTER); }
    return d;
  };
  const line = {
    listen(r) { ear = r; r.on('close', () => { if (ear === r) ear = null; }); },
    write(d) { for (let i = 0; i + 2 < d.length; i++) if (d[i] === 0xc0 && d[i + 1] === 0) { opcodes.add(d[i + 2]); asked = d[i + 2] === 0x13; said = 0; } if (waiting) waiting.push(d); else if (socket) socket.write(d); }
  };
  const s = await serve({'/esptool-js-0.7.1/bundle.js': firstStub()}, line), p = await visit(b, s, way, {remote: true});
  const off = async () => { if (!qemu) return; const end = new Promise(r => qemu.once('exit', r)); socket.destroy(); socket = null; qemu.kill('SIGKILL'); await end; kids.delete(qemu); qemu = null; };
  const t = {
    p, s, www, opcodes, spoil: false, flash: () => readFileSync(flash),
    async on(held) {
      await off(); waiting = null; heard = Buffer.alloc(0);
      qemu = spawn(starts[+held][0], starts[+held].slice(1), {stdio: 'ignore'}); kids.add(qemu);
      for (let i = 0; !socket; i++) { socket = await new Promise(ok => { const c = connect(serial, '127.0.0.1', () => ok(c)); c.on('error', () => ok(null)); }); if (!socket) { if (i > 100) throw new Error('QEMU doesn\'t start'); await sleep(100); } }
      socket.on('error', () => {});
      socket.on('data', d => {
        if (!(d = hurry(d))) return;
        // One wrong bit in the MD5 the chip answers with, behind a start and 8 bytes of header.
        for (let i = 0; t.spoil && asked && i < d.length; i++) if (++said > 9 && ![d[i], d[i] ^ 1].some(x => [0xc0, 0xdb, 0xdc, 0xdd].includes(x))) { d[i] ^= 1; t.spoil = false; }
        if (ear) ear.write(d);
      });
    },
    // Waits for it, but not when the page says that it went wrong.
    async reach(js, what, ms = LONG) { await p.until(`!!document.querySelector('.hero.badc')||(${js})`, what, ms); if (!await p.run(js)) throw new Error(`instead of ${what}: ${await p.text()}`); },
    async found() { await t.on(true); await sleep(1500); await p.act('pick'); await t.reach(`!!document.querySelector('[data-a=writeAsk]')`, 'the chip'); },
    async write() { await p.act('writeAsk'); await sleep(100); await p.act('write'); },
    async end() { await off(); p.errors.length = 0; await p.over(); s.stop(); }
  };
  return t;
}
const LONG = PACE ? 280000 : 60000;
const since = t => Math.round((Date.now() - t) / 1000) + ' s', WRITTEN = `!!document.querySelector('.wires .off')`;
const QEMUS = {
  // The wire on GPIO0 forgotten. Then a copy of all that is there.
  async copy(b) {
    const t = await bench(b, 'copy'), p = t.p;
    await t.on(false); await sleep(1500); let from = Date.now(); await p.act('pick'); await p.has('The board doesn\'t answer', 60000); console.log('  no answer: said after ' + since(from));
    await t.found(); await p.has('4 MB'); from = Date.now(); await p.act('copyAll'); await t.reach(`!!document.querySelector('.alert.g')`, 'the copy'); console.log('  4 MB read in ' + since(from));
    await p.until('saved[0].sha'); ok(await p.run('saved[0].sha') === createHash('sha256').update(NOISE.subarray(0, 4 * MB)).digest('hex'), 'the copy is what was in the flash'); ok(t.flash().equals(NOISE.subarray(0, 4 * MB)), 'and nothing was written yet');
    await t.end();
  },
  // The adapter pulled out halfway, and the next try on the same port.
  async pulled(b) {
    const t = await bench(b, 'pulled'), p = t.p, f = facts().boards.zbgw03.factory;
    await t.found(); await t.write(); await t.reach(`parseInt((document.querySelector('.card .v')||{innerText:'0'}).innerText)>15`, 'some of it');
    await p.run('fake.port.unplug()'); await p.has('The adapter was unplugged'); await p.has('Isn\'t Finished'); await p.run('fake.port.connected=true');
    await t.found(); await t.write(); await t.reach(WRITTEN, 'the end'); ok(createHash('sha256').update(t.flash().subarray(0, f.size)).digest('hex') === f.sha256, 'whole after all');
    await t.end();
  },
  // What is read back is something else.
  async spoiled(b) {
    const t = await bench(b, 'spoiled'), p = t.p;
    await t.found(); t.spoil = true; await t.write(); await p.until(`!!document.querySelector('.hero.badc')`, 'the end', LONG); await p.has('isn\'t what was sent', 1000); ok(!t.spoil && t.opcodes.has(0x13), 'the chip was asked for its sum');
    await t.end();
  },
  // Both boards' own files, from the bootloader to the line that the page
  // listens for. Further they don't get: QEMU has neither radio nor LAN8720.
  // The SLZB-MR5U talks over its USB, which QEMU hasn't, and waits for a clock
  // that never says it is ready there: only its bootloader is seen here.
  async boards() {
    const m = JSON.parse(readFileSync(join(tmp, 'boards/manifest.json'), 'utf8'));
    await Promise.all(Object.entries(m.boards).map(async ([board, {factory}]) => {
      const flash = join(tmp, board + '.bin'), s3 = board === 'mr5u', all = Buffer.alloc((s3 ? 16 : 4) * MB, 0xff), port = await freePort();
      readFileSync(join(tmp, 'boards', factory.file)).copy(all); writeFileSync(flash, all);
      const args = JSON.parse(python(`import emulator, json
print(json.dumps(emulator.command(Path(${JSON.stringify(flash)}), ["-display", "none", "-monitor", "none", "-serial", "tcp:127.0.0.1:${port},server=on,wait=on,nodelay=on"], "none", chip="${s3 ? 'esp32s3' : 'esp32'}")))`));
      const q = spawn(args[0], args.slice(1), {stdio: 'ignore'}); kids.add(q);
      let said = '', c = null;
      for (let i = 0; !c && i < 100; i++) { await sleep(100); c = await new Promise(r => { const x = connect(port, '127.0.0.1', () => r(x)); x.on('error', () => r(null)); }); }
      if (c) c.on('data', d => { said += d; });
      const says = s3 ? 'entry 0x' : `NamiBridge32 ${VERSION} on `;
      for (let i = 0; i < 200 && !said.includes(says); i++) await sleep(100);
      ok(said.includes(says), board + ' starts from its own file', said.slice(-300));
      if (c) c.destroy(); q.kill('SIGKILL'); kids.delete(q);
    }));
  },
  // A copy goes back as it was, to the last byte.
  async back(b) {
    const t = await bench(b, 'back', 'esp32', '#zbgw03/rewire'), p = t.p, copy = Buffer.alloc(4 * MB, 0xff);
    NOISE.copy(copy, 0, 5 * MB, 5.7 * MB); NOISE.copy(copy, 3.9 * MB, 6 * MB, 6.1 * MB); copy[0x1000] = 0xe9; copy.writeUInt16LE(0, 0x100c);
    t.s.swap['/made/copy'] = copy; await p.run(PICK); await p.run(`fake.file=['copy','zbgw03-0000-2026-12-26.bin']`);
    await t.on(true); await sleep(1500); await p.act('pick'); await t.reach(`!!document.querySelector('[data-a=copyPick]')`, 'the chip');
    await p.act('copyPick'); await p.until(`!!document.querySelector('.sheet')`, 'the question'); ok(t.flash().equals(NOISE.subarray(0, 4 * MB)), 'nothing is written before the answer');
    const from = Date.now(); await p.act('undo'); await t.reach(`!!document.querySelector('.hero.okc')`, 'the end'); console.log('  a copy written back and compared in ' + since(from));
    ok(t.flash().equals(copy), 'the flash is the copy'); await t.end();
  },
  // The other chip, with its own table and 16 MB.
  async s3(b) {
    const t = await bench(b, 's3', 'esp32s3'), p = t.p, image = readFileSync(join(site, 'firmware', facts().boards.mr5u.factory.file));
    await t.found(); await p.has('16 MB'); const from = Date.now();
    await t.write(); await t.reach(`!!document.querySelector('.wires .press.off')`, 'the end'); console.log('  the S3 written and compared in ' + since(from)); await p.until('fake.port.is', 'it listens');
    const now = t.flash(); ok(now.subarray(0, image.length).equals(image), 'the S3\'s flash is the file'); ok(now.subarray(image.length).every(x => x === 255), 'and nothing is left of what was there');
    await t.on(true); await p.has('the button was down', 20000);
    await t.on(false); await p.has(`NamiBridge32 ${VERSION} Runs`, 40000); await p.until(`!!document.querySelector('a[href="http://10.0.2.15/"]')`, 'its address', 40000);
    await t.end();
  },
  // All the way to the setup page.
  async whole(b) {
    const t = await bench(b, 'whole'), p = t.p, image = readFileSync(join(site, 'firmware', facts().boards.zbgw03.factory.file));
    await t.found(); console.log('  ' + (await p.run(`document.querySelector('.card').innerText`)).replace(/\s*\n\s*/g, ' ')); const from = Date.now();
    await t.write(); await t.reach(WRITTEN, 'the end'); console.log('  erased, written and compared in ' + since(from)); await p.until('fake.port.is', 'it listens');
    const now = t.flash(); ok(now.subarray(0, image.length).equals(image), 'the flash is the file'); ok(now.subarray(image.length).every(x => x === 255), 'and nothing is left of what was there');
    // Switched on with the wire still on, then without it.
    await t.on(true); await p.has('GPIO0 is still on GND', 20000);
    await t.on(false); await p.has(`NamiBridge32 ${VERSION} Runs`, 40000); await p.until(`!!document.querySelector('a[href="http://10.0.2.15/"]')`, 'its address', 40000);
    const info = await (async () => { for (let i = 0; ; i++) { try { return await (await fetch(`http://127.0.0.1:${t.www}/api/info`)).json(); } catch (e) { if (i > 40) throw e; } await sleep(500); } })();
    ok(info.product === 'NamiBridge32' && info.version === VERSION && info.mode === 'setup', 'a new bridge, waiting to be set up', info);
    await t.end();
  }
};

if (QEMU) {
  python(`import build_installer, release, json
r, b = Path(${JSON.stringify(join(tmp, 'release'))}), Path(${JSON.stringify(BUILDS)})
release.release(["emulator", "emulator-s3"], r, b, ${JSON.stringify(VERSION)})
m = json.loads((r / "manifest.json").read_text())
m["boards"] = {"zbgw03": m["boards"]["emulator"], "mr5u": m["boards"]["emulator-s3"]}
(r / "manifest.json").write_text(json.dumps(m))
build_installer.build(r, Path(${JSON.stringify(site)}))
release.release(release.BOARDS, Path(${JSON.stringify(join(tmp, 'boards'))}), b, ${JSON.stringify(VERSION)})`);
  const bin = execFileSync('/bin/sh', ['-c', 'command -v qemu-system-xtensa || ls -d "$HOME"/.espressif/tools/qemu-xtensa/*/qemu/bin | tail -1'], {encoding: 'utf8'}).trim();
  process.env.PATH += ':' + bin;
} else {
  python(`import build_installer, release
r = Path(${JSON.stringify(join(tmp, 'release'))})
release.release(release.BOARDS, r, Path(${JSON.stringify(BUILDS)}), ${JSON.stringify(VERSION)})
build_installer.build(r, Path(${JSON.stringify(site)}))
import zipfile, subprocess
for z in Path(${JSON.stringify(site)}).glob("kit/*.zip"):
    zipfile.ZipFile(z).extractall(${JSON.stringify(join(tmp, 'kit'))})
for tool in Path(${JSON.stringify(join(tmp, 'kit'))}).glob("*/tasmota_backup.py"):
    subprocess.run(["/usr/bin/python3", "-B", tool, "save", "--help"], check=True, capture_output=True)`);
}
// Bridges look for updates elsewhere on the site (tools/pages.py), at the address
// they have in them.
{
  const m = JSON.parse(readFileSync(join(tmp, 'release/manifest.json'), 'utf8')), at = readFileSync(join(ROOT, 'components/nb_ota/Kconfig'), 'utf8').match(/default "(https:[^"]+)"/)[1];
  ok(m.source === at && at.endsWith('/firmware/release.json'), 'the address in the firmware', m.source);
  ok(!existsSync(join(site, 'firmware/release.json')), 'no list in here, where nobody asks for it');
}
const all = QEMU ? QEMUS : FLOWS, names = args.filter(a => a in all), b = await browser();
await Promise.all((names.length ? names : Object.keys(all)).map(n => all[n](b).catch(e => { failed++; console.log(`FAILED: ${n}: ${e.stack.split('\n').slice(0, 4).join('\n')}`); })));
await b.end();
console.log(`${checks} checks, ${failed} failed`);
process.exit(failed ? 1 : 0);
