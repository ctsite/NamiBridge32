// SPDX-License-Identifier: GPL-3.0-or-later
//
// The page in a headless Chrome against tools/mock_server.py:
//
//     node test/web/test_page.mjs [--shots folder] [--part 1/3] [--at-once 8] [one of FLOWS…]
//
// Each flow has a page and a mock bridge of its own, so they run side by
// side: all of them at once, unless --at-once says how many a slower computer
// has room for. It checks what the page does, not what the firmware does:
// test/emulator/ has the other half.

import {spawn} from 'node:child_process';
import {mkdtempSync, readFileSync, rmSync, writeFileSync} from 'node:fs';
import {createServer} from 'node:net';
import {tmpdir} from 'node:os';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {browser, sleep} from './browser.mjs';

const ROOT = join(dirname(fileURLToPath(import.meta.url)), '../..');
const at = process.argv.indexOf('--shots'), SHOTS = at > 0 ? process.argv[at + 1] : null;
const HALL = 'FADEC000A55A1A01', LIVING = 'FADEC000A55A1A02', LAMP = 'FADEC000A55A1A04', BATH = 'FADEC000A55A1A06', STAIRS = 'FADEC000A55A1A07',
  STUDY = 'FADEC000A55A1A0A', CURTAIN = 'FADEC000A55A1A0B', GARAGE = 'FADEC000A55A1A0C', REMOTE = 'FADEC000A55A2B01', DOOR = 'FADEC000A55A2B05', LEAK = 'FADEC000A55A2B07',
  STRIP = 'FADEC000A55A3C04', CHARGER = 'FADEC000A55A4D1C';
let checks = 0, failed = 0;
const ok = (c, what, more) => { checks++; if (!c) { failed++; console.log('FAILED: ' + what + (more === undefined ? '' : ': ' + JSON.stringify(more))); } };

// From the ticked ones to what about them. A second tap that comes at once
// is taken for a double tap.
const next = async (p) => { await p.run(`document.querySelector('.sheet [data-a=pkGo]').click()`); await p.until(`!!document.querySelector('.sheet [data-a=pkSel]')`, 'what about it'); await sleep(450); };

const freePort = () => new Promise(r => { const s = createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => r(p)); }); });
// None outlives the test, however it ends.
const mocks = new Set();
process.on('exit', () => mocks.forEach(p => p.kill()));
for (const s of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(s, () => process.exit(1));
async function mock(scenario) {
  const port = await freePort();
  const p = spawn('python3', [join(ROOT, 'tools/mock_server.py'), '--still', '--port', port, '--scenario', scenario || 'mode=normal,admin=declined'], {stdio: 'ignore'});
  mocks.add(p);
  p.on('exit', () => mocks.delete(p));
  const base = 'http://127.0.0.1:' + port;
  for (let i = 0; ; i++) {
    try { if ((await fetch(base + '/')).ok) break; } catch (e) { if (i > 400) throw e; } // many start at once
    await sleep(80);
  }
  const api = async (method, path, body) => (await fetch(base + path, {method, headers: {'X-Nami': '1'}, body: body && JSON.stringify(body)})).json();
  return {base, api, get: path => api('GET', '/api/' + path), poke: d => api('POST', '/api/mock/home', d), stop: () => p.kill()};
}

// Whether the bridge may report on itself: asked once, answered by nothing but
// the two buttons, and changed on the Information page.
const statistics = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', pic = n => shot(lang, 'us-' + n), sheet = `document.querySelector('.sheet')`;
  const now = () => m.get('usage'), sc = d => m.api('POST', '/api/mock', d), esc = () => p.run(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))`);
  await m.api('PUT', '/api/lang', {lang});
  await sc({usage: 'ask'});
  // Not over the firmware page, nor over a device's.
  await p.open(m.base + '/?' + lang + '#fw');
  await sleep(700);
  ok(!await p.run(`!!${sheet}`) && (await now()).seen === false, 'not on the firmware page');
  await p.run(`location.hash='#devices'`);
  await p.until(`!!${sheet}&&!!document.querySelector('.sheet [data-a=usWhat]')`, 'asked on the first visit');
  await sleep(350);
  const said = await p.run(`${sheet}.innerText`), was = await now();
  ok(was.share === null && was.seen === true, 'which is no answer yet', was);
  ok(zh ? /使用統計/.test(said) && /Zigbee 裝置的廠牌和型號/.test(said) && /情況等/.test(said) && /不含你取的名稱/.test(said) && /隨時可以在.+關閉/.test(said) : /usage statistics/.test(said) && /maker and model of the Zigbee ones/.test(said) && /and the like/.test(said) && /No names you gave/.test(said) && /turn this off at any time/.test(said), 'what it is, in a few words', said);
  ok(/Google Analytics/.test(said) && said.length < (zh ? 240 : 560) && !await p.run(`!!document.getElementById('us-rep')`), 'where it goes, and no more than that', said.length);
  const wide = await p.run(`[...document.querySelectorAll('.sheet .row2 button')].map(b=>{const r=b.getBoundingClientRect();return [Math.round(r.width),r.bottom<=innerHeight,b.disabled]})`);
  ok(wide.length === 2 && Math.abs(wide[0][0] - wide[1][0]) <= 1 && wide.every(x => x[1] && !x[2]), 'both answers alike and in sight', wide);
  await pic('ask');
  await esc();
  await p.until(`!${sheet}&&!!document.querySelector('[data-a=usAsk]')`, 'closed, a card keeps the question');
  ok((await now()).share === null, 'closing it is no answer');
  await sleep(300);
  await pic('card');
  await p.open(m.base + '/?again' + lang + '#devices');
  await p.until(`!!document.querySelector('[data-a=usAsk]')`);
  await sleep(500);
  ok(!await p.run(`!!${sheet}`), 'it opens by itself only once');
  await act('usAsk');
  await p.until(`!!document.querySelector('.sheet [data-a=usWhat]')`);
  await act('usWhat');
  await p.until(`!!document.getElementById('us-rep')`, 'the whole report');
  const more = await p.run(`${sheet}.innerText`);
  ok(more.includes(String(was.report.devices)) && more.includes(was.report.firmware) && more.includes(was.report.models.find(x => x.via === 'zigbee').model), 'with the numbers of this bridge', more);
  ok((await p.run(`document.querySelector('.sheet a.lnk').href`)) === 'https://namibridge32.ctsite.cc/' + (zh ? 'zh-TW/' : '') + 'privacy/#statistics', 'the privacy page in its language');
  const whole = JSON.parse(await p.run(`document.getElementById('us-rep').value`));
  ok(whole.id === (zh ? '開啟分享後才會產生' : 'made when sharing is turned on') && JSON.stringify({...whole, id: null}) === JSON.stringify({...was.report}), 'to the last number', whole);
  await sleep(300);
  await pic('whole');
  // Back is where the answers are: the second of two taps isn't one.
  await p.run(`document.querySelector('[data-a=usBack]').click()`);
  await p.until(`!!document.querySelector('.sheet [data-a=usNo]')&&(document.querySelector('[data-a=usYes]').click(),true)`);
  await sleep(450);
  ok((await now()).share === null && await p.run(`!!document.querySelector('.sheet [data-a=usNo]')`), 'a double tap on Back is no answer');
  // Who hasn't answered is asked by the switch as well.
  await esc();
  await p.run(`location.hash='#info'`);
  await p.until(`!!document.getElementById('us-sw')`);
  await p.run(`document.getElementById('us-sw').click()`);
  await p.until(`!!document.querySelector('.sheet [data-a=usNo]')`, 'the switch asks first');
  ok((await now()).share === null, 'and shares nothing by itself');
  await sleep(450);
  await sc({usage_save: 'fail'});
  await act('usYes');
  await p.until(`!!document.querySelector('.sheet .fe')`, 'why it was not saved');
  ok((await now()).share === null, 'and nothing is shared');
  await sc({usage_save: 'ok'});
  await act('usNo');
  await p.until(`!${sheet}&&!document.querySelector('[data-a=usAsk]')`, 'answered, the card is gone');
  ok((await now()).share === false && (await text()).includes(zh ? '不會送出任何資料' : 'Nothing will be sent'), 'with no', await now());
  await p.run(`location.hash='#info'`);
  await p.until(`!!document.getElementById('us-sw')`, 'the switch');
  ok(await p.run(`document.getElementById('us-sw').getAttribute('aria-checked')`) === 'false', 'is off');
  await p.run(`document.getElementById('us-sw').click()`);
  await p.until(`document.getElementById('us-sw').getAttribute('aria-checked')==='true'&&!document.getElementById('us-sw').disabled`, 'on');
  const on = await now();
  ok(on.share === true && /^\d+\.\d+$/.test(on.report.id), 'with a number of its own', on);
  await p.run(`document.getElementById('us-sw').scrollIntoView({block:'center'})`);
  await pic('switch');
  await act('usWhat');
  await p.until(`!!document.getElementById('us-rep')`);
  ok((await p.run(`${sheet}.innerText`)).includes('crash_at'), 'where it crashed, explained');
  await act('close');
  await sc({usage_save: 'fail'});
  await p.run(`document.getElementById('us-sw').click()`);
  await p.until(`!!document.querySelector('.toast').textContent`, 'why it was not saved'); // until then the switch may look as if nobody had tapped it
  await p.until(`!document.getElementById('us-sw').disabled&&document.getElementById('us-sw').getAttribute('aria-checked')==='true'`, 'a switch that was not saved goes back');
  await sc({usage_save: 'ok'});
  await p.run(`document.getElementById('us-sw').click()`);
  await p.until(`document.getElementById('us-sw').getAttribute('aria-checked')==='false'&&!document.getElementById('us-sw').disabled`);
  ok((await now()).share === false && (await now()).report.id === null, 'off again, and the number is gone');
};

// The bridge helps another network, and comes back. The mock's first search
// finds that network closed, the second one two that are open.
const strengthen = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, 20000), pic = n => shot(lang, 'rp-' + n);
  const tabs = () => p.run(`[...document.querySelectorAll('.tabs button')].map(b=>b.innerText.trim()).join()`);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#zigbee');
  await act('rpAsk');
  await p.until(`!!document.querySelector('.sheet')`);
  ok(/19/.test(await p.run(`document.querySelector('.sheet').innerText`)), 'it says how many devices rest', await p.run(`document.querySelector('.sheet').innerText`));
  await pic('question');
  await act('zbSetGo');
  await has(zh ? '加入要增強的網路' : 'Join the Network to Strengthen', 'back after the restart, with what to do');
  ok(await p.run('location.hash') === '#repeater' && await tabs() === (zh ? '增強器,裝置,觸發,橋接器' : 'Repeater,Devices,Triggers,Bridge'), 'on a tab of its own, and none for groups', await tabs());
  ok(!(await text()).includes('PAN ID') && await p.run(`!!document.querySelector('.way.out .wn.slot')&&document.querySelectorAll('.steps li').length===2`), 'on no network, in two steps');
  await pic('start');
  await act('rpDo');
  await p.until(`!!document.querySelector('.wn.me.on')&&/^0:[23]\\d$/.test(document.querySelector('.wn.me').innerText)`, 'it searches, and counts');
  await pic('search');
  await has(zh ? '網路沒有開放加入' : 'The Network Isn’t Open', 'what to do about a closed one');
  await act('rpDo');
  await p.until(`document.querySelectorAll('[data-a=rpDo][data-v]').length===2`, 'two to choose from', 20000);
  await pic('choose');
  await act('rpDo', 1);
  await has(zh ? '訊號太弱' : 'The Signal Is Too Weak', 'in it, but badly');
  ok(await p.run(`!!document.querySelector('.way.weak .wn.mid')`) && /24%/.test(await p.run(`document.querySelector('.wcap').innerText`)) && (await text()).includes(zh ? '把它移近協調器' : 'Move it closer to the coordinator') &&
    (await text()).includes(zh ? '另一個裝置' : 'Another device'), 'another device is in between, and it says where to put it', await text());
  await pic('weak');
  await act('rpLeave');
  await act('rpLeaveGo');
  await has(zh ? '加入要增強的網路' : 'Join the Network to Strengthen', 'it left');
  await act('rpBack');
  await act('zbSetGo');
  await p.until(`location.hash==='#devices'&&${JSON.stringify(zh ? '裝置,群組,觸發,橋接器' : 'Devices,Groups,Triggers,Bridge')}===[...document.querySelectorAll('.tabs button')].map(b=>b.innerText.trim()).join()`, 'its own network again', 20000);
  ok((await m.get('zigbee')).repeater === false && (await m.get('devices')).state === 'online', 'with its devices');
  await p.run(`location.hash='#repeater'`);
  await p.until(`location.hash==='#devices'`, 'and the other tab is gone');
};

const toRepeater = async m => {
  await m.api('PUT', '/api/zigbee', {repeater: true});
  for (let i = 0, away = false; i < 80; i++) { // it restarts, a moment later
    const role = (await m.get('info').catch(() => ({}))).role;
    away = away || !role;
    if (away && role) break;
    await sleep(200);
  }
};

// Nothing wider than the screen, no text beyond its box, no control without a name, nothing raw.
const fits = async (p, lang, width, s) => {
  const r = await p.run(`(()=>{const w=innerWidth,out=[...document.querySelectorAll('#app *')].filter(e=>e.getBoundingClientRect().right>w+1&&!e.closest('canvas,.sea,.pills,pre,.log,.ripple')).slice(0,3).map(e=>e.tagName+'.'+e.className);
    const mute=[...document.querySelectorAll('#app button,#app a,#app input:not([type=file]),#app select')].filter(e=>!(e.innerText||'').trim()&&!e.getAttribute('aria-label')&&!e.getAttribute('aria-labelledby')&&!(e.labels&&e.labels.length)&&!e.hidden).slice(0,3).map(e=>e.outerHTML.slice(0,120));
    const key=(document.body.innerText.match(/(^|\\s)(undefined|null|NaN|\\[object Object\\]|[a-z]{1,4}\\.[A-Za-z]{2,}\\d?)(?=\\s|$)/gm)||[]).filter(x=>!/zb$|local$|bin$/.test(x));
    // Text that leaves its own box lies under what is beside it, or is cut off by the card.
    const over=[],walk=document.createTreeWalker(document.getElementById('app'),NodeFilter.SHOW_TEXT);
    for(let n;(n=walk.nextNode())&&over.length<3;){
      const e=n.parentElement,box=e.closest('.k,.v,.t1,.t2,.tx,.note,.b,.pill');if(!n.data.trim()||!box)continue;
      let cut=false;for(let a=e;a!==box.parentElement;a=a.parentElement){const c=getComputedStyle(a);cut=cut||c.overflowX!=='visible'||c.position==='absolute'}
      const g=document.createRange();g.selectNodeContents(n);const a=g.getBoundingClientRect(),b=box.getBoundingClientRect();
      if(!cut&&a.width&&b.width&&(a.right>b.right+2||a.left<b.left-2))over.push(box.className+': '+n.data)}
    return {out,mute,key,over}})()`);
  ok(!r.out.length, `${lang} ${width} ${s} is wider than the screen`, r.out);
  ok(!r.over.length, `${lang} ${width} ${s} has text beyond its box`, r.over);
  ok(!r.mute.length, lang + ' ' + s + ' has a control without a name', r.mute);
  ok(!r.key.length, lang + ' ' + s + ' shows something raw', r.key);
};

// The map of that network: who is there is told with it, under the names their
// coordinator has, and none of the bridge's own devices is in it.
const strengthMap = async (p, m, lang) => {
  const zh = lang !== 'en', w = (en, z) => zh ? z : en, text = () => p.run('document.body.innerText'), has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, 20000);
  const go = async (hash, x, why) => { await p.run(`location.hash=${JSON.stringify(hash)}`); await has(x, why); }, tab = () => p.run(`document.querySelector('.tabs [aria-current=page]').innerText.trim()`), pic = n => SHOTS && p.shot(join(SHOTS, `rpmap-${lang}-${n}.png`));
  const refused = async why => { const r = await fetch(m.base + '/api/map/scan', {method: 'POST', headers: {'X-Nami': '1', 'Content-Type': 'application/json'}, body: '{}'}); ok(!r.ok && (await r.json()).error === 'offline', why); };
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#map');
  await has(w('19 devices', '19 個裝置'), 'its own network, before');
  await toRepeater(m);
  await m.poke({rp: {state: 'no_network', error: ''}});
  // The page that stayed open knows of the change, and forgets what it had.
  await p.until(`[...document.querySelectorAll('.tabs button')].some(b=>b.innerText.trim()===${JSON.stringify(w('Repeater', '增強器'))})`, 'the other role', 20000);
  await go('#repeater', w('Join the Network to Strengthen', '加入要增強的網路'));
  await go('#map', w('Join a network first', '加入網路後'), 'no network, no map');
  await refused('nor is one drawn');
  await m.poke({rp: {state: 'online', lqi: 214, via: '0x0000', direct: true, names: {at: m.base.replace('http://', '')}}});
  await go('#repeater', w('Joined the Network', '已加入網路'));
  await p.until(`!!document.querySelector('[data-v="#map"]')`, 'the way to the map');
  await p.run(`document.querySelector('[data-v="#map"]').click()`);
  await has(w('See how this network is connected', '看看這個網路怎麼連'), 'nobody has drawn it yet');
  ok(await tab() === w('Repeater', '增強器'), 'it belongs to that tab');
  ok(!/19/.test(await p.run(`document.querySelector('.mpan').innerText`)), 'and shows nothing of its own', await text());
  const name = (await m.get('reach')).name, co = name.length > 18 ? name.slice(0, 17) + '…' : name, me = w('This one', '這台');
  await p.run(`(()=>{const c=CanvasRenderingContext2D.prototype,f=c.fillText,k=c.clearRect;window.told=[];window.last=[];window.at={};window.over=[];const both=()=>{const a=at["${co}"],b=at["${me}"];if(a&&b&&Math.abs(a[0]-b[0])<a[2]+b[2]&&Math.abs(a[1]-b[1])<13)over.push([location.hash,a,b])};c.clearRect=function(){if(last.length){told.push(last);both()}last=[];at={};return k.apply(this,arguments)};c.fillText=function(s,x,y){last.push(s);at[s]=[x,y,this.measureText(s).width/2];return f.apply(this,arguments)}})()`);
  await p.run(`document.querySelector('[data-a=mapScan]').click()`);
  await has(w('Asking device', '正在詢問第'), 'one after the other');
  await has(w('12 devices. 5 go through this one. 1 weak link. 1 didn’t answer.', '共 12 個裝置。5 個經由這台。1 條微弱的連線。1 個沒有回應。'), 'the whole of it');
  await pic('whole');
  // This one and the coordinator are named from wherever one looks.
  await sleep(900);
  const key = k => p.run(`document.getElementById('mapc').dispatchEvent(new KeyboardEvent('keydown',{key:'${k}',bubbles:true}))`), turn = async (...near) => { for (const k of near) await key(k); for (let i = 0; i < 42; i++) { await key('ArrowRight'); await sleep(20); } await sleep(300); };
  await p.run(`told=[];document.getElementById('mapc').focus()`);
  await turn();
  const views = await p.run('told');
  ok(views.length > 20 && views.every(v => v.includes(co) && v.includes(w('This one', '這台'))), 'both ends have their names in every view', [views.length, views.find(v => !v.includes(co) || !v.includes(w('This one', '這台')))]);
  // Tapped, or chosen in the list.
  const panel = async (id, ...xs) => { await p.run(`location.hash='#map/${id}'`); await p.until(`!!document.querySelector('.mpan .hdr')`, id); await sleep(150); const s = await p.run(`document.querySelector('.mpan').innerText.replace(/\\s+/g,' ')`);
    for (const x of xs) ok(s.includes(x), id + ' says ' + x, s); ok(!await p.run(`!!document.querySelector('.mpan [data-v^="#device"]')`) && !/0x0000|undefined|null/.test(s), id + ' has no page here', s); await pic(id); };
  await panel('0x3B9C', w('This one', '這台'), (await m.api('GET', '/api/info')).name || 'NamiBridge32', w('Straight to the coordinator', '直接連到協調器'), '84%', w('Through this one: ', '經由這台的裝置：'), w('and 3 more', '和另外 3 個'));
  await panel('0xA771', '0xA771', w('Battery device', '電池裝置'), w('4 steps to the coordinator', '經過 4 段到達協調器'));
  await turn('-', '-');
  await panel('0xC3D8', w('It didn’t answer when the map was drawn', '繪製時它沒有回應'));
  await turn();
  await turn('+', '+');
  await panel('0x4F2A', 'Hall ceiling light', '0x4F2A', '84%');
  await panel('bridge', name, w('Coordinator', '協調器'));
  // Its own way is the one it has now, as on its tab, whatever it was when the map was drawn.
  await m.poke({rp: {lqi: 180, via: '0x4F2A', direct: false}});
  await p.run(`location.hash='#map/0x3B9C'`);
  await has(w('2 steps to the coordinator', '經過 2 段到達協調器'), 'its way now');
  ok(/71%[^%]*Hall ceiling light/.test(await p.run(`document.querySelector('.mpan').innerText`)), 'by whom it goes now, and how well', await p.run(`document.querySelector('.mpan').innerText`));
  // One that goes by this one on the map: they don't lead to each other.
  await m.poke({rp: {via: '0xB6E0'}});
  await has(w('Straight to the coordinator', '直接連到協調器'), 'never in a circle');
  await m.poke({rp: {lqi: 214, via: '0x0000', direct: true}});
  ok(!(await p.run('over')).length, 'and never one name over the other', await p.run('over.slice(0,4)'));
  // The same without a picture; a coordinator that counts in halves isn't a weak one.
  await p.run(`location.hash='#map'`);
  await p.until(`!document.querySelector('.mpan .hdr')`);
  await p.run(`document.querySelector('[data-a=mapView][data-v=list]').click()`);
  await p.until(`!!document.querySelector('.mlist')`, 'the list');
  const rows = await p.run(`[...document.querySelectorAll('.mlist [data-v^="#map/"]')].map(e=>[e.querySelector('.t1').innerText,(e.querySelector('.sg b')||{}).innerText||''])`);
  ok(rows.length === 13 && rows.some(r => r[0] === 'Hall ceiling light' && r[1] === '84%') && rows.some(r => r[0] === '後陽台插座' && r[1] === '19%') && rows.some(r => r[0] === '0x90AE'), 'everybody, under the names there are', rows);
  const own = (await m.get('devices')).devices.map(d => d.name).filter(n => n && !rows.some(r => r[0] === n)), all = await p.run(`document.querySelector('.mlist').innerText`);
  ok(own.length > 9 && !own.some(n => all.includes(n)) && !(zh ? /橋接器/ : /the bridge\b/).test(all), 'and nothing of the bridge\'s own', all);
  await pic('list');
  await p.run(`document.querySelector('[data-a=mapView][data-v="3d"]').click()`);
  await p.run(`document.querySelector('[data-a=back]').click()`);
  await p.until(`location.hash==='#repeater'`, 'back to the tab');
  // Names come by themselves when the map is where one arrives.
  await m.poke({rp: {state: 'online', names: {at: m.base.replace('http://', '')}}});
  await p.open(m.base + '/?again' + lang + '#map');
  await p.until(`!!document.querySelector('.mpan')`);
  for (let i = 0; i < 60 && !(await m.get('zigbee')).names.count; i++) await sleep(200);
  ok((await m.get('zigbee')).names.count === 55, 'the names were read for it');
  // Another network has another map, and its own is back with its own role.
  await m.api('POST', '/api/zigbee/repeater', {do: 'leave'});
  await go('#repeater', w('Join the Network to Strengthen', '加入要增強的網路'));
  await go('#map', w('Join a network first', '加入網路後'), 'gone with the network');
  await m.poke({rp: {state: 'online'}});
  ok((await m.get('map')).at === 0, 'at the bridge as well');
  await m.api('PUT', '/api/zigbee', {on: true, repeater: false});
  for (let i = 0; i < 60 && (await m.api('GET', '/api/info').catch(() => ({}))).role !== 'coordinator'; i++) await sleep(300);
  await p.open(m.base + '/?own' + lang + '#map');
  await has(w('19 devices', '19 個裝置'), 'its own again');
  ok(!(await text()).includes(w('This one', '這台')), 'as it was');
};

// In that network: what its pages show, and what goes wrong there.
const strengthens = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, 20000), pic = n => shot(lang, 'rp-' + n);
  const go = async (hash, x, why) => { await p.run(`location.hash=${JSON.stringify(hash)}`); await p.until(`document.querySelector('.scr').dataset.k.startsWith(${JSON.stringify(hash.slice(1).split('/')[0])})`, hash); await has(x, why); };
  const tap = async v => { await p.until(`!!document.querySelector('[data-v="${v}"]')`, v); await p.run(`document.querySelector('[data-v="${v}"]').click()`); };
  // What the mock is told shows at once, not when the page looks again.
  const poke = async d => { await m.poke(d); await p.run(`document.dispatchEvent(new Event('visibilitychange'))`); }, rp = async (say, x, why) => { await poke({rp: say}); await has(x, why); };
  await m.api('PUT', '/api/lang', {lang});
  await toRepeater(m);
  await m.poke({rp: {state: 'online'}});
  await p.open(m.base + '/?' + lang);
  await has(zh ? '已加入網路' : 'Joined the Network', 'the first tab without an address');

  // As good as it gets, and a signal that isn't measured yet is no bad one.
  await rp({state: 'online', lqi: 0, via: null}, zh ? '還沒量到' : 'Not measured yet', 'nothing measured');
  ok(await p.run(`!!document.querySelector('.way.none')`) && (await text()).includes(zh ? '已加入網路' : 'Joined the Network'), 'which is no weak signal');
  await rp({state: 'online', lqi: 214, via: '0x0000', direct: true, children: 2}, '84%');
  ok(await p.run(`!!document.querySelector('.way.good')&&!document.querySelector('.wn.mid')`), 'straight to the coordinator');

  // Whether it carries messages for that network's bridge, and what comes of it.
  const line = `document.querySelector('label[for=rl-c] .t2').innerText`, says = (x, why) => p.until(`${line}.startsWith(${JSON.stringify(x)})`, why, 20000),
    lit = on => p.until(`document.getElementById('rl-c').getAttribute('aria-checked')==='${on}'&&!document.getElementById('rl-c').disabled`, 'the switch: ' + on);
  await says(zh ? '協調器還沒有選用這台' : 'The coordinator hasn’t chosen', 'nobody uses it yet');
  await poke({carrier: {key: true}});
  await says(zh ? '等待協調器連線' : 'Waiting for the coordinator', 'it has a key, and no link');
  ok(!await p.run(`!!document.querySelector('a.r[target=_blank]')`), 'nobody knows who the coordinator is');
  // Now it does: the bridge at that address is asked for its name, here the mock itself.
  await poke({carrier: {linked: true, bridge: m.base.replace('http://', '')}});
  await says(zh ? '已連上協調器，還沒用到' : 'Connected to the coordinator, not used yet', 'linked');
  await p.until(`document.querySelector('a.r[target=_blank]')?.href===${JSON.stringify(m.base + '/')}`, 'and the way to its page', 20000);
  const name = (await m.get('reach')).name;
  ok(name && await p.run(`document.querySelector('a.r[target=_blank]').innerText.includes(${JSON.stringify(name)})`), 'under its name');
  await poke({carrier: {used: 240, sent: 3, failed: 0, heard: 5}});
  await says(zh ? '已連上協調器，4 分鐘前用過' : 'Connected to the coordinator, last used 4 min ago', 'when it was used');
  await pic('good');
  await p.run(`document.getElementById('rl-c').scrollIntoView({block:'center'})`);
  await pic('carry');
  await p.run(`document.querySelector('label[for=rl-c]').click()`); // its words are part of the switch
  await lit(false);
  await says(zh ? '已關閉，訊息只走 Zigbee' : 'Off. Messages go by Zigbee only', 'switched off');
  ok((await m.get('zigbee')).carrier.on === false, 'at the bridge as well');
  await p.run(`document.getElementById('rl-c').click()`);
  await lit(true);
  ok((await m.get('zigbee')).carrier.on === true, 'and on again');

  // Whom it hears, the weakest first, and what sleeps behind it last.
  await tap('#rpnear');
  await p.until(`document.querySelectorAll('.card div.r .dv').length===8`, 'all it hears'); // the names' own card has a row as well, once they are read, which is a link
  const pct = await p.run(`[...document.querySelectorAll('.card .r .sg b')].map(b=>parseInt(b.innerText))`);
  ok(pct.length === 6 && pct.every((x, i) => !i || x >= pct[i - 1]) && await p.run(`!document.querySelector('.card .r:last-child .sg')`), 'in that order', pct);
  ok(await p.run(`document.querySelectorAll('.card .r .bdg').length===1&&document.querySelector('.bdg').closest('.r').innerText.includes(${JSON.stringify(name)})`), 'and which one it goes through');
  await pic('near');

  // What they are called: read by itself from a coordinator that is found, and
  // a tap away otherwise. The mock is that bridge as well.
  const at = m.base.replace('http://', ''), rows = `[...document.querySelectorAll('.card .r .t1')].map(e=>e.innerText)`;
  const named = async (names, more) => { await m.poke({rp: {state: 'online', lqi: 214, via: '0x0000', direct: true, children: 2, ...more, names: {at, ...names}}}); await p.run(`document.dispatchEvent(new Event('visibilitychange'))`); };
  const press = a => p.run(`document.querySelector('[data-a=${a}]').click()`), type = (id, v) => p.run(`(()=>{const e=document.getElementById('${id}');e.value=${JSON.stringify(v)};e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
  await named({});
  // The page may have read them before that already, from where the mock says at first.
  await p.until(`document.querySelector('a.r[target=_blank]')?.href===${JSON.stringify(m.base + '/')}&&${rows}.includes('Hall ceiling light')&&${rows}.includes('客廳插座')`, 'their names, without a tap', 20000);
  ok(await p.run(`${rows}.includes('0xC3D8')&&${rows}.includes(${JSON.stringify(name)})`), 'an address where there is no name', await p.run(rows));
  await has(zh ? '54 個裝置有名稱，剛剛讀取' : '54 devices have names, read just now', 'how many, and how old');
  ok(await p.run(`document.querySelector('a.r[target=_blank]').href===${JSON.stringify(m.base + '/')}`), 'and whose they are');
  await pic('near-names');
  await press('rnGo');
  await has(zh ? '正在讀取名稱' : 'Reading the names', 'once more, by hand');
  ok(await p.run(`${rows}.includes('Hall ceiling light')`), 'while those of before stay');
  await p.until(`!!document.querySelector('[data-a=rnGo]')`, 'through', 20000);
  // Not found: by hand, with the address.
  await named({how: 'hidden'});
  await has(zh ? '沒有自動找到協調器' : 'The coordinator wasn’t found', 'it isn’t found');
  ok(await p.run(`${rows}.includes('0x4F2A')`), 'and there are addresses');
  await pic('near-hidden');
  await press('rnAsk');
  await p.until(`document.activeElement.id==='rn-host'`, 'where it is');
  for (const [host, x] of [['', zh ? '無法使用這個位址' : 'This address can’t be used'], ['0.0.0.1', zh ? '另一個 Zigbee 網路' : 'another Zigbee network'], ['0.0.0.0', zh ? '沒有回應' : 'Nothing answers']]) {
    await type('rn-host', host);
    await p.run(`document.querySelector('.sheet form button[type=submit]').click()`);
    await p.until(`!!document.querySelector('.sheet .fe')&&document.querySelector('.sheet .fe').innerText.includes(${JSON.stringify(x)})`, 'what is wrong with ' + host, 20000);
  }
  await pic('near-wrong');
  await type('rn-host', 'http://' + at + '/');
  await p.run(`document.querySelector('.sheet form button[type=submit]').click()`);
  await p.until(`!document.querySelector('.sheet')&&${rows}.includes('Hall ceiling light')`, 'and there it is', 20000);
  // Locked: a password, once, and nothing is read by itself.
  await named({how: 'locked'});
  await has(zh ? '協調器設有網頁密碼' : 'The coordinator has a web password', 'it is locked');
  await press('rnAsk');
  await p.until(`document.activeElement.id==='rn-pw'&&document.getElementById('rn-host').value===${JSON.stringify(at)}`, 'only the password is missing');
  for (const pw of ['wrong', 'secret']) {
    await type('rn-pw', pw);
    await p.run(`document.querySelector('.sheet form button[type=submit]').click()`);
    await p.until(pw === 'wrong' ? `!!document.querySelector('.sheet .fe')` : `!document.querySelector('.sheet')`, pw, 20000);
  }
  ok(await p.run(`${rows}.includes('Hall ceiling light')&&!!document.querySelector('[data-a=rnAsk]')&&!document.querySelector('[data-a=rnGo]')`), 'read');
  await press('rnAsk');
  await p.until(`document.activeElement.id==='rn-pw'&&!document.activeElement.value`, 'and it would be asked for again');
  await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
  await act('back');
  await p.until(`location.hash==='#repeater'`, 'back to the tab');
  // Another device in between has its name there, and a way that is still being looked for isn’t called too weak.
  await named({}, {lqi: 61, direct: false, via: '0x1E64', online_s: 40});
  await p.until(`document.querySelector('.card .hn')?.innerText==='Landing repeater'&&document.querySelector('h1').innerText===${JSON.stringify(zh ? '已加入網路' : 'Joined the Network')}`, 'who comes next, and nothing is wrong yet', 20000);
  await rp({state: 'online', lqi: 61, direct: false, via: '0x1E64', online_s: 200}, zh ? '訊號太弱' : 'The Signal Is Too Weak', 'later it is');
  await named({}, {});
  await p.until(`!!document.querySelector('.way.good')`, 'as before', 20000);

  // The numbers behind it, and four questions to the next device.
  await tap('#rpinfo');
  await has('0x3B9C', 'its own address');
  ok(/LQI 214/.test(await text()) && /FADEC000A55A9F9C/.test(await text()) && /20 dBm/.test(await text()) && (await text()).includes(zh ? '還沒有' : 'Not yet'), 'and the rest', await text());
  await act('rpTest');
  await p.until(`document.querySelector('[data-a=rpTest]').disabled`, 'one at a time');
  await has(zh ? '4 次都有回應，平均 27 ms（18–41 ms）' : 'All 4 answered, 27 ms on average (18–41 ms)', 'how it went');
  await rp({state: 'online', silent_s: 125, rssi: -58}, zh ? '2 分鐘前' : '2 min ago', 'when the coordinator was heard');
  ok(/-58 dBm/.test(await text()), 'and how strong');
  await pic('info');
  await poke({rp: {state: 'online', mute: true}});
  await act('rpTest');
  await has(zh ? '沒有回應。把橋接器移近一點' : 'No answer. Move the bridge closer', 'nobody answered');
  await p.run(`document.execCommand=()=>{window.got=document.activeElement.value;return true}`);
  await act('rpCopy');
  const facts = await p.run('window.got');
  ok(/"lqi"/.test(facts) && !/FADEC|0x5A|127\.0|Hall|Landing|names/.test(facts), 'a report without whose network it is', facts);
  await m.poke({rp: {state: 'online', mute: false}});

  // The other tabs: what works, and what rests in one row.
  await go('#bridge', zh ? 'Zigbee 無線模組' : 'Zigbee Radio');
  ok(await p.run(`!document.querySelector('[data-v="#map"]')&&!document.querySelector('[data-v="#drivers"]')&&!document.querySelector('.r [role=switch]')`), 'no drivers or Zigbee switch, and the map is on the first tab');
  await pic('bridge');
  await go('#zigbee', 'EmberZNet');
  ok(await p.run(`!document.querySelector('[data-a=rpAsk]')&&!!document.querySelector('[data-a=zbFw]')`), 'the radio and its firmware, nothing else', await text());
  for (const gone of ['groups', 'group/1', 'drivers']) {
    await p.run(`location.hash='#${gone}'`);
    await p.until(`location.hash==='#repeater'`, gone + ' leads to the first tab');
  }
  await go('#devices', zh ? '19 個 Zigbee 裝置休息中' : '19 Zigbee devices are resting');
  ok(!/Zigbee is off|Zigbee 已關閉/.test(await text()) && await p.run(`!document.querySelector('.rest')`), 'and not that Zigbee is off');
  await pic('devices');
  await tap('#rprest');
  await p.until(`document.querySelectorAll('.rest .r').length===19`, 'which ones');
  ok(await p.run(`document.querySelector('.tabs [aria-current=page]').innerText.trim()`) === (zh ? '裝置' : 'Devices'), 'they belong to that tab');
  await pic('resting');
  await act('back');
  await p.until(`location.hash==='#devices'`);
  await go('#add', zh ? 'Zigbee 裝置要等' : 'Zigbee devices can be added once');
  ok(await p.run(`!document.querySelector('[data-a=permit]')`) && /Yeelight/.test(await text()), 'what can be added now', await text());
  await pic('add');
  await go('#triggers', zh ? '休息中的項目用到' : 'What rests uses');
  ok(await p.run(`document.querySelectorAll('.lr.idle').length===3`), 'which triggers rest');
  await pic('triggers');

  // What goes wrong, each with its way out.
  await go('#repeater', zh ? '已加入網路' : 'Joined the Network');
  await rp({state: 'no_network', error: 'removed'}, zh ? '已被移出網路' : 'Taken off the Network', 'the coordinator removed it');
  ok(await p.run(`!!document.querySelector('.way.cut .wx')&&document.querySelectorAll('.steps li').length===2&&!!document.querySelector('[data-a=rpDo]')&&!!document.querySelector('[data-a=rpBack]')`), 'join again, or be a bridge again');
  await pic('removed');
  for (const [error, x] of [['none', zh ? '找不到網路' : 'No Network Heard'], ['failed', zh ? '沒有加入成功' : 'Joining Didn’t Work']]) {
    await rp({state: 'no_network', error}, x);
    ok(await p.run(`document.querySelectorAll('.main .b, .main [data-a=rpDo]').length>0&&!!document.querySelector('[data-a=rpBack]')`), error + ': another try, or back');
  }
  await rp({state: 'no_answer', error: ''}, zh ? '無線模組沒有回應' : 'radio', 'the radio says nothing');
  await pic('silent');
  await rp({state: 'old_firmware'}, zh ? '請先更新 Zigbee' : 'Update the Zigbee radio first', 'its firmware is too old');
  ok(await p.run(`!!document.querySelector('[data-a=zbFw],[data-v="#zigbee"]')`), 'and the way to a newer one', await text());
  await pic('old');
  await rp({state: 'online', lqi: 214, via: '0x0000', direct: true}, zh ? '已加入網路' : 'Joined the Network', 'all well again');
};

// What one device sends over MQTT, triggers as the old bridge's scripts had
// them, and why the bridge started.
const scripts = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', pic = n => shot(lang, 'sc-' + n), dev = async id => (await m.get('devices')).devices.find(x => x.ieee === id);
  const submit = async () => { await p.run(`document.querySelector('.sheet button[type=submit]').click()`); await p.until(`!document.querySelector('.sheet')`, 'the sheet closes'); };
  const edit = async a => { await p.run(`document.querySelector('[data-a=tpEdit][data-v=${a}]').click()`); await p.until(`!!document.getElementById('tp-on')`); };
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#device/' + DOOR);
  await p.until(`!!document.querySelector('[data-v="#topics/${DOOR}"]')`, 'the way there, on the device');
  await pic('device');
  await p.run(`document.querySelector('[data-v="#topics/${DOOR}"]').click()`);
  await p.until(`document.querySelectorAll('[data-a=tpEdit]').length===3&&!document.body.innerText.includes('/…/')`, 'its values, and the bridge\'s topic');
  ok((await text()).split('…/Contact').length === 3 && (await text()).includes('/Front_door/SENSOR'), 'as they always were sent', await text());
  await pic('topics');
  await edit('ZoneStatusChange');
  ok(/Front_door\/Contact/.test(await text()) && (await text()).includes(zh ? '也用這個名稱' : 'has this name, too'), 'two on one topic are told');
  await p.type('tp-name', 'Door state');
  ok(await p.run(`document.querySelector('.sheet button[type=submit]').disabled`) && (await text()).includes(zh ? '不能有空格' : 'No spaces'), 'not every name can be a topic');
  await p.type('tp-name', 'State');
  await p.run(`document.getElementById('tp-keep').click()`);
  await pic('value');
  await submit();
  await p.until(`document.body.innerText.includes('…/State')`, 'under its new name');
  ok(JSON.stringify((await dev(DOOR)).mqtt) === '{"alone":{"ZoneStatusChange":{"name":"State","retain":false}}}', 'only what differs is kept', (await dev(DOOR)).mqtt);
  // From here on the list comes late, and the next change before it.
  await p.run(`(()=>{const f=window.fetch;window.fetch=function(u){const r=f.apply(this,arguments);return /\\/api\\/devices(\\?|$)/.test(String(u))?r.then(x=>new Promise(k=>setTimeout(()=>k(x),1500))):r;};})()`);
  await edit('BatteryPercentage');
  await p.run(`document.getElementById('tp-on').click()`);
  await p.until(`!document.getElementById('tp-name')`, 'nothing to name when it is not sent');
  await submit();
  await p.run(`document.getElementById('tp-all').click()`);
  await p.until(`document.getElementById('tp-all').getAttribute('aria-checked')==='true'&&!document.getElementById('tp-all').disabled`, 'the whole message is retained');
  ok(JSON.stringify((await dev(DOOR)).mqtt) === '{"alone":{"ZoneStatusChange":{"name":"State","retain":false},"BatteryPercentage":false},"retain":true}', 'and one stays out', (await dev(DOOR)).mqtt);
  await pic('changed');
  // Back to how it was leaves nothing.
  await edit('ZoneStatusChange');
  await p.type('tp-name', 'Contact');
  await p.run(`document.getElementById('tp-keep').click()`);
  await submit();
  await edit('BatteryPercentage');
  await p.run(`document.getElementById('tp-on').click()`);
  await submit();
  await p.run(`document.getElementById('tp-all').click()`);
  await p.until(`document.getElementById('tp-all').getAttribute('aria-checked')==='false'&&!document.getElementById('tp-all').disabled`);
  ok((await dev(DOOR)).mqtt === undefined, 'back to always', (await dev(DOOR)).mqtt);
  // Two of a kind.
  const [one, two] = ['FADEC000A55A2B03', 'FADEC000A55A2B04'];
  await p.run(`location.hash='#topics/${one}'`);
  await p.until(`!!document.querySelector('[data-v=Humidity]')`);
  ok(!await p.run(`!!document.querySelector('[data-a=tpLike]')`), 'they are alike');
  await edit('Humidity');
  await p.type('tp-name', 'RH');
  await submit();
  await p.until(`!!document.querySelector('[data-a=tpLike]')`, 'and then not');
  await pic('like');
  await act('tpLike');
  await p.until(`!document.querySelector('[data-a=tpLike]')`, 'both have it');
  ok((await dev(two)).mqtt.alone.Humidity.name === 'RH', 'the other one, too');
  // Any or all, and every report.
  await p.run(`location.hash='#trigger/new'`);
  const choose = async (id, label) => {
    await p.until(`!!document.querySelector('.sheet [data-a=pkTick][data-v^="${id}"]')`);
    await p.run(`document.querySelector('.sheet [data-a=pkTick][data-v^="${id}"]').click()`);
    await sleep(100);
    await next(p);
    await p.run(`[...document.querySelectorAll('[data-a=pkSel]')].find(e=>e.innerText.includes(${JSON.stringify(label)})).click()`);
  };
  await choose(one, zh ? '溫度高於' : 'Temperature above');
  await p.run(`document.getElementById('pk-each').click()`);
  await pic('each');
  await submit();
  ok((await text()).includes(zh ? '（每次回報）' : '(every report)') && !await p.run(`!!document.querySelector('[data-v^="tr-all"]')`), 'one is always any', await text());
  await act('trAdd');
  await choose(one, zh ? '濕度低於' : 'Humidity below');
  await submit();
  await p.until(`!!document.querySelector('[data-v="tr-all/all"]')`, 'two of one device can be asked for together');
  await p.run(`document.querySelector('[data-v="tr-all/all"]').click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(zh ? '同一則訊息裡全部符合' : 'one message says all of this')})`);
  await pic('all');
  await p.run(`document.querySelector('[data-a=trAdd][data-v=do]').click()`);
  await p.until(`!!document.querySelector('[data-a=pkOther][data-v=yeelight]')`);
  await p.run(`document.querySelector('[data-a=pkOther][data-v=yeelight]').click()`);
  await p.until(`!!document.getElementById('fo-host')`);
  await p.type('fo-host', '192.0.2.9');
  await p.run(`document.querySelector('[data-v="fo-yv/on"]').click()`);
  await p.until(`!!document.getElementById('fo-br')`);
  await p.type('fo-br', '100');
  await pic('yeelight');
  await submit();
  await act('trSave');
  await p.until(`location.hash.startsWith('#topics/')`);
  const r = (await m.get('rules')).rules.at(-1);
  ok(r.all === true && r.when.length === 2 && !r.when.some(w => 'each' in w) && r['do'][0].bright === 100, 'saved so', r);
  await pic('triggers');
  await p.run(`location.hash='#trigger/${'${r.id}'}'`.replace('${r.id}', r.id));
  await p.until(`document.querySelector('[data-v="tr-all/all"]')?.getAttribute('aria-pressed')==='true'`, 'and read so');
  await p.run(`document.querySelector('[data-a=trDel][data-v="when/1"]').click()`);
  await p.run(`document.querySelector('[data-a=trEdit][data-v="when/0"]').click()`);
  await p.until(`!!document.getElementById('pk-each')`);
  await p.run(`document.getElementById('pk-each').click()`);
  await submit();
  await act('trSave');
  await p.until(`location.hash.startsWith('#topics/')`);
  const now = (await m.get('rules')).rules.at(-1);
  ok(!('all' in now) && now.when[0].each === true, 'one alone needs no all', now);
  // Keys with names of their own say the whole message under them.
  await p.run(`location.hash='#topics/${LIVING}'`);
  await p.until(`document.querySelectorAll('.tpc').length>1&&!document.body.innerText.includes('/…/')`, 'a topic for each key');
  const living = await dev(LIVING), tops = await p.run(`[...document.querySelectorAll('.tpc')].map(e=>e.textContent).filter(x=>x.startsWith('tele/')).map(x=>x.split('/').slice(2).join('/'))`);
  ok(JSON.stringify(tops) === JSON.stringify([...new Set(living.eps.map(e => (e.name || living.name).replace(/[+# ]/g, '_') + '/SENSOR'))]), 'under the names they have', tops);
  await pic('keys');
  // What went round rests, and says so.
  const l = (await m.get('rules')).links[0];
  await m.poke({loop: 'link/' + l.id});
  await m.poke({loop: r.id});
  await p.run(`location.hash='#triggers'`);
  await p.until(`document.querySelectorAll('.t3.bad').length===2`, 'both in the list');
  await pic('loops');
  await p.run(`location.hash='#link/${'${l.id}'}'`.replace('${l.id}', l.id));
  await p.until(`document.querySelector('.alert.w')?.innerText.includes(${JSON.stringify(zh ? '一直互相觸發' : 'kept setting each other off')})`, 'the switches say it');
  await pic('loop');
  await p.run(`location.hash='#trigger/${'${r.id}'}'`.replace('${r.id}', r.id));
  await p.until(`document.querySelector('.alert.w')?.innerText.includes(${JSON.stringify(zh ? '一直重複執行' : 'kept setting itself off')})`, 'and the trigger');
  await p.run(`location.hash='#info'`);
  await p.until(`!!document.querySelector('[data-v="#restarts"]')`);
  await p.run(`document.querySelector('[data-v="#restarts"]').click()`);
  await p.until(`document.querySelectorAll('.main .r').length===4&&document.querySelector('.main .r').innerText.includes('0.6.0')`, 'the latest start first');
  ok(await p.run(`document.querySelectorAll('.t1.bad').length`) === 2, 'those that went wrong stand out');
  await pic('restarts');
};

// For the flows about Bluetooth lamps.
const lampTools = p => {
  const text = () => p.run('document.body.innerText'), has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, 20000);
  const act = async (a, n = 0) => {
    await p.until(`(e=>e&&!e.disabled)(document.querySelectorAll('[data-a=${a}]')[${n}])`, a + ' can be pressed', 8000);
    await p.run(`document.querySelectorAll('[data-a=${a}]')[${n}].click()`);
  };
  const blink = async (n, again) => {
    await act('lmBlink', again ? 1 : 0);
    await p.until(`(e=>e&&e.disabled)(document.querySelector('[data-a=lmYes]'))&&/${n} 種，共 4|${n} of 4/.test(document.body.innerText)`, 'way ' + n + ', and no answer before the lamp had its time');
  };
  const shot = async (lang, name) => { await sleep(400); ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), 'lamp ' + lang + ' ' + name + ' fits'); if (SHOTS) await p.shot(join(SHOTS, 'lamp-' + lang + '-' + name + '.png')); };
  return {text, act, blink, has, shot};
};
// Pairing is on, nobody has come yet, and only whom the test lets join will.
const ROWS = `[...document.querySelectorAll('.fnd .r[data-k]')].map(r=>r.dataset.k.slice(-4))`;
const lookOn = async (p, m, lang, tag) => {
  await m.poke({found: []});
  await p.open(m.base + '/?' + tag + '#add');
  await p.until(`/[23]:\\d\\d/.test(document.body.innerText)&&!!document.querySelector('.fnd [data-k=slot]')`, 'it looks for them, and says that none has come');
  // Every drop that is let fall, and whatever else is still moving.
  await p.run(`window.drops=0;new MutationObserver(l=>l.forEach(x=>x.addedNodes.forEach(n=>{if(n.className==='adg')window.drops++}))).observe(document.body,{childList:true})`);
};
// Adding devices: each comes in by itself, and the page leads through naming
// them and to what they still lack.
const guide = async (p, m, lang) => {
  const {text, act, has} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b, moving = `document.getAnimations().filter(a=>!(a instanceof CSSAnimation)).length`;
  const pic = async n => {
    for (const [tag, width, dark] of [['', 390, false], ['-dark', 390, true], ['-320', 320, false]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]});
      await sleep(250);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), `${lang} ${n} fits in ${width}`);
      if (SHOTS) await p.shot(join(SHOTS, `guide-${lang}-${n}${tag}.png`));
    }
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}]});
  };
  const rows = () => p.run(ROWS), dock = () => p.run(`document.querySelector('.dock').innerText`), save = () => p.run(`document.querySelector('.sheet button[type=submit]').click()`);
  const next = who => p.until(`document.querySelector('.dock [data-a=names]')?.innerText.includes(${JSON.stringify(who)})`, 'the next step is ' + who);
  await m.api('PUT', '/api/lang', {lang});
  await lookOn(p, m, lang, lang);
  ok((await dock()).trim() === w('停止', 'Stop'), 'nothing to do yet but to stop');
  await pic('looking');
  // Two at the same moment: each has a drop of its own, once.
  await m.poke({found: [['switch', 0x3D01], ['lamp', 0x3D02]]});
  await p.until(ROWS + `.length===2&&window.drops===2`, 'each has a drop');
  ok((await rows()).join() === '3D01,3D02', 'as they came');
  await sleep(2600);
  ok(await p.run(`window.drops===2&&!document.querySelector('.adg')&&!${moving}`), 'which falls once, however often the page is drawn');
  ok(await p.run(`document.querySelectorAll('.fnd .drp:not(.zz)').length===2&&document.querySelector('.tips')!==null`), 'nobody knows yet what they are, and how to pair stays there');
  await has(w('正在了解它的功能', 'Asking what it can do'));
  await pic('asking');
  await m.poke({known: 0x3D02});
  await next(w('燈', 'Lamp'));
  await m.poke({known: 0x3D01});
  await p.until(`document.querySelectorAll('.fnd .pill').length===2`);
  await sleep(1300);
  ok((await rows()).join() === '3D01,3D02' && !await p.run(moving), 'a row keeps its place when it is known');
  await next(w('燈', 'Lamp'));
  await pic('ready');
  // A lamp: its name, and a switch to see which one it is.
  await act('names', 2);
  await p.until(`document.activeElement.id==='nm'`, 'one field, and it is ready to type in');
  ok(await p.run(`!document.querySelector('.sheet .stp')&&!!document.querySelector('.sheet [data-a=key]')`), 'no steps for a single name');
  await pic('lamp');
  await p.type('nm', 'Porch lamp');
  // One that comes meanwhile lets nothing fall over the sheet.
  await m.poke({found: [['remote', 0x3D03]]});
  await p.until(ROWS + `.length===3`);
  ok(await p.run(`window.drops===2&&document.activeElement.id==='nm'&&document.getElementById('nm').value==='Porch lamp'`), 'and neither the sheet nor what is typed is disturbed');
  await save();
  await p.until(`!document.querySelector('.sheet')&&${ROWS}.length===3`);
  await sleep(900);
  ok(await p.run(`window.drops`) === 2, 'nor afterwards');
  // The switch: its name, then its keys.
  await next(w('開關', 'Switch'));
  await sleep(450);
  await p.run(`document.querySelector('.dock [data-a=names]').click()`);
  await has(w('第 1 步，共 2 步', 'Step 1 of 2'));
  await pic('name');
  await p.type('nm', 'Hall switch');
  await save();
  await p.until(`!!document.querySelector('.sheet .fe')&&document.activeElement.id==='nm'`, 'a name that is taken stays on this step');
  await p.type('nm', 'Guest switch');
  await save();
  await p.until(`document.querySelectorAll('.sheet .nmp .rk').length===3`, 'its keys');
  await save();
  await sleep(150);
  ok(await p.run(`!!document.querySelector('.sheet .nmp')`), 'a second tap that comes at once is not its answer');
  ok((await m.get('devices')).devices.find(d => d.ieee.endsWith('3D01')).name === 'Guest switch', 'and the name is stored already');
  await sleep(900);
  await m.poke({node: 0x3D01, ep: 2, press: 'single'});
  await p.until(`document.querySelector('.sheet .rk.hit .nm')?.innerText.includes(${JSON.stringify(w('第 2 鍵', 'Key 2'))})&&!!document.querySelector('label.hit[for=nk2]')`, 'pressed on the wall, it shows which one it is');
  await p.type('nk1', 'Hallway');
  await p.type('nk2', 'Table');
  ok(await p.run(`document.querySelector('.sheet .nmp .rk .nm').innerText`) === 'Hallway', 'the plate shows the name as it is typed');
  await pic('keys');
  await save();
  await p.until(`!document.querySelector('.sheet')&&document.querySelector('.fnd').innerText.includes('Table')`);
  const eps = (await m.get('devices')).devices.find(d => d.ieee.endsWith('3D01')).eps;
  ok(eps[0].name === 'Hallway' && eps[1].name === 'Table' && !eps[2].name, 'and all of it is stored', eps);
  // One with a name has everything in one sheet.
  await p.run(`document.querySelector('.fnd [data-k$="3D01"] .pill').click()`);
  await p.until(`!!document.querySelector('.sheet #nm')&&!!document.querySelector('.sheet #nk3')&&!document.querySelector('.sheet .stp')`, 'changed later in one go');
  await pic('rename');
  await act('close');
  await m.poke({known: 0x3D03});
  await next(w('遙控器', 'Remote'));
  await sleep(500);
  await pic('named');
  await act('adDone');
  await has(w('加入了 3 個裝置', '3 Devices Added'));
  ok((await m.get('zigbee')).permit === 0, 'pairing is over');
  ok(await p.run(`document.querySelectorAll('[data-a=linkWith],[data-a=ciPick],[data-a=trigWith]').length`) === 3, 'and what each of them still lacks');
  await pic('added');
  await act('linkWith');
  await p.until(`location.hash==='#link/new'&&!!document.querySelector('.sheet')`, 'which of its keys is asked there');
  await p.run('history.back()');
  await p.until(`!document.querySelector('.sheet')`);
  await sleep(300);
  await p.run('history.back()');
  await p.until(`location.hash==='#add'&&${ROWS}.length===3`, 'back again they are still listed');
  await sleep(1500);
  ok((await m.get('zigbee')).permit === 0 && await p.run(`window.drops===2&&!${moving}`), 'nothing falls once more, and pairing stays closed');
  // One that is taken out of the network keeps its row.
  await m.api('DELETE', '/api/devices/' + (await m.get('devices')).devices.find(d => d.ieee.endsWith('3D02')).ieee);
  await p.until(`!!document.querySelector('.fnd [data-k$="3D02"].gone')&&${ROWS}.length===3`, 'gone, and nothing else has moved');
  await has(w('加入了 2 個裝置', '2 Devices Added'));
  await pic('gone');
  await act('permit');
  await p.until(`/[23]:\\d\\d/.test(document.body.innerText)&&${ROWS}.length===3`, 'and it can go on looking');
  ok((await m.get('zigbee')).permit > 100, 'for as long as before');
  await p.run(`location.hash='#devices'`);
  await sleep(600);
  ok((await m.get('zigbee')).permit === 0, 'until one leaves');
};
// A remote with eight keys: as many rockers, fields for names and triggers.
const pad = async (p, m, lang) => {
  const {act} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b;
  const pic = async n => {
    for (const [tag, width, dark] of [['', 390, false], ['-dark', 390, true], ['-320', 320, false]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]});
      await sleep(300);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), `${lang} ${n} fits in ${width}`);
      if (SHOTS) await p.shot(join(SHOTS, `pad-${lang}-${n}${tag}.png`));
    }
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}]});
  };
  await m.api('PUT', '/api/lang', {lang});
  await m.poke({found: [['pad', 0x3D09]]});
  await m.poke({known: 0x3D09});
  const id = (await m.get('devices')).devices.find(d => d.ieee.endsWith('3D09')).ieee;
  await p.open(m.base + '/?pad' + lang + '#device/' + id);
  const keys = `[...document.querySelectorAll('.plate .rk .nm')].map(e=>e.innerText)`, all = [1, 2, 3, 4, 5, 6, 7, 8].map(n => w(`第 ${n} 鍵`, `Key ${n}`));
  await p.until(keys + '.length===8', 'a rocker for each of its keys');
  ok((await p.run(keys)).join() === all.join(), lang + ': in their order', await p.run(keys));
  for (const n of [1, 8, 5]) {
    await m.poke({node: 0x3D09, ep: n, press: 'single'});
    await p.until(`[...document.querySelectorAll('.plate .rk')].map((e,i)=>e.classList.contains('hit')?i+1:0).filter(Boolean).join()==='${n}'`, 'the one that is pressed shows it, and no other');
  }
  await pic('device');
  const save = () => p.run(`document.querySelector('.sheet button[type=submit]').click()`);
  await act('names');
  await p.until(`document.activeElement.id==='nm'`, 'its own name first');
  await p.type('nm', w('書桌遙控器', 'Desk remote'));
  await save();
  await p.until(`document.querySelectorAll('.sheet input[id^=nk]').length===8`, 'then a name for each');
  await sleep(900);
  const lamp = (await m.get('devices')).devices.find(d => d.name && d.type === 'router' && d.eps.length === 1 && d.eps[0].in.includes(8)).name;
  await p.type('nk5', lamp);
  await save();
  await p.until(`document.activeElement.id==='nk5'&&document.querySelectorAll('.sheet .fe').length===1&&document.querySelector('.sheet .fe').previousElementSibling.id==='nk5'`, 'a name in use is told at its key, on this step as well');
  await p.type('nk5', w('閱讀', 'Reading'));
  await pic('names');
  await save();
  await p.until(`!document.querySelector('.sheet')&&${keys}[4]===${JSON.stringify(w('閱讀', 'Reading'))}`, 'and it is on its rocker');
  await act('trigWith');
  await p.until(`(document.querySelector('.sheet')?.innerText||'').includes(${JSON.stringify(w('由什麼觸發', 'What sets it off'))})`, 'a trigger asks which of them');
  const sheet = await p.run(`document.querySelector('.sheet').innerText`);
  ok(all.filter((x, i) => i !== 4).every(x => sheet.includes(x)) && sheet.includes(w('閱讀', 'Reading')), lang + ': all eight are offered', sheet);
  await pic('trigger');
};
// Names that are in use: each field says so itself, and who has it.
const namesTaken = async (p, m, lang) => {
  const {act} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b;
  const pic = async n => {
    for (const [tag, width, dark] of [['', 390, false], ['-dark', 390, true], ['-320', 320, false]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]});
      await sleep(300);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), `${lang} ${n} fits in ${width}`);
      if (SHOTS) await p.shot(join(SHOTS, `names-${lang}-${n}${tag}.png`));
    }
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}]});
  };
  const list = async () => (await m.get('devices')).devices, save = () => p.run(`document.querySelector('.sheet button[type=submit]').click()`);
  // What is wrong, by field, and whether all of it can be seen above the buttons.
  const wrong = () => p.run(`[...document.querySelectorAll('.sheet .fe')].map(e=>e.previousElementSibling.id+': '+e.innerText)`);
  const seen = () => p.run(`(f=>{const e=f.nextElementSibling.getBoundingClientRect(),b=document.querySelector('.sheet .row2').getBoundingClientRect();return f.getAttribute('aria-invalid')==='true'&&f.getAttribute('aria-describedby')===f.nextElementSibling.id&&e.bottom<=b.top&&f.getBoundingClientRect().top>0})(document.activeElement)`);
  const open = async () => { await act('names'); await p.until(`document.querySelectorAll('.sheet input[id^=nk]').length===8`, 'the sheet has all names'); await sleep(450); };
  const gone = () => p.until(`!document.querySelector('.sheet')`, 'stored');
  await m.api('PUT', '/api/lang', {lang});
  await m.poke({found: [['pad', 0x3D09]]});
  await m.poke({known: 0x3D09});
  const id = (await list()).find(d => d.ieee.endsWith('3D09')).ieee, keys = async () => (await list()).find(d => d.ieee === id).eps.map(e => e.name || '');
  const lamp = (await list()).find(d => d.name && d.type === 'router' && d.eps.length === 1 && d.eps[0].in.includes(8)), wall = (await list()).find(d => d.type === 'router' && d.eps.filter(e => e.name && e.in.includes(6)).length > 1);
  const remote = (await list()).find(d => d.model === 'TS0044');
  await m.api('PATCH', '/api/devices/' + id, {name: 'Desk remote', eps: {5: 'Reading', 6: 'Dining'}});
  await p.open(m.base + '/?names' + lang + '#device/' + id);
  await open();
  await p.type('nk3', 'reading');
  await p.type('nk7', lamp.name);
  await save();
  await p.until(`document.querySelectorAll('.sheet .fe').length===2`, 'both that are in use');
  await sleep(500);
  const two = await wrong();
  ok(two[0] === 'nk3: ' + w('第 5 鍵也叫這個名稱，請換一個。', 'Key 5 has this name as well. Choose another one.') && two[1] === 'nk7: ' + w('另一個裝置（燈）已經叫這個名稱，請換一個。', 'Another device (Lamp) already has this name. Choose another one.'), lang + ': each at its own field, with who has it', two);
  ok(await p.run(`document.activeElement.id`) === 'nk3' && await seen(), lang + ': the first of them is ready to be changed, and what is wrong can be read');
  ok(await p.run(`document.querySelectorAll('.sheet .badb').length`) === 2, 'no other field is marked');
  await pic('two');
  await p.type('nk3', 'Evening');
  await p.until(`document.querySelectorAll('.sheet .fe').length===1`, 'once it is another name it is no longer wrong');
  const at = wall.eps.findIndex(e => e.name) , key = wall.eps[at];
  await p.type('nk7', key.name);
  await save();
  await p.until(`document.activeElement.id==='nk7'&&document.querySelector('.sheet .fe')?.innerText.includes(${JSON.stringify(wall.name)})`, 'the next one');
  await sleep(500);
  ok((await wrong()).join() === 'nk7: ' + w(`「${wall.name}」的第 ${at + 1} 鍵已經叫這個名稱，請換一個。`, `Key ${at + 1} of ${wall.name} already has this name. Choose another one.`) && await seen(), lang + ': which key of which device', await wrong());
  await pic('key');
  ok((await keys()).join() === ',,,,Reading,Dining,,', 'nothing was stored meanwhile');
  await p.type('nk7', '');
  await p.type('nm', lamp.name);
  await save();
  await p.until(`document.activeElement.id==='nm'&&document.querySelectorAll('.sheet .fe').length===1`, 'the name of the device itself');
  await p.type('nm', 'Desk remote');
  // Two keys change theirs, and one is called like a key of another remote.
  await p.type('nk5', 'Dining');
  await p.type('nk6', 'Reading');
  const theirs = remote.eps.find(e => e.name)?.name || 'Movie';
  await m.api('PATCH', '/api/devices/' + remote.ieee, {eps: {[remote.eps[0].id]: theirs}});
  await p.type('nk8', theirs);
  await save();
  await gone();
  ok((await keys()).join() === `,,Evening,,Dining,Reading,,${theirs}`, lang + ': all of it is stored', await keys());
};
// One that was here before is paired again, as a sensor may want after its
// battery was changed: it comes back as itself, and nothing is asked of anybody.
const guideBack = async (p, m, lang) => {
  const {act, has} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b;
  const asks = w('已加入過，正在重新確認功能…', 'Was here before. Checking what it can do…'), kept = w('已重新連上，名稱和觸發都還在', 'Connected again, names and triggers kept');
  const pic = async n => {
    for (const [tag, width, dark] of [['', 390, false], ['-dark', 390, true], ['-320', 320, false], ['-wide', 1100, false]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]});
      await sleep(250);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), `${lang} back ${n} fits in ${width}`);
      if (SHOTS) await p.shot(join(SHOTS, `back-${lang}-${n}${tag}.png`));
    }
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}]});
  };
  const row = (n, x) => p.run(`(r=>r&&(${x}))(document.querySelector('.fnd [data-k$="${n}"]'))`), dock = () => p.run(`document.querySelector('.dock').innerText`);
  const at = async (n, s) => p.until(`(document.querySelector('.fnd [data-k$="${n}"]')?.innerText||'').includes(${JSON.stringify(s)})`, n + ': ' + s);
  await m.api('PUT', '/api/lang', {lang});
  await lookOn(p, m, lang, 'back' + lang);
  await sleep(1300);
  ok((await p.run(ROWS)).join() === 'slot', 'those that are only here are not found');
  const was = (await m.get('devices')).devices.find(d => d.ieee === HALL);
  await m.poke({again: 0x1A01});
  await at('1A01', asks);
  ok(await p.run(`window.drops`) === 0, 'it is no drop');
  ok(await row('1A01', `r.querySelector('.t1').innerText`) === was.name && await row('1A01', `!!r.querySelector('.tile.plt')&&!r.querySelector('.drp')&&!r.querySelector('.pill')`), 'its own name and mark, though the bridge asks it anew');
  ok(await row('1A01', `r.classList.contains('bk')&&getComputedStyle(r.querySelector('.rg')).animationName==='drp'`), 'and a ring goes on around it');
  ok((await p.run(`document.querySelector('[role=status].vh').innerText`)).includes(asks), 'which is said as well');
  ok((await dock()).trim() === w('完成', 'Done'), 'nothing to name');
  await sleep(700);
  await pic('asked');
  await m.poke({asleep: 0x1A01});
  await at('1A01', w('沒有回應', 'Not responding'));
  ok(await row('1A01', `!r.classList.contains('bk')&&!!r.querySelector('.t2.bad')`), 'given up on, it says so and stands still');
  await m.poke({known: 0x1A01});
  await at('1A01', kept);
  ok(await row('1A01', `!r.querySelector('.pill')&&!!r.querySelector('.t2.ok')&&!r.classList.contains('bk')`), 'and is as it was: nothing to press');
  ok((await dock()).trim() === w('完成', 'Done'), 'no name is asked for');
  const now = (await m.get('devices')).devices.find(d => d.ieee === HALL);
  ok(now.name === was.name && now.eps.map(e => e.name).join() === was.eps.map(e => e.name).join(), 'names as before', now);
  // Once more in the same visit: the same row.
  await m.poke({again: 0x1A01});
  await at('1A01', asks);
  await m.poke({known: 0x1A01});
  await at('1A01', kept);
  // Beside a new one, which is still a drop, and the one that is named next.
  await m.poke({found: [['lamp', 0x3D02]]});
  await p.until(ROWS + `.join()==='1A01,3D02'&&window.drops===1`, 'a new one comes as ever');
  await m.poke({again: 0x2B05});
  await at('2B05', asks);
  await m.poke({known: 0x3D02});
  await p.until(`document.querySelector('.dock [data-a=names]')?.innerText.includes(${JSON.stringify(w('燈', 'Lamp'))})`, 'the new one is named');
  await sleep(1300);
  await pic('both');
  await m.poke({asleep: 0x2B05});
  await at('2B05', w('它睡著了', 'fell asleep'));
  ok(await row('2B05', `!r.classList.contains('bk')&&!!r.querySelector('.tile.dv')`), 'one with a battery is to be woken');
  await m.poke({known: 0x2B05});
  await at('2B05', kept);
  await act('adDone');
  await has(w('加入了 1 個裝置', '1 Device Added'));
  ok(await p.run(`document.querySelectorAll('[data-a=linkWith],[data-a=ciPick],[data-a=trigWith]').length`) === 1, 'only the new one lacks something');
  await pic('end');
  // Taken over from another bridge and never read to the end, as many with a
  // battery are: the flag that it is ready was down all the while.
  await m.poke({taken: 1});
  await lookOn(p, m, lang, 'taken' + lang);
  await sleep(1300);
  ok((await p.run(ROWS)).join() === 'slot', 'one that was never read is not found either');
  await m.poke({again: 0x2B01});
  await at('2B01', asks);
  await m.poke({known: 0x2B01});
  await at('2B01', kept);
  // Only such ones, and the time is over.
  await m.api('POST', '/api/zigbee/permit', {seconds: 0});
  await has(w('1 個裝置已重新連上', '1 Device Connected Again'));
  ok(await p.run(`!!document.querySelector('.fnd [data-a=permit]')&&!document.querySelector('.fnd ~ .hd [data-a]')`) && (await dock()).trim() === w('回到裝置清單', 'Back to Devices'), 'which weren’t added', await dock());
  await pic('only');
  // Removed on another phone, it is new when it comes again.
  await act('permit');
  await p.until(`/[23]:\\d\\d/.test(document.body.innerText)`);
  await m.api('DELETE', '/api/devices/' + STUDY);
  // Until the page has asked twice more: the first of these may have been under way.
  await p.run(`performance.clearResourceTimings()`);
  await p.until(`performance.getEntriesByType('resource').filter(e=>/\\/api\\/devices(\\?|$)/.test(e.name)).length>1`, 'the page sees it go');
  await m.poke({found: [['switch', 0x1A0A]]});
  await at('1A0A', w('新裝置', 'New device'));
  ok(await p.run(`window.drops`) === 1, 'as a drop');
};
// Tasmota's rescue system gives way to a second slot, once and only when asked.
const rescueGone = async (p, m, lang) => {
  const {shot} = lampTools(p), zh = lang !== 'en', row = `document.querySelector('[data-a=bhDrop]')`;
  const text = (en, zhs) => `document.body.innerText.includes(${JSON.stringify(zh ? zhs : en)})`;
  const go = async () => {
    await p.until(`!!${row}`);
    await p.run(`${row}.click()`);
    await p.until(`!!document.querySelector('.sheet .alert')`, 'it asks');
  }, yes = () => p.run(`[...document.querySelectorAll('.sheet button')].pop().click()`);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#fw');
  await p.until(`!!${row}`);
  ok(await p.run(`${row}.classList.contains('bd')&&!${row}.nextElementSibling`), 'the last row, in red');
  await p.run(`${row}.scrollIntoView({block:'center'})`);
  await shot(lang, 'rescue-row');
  await go();
  ok(await p.run(text('can’t be undone', '無法復原') + '&&' + text('Keep the power on', '不能斷電') + '&&' + text('flashed by wire', '接線修復') + '&&' + text('1856 KB', '1856 KB')), 'and says what is gone and what may go wrong');
  await shot(lang, 'rescue-ask');
  await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
  await p.until(`!document.querySelector('.sheet')`);
  ok((await m.get('firmware')).can_split, 'nothing done until then');
  // Tasmota's own file for the Bridge Pro still fits.
  ok(await p.run(`(${row}.click(),1)`) && await p.until(`!!document.querySelector('.sheet')`).then(() => p.run(text('tasmota32.bin for this board', '這個機型目前的 tasmota32.bin'))), 'its file no longer fits');
  await m.api('POST', '/api/mock', {board: 'zbbpro'});
  await p.open(m.base + '/?' + lang + '&pro#fw');
  await go();
  ok(await p.run(text('1856 KB', '1856 KB') + `&&!document.querySelector('.sheet').innerText.includes('tasmota32.bin')`), 'on the Bridge Pro nothing of that');
  await m.api('POST', '/api/mock', {board: 'zbgw03'});
  await p.open(m.base + '/?' + lang + '#fw');
  // The bridge has looked again and left all as it was.
  await m.api('POST', '/api/mock', {flash: 'stuck'});
  await go(); await yes();
  await p.until(text('nothing was changed', '沒有做任何變更'), 'it says when nothing came of it', 40000);
  await shot(lang, 'rescue-not');
  await m.api('POST', '/api/mock', {flash: 'tasmota'});
  await go(); await yes();
  await p.until(text('Removing Tasmota’s rescue system', '正在移除 Tasmota 救援系統'), 'the wait');
  await shot(lang, 'rescue-wait');
  await p.until(text('has two slots now', '現在有兩個韌體分區'), 'and then what came of it', 40000);
  await p.until(`!${row}&&!document.querySelector('[data-a=bhRescue]')&&!!document.querySelector('[data-a=bhAsk]')`, 'only the file is left as a way back');
  ok(await p.run(text('goes back to this one', '自動換回目前的版本')), 'and a version that fails gives way');
  await shot(lang, 'rescue-done');
  // Whoever never had Tasmota reads nothing of it.
  await m.api('POST', '/api/mock', {flash: 'new'});
  await p.open(m.base + '/?new' + lang + '#fw');
  await p.until(text('Official Versions Only', '只安裝官方版本'));
  ok(!await p.run(`document.body.innerText.includes('Tasmota')`), 'no word of Tasmota on a new board', await p.run(`document.body.innerText`));
};
const addLamp = async (p, m, lang) => {
  const {text, act, blink, shot} = lampTools(p), ID = '0001C0FFEE005A1E';
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#add');
  await p.until(`!!document.querySelector('[data-v="#lamp"]')`, 'lamps are on the page for new devices');
  await shot(lang, 'add');
  await p.run(`document.querySelector('[data-v="#lamp"]').click()`);
  await p.until(`!!document.querySelector('[data-a=lmPair]')`);
  await shot(lang, 'start');
  await act('lmPair');
  await p.until(`!!document.querySelector('.hero.ripple.on')&&/0:[34]\\d/.test(document.body.innerText)`, 'it calls for 40 seconds');
  await shot(lang, 'pair');
  await blink(1);
  await blink(2);
  await blink(3);
  await blink(3, true);
  await shot(lang, 'ask');
  await act('lmYes');
  await p.until(`!!document.getElementById('nm')`, 'its name is asked for at once');
  ok((await m.get('devices')).devices.some(x => x.ieee === ID), 'the lamp is there');
  await p.type('nm', 'Dining lamp');
  await p.run(`document.querySelector('.sheet button[type=submit]')?.click()`);
  await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes('Dining lamp')`);
  ok(/can’t answer|不會回報狀態/.test(await text()) && !/Ask It Again|Signal/.test(await text()), 'its page says that it can not answer');
  ok(await p.run(`(e=>e.min==='154'&&e.max==='370')(document.querySelector('[id=sl-ct1]'))`), 'warmth within its range');
  await p.run(`document.querySelector('[data-a=key]').click()`);
  await p.until(`document.querySelector('[data-a=key]').getAttribute('aria-checked')==='false'`, 'its switch works');
  await act('more');
  await shot(lang, 'device');
  await act('lmFollow');
  await p.until(`!!document.querySelector('.sheet')`);
  await shot(lang, 'follow');
  await p.until(`/Heard It|聽到了/.test(document.querySelector('.sheet')?.innerText||'')`, 'an app was heard', 8000);
  await act('close');
  await p.until(`!!document.querySelector('[data-a=lmAlone]')&&/follows 1 sender|跟隨 1 個來源/.test(document.body.innerText)`, 'and is followed');
  await act('lmAlone');
  await p.until(`!document.querySelector('[data-a=lmAlone]')`, 'until it is told to stop');
  await p.run(`location.hash='#group/new'`);
  await act('mbAdd');
  await p.until(`document.querySelectorAll('.sheet .r').length>3`);
  ok(!(await p.run(`document.querySelector('.sheet').innerText`)).includes('Dining lamp'), 'a Zigbee group can not have it');
  await act('close');
  await p.run(`location.hash='#link/new'`);
  await p.until(`document.querySelector('.scr').getAttribute('data-k').startsWith('link')`);
  await act('mbAdd');
  await p.until(`document.querySelectorAll('.sheet .r').length>3`);
  ok((await p.run(`document.querySelector('.sheet').innerText`)).includes('Dining lamp'), 'a link can', await text());
  await m.api('DELETE', '/api/devices/' + ID);
};

// What else Bluetooth hears, on a Bridge Pro: by how near it is, and carrying
// a device to the bridge brings it to the top.
// The bridge's time zone and place: what the browser gives by itself, what is
// chosen, and what the page says about both.
const time = async (p, m, lang) => {
  const zh = lang !== 'en', w = (a, b) => zh ? a : b, body = () => p.run('document.body.innerText'), dark = zh;
  const shot = async n => { await sleep(300); ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ': ' + n + ' fits'); if (SHOTS) await p.shot(join(SHOTS, 'time-' + lang + '-' + n + '.png'), true); };
  const has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x);
  await p.call('Emulation.setTimezoneOverride', {timezoneId: 'Europe/Berlin'});
  if (dark) await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'dark'}]});
  await m.api('PUT', '/api/lang', {lang});
  await m.api('PUT', '/api/rules', {links: [], rules: []});
  await p.open(m.base + '/?' + lang + '#devices');
  let z;
  for (let i = 0; i < 50 && (z = await m.get('timezone')).name !== 'Europe/Berlin'; i++) await sleep(100);
  ok(z.auto && z.name === 'Europe/Berlin' && z.rule === '<+01>-1<+02>,M3.5.0,M10.5.0/3', lang + ': the browser gives its zone, with daylight saving', z);
  await p.run(`location.hash='#bridge'`);
  await p.until(`/${w('時間與位置', 'Time and place')}\\s+\\d\\d:\\d\\d/.test(document.body.innerText)`, 'the time beside the way there');
  await shot('bridge');
  await p.run(`document.querySelector('[data-v="#time"]').click()`);
  await has(w('在下面填上位置', 'Enter the place below'), 'without a place it asks for one');
  ok(/Europe\/Berlin UTC\+0[12]:00/.test(await body()) && w(/夏令時間\s+(3|10)月\d+日 0[23]:00 (開始|結束)/, /Daylight saving time\s+(Starts March|Ends October) \d+ 0[23]:00/).test(await body()), lang + ': the zone and its next change', await body());
  const save = `[data-a=tzSave]`, off = () => p.run(`document.querySelector('${save}').disabled`);
  ok(await off(), 'nothing to save yet');
  await shot('empty');
  await p.type('pl-lat', '52.5');
  ok(await off(), 'half a place is none');
  await p.type('pl-lat', '91');
  await p.type('pl-lon', '13.4');
  ok(await off(), 'nor is one off the earth');
  await p.run(`(e=>{for(const x of ['5','52','52,','52,5']){e.value=x;e.dispatchEvent(new Event('input',{bubbles:true}))}})(document.getElementById('pl-lat'))`);
  ok(await p.run(`document.getElementById('pl-lat').value+'|'+document.getElementById('pl-lon').value`) === '52,5|13.4' && await off(), 'a comma typed is not a pair');
  // Both from the clipboard, as a map gives them.
  await p.run(`(e=>{e.value='52.5200, 13.4050';e.dispatchEvent(new Event('input',{bubbles:true}))})(document.getElementById('pl-lon'))`);
  ok(await p.run(`document.getElementById('pl-lat').value+'|'+document.getElementById('pl-lon').value`) === '52.5200|13.4050', 'a pasted pair fills both');
  await p.run(`document.querySelector('${save}').click()`);
  await p.until(`!!document.querySelector('.sun svg')`, 'the day is drawn');
  z = await m.get('timezone');
  const hm = x => ('0' + (x / 60 | 0)).slice(-2) + ':' + ('0' + x % 60).slice(-2);
  ok(z.place.lat === 52.52 && z.place.lon === 13.405 && z.auto, 'the place alone was saved', z);
  ok((await body()).includes(hm(z.sunrise)) && (await body()).includes(hm(z.sunset)), 'with the bridge\'s sunrise and sunset', await body());
  ok(await off(), 'saved, so nothing is left to save');
  await shot('day');
  // Another zone by hand: it no longer fits the place, and the page says so.
  await p.run(`document.querySelector('[data-a=tzA]').click()`);
  await p.until(`document.querySelectorAll('#tzz option').length>300`, 'zones to choose from');
  await p.run(`(e=>{e.value='Australia/Lord_Howe';e.dispatchEvent(new Event('input',{bubbles:true}))})(document.getElementById('tzz'))`);
  await p.run(`document.querySelector('${save}').click()`);
  await has(w('時區和位置對不上', 'don’t match'), 'a zone that does not fit the place');
  z = await m.get('timezone');
  ok(!z.auto && z.rule === '<+1030>-10:30<+11>-11,M10.1.0,M4.1.0', 'its rule, by half an hour', z);
  await shot('odd');
  for (const [name, rule] of [['Asia/Taipei', '<+08>-8'], ['America/New_York', '<-05>5<-04>,M3.2.0,M11.1.0'], ['Asia/Katmandu', '<+0545>-5:45'],
    ['America/St_Johns', '<-0330>3:30<-0230>,M3.2.0,M11.1.0'], ['Australia/Sydney', '<+10>-10<+11>,M10.1.0,M4.1.0/3']]) {
    await p.run(`(e=>{e.value='${name}';e.dispatchEvent(new Event('input',{bubbles:true}))})(document.getElementById('tzz'))`);
    await p.until(`!document.querySelector('${save}').disabled`, name + ' can be saved');
    await p.run(`document.querySelector('${save}').click()`);
    // The button is off while it saves, too.
    for (let i = 0; i < 50 && (await m.get('timezone')).name !== name; i++) await sleep(50);
    await p.until(`(b=>b.disabled&&b.innerText.trim()===${JSON.stringify(w('儲存', 'Save'))})(document.querySelector('${save}'))`, name + ' is saved');
    z = await m.get('timezone');
    ok(z.name === name && z.rule === rule, 'the rule of ' + name, z);
  }
  // Far north in winter or summer there is nothing to draw.
  await p.type('pl-lat', '-89.5');
  await p.until(`!document.querySelector('${save}').disabled`, 'the pole can be saved');
  await p.run(`document.querySelector('${save}').click()`);
  await p.until(`!document.querySelector('.sun')`, 'no sunrise at the pole');
  ok(w(/太陽不會/, /sun doesn’t/).test(await body()), 'in words', await body());
  // Back to automatic, which takes this browser's zone at once.
  await p.run(`document.querySelector('[data-a=tzA]').click()`);
  await p.until(`!document.querySelector('${save}').disabled`, 'which can be saved');
  await p.run(`document.querySelector('${save}').click()`);
  await p.until(`/Europe\\/Berlin UTC/.test(document.body.innerText)&&document.querySelector('${save}').disabled`, 'automatic again');
  await p.run(`document.querySelector('[data-a=back]').click()`);
  await p.until(`location.hash==='#bridge'`, 'back to the Bridge tab');
};
const around = async (p, m, lang) => {
  const {text, shot} = lampTools(p), en = lang === 'en', has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + (why || x));
  const part = n => p.run(`(()=>{const h=[...document.querySelectorAll('.hd')][${n}];return h?h.innerText+' '+h.nextElementSibling.innerText:''})()`);
  await m.api('PUT', '/api/lang', {lang});
  await m.poke({quiet: true});
  // Whoever opens the bridge and wonders about Bluetooth finds it there, and at its switch.
  const back = async to => { await p.run(`document.querySelector('[data-a=back]').click()`); await p.until(`location.hash==='${to}'`, lang + ': and back to ' + to); };
  await p.open(m.base + '/?' + lang + '#devices');
  await has(en ? 'About 14 devices heard' : '聽到約 14 個裝置', 'on the first page');
  await shot(lang, 'ar-home');
  await p.run(`document.querySelector('[data-v="#around"]').click()`);
  await has('LYWSD03MMC');
  await back('#devices');
  await p.run(`location.hash='#bridge'`);
  await p.until(`!!document.querySelector('.lr [data-v="#around"]')`, lang + ': at the switch');
  ok((await text()).includes(en ? 'About 14 devices heard' : '聽到約 14 個裝置'), lang + ': which says how many', await text());
  await shot(lang, 'ar-bridge');
  await p.run(`document.querySelector('[data-v="#around"]').click()`);
  await has('LYWSD03MMC');
  await back('#bridge');
  await p.open(m.base + '/?' + lang + '#add');
  await p.until(`!!document.querySelector('.hero.ripple.on')`, lang + ': pairing is on');
  await has(en ? 'about 14' : '約 14 個', 'how many are heard, while Zigbee is on');
  ok((await text()).includes(en ? 'are only listed' : '只會列出名稱') && !await p.run(`!!document.querySelector('[data-v="#keys"]')`), lang + ': and nothing of keys in a build without them');
  ok((await text()).includes(en ? 'BTHome, ATC' : 'BTHome、ATC') && await p.run(`!!document.querySelector('.hero.ripple.on')`), lang + ': and what can be added, beside the pairing', await text());
  await shot(lang, 'ar-add');
  await p.run(`document.querySelector('[data-v="#around"]').click()`);
  await has('LYWSD03MMC');
  const top = await part(0), mid = await part(1), far = await part(2);
  ok(!top.includes('Apple') && top.includes(en ? 'Bring the device' : '拿到橋接器旁邊'), lang + ': an iPhone beside the bridge is not what is looked for', top);
  ok(mid.includes('[TV] Den') && mid.includes('Samsung') && mid.includes('0x0863') && !mid.includes('Apple') && /Google\s+1/.test(mid) && mid.includes('C0:00:00:5A:01:01'), lang + ': nearby', mid);
  ok(far.includes('Kitchen scale') && far.includes(en ? 'service code 0x181D' : '服務代碼 0x181D') && !far.includes('Apple') && /Samsung\s+1/.test(far), lang + ': far away', far);
  await shot(lang, 'ar-far');
  // Apple's are one row, whatever their distance, and listed behind it.
  const apple = await p.run(`[...document.querySelectorAll('[data-v="#around/apple"]')].map(e=>e.innerText).join('|')`);
  ok(/^Apple\s/.test(apple) && apple.includes(en ? '6 devices' : '6 個') && !apple.includes('|'), lang + ': one row for Apple', apple);
  await p.run(`scrollTo(0,1e5)`);
  await sleep(300);
  await shot(lang, 'ar-maker');
  await p.run(`document.querySelector('[data-v="#around/apple"]').click()`);
  await p.until(`document.querySelector('h1').innerText==='Apple'&&document.querySelectorAll('.card .r').length===6`, lang + ': all six at once, without waiting');
  ok((await part(0)).includes('5A:00:00:5A:01:04') && ((await part(1)).match(/5A:/g) || []).length > 2 && !(await text()).includes('Samsung'), lang + ': by distance, and nobody else', await text());
  await p.until(`document.documentElement.scrollWidth<=innerWidth`, lang + ': and fits');
  await sleep(2300);
  ok(await p.run(`document.querySelectorAll('.card .r').length`) === 6, lang + ': also after asking again');
  await shot(lang, 'ar-apple');
  await back('#around');
  await has('LYWSD03MMC');
  await m.poke({scale: -46});
  await p.until(`(()=>{const h=document.querySelector('.hd');return h.nextElementSibling.innerText.includes('Kitchen scale')})()`, lang + ': carried to the bridge, it is on top');
  await sleep(1800);
  await shot(lang, 'ar-near');
  await m.poke({scale: -58});
  await sleep(2600);
  ok((await part(0)).includes('Kitchen scale'), lang + ': and stays there at the edge');
  await p.run(`document.querySelector('[data-a=back]').click()`);
  await p.until(`location.hash==='#add'&&!!document.querySelector('.hero')`);
  await m.api('PUT', '/api/bluetooth', {on: false});
  await p.run(`location.hash='#around'`);
  await has(en ? 'Bluetooth is off' : '藍牙已關閉');
};

// Keys out of a Xiaomi account: on a phone by a link, elsewhere by a code to
// scan; what was heard is added at once, the rest waits.
const signIn = async (p, m, lang, phone) => {
  const {text, act, shot} = lampTools(p), en = lang === 'en', w = (a, b) => en ? a : b, has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + (why || x), 20000);
  const as = (phone ? 'ky-' : 'ky-wide-'), pic = n => shot(lang, as + n), sheetErr = () => p.until(`!!document.querySelector('.sheet .fe')`, 'what is wrong with it');
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#add');
  await has('MCCGQ02HL');
  ok(await p.run(`document.querySelectorAll('.pill[data-v="#keys"]').length`) === 1, lang + ': the one that is encrypted leads there');
  await pic('add');
  await p.run(`document.querySelector('.pill[data-v="#keys"]').click()`);
  await has(w('Sign In with Xiaomi', '用小米帳號登入'));
  ok((await text()).includes(w('never sees your account or password', '看不到帳號和密碼')), lang + ': it says what becomes of the password', await text());
  await pic('start');
  await act('kyGo');
  await p.until(`!!document.querySelector('.qr img')&&document.querySelector('.qr img').naturalWidth>0`, lang + ': the code');
  const main = await p.run(`[...document.querySelectorAll('.main a.b')].map(a=>[a.className,a.target,a.rel,a.href.split('?')[0]])`);
  ok(main.length === 1 && main[0][0] === (phone ? 'b mt' : 'b b3') && main[0][1] === '_blank' && /noopener/.test(main[0][2]) && main[0][3] === 'https://account.xiaomi.com/longPolling/login', lang + ': the link comes first on a phone only', main);
  ok(/[45]:\d\d/.test(await text()), lang + ': and how long it is good for');
  await pic('code');
  // Another page sees that somebody signs in, and no code.
  const other = await fetch(m.base + '/api/bluetooth/keys?view=somebody-else-1234').then(r => r.json());
  ok(other.state === 'wait' && !other.qr && !other.link, 'the code is for one page', other);
  await p.run(`window.kept=sessionStorage.ky;sessionStorage.ky='another-page-000';location.reload()`);
  await has(w('Another Page Is Signing In', '另一個頁面正在登入'));
  await pic('other');
  await act('kyStop');
  await has(w('Sign In with Xiaomi', '用小米帳號登入'));
  // What may go wrong.
  await act('kyGo');
  await p.until(`!!document.querySelector('.qr img')`);
  await m.poke({scan: 'expired'});
  await has(w('before the code ran out', '過期前沒有人登入'));
  await pic('expired');
  await act('kyGo');
  await p.until(`!!document.querySelector('.qr img')`);
  if (phone) {      // a device without the internet
    // Once more where the page was drawn anew before the browser had found out.
    await p.until(`(i=>{if(i&&!i.src.endsWith(',no'))i.src='data:image/png,no';return !document.querySelector('.qr')&&!!document.querySelector('.main a.b.mt')})(document.querySelector('.qr img'))`, lang + ': no code to see, but the link');
  }
  await m.poke({scan: true});
  await p.until(`!!document.querySelector('.hero.ripple.on')&&!!document.querySelector('.prog')`, lang + ': it fetches');
  await sleep(1200);
  await pic('fetch');
  await has(w('3 Keys Fetched', '取得 3 個密鑰'));
  await has('Front door');
  await p.until(`document.querySelectorAll('[data-a=btKeep]').length===1&&document.body.innerText.includes('Bedside button')`, lang + ': one can be added now');
  await pic('done');
  await act('btKeep');
  await p.until(`!!document.getElementById('nm')`, lang + ': added, and named');
  await act('close');
  await p.until(`!document.querySelector('[data-a=btKeep]')&&document.body.innerText.includes('Bedside button')`, lang + ': the others wait');
  const door = Object.values((await m.get('devices')).devices).find(d => d.ieee === '0000A4C138005A03').ieee;
  await act('kyStop');
  await has(w('Sign In with Xiaomi', '用小米帳號登入'));
  // Its key doesn't fit any more: said in the list and on its page, and typed in.
  await m.poke({lock: door});
  await p.run(`location.hash='#devices'`);
  await has(w('Its key doesn’t fit', '密鑰不符'));
  await p.run(`location.hash='#device/${door}'`);
  await p.until(`!!document.querySelector('[data-a=kyOf]')`);
  await pic('device');
  await act('kyOf');
  await act('kyType');
  await p.until(`!!document.getElementById('ky-key')`);
  await p.type('ky-key', '0011');
  await p.run(`document.querySelector('.sheet [type=submit]').click()`);
  await sheetErr();
  ok(/24/.test(await p.run(`document.querySelector('.sheet .fe').innerText`)), lang + ': too short');
  await p.run(`document.getElementById('ky-key').value=''`);
  await p.type('ky-key', 'ff112233445566778899aabbccddeeff');
  await p.run(`document.querySelector('.sheet [type=submit]').click()`);
  await p.until(`/${w('doesn’t fit', '不符')}/.test((document.querySelector('.sheet .fe')||{}).innerText)`, lang + ': the wrong one');
  await pic('wrong');
  await p.run(`document.getElementById('ky-key').value=''`);
  await p.type('ky-key', '00 11 22 33 44 55 66 77 88 99 aa bb cc dd ee ff');
  await p.run(`document.querySelector('.sheet [type=submit]').click()`);
  await p.until(`!document.querySelector('.sheet')&&/${w('The key fits', '密鑰正確')}/.test(document.body.innerText)`, lang + ': the right one');
  await p.run(`document.querySelector('[data-a=back]').click()`);
  await p.until(`location.hash==='#device/${door}'&&!document.querySelector('[data-a=kyOf]')`, lang + ': and back to its page');
  // Leaving takes the code along.
  await p.run(`location.hash='#keys'`);
  await act('kyGo');
  await p.until(`!!document.querySelector('.main a.b')`);
  await p.run(`document.querySelector('[data-a=back]').click()`);
  for (let i = 0; i < 20 && (await m.get('bluetooth/keys')).state !== 'off'; i++) await sleep(100);
  ok((await m.get('bluetooth/keys')).state === 'off', lang + ': a code nobody looks at is given back');
};

// On a Bridge Pro: a Tasmota bridge's place is taken, and what that board
// hasn't isn't offered.
const moving = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), w = lang === 'en' ? {none: 'doesn’t answer', opt: 'SetOption66 0', run: 'Reading the Old Bridge', got: '12 Devices Can Move In', done: '12 Devices Moved In', wait: '12 devices ready', rp: 'Repeater'} :
    {none: '沒有回應', opt: 'SetOption66 0', run: '正在讀取舊橋接器', got: '12 個裝置可以搬過來', done: '12 個裝置搬過來了', wait: '12 個裝置待搬', rp: '增強器'};
  const has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + (why || x), 20000), pic = async n => { await sleep(350); await shot(lang, 'mv-' + n); };
  const read = async host => { await p.run(`document.getElementById('mv-host').value=''`); await p.type('mv-host', host); await p.run(`document.querySelector('form[data-f=mvRead] button[type=submit]').click()`); };
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#zigbee');
  await p.until(`!!document.querySelector('[data-v="#move"]')`, 'the way in');
  ok(!(await text()).includes(w.rp) && (await text()).includes('Z-Stack'), lang + ': no repeater on this board');
  await pic('row');
  await p.run(`document.querySelector('[data-v="#move"]').click()`);
  await p.until(`!!document.getElementById('mv-host')`);
  await pic('start');
  await read('0.0.0.0');
  await has(w.none, 'nobody there');
  await read('http://0.0.0.1/');
  await has(w.opt, 'what to turn off there');
  await pic('option');
  await read('192.0.2.9');
  await has(w.run);
  await p.until(`+document.querySelector('.hero.ripple.on b')?.innerText>3`, lang + ': the devices are counted', 20000);
  await pic('reading');
  await p.open(m.base + '/?' + lang + '#zigbee');
  await has(w.wait, 'it goes on without the page');
  await p.run(`document.querySelector('[data-v="#move"]').click()`);
  await has(w.got);
  ok(!(await p.run(`!!document.querySelector('.hero.ripple.on')`)), lang + ': the water is still again');
  await pic('ready');
  await act('mvGo');
  await p.until(`/19/.test(document.querySelector('.sheet')?.innerText)`, 'with devices of its own it says what is lost');
  ok((await p.run(`document.querySelector('.sheet').innerText`)).includes(lang === 'en' ? 'Is the Old Bridge Unplugged?' : '舊橋接器拔掉電源了嗎？'), lang + ': and asks whether the old one is off');
  await pic('question');
  if (lang === 'en') {
    await p.call('Emulation.setDeviceMetricsOverride', {width: 320, height: 640, deviceScaleFactor: 2, mobile: true});
    await pic('question-narrow');
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
  }
  await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
  await p.until(`!document.querySelector('.sheet')&&!!document.querySelector('[data-a=mvGo]')`, 'who hasn’t unplugged it can go back');
  await act('mvGo');
  await act('mvGoGo');
  await has(w.done);
  await pic('done');
  await p.run(`document.querySelector('[data-v="#devices"].b').click()`);
  await p.until(`location.hash==='#devices'&&document.querySelectorAll('.r').length>3`, lang + ': and on to the devices');
  await p.run(`location.hash='#move'`);
  await p.until(`!!document.getElementById('mv-host')`, lang + ': the end is shown once');
  await p.run(`location.hash='#zigbee'`);
  await p.until(`!!document.querySelector('[data-a=zbFw]')`);
  await p.run(`HTMLInputElement.prototype.click=function(){}`);
  await act('zbFw');
  ok(await p.run(`document.getElementById('f-any').accept`) === '.hex', 'its radio takes .hex files');
};

// Zigbee is off here and the old bridge still runs: everything is put in its
// place, and before Zigbee goes on somebody has to say that the old one is off.
const ahead = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), en = lang === 'en', w = (a, b) => en ? a : b, has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + (why || x), 20000);
  const pic = async n => { await sleep(350); await shot(lang, 'ahead-' + n); };
  if (!en) await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'dark'}]});
  await m.api('PUT', '/api/lang', {lang});
  await m.api('PUT', '/api/zigbee', {on: false});
  await sleep(4500);
  await p.open(m.base + '/?' + lang + '#zigbee');
  await p.until(`!!document.querySelector('[data-v="#move"]')`, lang + ': the way in while Zigbee is off');
  await p.run(`document.querySelector('[data-v="#move"]').click()`);
  await p.until(`!!document.getElementById('mv-host')`);
  await p.type('mv-host', '192.0.2.9');
  await p.run(`document.querySelector('form[data-f=mvRead] button[type=submit]').click()`);
  await has(w('12 Devices Can Move In', '12 個裝置可以搬過來'));
  ok((await text()).includes(w('can go on running', '可以繼續運作')) && !(await text()).includes(w('Now unplug', '現在請拔掉')), lang + ': the old one may go on', await text());
  await pic('ready');
  await act('mvGo');
  await p.until(`!!document.querySelector('.sheet')`);
  await act('mvGoGo');
  await has(w('12 Devices Moved In', '12 個裝置搬過來了'));
  ok((await text()).includes('192.0.2.9') && (await text()).includes(w('once Zigbee is on', '開啟 Zigbee 後')), lang + ': what is left to do', await text());
  await pic('done');
  await p.run(`document.querySelector('[data-v="#devices"].b').click()`);
  await p.until(`location.hash==='#devices'&&document.querySelectorAll('.card.rest .r').length>3`, lang + ': the devices are listed');
  ok(/樓下樓梯燈.*樓上樓梯燈/.test(await p.run(`[...document.querySelectorAll('.card.rest')].at(-1).innerText`)), lang + ': with the names of their keys, before they have told what they are');
  await pic('devices');
  // Also where Zigbee takes Bluetooth's place, which has a question of its own.
  if (en) {
    await m.poke({tight: true});
    ok((await m.get('bluetooth')).one_radio, 'only one radio fits');
    await p.call('Emulation.setDeviceMetricsOverride', {width: 320, height: 640, deviceScaleFactor: 2, mobile: true});
  }
  await p.run(`document.querySelector('[data-a=zbSet]').click()`);
  await p.until(`/192\.0\.2\.9/.test(document.querySelector('.sheet')?.innerText)`, lang + ': the question names the old bridge');
  await pic('question');
  ok((await p.run(`document.querySelector('.sheet').innerText`)).includes(w('Is the old bridge unplugged?', '舊橋接器拔掉電源了嗎？')), lang + ': and asks whether it is unplugged');
  ok((await m.api('PUT', '/api/zigbee', {on: true})).error?.code === 'changed' || !(await m.get('zigbee')).on, lang + ': not without that answer');
  await act('zbSetGo');
  await p.until(`location.hash==='#devices'&&!document.querySelector('.card.rest')&&document.querySelectorAll('.lrb[data-a=nav]').length>3`, lang + ': on, and they work', 20000);
};

// The old bridge's backup in place of the bridge: here it was this board.
const backup = async (p, m, lang) => {
  const {text, act, shot} = lampTools(p), w = lang === 'en' ? {bad: 'isn’t a backup', title: 'The Backup of old-bridge', hand: 'Left for You', got: '12 Devices Can Move In', here: 'nothing to unplug', plug: 'Leave the old bridge unplugged', left: 'stay behind', done: '12 Devices Moved In'} :
    {bad: '不是給這台橋接器的備份', title: 'old-bridge 的備份', hand: '需要自己處理', got: '12 個裝置可以搬過來', here: '沒有東西要拔', plug: '請不要再接上', left: '不會搬過來', done: '12 個裝置搬過來了'};
  const has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + (why || x), 20000), pic = async n => { await sleep(350); await shot(lang, 'mvf-' + n); };
  const pick = lines => p.run(`(()=>{const i=document.getElementById('f-any'),d=new DataTransfer();d.items.add(new File([${JSON.stringify(lines.map(x => JSON.stringify(x)).join('\n') + '\n')}],'x.jsonl'));i.files=d.files;i.dispatchEvent(new Event('change',{bubbles:true}))})()`);
  const rule = (id, name) => ({id, name, on: true, when: [{t: 'value', dev: HALL, ep: 1, attr: 'Power', op: 'changes'}], do: [{a: 'set', dev: LAMP, cmd: 'Power', v: ['$']}]});
  await m.api('PUT', '/api/lang', {lang});
  const own = (await m.get('rules')).rules.length;
  await p.open(m.base + '/?' + lang + '#move');
  await p.until(`!!document.querySelector('[data-a=mvPick]')`);
  await p.run(`HTMLInputElement.prototype.click=function(){}`);
  await pic('start');
  await act('mvPick');
  await pick([{type: 'something else'}]);
  await has(w.bad, 'another file');
  await act('mvPick');
  await pick([{namibridge32: 'import', v: 1, host: '192.0.2.7', name: 'old-bridge', tasmota: '13.0.0.1', at: 1, devices: 12}, {cmd: 'ZbConfig', answer: {}}, {put: 'mqtt', body: {enabled: true, host: '192.0.2.20', port: 1883, user: ''}},
    {put: 'drivers/made_up.zb', text: '#Z2Tv1\n:ACME*\n'}, {put: 'rules', body: {rules: [rule('t1', 'Old one'), rule('t2', 'Old two')], links: []}}, {note: 'script', name: 'odd.be', line: 7, text: "tasmota.add_rule('Odd#Thing', def () end)", why: 'what sets it off'}]);
  await has(w.title);
  const said = await text();
  ok(said.includes(w.hand) && said.includes('odd.be:7'), lang + ': what is left to do by hand');
  ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ': the backup fits');
  await pic('holds');
  for (const again of [false, true]) {
    if (again) { await act('mvDrop'); await p.until(`!!document.querySelector('[data-a=mvPick]')`); await pick([{namibridge32: 'import', v: 1, host: '192.0.2.7', name: 'old-bridge', devices: 12}, {cmd: 'ZbConfig', answer: {}}, {put: 'rules', body: {rules: [rule('t1', 'Old one'), rule('t2', 'Old two')], links: []}}]); await has(w.title); }
    await act('mvBring');
    await has(w.got);
    ok((await m.get('rules')).rules.length === own + 2, lang + ': its triggers beside our own' + (again ? ', once' : ''));
  }
  ok((await m.get('drivers')).drivers.some(d => d.name === 'made_up.zb' || d.name === 'made_up'), lang + ': its driver');
  const ready = await text();
  ok(ready.includes(w.here) && !ready.includes(w.left), lang + ': it was this board');
  await pic('ready');
  await act('mvGo');
  await p.until(`!!document.querySelector('.sheet')`);
  ok((await p.run(`document.querySelector('.sheet').innerText`)).includes(lang === 'en' ? 'nothing has to be paired again' : '不需要重新配對'), lang + ': the same network, so no word of pairing again');
  await pic('question');
  await act('mvGoGo');
  await has(w.done);
  ok(!(await text()).includes(w.plug), lang + ': no other bridge to keep off');
  await pic('done');
};

// A Yeelight lamp on the home's network: found, added, run as any lamp, and what
// is said when it can't be found or doesn't answer.
const DESK = '00021A2B3C4D5E6F';
const wifi = async (p, m, lang, pre) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b, pic = n => shot(pre, 'yl-' + n);
  const has = (x, why, ms) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, ms || 8000);
  const ask = async host => { await p.type('yl-ip', host); await p.run(`document.getElementById('yl-ip').form.requestSubmit()`); };
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#add');
  await p.until(`!!document.querySelector('[data-v="#yeelight"]')`, 'under Add');
  await pic('add');
  await p.run(`document.querySelector('[data-v="#yeelight"]').click()`);
  await has(w('正在搜尋燈', 'Searching for lamps'));
  if (zh) {
    // A router that keeps the search from the lamps.
    await has('沒有找到燈');
    await pic('none');
    await ask('192.168.1');
    await has('位址不正確', 'half an address');
    await pic('bad');
    ok(await p.run(`document.activeElement.id`) === 'yl-ip', 'and the field has the focus');
    await ask('192.168.1.250');
    await has('正在詢問 192.168.1.250');
    await has('192.168.1.250 沒有回應');
    await pic('nobody');
    await ask('192.168.1.31');
  } else {
    await p.until(`document.querySelectorAll('[data-a=ylKeep]').length===2`, 'both lamps that answer');
    await pic('found');
  }
  await p.until(`!!document.querySelector('[data-a=ylKeep]')`);
  await p.run(`document.querySelector('[data-a=ylKeep][data-v="${DESK}"]').click()`);
  await p.until(`location.hash==='#device/${DESK}'&&!!document.getElementById('nm')`, 'its name is asked for at once');
  await p.type('nm', w('書桌燈', 'Desk lamp'));
  await p.run(`document.getElementById('nm').form.requestSubmit()`);
  await p.until(`!document.querySelector('.sheet')&&document.querySelector('h1').innerText===${JSON.stringify(w('書桌燈', 'Desk lamp'))}`);
  await pic('device');
  ok(/Wi-Fi/.test(await text()) && (await text()).includes('192.168.1.31'), 'how it is reached');
  ok(!await p.run(`!!document.querySelector('[data-a=dvAsk],[data-v="#map/${DESK}"]')`), 'nothing that is Zigbee’s');
  ok(await p.run(`(()=>{const e=document.getElementById('sl-ct1');return e.min+'-'+e.max})()`) === '154-370', 'the warmth it can do');
  await p.run(`document.querySelector('.pwr').click()`);
  await has(w('裝置已確認', 'Confirmed'));
  ok(await p.run(`document.querySelector('.pwr').getAttribute('aria-checked')`) === 'false', 'off');
  await act('more');
  ok((await text()).includes('Yeelight desklamp') && !await p.run(`!!document.getElementById('rw-cmd')`), 'more about it, without raw commands');
  await p.run(`document.querySelector('[data-a=dvRm]').click()`);
  await has(w('橋接器不再控制它', 'stops controlling it'));
  await pic('remove');
  await act('close');
  await p.run(`location.hash='#add'`);
  await p.until(`!!document.querySelector('[data-v="#yeelight"]')`);
  await p.run(`document.querySelector('[data-v="#yeelight"]').click()`);
  await p.until(`!!document.getElementById('yl-ip')`);
  if (zh) await ask('192.168.1.31');
  await p.until(`!!document.querySelector('.bdg')`, 'known the next time');
  ok((await text()).includes(w('書桌燈', 'Desk lamp')) , 'by its name');
  await pic('known');
};
// One that lost its power.
const wifiGone = async (p, m) => {
  const {text, shot} = lampTools(p);
  await p.open(m.base + '/?en#device/' + DESK);
  await p.until(`document.body.innerText.includes('LAN Control')`, 'it says what to check');
  await p.run(`document.querySelector('.pwr').click()`);
  await p.until(`document.body.innerText.includes('trying again')`, 'the bridge goes on trying', 9000);
  await shot('gone', 'yl-trying');
  await p.until(`document.body.innerText.includes('Not confirmed')||document.body.innerText.includes('previous state')||document.body.innerText.includes('No confirmation')`, 'and gives up', 14000);
  ok(await p.run(`document.querySelector('.pwr').getAttribute('aria-checked')`) === 'false' && (await text()).includes('State unknown'), 'and nobody says that it is on');
  await p.run(`document.querySelector('[data-v="#yeelight/${DESK}"]').click()`);
  await p.until(`document.querySelectorAll('.bdg').length===1`, 'searched again from there');
  await p.run(`document.querySelector('.top [data-a]').click()`);
  await p.until(`location.hash==='#device/${DESK}'`, 'and back to it');
  ok(!(await text()).includes('undefined'), 'whole');
};

// A Bridge Pro without Bluetooth, whose lamps on the home's network don't need it.
// Without Bluetooth Zigbee is switched off all the same, for another bridge to
// take over or to get this one ready beside it, and on again.
const zigbeeOff = async (p, m, pre, pages) => {
  for (const [lang, off, on, ask] of [['zh-Hant', 'Zigbee 已關閉', '開啟 Zigbee', '關閉 Zigbee？'], ['en', 'Zigbee is off', 'Turn On Zigbee', 'Turn off Zigbee?']]) {
    const {text, act, shot} = lampTools(p), has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ' ' + (why || x), 20000);
    await m.api('PUT', '/api/lang', {lang});
    if (lang === 'en') {    // once on a small phone, in the dark
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'dark'}]});
      await p.call('Emulation.setDeviceMetricsOverride', {width: 320, height: 640, deviceScaleFactor: 2, mobile: true});
    }
    await p.open(m.base + '/?' + lang + '#bridge');
    await shot(lang, pre + '-on-bridge');
    await act('zbSet');
    await has(ask);
    ok(!/bluetooth|藍牙/i.test(await text()), lang + ': the question speaks of Bluetooth', await text());
    ok((await text()).includes(lang === 'en' ? 'save a backup first' : '請先儲存備份'), lang + ': it says what to do first', await text());
    await shot(lang, pre + '-off-ask');
    await act('zbSetGo');
    await p.until(`document.querySelector('[data-a=zbSet]')?.getAttribute('aria-checked')==='false'&&!document.querySelector('.sheet')`, lang + ': off after a restart', 20000);
    ok((await m.get('zigbee')).state === 'disabled', lang + ': it is off');
    for (const s of pages.split(' ')) {
      await p.run(`location.hash='#${s}'`);
      await p.until(`location.hash==='#${s}'`, lang + ' ' + s);
      if (/^(devices|groups|add|map|zigbee|triggers|device\/)/.test(s)) await has(off, s + ': says that Zigbee is off');
      await sleep(400);
      const t = await text();
      if (/^(devices|groups|add|map|zigbee|device\/)/.test(s)) ok(t.includes(on), lang + ' ' + s + ': and offers to turn it on', t);
      ok(!/bluetooth|藍牙|undefined/i.test(t), lang + ' ' + s + ': speaks of Bluetooth while Zigbee is off', t);
      ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ' ' + s + ' fits');
      await shot(lang, pre + '-off-' + s.split('/')[0]);
    }
    await p.run(`location.hash='#bridge'`);
    await act('zbSet');
    await act('zbSetGo');
    await p.until(`document.querySelector('[data-a=zbSet]')?.getAttribute('aria-checked')==='true'&&!document.querySelector('.sheet')`, lang + ': on again', 20000);
    ok((await m.get('zigbee')).on, lang + ': it is on');
  }
};
const wifiOnly = async (p, m) => {
  const {text, shot} = lampTools(p), no = async where => ok(!/Bluetooth|undefined/.test(await text()), where + ': not a word of Bluetooth', (await text()).match(/.*Bluetooth.*/g));
  await p.open(m.base + '/?en#devices');
  await p.until(`document.body.innerText.includes('Desk lamp')`, 'the lamp is in the list');
  await no('the list');
  await p.run(`document.querySelector('[data-v="#device/${DESK}"]').click()`);
  await p.until(`!!document.querySelector('.pwr')`);
  const was = await p.run(`document.querySelector('.pwr').getAttribute('aria-checked')`);
  await p.run(`document.querySelector('.pwr').click()`);
  await p.until(`document.querySelector('.pwr').getAttribute('aria-checked')!=='${was}'&&document.body.innerText.includes('Confirmed')`, 'it is switched');
  await no('its page');
  await shot('only', 'yl-device');
  for (const s of ['bridge', 'radios', 'add', 'groups', 'triggers']) {
    await p.run(`location.hash='#${s}'`);
    await sleep(700);
    await no(s);
    if (s === 'add') await shot('only', 'yl-add');
  }
  await p.run(`location.hash='#add'`);
  await p.until(`!!document.querySelector('[data-v="#yeelight"]')`, 'and another can be added');
  await zigbeeOff(p, m, 'wifi', 'bridge devices groups add map zigbee move triggers device/' + HALL);
};

// What can be set on Tuya's devices: asked when the page opens, shown as the
// device says it, and nothing it doesn't know.
const PLUG = 'FADEC000A55A1A03';
// New firmware for a device, of a build that has it (USE_DEVICE_UPDATES).
const updates = async (p, m, lang, pre) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b, pic = n => shot(pre, 'up-' + n);
  const has = (x, why, ms) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, ms || 8000);
  // A maker puts something of its own before the file, and after it.
  const pick = (version, type = 513, magic = 0x1E, size = 3000) => p.run(`(()=>{const n=${size},b=new Uint8Array(20+n+9),v=new DataView(b.buffer);b.set([${magic},0xF1,0xEE,0x0B],20);v.setUint16(30,4742,true);v.setUint16(32,${type},true);v.setUint32(34,${version},true);v.setUint32(72,n,true);const i=document.getElementById('f-any'),d=new DataTransfer();d.items.add(new File([b],'x.ota'));i.files=d.files;i.dispatchEvent(new Event('change',{bubbles:true}))})()`);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#device/' + HALL);
  await act('more');
  await p.until(`!!document.querySelector('[data-v="#devfw/${HALL}"]')`, 'the way there, on the device');
  await p.run(`HTMLInputElement.prototype.click=function(){}`);
  await pic('device');
  await p.run(`document.querySelector('[data-v="#devfw/${HALL}"]').click()`);
  await has(w('正在詢問裝置', 'Asking the device'));
  await has('0x00001005', 'what it runs');
  await pic('known');

  // Zigbee2MQTT's list, which the page asks GitHub for when it is told to.
  const HUB = 'https://raw.githubusercontent.com/Koenkk/zigbee-OTA/', asked = [];
  const {model, manuf: maker} = (await m.api('GET', '/api/devices')).devices.find(d => d.ieee === HALL);
  const entry = (v, more) => ({fileName: 'x.ota', fileVersion: v, fileSize: 3085, url: HUB + 'master/images/' + v + '.ota', imageType: 513, manufacturerCode: 4742, sha512: '', otaHeaderString: '', ...more});
  const file = (v, cut = 0) => { const b = Buffer.alloc(3085 - cut); b.set([0x1E, 0xF1, 0xEE, 0x0B], 20); b.writeUInt16LE(4742, 30); b.writeUInt16LE(513, 32); b.writeUInt32LE(v, 34); b.writeUInt32LE(3000, 72); return b; };
  let list = null, body = null;
  await p.serve(HUB, (url, q) => { asked.push([url, q]); return url === HUB + 'master/index.json' ? list && {body: JSON.stringify(list)} : body && {body}; });
  // The page keeps the list for ten minutes.
  const check = async say => { await p.run('Date.now=(o=>()=>o()+660000)(Date.now)'); await act('upCheck'); await has(say); };
  ok(!asked.length, 'nobody outside is asked by itself');
  await check(w('連不到 GitHub', 'GitHub can’t be reached'));
  await pic('offline');
  list = [entry(0x1010, {imageType: 514}), entry(0x1010, {modelId: 'other'}), entry(0x1010, {manufacturerName: ['nobody']}), entry(0x1010, {hardwareVersionMin: 2, hardwareVersionMax: 3}), entry(0x1010, {url: 'https://example.com/x.ota'})];
  await check(w('清單裡沒有這款裝置', 'no firmware for this kind'));
  await pic('none');
  list.push(entry(0x1005), entry(0x1001));
  await check(w('已經是清單上最新', 'newest version on the list'));
  await pic('newest');
  list.push(entry(0x2000, {minFileVersion: 0x1006}));
  await check(w('不能從裝置目前的版本', 'not one that can follow'));
  // One the bridge has no room for isn't offered: it says so, with both sizes.
  list.push(entry(0x1012, {fileSize: 832000}));
  await check(w('有新版韌體 0x00001012，但檔案有 813 KB，超過這台橋接器能存放的 195 KB', 'new version, 0x00001012, but its file has 813 KB and this bridge can hold 195 KB'));
  ok(!await p.run(`!!document.querySelector('[data-a=upNew],.sheet')`) && await p.run(`document.querySelector('.alert[role=alert]').innerText`).then(x => x.includes(w('放不下這個新版', 'too large for this bridge'))), 'and there is nothing to tap');
  await pic('large');
  // A smaller one before it is offered instead.
  list.push(entry(0x1008), entry(0x1010, {modelId: model, manufacturerName: ['nobody', maker], minFileVersion: 0x1005, maxFileVersion: 0x1007}));
  await check(w('有新版 0x00001010', 'Version 0x00001010 is available'));
  ok(!await p.run(`!!document.querySelector('[data-a=upCheck]')`), 'the button is for updating now');
  await pic('found');
  const n = asked.length;
  await act('upNew');
  await p.until(`/0x00001005.*0x00001010/s.test(document.querySelector('.sheet')?.innerText)`, 'the question comes before the download');
  ok(asked.length === n, 'nothing is fetched yet');
  await act('upFetchGo');
  await has(w('下載沒有完成', 'download didn’t finish'));
  for (const wrong of [file(0x1010, 5), file(0x1011)]) {
    body = wrong;
    await act('upNew');
    await act('upFetchGo');
    await has(w('和清單不符', 'isn’t the one on the list'));
  }
  await pic('download');
  ok(/0x00001005/.test(await text()), 'and the device keeps what it has');
  ok(asked.length > 6 && asked.every(([url, q]) => !url.includes('?') && q.method === 'GET' && q.referrerPolicy === 'no-referrer' && !q.headers.Referer && (!q.headers.Origin || q.headers.Origin === 'null') && !JSON.stringify(q).includes('127.0.0.1')), 'GitHub isn’t told whose page it is', JSON.stringify(asked[0]));

  for (const [v, type, magic, say] of [[0x1010, 513, 0, w('不是 Zigbee', 'isn’t firmware')], [0x1010, 514, 0x1E, w('另一款裝置', 'another kind')], [0x1005, 513, 0x1E, w('沒有比裝置', 'isn’t newer')]]) {
    await act('upPick');
    await pick(v, type, magic);
    await has(say, 'turned away before it is sent');
  }
  ok(!await p.run(`!!document.querySelector('.sheet')`), 'and not asked about');
  await pic('wrong');
  // Larger than the bridge can hold: turned away with both sizes, and when there
  // is less room than it said a moment ago, by the bridge.
  await act('upPick');
  await pick(0x1010, 513, 0x1E, 250000);
  await has(w('檔案有 245 KB，超過這台橋接器能存放的 195 KB', 'has 245 KB, and this bridge can hold 195 KB'), 'how large it is, and how large it may be');
  ok(!await p.run(`!!document.querySelector('.sheet')`), 'and it is not asked about');
  await pic('large-file');
  await m.poke({fw_room: 200000, told: 300000});
  await p.open(m.base + '/?again' + lang + '#devfw/' + HALL);
  await p.run(`HTMLInputElement.prototype.click=function(){}`);
  await has('0x00001005');
  await act('upPick');
  await pick(0x1010, 513, 0x1E, 250000);
  await act('upGo');
  await has(w('檔案太大', 'file is too large'), 'the bridge says why not');
  await m.poke({fw_room: 200000});
  await p.open(m.base + '/?once' + lang + '#devfw/' + HALL);
  await p.run(`HTMLInputElement.prototype.click=function(){}`);
  await has('0x00001005');
  ok(/0x00001005/.test(await text()), 'and another file can be picked');
  await act('upPick');
  await pick(0x1010);
  await p.until(`/0x00001005.*0x00001010/s.test(document.querySelector('.sheet')?.innerText)`, 'the question says from what to what');
  await pic('question');
  await act('upGo');
  await has(w('正在傳送到裝置', 'Sending to the device'));
  await pic('sending');
  ok(/%/.test(await text()), 'how far it is');
  // Another device has to wait, and this one goes on without its page.
  await p.run(`location.hash='#devfw/${PLUG}'`);
  await has(w('正在更新另一個裝置', 'Another device is being updated'));
  await pic('other');
  await p.run(`location.hash='#devfw/${HALL}'`);
  await has(w('更新完成', 'Updated'), 'it goes on without the page', 20000);
  ok((await text()).includes('0x00001010'), 'and names the new version');
  await pic('done');
  await act('nav');
  await p.until(`location.hash==='#device/${HALL}'`);
  // Stopped on the way.
  await p.run(`location.hash='#devfw/${PLUG}'`);
  await has('0x00001005');
  await act('upPick');
  await pick(0x2000);
  await act('upGo');
  await has(w('正在傳送到裝置', 'Sending to the device'));
  await act('upStop');
  await has(w('已停止更新', 'was stopped'));
  await pic('stopped');
  // From the list to the end.
  list = [entry(0x1010)];
  body = file(0x1010);
  await act('upAsk');
  await has('0x00001005');
  await check(w('有新版 0x00001010', 'Version 0x00001010 is available'));
  await act('upNew');
  await act('upFetchGo');
  await has(w('正在傳送到裝置', 'Sending to the device'));
  await has(w('更新完成', 'Updated'), 'with the file from the list', 20000);
  // One that finds the file unfit, and one that never answers.
  await p.run(`location.hash='#devfw/${BATH}'`);
  await has('0x00001005');
  await act('upPick');
  await pick(0x2000);
  await act('upGo');
  await has(w('沒有接受這個檔案', 'didn’t take this file'), '', 20000);
  await pic('refused');
  await p.run(`location.hash='#devfw/${GARAGE}'`);
  await has(w('裝置沒有回應', 'No answer from the device'));
  await pic('silent');
  await act('upAsk');
  await has(w('正在詢問裝置', 'Asking the device'));
};

// The same, found when a device is read again: only then, and it asks at once.
const along = async (p, m, lang, pre) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b, pic = n => shot(pre, 'along-' + n);
  const says = (x, why, ms) => p.until(`document.querySelector('[data-a=dvAsk] .t2')?.textContent.includes(${JSON.stringify(x)})`, why || x, ms || 12000);
  const see = () => p.run(`document.querySelector('[data-a=dvAsk]').scrollIntoView({block:'center'})`);
  const HUB = 'https://raw.githubusercontent.com/Koenkk/zigbee-OTA/', asked = [];
  const entry = v => ({fileVersion: v, fileSize: 3085, url: HUB + 'master/images/' + v + '.ota', imageType: 513, manufacturerCode: 4742});
  const file = Buffer.alloc(3085);
  file.set([0x1E, 0xF1, 0xEE, 0x0B], 20); file.writeUInt16LE(4742, 30); file.writeUInt16LE(513, 32); file.writeUInt32LE(0x1010, 34); file.writeUInt32LE(3000, 72);
  let list = null;
  await p.serve(HUB, url => { asked.push(url); return url === HUB + 'master/index.json' ? list && {body: JSON.stringify(list)} : {body: file}; });
  const again = async say => { await p.run('Date.now=(o=>()=>o()+660000)(Date.now)'); await act('dvAsk'); await says(say); };
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#device/' + HALL);
  await says('GitHub', 'it says beforehand whom it asks');
  ok(!await p.run(`!!document.querySelector('[data-v^="#devfw/"]')`), 'and the page for files is out of the way');
  await see();
  await pic('before');
  await sleep(1500);
  ok(!asked.length, 'nobody outside is asked by itself');
  await act('dvAsk');
  await says(w('正在讀取', 'Asking'), 'first what it can do');
  ok(await p.run(`document.querySelector('[data-a=dvAsk]').disabled`), 'once at a time');
  await pic('busy');
  await says(w('連不到 GitHub', 'GitHub can’t be reached'));
  list = [entry(0x1005)];
  await again(w('沒有新版韌體', 'No new firmware'));
  ok(!await p.run(`!!document.querySelector('.sheet')`), 'nothing to ask then');
  await see();
  await pic('none');
  // Too large for the bridge: said where one tapped, and nothing is offered.
  list = [{...entry(0x1012), fileSize: 832000}];
  await again(w('檔案有 813 KB，超過這台橋接器能存放的 195 KB', 'has 813 KB and this bridge can hold 195 KB'));
  await sleep(500);
  ok(!await p.run(`!!document.querySelector('.sheet,[data-a=upNew]')`) && !asked.some(u => u.endsWith('.ota')), 'a file it has no room for is neither offered nor fetched');
  await see();
  await pic('large');
  // Whoever left isn't asked anything.
  list = [entry(0x1010)];
  await p.run('Date.now=(o=>()=>o()+660000)(Date.now)');
  await act('dvAsk');
  await p.run(`location.hash='#devices'`);
  await sleep(4000);
  ok(!await p.run(`!!document.querySelector('.sheet')`), 'nobody is asked on another page');
  await p.run(`location.hash='#device/${HALL}'`);
  await p.until(`document.querySelector('[data-a=dvAsk]')?.dataset.v==='${HALL}'`);
  await act('dvAsk');
  await p.until(`/0x00001005.*0x00001010/s.test(document.querySelector('.sheet')?.innerText)`, 'a new one is asked about at once', 12000);
  ok(!asked.some(u => u.endsWith('.ota')), 'before anything is fetched');
  await pic('question');
  await act('close');
  await says('0x00001010', 'no is an answer');
  await see();
  await pic('later');
  const size = (width, dark) => Promise.all([p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true}), p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]})]);
  await size(320, true);
  await see();
  await pic('later-320');
  await act('upNew');
  await pic('question-320');
  await act('close');
  await size(390, false);
  await act('upNew');
  await act('upFetchGo');
  await p.until(`location.hash==='#devfw/${HALL}'&&document.body.innerText.includes(${JSON.stringify(w('正在傳送到裝置', 'Sending to the device'))})`, 'then it goes on where one sees how far it is', 12000);
  await p.run(`location.hash='#device/${HALL}'`);
  await p.until(`!!document.querySelector('.r[data-v="#devfw/${HALL}"]')&&document.querySelector('[data-a=dvAsk]').disabled`, 'and the device says so meanwhile', 8000);
  await see();
  await pic('running');
  await says(w('更新完成', 'Updated'), 'to the end', 20000);
  // One that never answers.
  await p.run(`location.hash='#device/${GARAGE}'`);
  await p.until(`document.querySelector('[data-a=dvAsk]')?.dataset.v==='${GARAGE}'`);
  await act('dvAsk');
  await says(w('裝置沒有回應', 'No answer from the device'));
};

const AIR = 'FADEC000A55A2B03', AIR_NODE = 11011;
const wake = async (p, m, lang) => {
  const zh = lang !== 'en', w = (a, b) => zh ? a : b, {text, act} = lampTools(p), poke = d => m.api('POST', '/api/mock/home', d);
  const has = (x, why, ms = 6000) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, ms);
  const pic = async n => { await sleep(350); ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), 'wake ' + n + ' fits'); if (SHOTS) await p.shot(join(SHOTS, 'wake-' + lang + '-' + n + '.png')); };
  const pick = a => p.run(`document.querySelector('[data-a=wkPick][data-v="1/${a}"]').click()`), send = `document.querySelector('form[data-f=wkGo] [type=submit]')`;
  const talk = () => p.run(`[...document.querySelectorAll('.talk li')].map(l=>(l.classList.contains('its')?'< ':'> ')+(l.classList.contains('gone')?'~':'')+l.querySelector('span').textContent)`);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#device/' + HALL);
  await p.until(`!!document.querySelector('[data-a=dvRm]')`);
  await act('more');
  ok(!await p.run(`!!document.querySelector('[data-v^="#wake/"]')`), 'a switch listens all the time');
  await p.run(`location.hash='#device/${AIR}'`);
  await has(w('樓梯間溫濕度計', 'Landing climate'), 'the thermometer').catch(() => {});
  if (!await p.run(`!!document.querySelector('.disc.open')`)) await act('more');
  await p.until(`!!document.querySelector('[data-v="#wake/${AIR}"]')`, 'among the rest of what it can do');
  await p.run(`document.querySelector('[data-v="#wake/${AIR}"]').click()`);

  // Choosing: nothing is chosen before, and the button says what it will do.
  await p.until(`!!${send}`, 'the choices');
  ok(await p.run(`${send}.getBoundingClientRect().bottom<=innerHeight-60||innerWidth<360`), 'its button is in sight');
  ok(await p.run(`${send}.disabled&&${send}.textContent===${JSON.stringify(w('請先選擇', 'Choose something first'))}`), 'nothing chosen yet');
  ok((await text()).includes(w('上次：23.5', 'Last: 23.5')), 'what it said last', await text());
  await pic('choose');
  await pick('Temperature');
  await pick('BatteryVoltage');
  await p.until(`!${send}.disabled&&/2/.test(${send}.textContent)`, 'two of them');
  await p.type('wk-own', 'Nonsense');
  await p.until(`/3/.test(${send}.textContent)`);
  await p.run(`${send}.click()`);
  await has(w('不認得這個名稱', 'doesn’t know this name'), 'a name nobody knows');
  await pic('odd');
  await p.type('wk-own', '');
  await p.until(`/2/.test(${send}.textContent)`, 'what was chosen stays');
  await p.run(`${send}.click()`);

  // Asleep: one question that never arrived.
  await has(w('還沒醒來', 'Not awake yet'), 'it sleeps');
  await p.until(`!!document.querySelector('.talk li.gone')`, 'the question went nowhere', 8000);
  ok((await talk()).length === 1, 'one line of it', await talk());
  await pic('asleep');
  // On the device's page it stands in sight now, and leaving changes nothing.
  await p.run(`location.hash='#device/${AIR}'`);
  await p.until(`!!document.querySelector('[data-v="#wake/${AIR}"]')&&document.body.innerText.includes(${JSON.stringify(w('等它醒來', 'Waiting for it'))})`, 'in sight while it waits');
  await p.run(`document.querySelector('[data-v="#wake/${AIR}"]').scrollIntoView({block:'center'})`);
  await pic('row');
  await p.run(`location.hash='#wake/${AIR}'`);
  await has(w('還沒醒來', 'Not awake yet'));

  // Again and again, while somebody presses its button.
  await act('wkOften');
  await has(w('現在請按裝置上的按鈕', 'Press the device’s button now'), 'it says what to do');
  await p.until(`/${w('問了 [2-9] 次', 'Asked [2-9] times')}/.test(document.body.innerText)`, 'many tries are one line', 16000);
  ok((await talk()).filter(l => l.includes('~')).length === 1, 'and stay one', await talk());
  await pic('often');
  await act('wkOften');
  await p.until(`document.getElementById('wk-often').getAttribute('aria-checked')==='false'`, 'off again');

  // It wakes and misses the question; then has it and says nothing; then answers.
  await poke({wakes: AIR_NODE, does: 'misses'});
  await has(w('它醒過，但沒收到問題', 'It woke but missed the question'), 'awake, and out of luck');
  ok((await talk()).some(l => l === '< ' + w('醒來了', 'Woke up')), 'its own side of it', await talk());
  await pic('missed');
  await poke({wakes: AIR_NODE, does: 'dumb'});
  await has(w('它醒著，但沒有回答', 'It’s awake but doesn’t answer'), 'it had the question');
  ok((await talk())[0].startsWith('< ~'), 'an answer that is missing', await talk());
  await pic('silent');
  await poke({wakes: AIR_NODE, lacks: ['BatteryVoltage']});
  await has(w('問完了，有些沒有讀到', 'Finished, but not everything was read'), 'one is missing');
  ok((await text()).includes(w('裝置沒有這一項', 'The device doesn’t have this')) && /23.5\s°C/.test(await text()), 'the value, and why there is no other', await text());
  ok(!await p.run(`!!document.getElementById('wk-often')`), 'nothing left to ask for');
  await pic('part');

  // The same again, all of it this time. Then something else.
  await act('wkAgain');
  await has(w('還沒醒來', 'Not awake yet'), 'from the start');
  ok((await m.get('devices/' + AIR + '/reads')).items.map(i => i.name).join() === 'Temperature,BatteryVoltage', 'the same two');
  await poke({wakes: AIR_NODE});
  await has(w('全部讀到了', 'All values read'), 'all of them');
  ok(/2.9\sV/.test(await text()), 'with its unit', await text());
  await pic('done');
  await act('wkStop');
  await p.until(`!!${send}&&${send}.disabled`, 'to choose anew');
  ok((await m.get('devices/' + AIR + '/reads')).state === 'none', 'the bridge has forgotten it');
  // By numbers.
  await p.type('wk-own', '0402/0000');
  await p.until(`!${send}.disabled`);
  await p.run(`${send}.click()`);
  await has('0402/0000');
  await act('wkStop');
  await p.until(`!!${send}`, 'stopped');
  // Four keys, one battery.
  await p.run(`location.hash='#wake/${REMOTE}'`);
  await p.until(`document.querySelectorAll('[data-a=wkPick]').length===4`, 'what is the device’s own stands there once');
  // Eight at once, a typed one among them.
  await poke({node: AIR_NODE, clusters: [0, 1, 1024, 1026, 1027, 1029, 1030]});
  await p.run(`location.hash='#wake/${AIR}'`);
  await p.until(`document.querySelectorAll('[data-a=wkPick]').length===9`, 'nine to choose from', 8000);
  for (let i = 0; i < 8; i++) await p.run(`document.querySelectorAll('[data-a=wkPick]')[${i}].click()`);
  await p.until(`/8/.test(${send}.textContent)&&!${send}.disabled&&document.querySelectorAll('[data-a=wkPick]')[8].disabled`, 'no ninth to tick');
  ok((await text()).includes(w('一次最多 8 項', 'Up to 8 at once')), 'and why', await text());
  await pic('full');
  await p.type('wk-own', '0402/0001');
  await p.until(`${send}.disabled&&document.querySelector('.fe')`, 'none to type either');
  await p.run(`document.querySelectorAll('[data-a=wkPick]')[0].click()`);
  await p.until(`!${send}.disabled&&!document.querySelector('.fe')&&/8/.test(${send}.textContent)`, 'until one is taken away');
  // One that never said what it has: what its model stands for, and its battery and its model can be asked for all the same.
  const picks = `[...document.querySelectorAll('[data-a=wkPick]')].map(b=>b.dataset.v.split('/')[1]).join(' ')`;
  await p.run(`location.hash='#devices'`);
  await p.until(`document.querySelectorAll('.r').length>5`, 'the list');
  await poke({node: AIR_NODE, clusters: null});
  await p.run(`location.hash='#wake/${AIR}'`);
  await p.until(`${picks}==='Temperature Humidity BatteryPercentage BatteryVoltage ModelId SWBuildID'`, 'what every one has', 8000);
  await p.run(`document.querySelector('[data-a=wkPick][data-v$=ModelId]').click()`);
  await p.until(`!${send}.disabled`, 'one of them is chosen');
  await p.run(`${send}.click()`);
  await p.until(`document.querySelector('.talk')`, 'and asked for');
};

const tuya = async (p, m, lang, pre) => {
  const {text, act, shot} = lampTools(p), zh = lang !== 'en', w = (a, b) => zh ? a : b, pic = n => shot(pre, 'tuya-' + n);
  const set = v => p.run(`document.querySelector('[data-a=tuSet][data-v="${v}"]').click()`), on = v => p.run(`document.querySelector('[data-a=tuSet][data-v="${v}"]').getAttribute('aria-pressed')==='true'`);
  const ready = () => p.until(`!!document.querySelector('[data-a=tuSet]')&&!document.querySelector('[data-a=tuSet][disabled]')`, 'it has answered', 8000);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#device/' + LEAK);
  await p.until(`!!document.querySelector('[data-a=dvRm]')`);
  ok(!await p.run(`!!document.querySelector('[data-v^="#tuya/"]')`), 'a sensor has none');
  await p.run(`location.hash='#device/${HALL}'`);
  await p.until(`!!document.querySelector('[data-v="#tuya/${HALL}"]')`, 'the way there, on the device');
  await pic('device');
  await p.run(`document.querySelector('[data-v="#tuya/${HALL}"]').click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('正在詢問', 'Asking the device'))})`, 'it says that it asks');
  await pic('asking');
  await ready();
  ok(await p.run(`document.getElementById('tu-backlight').getAttribute('aria-checked')`) === 'true' && await on('led/0/1') && await on('start/1/2') && await on('start/2/0'), 'as the device has it');
  ok((await text()).includes('Hall light') && !(await text()).includes(w('鎖住', 'Lock the')), 'by the names of its keys, and only what it has', await text());
  ok(!await p.run(`!!document.querySelector('[data-v="led/0/3"]')`), 'a switch has no light that is always on');
  await pic('switch');
  // An answer that gets lost is asked for again.
  await p.run(`(()=>{const f=window.fetch;let n=0;window.fetch=(u,o)=>/settings$/.test(u)&&o.method==='GET'&&!n++?Promise.reject(new Error('lost')):f(u,o)})()`);
  await p.run(`location.hash='#device/${HALL}'`);
  await p.until(`!!document.querySelector('[data-v="#tuya/${HALL}"]')`);
  await p.run(`document.querySelector('[data-v="#tuya/${HALL}"]').click()`);
  // It was asked before: what there is stands there at once, and only how it is set is read.
  await p.until(`!!document.querySelector('[data-a=tuSet][disabled]')&&document.body.innerText.includes(${JSON.stringify(w('正在讀取目前的設定', 'Reading how it is set'))})`, 'its controls at once, without a value yet');
  ok(!await p.run(`!!document.querySelector('.seg [aria-pressed=true]')&&!!document.querySelector('#tu-backlight[disabled]')`), 'and none it doesn’t know');
  await pic('reading');
  const tall = await p.run(`document.querySelector('.main').scrollHeight`);
  await ready();
  await p.until(`!!document.querySelector('[data-a=tuAsk][data-v=anew]')`, 'and it can be asked again');
  ok(await p.run(`document.querySelector('.main').scrollHeight`) === tall, 'nothing has moved by it');
  await pic('read');
  await set('backlight/0/0');
  await p.until(`document.getElementById('tu-backlight').getAttribute('aria-checked')==='false'&&document.body.innerText.includes(${JSON.stringify(w('傳送中', 'Sending'))})`, 'at once, and it says that it is under way');
  await pic('busy');
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('裝置已確認', 'Confirmed by the device'))})&&!document.body.innerText.includes(${JSON.stringify(w('傳送中', 'Sending'))})`, 'the device has said yes', 8000);
  await set('start/2/2');
  await p.until(`document.querySelector('[data-v="start/2/2"]').getAttribute('aria-pressed')==='true'`);
  await sleep(2500);
  const own = (await m.get('devices/' + HALL + '/settings')).items;
  ok(own.find(x => x.key === 'backlight').value === 0 && own.find(x => x.key === 'start' && x.ep === 2).value === 2 && own.find(x => x.key === 'start' && x.ep === 1).value === 2, 'each key for itself', own);
  // Its like, never asked, has them at once as well; and asked anew it is asked for all of them.
  await p.run(`location.hash='#tuya/${STAIRS}'`);
  await p.until(`!!document.querySelector('[data-v="start/2/0"]')&&document.body.innerText.includes('樓下樓梯燈')`, 'its like', 600);
  await ready();
  await p.run(`document.querySelector('[data-a=tuAsk][data-v=anew]').click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('正在詢問', 'Asking the device'))})`, 'asked anew');
  await ready();
  // A plug, whose lock refuses.
  await p.run(`location.hash='#tuya/${PLUG}'`);
  await p.until(`!!document.getElementById('tu-lock')`, 'a plug has others', 8000);
  ok(await on('led/0/3') && !await p.run(`!!document.getElementById('tu-backlight')`), 'its light is always on');
  await pic('plug');
  await p.run(`document.getElementById('tu-lock').click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('沒有接受', 'didn’t accept'))})`, 'it says that nothing came of it', 8000);
  ok(await p.run(`document.getElementById('tu-lock').getAttribute('aria-checked')`) === 'false', 'and shows what is so');
  // Another page asks another device: this one waits, and asks again.
  await p.run(`location.hash='#tuya/${HALL}'`);
  await p.until(`!!document.querySelector('#tu-backlight[disabled]')`);
  await m.api('POST', '/api/devices/' + PLUG + '/settings');
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('正在詢問', 'Asking the device'))})`, 'another one was asked');
  await p.until(`!!document.querySelector('#tu-backlight:not([disabled])')`, 'in its turn', 12000);
  // A scene switch: each key either switches or only tells.
  await p.run(`location.hash='#tuya/${LIVING}'`);
  await p.until(`!!document.querySelector('[data-v="mode/3/1"]')`, 'what its keys are for', 8000);
  ok(await on('mode/1/0') && await on('mode/3/1'), 'each for itself');
  await set('mode/1/1');
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('裝置已確認', 'Confirmed by the device'))})`);
  await p.run(`document.querySelector('[data-v="mode/3/1"]').scrollIntoView({block:'center'})`);
  await pic('mode');
  // Sonoff's adapter, and one that has a setting and doesn't say how it is.
  await p.run(`location.hash='#device/${CHARGER}'`);
  await p.until(`!!document.querySelector('[data-v="#tuya/${CHARGER}"]')`, 'not only Tuya has settings');
  await p.run(`location.hash='#tuya/${CHARGER}'`);
  await p.until(`!!document.getElementById('tu-turbo')`, 'how strong it sends', 8000);
  await pic('turbo');
  await p.run(`document.getElementById('tu-turbo').click()`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('傳送中', 'Sending'))})`);
  await p.until(`!document.body.innerText.includes(${JSON.stringify(w('傳送中', 'Sending'))})&&document.getElementById('tu-turbo').getAttribute('aria-checked')==='true'`, 'it has taken that', 8000);
  await p.run(`location.hash='#tuya/${STRIP}'`);
  await p.until(`!!document.querySelector('#tu-stay_off[disabled]')&&document.body.innerText.includes(${JSON.stringify(w('裝置沒有回應', 'No answer from the device'))})`, 'a value nobody knows', 8000);
  await p.run(`document.getElementById('tu-stay_off').click()`);
  ok(!(await m.get('devices/' + STRIP + '/settings')).items[0].busy, 'isn’t set blindly');
  await pic('unsaid');
  // Bright by steps, a lamp, a curtain; none, and one that keeps quiet.
  await p.run(`location.hash='#tuya/${STUDY}'`);
  await p.until(`!!document.querySelector('[data-v="level/0/2"]')`, 'how bright', 8000);
  await pic('level');
  await p.run(`location.hash='#tuya/${LAMP}'`);
  await p.until(`!!document.getElementById('tu-stay_off')`, 'a lamp', 8000);
  await pic('lamp');
  await p.run(`location.hash='#tuya/${CURTAIN}'`);
  await p.until(`!!document.querySelector('[id^=tu-reverse]')`, 'a curtain', 8000);
  await pic('curtain');
  await p.run(`location.hash='#tuya/${BATH}'`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('沒有可以調整', 'Nothing to Set'))})&&!!document.querySelector('[data-a=tuAsk][data-v=anew]')`, 'one that has none says so', 8000);
  await pic('none');
  await p.run(`location.hash='#tuya/${GARAGE}'`);
  await p.until(`!!document.querySelector('.main [data-a=tuAsk],[data-a=tuAsk]')`, 'one that keeps quiet can be asked again', 12000);
  await pic('silent');
  await act('tuAsk');
  await p.until(`!document.querySelector('[data-a=tuAsk]')`);
  await p.run(`location.hash='#device/${GARAGE}'`);
  await p.until(`!!document.querySelector('[data-a=dvRm]')`);
};

// Lamps on the keys of wall switches: without power, starting, held values, and
// saying which key feeds which lamp.
const circuits = async (p, m, lang) => {
  const {text, act} = lampTools(p), zh = lang !== 'en', w = (en, tw) => zh ? tw : en;
  const SPOT = 'FADEC000A55A5E01', PORCH = 'FADEC000A55A5E02', MIRROR = 'FADEC000A55A5E03', SHED = 'FADEC000A55A5E04', READING = 'FADEC000A55A1A08';
  const dev = async id => (await m.get('devices')).devices.find(x => x.ieee === id), power = async (id, ep = 1) => (await dev(id)).eps[ep - 1].values.Power;
  const pic = async n => { await sleep(400); ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), 'circuits ' + lang + ' ' + n + ' fits'); if (SHOTS) await p.shot(join(SHOTS, 'circuits-' + lang + '-' + n + '.png'), !/sheet/.test(n)); };
  const row = id => `document.querySelector('.fl [data-v="#device/${id}"]')`, sws = id => `document.querySelector('.fl [data-v="${id}/1"]')`;
  const wire = nm => `[...document.querySelectorAll('.fw')].find(e=>e.getAttribute('aria-label').includes(${JSON.stringify(nm)}))`;
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#devices');
  await p.until(`document.querySelectorAll('.fw').length===3`, 'a wire for each key that feeds something');
  // The list: below their switch, and nowhere else unless they are in trouble.
  const list = await text();
  ok(await p.run(`(e=>e.classList.contains('on')&&[...e.querySelectorAll('.t1')].map(x=>x.innerText).join())(${wire('Hall light')})`) === 'Bedroom lamp,Coat rack spot,' + w('Ordinary bulbs', '一般燈泡'), 'the lit wire and what hangs on it');
  ok(await p.run(`(e=>!e.classList.contains('on')&&e.innerText.includes(${JSON.stringify(w('No power', '沒通電'))}))(${wire('Porch light')})`), 'the dark one, with a lamp without power');
  ok(await p.run(`${wire('Bathroom switch')}.classList.contains('solo')&&!${wire('Bathroom switch')}.querySelector('.fk')`), 'one key without a name of its own isn’t named twice');
  ok(list.split('Bedroom lamp').length === 2 && list.split('Mirror lamp').length === 2, 'each once');
  ok(list.split('Coat rack spot').length === 3 && new RegExp(w('Needs a look', '需要留意') + '[\\s\\S]*Coat rack spot[\\s\\S]*' + w('All the others', '其他裝置')).test(list), 'one that doesn’t answer with its key on needs a look, too', list.slice(0, 300));
  ok(!new RegExp(w('Not responding', '沒有回應')).test(await p.run(`${row(PORCH)}.innerText`)) && list.includes(w('May have no power', '可能沒通電')), 'no power is no fault', list.slice(0, 200));
  ok(list.includes(w('23 devices', '23 個裝置')), 'and all are counted', list.slice(-200));
  await pic('list');
  await p.type('find', 'mirror');
  await p.until(`!document.body.innerText.includes('Hall switch')`, 'the search');
  ok((await text()).includes('Bathroom switch') && !!await p.run(`!!${row(MIRROR)}`), 'finds a lamp where it hangs');
  await p.type('find', '');
  await p.until(`document.querySelectorAll('.fw').length===3`);
  // On: its key first, and that is said.
  await p.run(`${sws(PORCH)}.click()`);
  await p.until(`${wire('Porch light')}.classList.contains('on')`, 'the wire is lit at once', 1000);
  ok((await text()).includes(w('Switching on Porch light', '正在打開「Porch light」')) && (await p.run(`${row(PORCH)}.innerText`)).includes(w('Starting…', '正在通電…')), 'it says what else happens', await p.run(`${row(PORCH)}.innerText`));
  await p.until(`${row(PORCH)}.innerText.includes('25%')`, 'on, with what it was to have');
  ok(await power(HALL, 2) === 1 && await power(PORCH) === 1, 'the bridge switched both');
  // Off by itself: the key stays on.
  await p.run(`${sws(PORCH)}.click()`);
  await p.until(`${row(PORCH)}.innerText.includes(${JSON.stringify(w('Off', '關'))})`);
  await sleep(300);
  ok(await power(HALL, 2) === 1 && await power(PORCH) === 0, 'one lamp off, its key on');
  // The lamp's own page, without power.
  await p.run(`location.hash='#device/${MIRROR}'`);
  await p.until(`!!document.querySelector('.box.why')`, 'why it is dark');
  ok(/Bathroom switch/.test(await p.run(`document.querySelector('.box.why').innerText`)) && !await p.run(`!!document.querySelector('.alert')`), 'and nothing red');
  await pic('lamp');
  await act('white', 0);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('Kept until it has power', '通電後就會套用'))})`, 'a white waits');
  await sleep(300);
  ok((await dev(MIRROR)).held.CT === 333 && await power(BATH) === 0, 'and switches nothing on', await dev(MIRROR));
  await sleep(6500);
  ok(!(await text()).includes(w('didn’t answer', '沒有回應')) && await p.run(`document.querySelectorAll('[data-a=white]')[0].getAttribute('aria-checked')||document.querySelectorAll('[data-a=white]')[0].getAttribute('aria-pressed')`) === 'true', 'nobody waits for an answer, and it stays chosen');
  // The key's page: all of them at once.
  await p.run(`document.querySelector('[data-v="#circuit/${BATH}-1"]').click()`);
  await p.until(`location.hash==='#circuit/${BATH}-1'&&document.querySelectorAll('.fl').length===1`);
  await p.run(`(e=>{e.value=30;e.dispatchEvent(new Event('input',{bubbles:true}))})(document.querySelector('[data-i=ciSlide]'))`);
  await p.until(`document.body.innerText.includes('30%')`);
  await sleep(600);
  ok((await dev(MIRROR)).held.Dimmer === 76 && await power(BATH) === 0, 'brightness waits on every lamp of it', (await dev(MIRROR)).held);
  await act('ciWhite', 2);
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('Cool', '白光'))})&&document.querySelectorAll('[data-a=ciWhite]')[2].getAttribute('aria-pressed')==='true'`, 'one white for all');
  await sleep(300);
  const white = (await dev(MIRROR)).held.CT;
  ok(white < 200 && await power(BATH) === 0, 'which waits as well', white);
  await p.run(`document.querySelector('.pwr').click()`);
  await p.until(`document.querySelector('.fw.on')&&${row(MIRROR)}.innerText.includes('30%')`, 'on, and as it was set');
  ok(await power(BATH) === 1, 'the key');
  await pic('circuit');
  // Its lamps: a tick counts at once, and nothing moves under the finger.
  await act('ciAdd');
  await p.until(`!!document.querySelector('.sheet [data-a=ciTick]')`);
  ok(await p.run(`document.querySelector('.sheet [data-a=ciTick]').innerText.includes('Reading lamp')`), 'those without a key come first', await p.run(`document.querySelector('.sheet').innerText`));
  await pic('sheet-add');
  await act('ciTick', 0);
  await p.until(`document.querySelector('.sheet [data-a=ciTick]').getAttribute('aria-checked')==='true'`);
  await sleep(500);
  ok(JSON.stringify((await dev(READING)).fed) === JSON.stringify({dev: BATH, ep: 1}) && await p.run(`document.querySelector('.sheet [data-a=ciTick]').innerText.includes('Reading lamp')`), 'bound, and still at its place', (await dev(READING)).fed);
  // One of another key comes over, and goes back where it was.
  const tick = `document.querySelector('.sheet [data-v="${PORCH}"]')`;
  await p.run(tick + '.click()');
  await p.until(tick + `.getAttribute('aria-checked')==='true'`);
  await sleep(400);
  ok((await dev(PORCH)).fed.dev === BATH, 'moved from another key');
  await p.run(tick + '.click()');
  await p.until(tick + `.getAttribute('aria-checked')==='false'`);
  await sleep(400);
  ok(JSON.stringify((await dev(PORCH)).fed) === JSON.stringify({dev: HALL, ep: 2}), 'and back', (await dev(PORCH)).fed);
  await p.run(`document.querySelector('.sheet .row2 button').click()`);
  await p.until(`!document.querySelector('.sheet')&&document.querySelectorAll('.fl').length===2`, 'both hang there');
  // The key's page and the lamp's open each other; Back doesn't go round.
  for (let i = 0; i < 2; i++) {
    await p.run(`${row(MIRROR)}.click()`);
    await p.until(`location.hash==='#device/${MIRROR}'&&!!document.querySelector('[data-v="#circuit/${BATH}-1"]')`);
    await p.run(`document.querySelector('[data-v="#circuit/${BATH}-1"]').click()`);
    await p.until(`location.hash==='#circuit/${BATH}-1'&&!!${row(MIRROR)}`);
  }
  for (let i = 0; i < 2; i++) { await p.run(`document.querySelector('.top [data-a]').click()`); await sleep(200); }
  ok(await p.run('location.hash') === '#devices', 'Back ends at the list', await p.run('location.hash'));
  await p.run(`location.hash='#circuit/${BATH}-1'`);
  await p.until(`!!document.getElementById('ci-o')`);
  await p.run(`document.getElementById('ci-o').click()`);
  await p.until(`document.querySelectorAll('.fl').length===3`, 'and ordinary bulbs');
  await sleep(300);
  ok(JSON.stringify((await dev(BATH)).others) === '[1]', 'which the bridge knows');
  // From the lamp's side; the key somebody presses on the wall comes first.
  await p.run(`location.hash='#device/${SHED}'`);
  await act('ciPick');
  await p.until(`document.querySelectorAll('.sheet [role=radio]').length>6`);
  ok(await p.run(`[...document.querySelectorAll('.sheet [role=radio]')].findIndex(e=>e.getAttribute('aria-checked')==='true')`) === 1, 'as it is now');
  await m.poke({node: 0x1A07, ep: 2, attr: 'Power', v: 1});
  await p.until(`document.querySelectorAll('.sheet [data-a=ciSet]')[2].innerText.includes('樓上樓梯燈')`, 'the key just pressed comes first', 4000);
  await pic('sheet-pick');
  await act('ciSet', 2);
  await p.until(`document.body.innerText.includes('樓上樓梯燈')&&!document.querySelector('.sheet')`);
  await sleep(300);
  ok(JSON.stringify((await dev(SHED)).fed) === JSON.stringify({dev: STAIRS, ep: 2}), 'bound from the lamp', (await dev(SHED)).fed);
  await act('ciPick');
  await act('ciSet', 0);
  await sleep(500);
  ok(!(await dev(SHED)).fed, 'and always with power again');
  // The switch says what hangs on each key. A key without lamps asks for them.
  await p.run(`location.hash='#device/${HALL}'`);
  await p.until(`!!document.querySelector('[data-v="#circuit/${HALL}-1"]')`);
  ok(/Bedroom lamp.{1,2}Coat rack spot/.test(await p.run(`document.querySelector('[data-v="#circuit/${HALL}-1"]').innerText`)), 'its lamps on the switch');
  await p.run(`location.hash='#circuit/${STUDY}-3'`);
  await p.until(`document.querySelectorAll('[data-a=ciAdd]').length===1&&!!document.querySelector('.empty')`, 'an empty one');
  await pic('none');
  // In a group: no power is no fault there either, and on lights its key first.
  await m.api('POST', '/api/devices/' + BATH + '/command', {ep: 1, cmd: 'Power', v: [0]});
  const g = await m.get('groups');
  g.groups[0].members.push({dev: MIRROR, ep: 1});
  await m.api('PUT', '/api/groups', g);
  await p.run(`location.hash='#groups'`);
  const mk = `document.querySelector('[data-v="${MIRROR}/1"]')`;
  await p.until(`!!${mk}&&${mk}.innerText.includes(${JSON.stringify(w('No power', '沒通電'))})`, 'without power in its group');
  ok(!await p.run(`!!${mk}.querySelector('.bad')`), 'in grey');
  await pic('group');
  const gk = `document.querySelector('[data-a=grKey][data-v="100"]')`;
  await p.run(`${gk}.click()`);
  await p.until(`${gk}.getAttribute('aria-checked')==='false'`, 'all off');
  await sleep(2500);
  await p.run(`${gk}.click()`);
  await p.until(`${mk}.getAttribute('aria-checked')==='true'`, 'the group is on');
  await sleep(1200);
  ok(await power(BATH) === 1 && await power(MIRROR) === 1, 'and with it the key');
  // The map: without power in grey, and not among those that don't answer.
  await m.api('PATCH', '/api/devices/' + SHED, {fed: {dev: STUDY, ep: 1}});
  await p.run(`location.hash='#map/${SHED}'`);
  await p.until(`(e=>!!e&&e.innerText.includes(${JSON.stringify(w('No power', '沒通電'))}))(document.querySelector('.mpan'))`, 'the map says why it is out of reach');
  await pic('map');
  // A lamp of Bluetooth's hangs on a key as well. It never answers.
  await m.api('POST', '/api/bluetooth/lamp', {do: 'pair'});
  const BULB = (await m.api('POST', '/api/bluetooth/lamp', {do: 'keep', way: 2})).id;
  await m.api('POST', '/api/devices/' + BATH + '/command', {ep: 1, cmd: 'Power', v: [1]});
  await p.run(`location.hash='#circuit/${BATH}-1'`);
  await act('ciAdd');
  const bt = `document.querySelector('.sheet [data-v="${BULB}"]')`;
  await p.until(`!!${bt}`, 'it can be chosen');
  await p.run(`${bt}.click()`);
  await p.until(`${bt}.getAttribute('aria-checked')==='true'`);
  await p.run(`document.querySelector('.sheet .row2 button').click()`);
  await p.until(`!!${row(BULB)}`, 'and hangs there');
  // The page shows it as soon as it is sent.
  for (let i = 0; i < 30 && !(await dev(BULB)).fed; i++) await sleep(100);
  ok(JSON.stringify((await dev(BULB)).fed) === JSON.stringify({dev: BATH, ep: 1}), 'which the bridge knows', await dev(BULB));
  await m.api('POST', '/api/devices/' + BATH + '/command', {ep: 1, cmd: 'Power', v: [0]});
  await p.run(`location.hash='#devices'`);
  await p.until(`!!${row(BULB)}&&${row(BULB)}.innerText.includes(${JSON.stringify(w('No power', '沒通電'))})`, 'without power');
  await pic('bluetooth');
  await p.run(`location.hash='#device/${BULB}'`);
  await p.until(`!!document.querySelector('.box.why')&&!document.querySelector('.alert')`, 'and why');
  await pic('bluetooth-lamp');
  await act('ciPick');
  await p.until(`document.querySelectorAll('.sheet [role=radio]').length>6`);
  ok(!await p.run(`!!document.querySelector('.sheet [data-v="plain"]')`), 'no other switch to choose for one that never answers');
  await pic('sheet-bluetooth');
  await p.run(`document.querySelector('.sheet .row2 button').click()`);
  await p.until(`!document.querySelector('.sheet')`);
  await p.run(`window.TOLD=[];window.TI=setInterval(()=>{var x=(document.querySelector('.cs .t2')||{}).innerText;if(x&&TOLD[TOLD.length-1]!==x)TOLD.push(x)},40);document.querySelector('.pwr').click()`);
  await p.until(`TOLD.includes(${JSON.stringify(w('Sent', '已送出'))})`, 'told what goes on', 6000);
  await p.run('clearInterval(TI)');
  const told = await p.run('TOLD.join("|")');
  ok(told.startsWith(w('Sending…', '傳送中…')) && !told.includes(w('Confirmed', '已確認')) && await power(BULB) === 1 && await power(BATH) === 1, 'sent once it has power, never confirmed', told);
  // While Zigbee is off, every lamp rests in the list, at its own place.
  await m.api('PUT', '/api/zigbee', {on: false});
  await p.open(m.base + '/?' + lang + '#devices');
  await p.until(`!!document.querySelector('.rest')`);
  ok(!await p.run(`!!document.querySelector('.fw')`) && await p.run(`document.querySelectorAll('.rest > *').length`) === 23, 'all 23 rest', await p.run(`document.querySelectorAll('.rest > *').length`));
  ok(await p.run(`(e=>!!e&&!e.closest('.rest'))(document.querySelector('[data-v="#device/${BULB}"]'))`), 'but not a lamp of Bluetooth’s, which has a row of its own then');
  await pic('rest');
  await p.run(`location.hash='#device/${BULB}'`);
  await p.until(`!!document.querySelector('.pwr')`);
  ok(!await p.run(`!!document.querySelector('[data-a=ciPick]')`), 'and can’t be hung elsewhere meanwhile');
  const back = async () => { await sleep(700); for (let i = 0; i < 20 && !await m.get('devices').catch(() => 0); i++) await sleep(300); };
  await back(); // it restarts each time
  await m.api('PUT', '/api/zigbee', {on: true});
  await back();
  // A switch that can't feed a lamp says so.
  ok((await m.api('PATCH', '/api/devices/' + SPOT, {fed: {dev: SPOT, ep: 1}})).error === 'fed', 'not on itself');
};

// The same by keyboard, on a wide screen, and a key with eight lamps.
const circuitKeys = async (p, m) => {
  const key = async (k, code, text) => { for (const type of ['keyDown', 'keyUp']) await p.call('Input.dispatchKeyEvent', {type, key: k, code: k === ' ' ? 'Space' : k, windowsVirtualKeyCode: code, text: type === 'keyDown' ? text : undefined}); };
  const at = what => p.run(`!!document.activeElement.closest(${JSON.stringify(what)})`), READING = 'FADEC000A55A1A08';
  const tabTo = async what => { for (let i = 0; i < 40; i++) { if (await at(what)) return true; await key('Tab', 9); } return false; };
  await p.open(m.base + '/?en#circuit/' + STUDY + '-2');
  await p.until(`document.querySelectorAll('.fl').length===8`, 'eight lamps on one key');
  if (SHOTS) await p.shot(join(SHOTS, 'circuits-wide.png'), true);
  ok(await tabTo('.pwr'), 'the power button by Tab');
  await key(' ', 32, ' ');
  await p.until(`!!document.querySelector('.fw.on')&&[...document.querySelectorAll('.fl [role=switch]')].every(e=>e.getAttribute('aria-checked')==='true')`, 'all eight are on');
  ok(await at('.pwr'), 'and the focus stays');
  ok(await tabTo('[data-a=ciAdd]'), 'the way to choose');
  await key('Enter', 13, '\r');
  await p.until(`document.activeElement.id==='sh-t'`, 'the heading of the sheet');
  ok(await tabTo(`[data-a=ciTick][data-v="${READING}"]`), 'a lamp by Tab');
  await key(' ', 32, ' ');
  await p.until(`document.activeElement.getAttribute('aria-checked')==='true'`, 'ticked, with the focus still on it');
  await sleep(1300);
  ok(await at(`[data-v="${READING}"]`), 'also when the answer came');
  const inside = [];
  for (let i = 0; i < 25; i++) { await key('Tab', 9); inside.push(await p.run(`!!document.activeElement.closest('.sheet')||document.activeElement===document.body`)); }
  ok(inside.every(Boolean), 'Tab stays in the sheet');
  await key('Escape', 27);
  await p.until(`!document.querySelector('.sheet')&&document.activeElement.dataset.a==='ciAdd'`, 'back to what opened it');
  ok(await p.run(`document.querySelectorAll('.fl').length`) === 9, 'nine now');
  await p.run(`location.hash='#device/${READING}'`);
  await p.until(`!!document.querySelector('[data-a=ciPick]')`);
  ok(await tabTo('[data-a=ciPick]'), 'where its power comes from, by Tab');
  await key('Enter', 13, '\r');
  await p.until(`document.activeElement.id==='sh-t'`);
  ok(await tabTo('[data-a=ciSet][data-v=""]'), 'the first answer');
  await key(' ', 32, ' ');
  await p.until(`!document.querySelector('.sheet')&&document.activeElement.dataset.a==='ciPick'&&document.body.innerText.includes('Always has power')`, 'taken, and back');
};

// Every line of MQTT can be copied whole, and what is sent to a device
// arrives at the key it was copied for.
const mqttCopies = async (p, m, lang) => {
  const zh = lang !== 'en', shot = async n => { await sleep(300); ok(await p.run('document.documentElement.scrollWidth<=innerWidth'), n + ' fits'); if (SHOTS) await p.shot(join(SHOTS, `copies-${lang}-${n}.png`), true); };
  const open = async h => { await p.run(`location.hash='#${h}'`); await p.until(`document.querySelector('.scr').dataset.k==='${h.replace('/', '')}'&&!!document.querySelector('.scr [data-a=copyMac]')`, h + ' can be copied'); };
  // What each button copies, what its label says, and what stands beside it.
  // One after the other, as a person does: the page is drawn anew after each.
  const all = async () => {
    const q = `[...document.querySelectorAll('.scr [data-a=copyMac]')]`, out = [];
    for (let i = 0, n = await p.run(q + '.length'); i < n; i++) out.push(await p.run(`new Promise(r=>setTimeout(()=>{const b=${q}[${i}],l=[b.getAttribute('aria-label'),b.closest('.r').innerText];window.got=null;b.focus();b.click();r([window.got,...l])}))`));
    return out;
  };
  await m.api('PUT', '/api/lang', {lang});
  await m.api('PUT', '/api/mqtt', {enabled: true, host: '192.0.2.20', port: 1883, topic: 'Attic'});
  await p.open(m.base + '/?' + lang);
  await p.run(`document.execCommand=()=>{window.got=document.activeElement.value;return true}`);
  const devs = (await m.get('devices')).devices;
  // As zb_net_find() does: the device's own name before its keys', and the
  // first of all that has it.
  const find = what => {
    for (const same of [(a, b) => a === b, (a, b) => (a || '').toLowerCase() === b.toLowerCase()]) for (const d of devs) {
      if (d.name && same(d.name, what)) return [d.ieee, 0];
      for (const e of d.eps) if (e.name && same(e.name, what)) return [d.ieee, e.id];
    }
    return [devs.find(d => '0x' + d.ieee === what)?.ieee, 0];
  };
  const CL = {Power: 6, Dimmer: 8, CT: 768, ShutterLift: 258}, seen = {};
  for (const d of devs) {
    await open('topics/' + d.ieee);
    await p.until(`!document.body.innerText.includes('/…/')`, d.name + ': its topics are whole');
    const got = await all(), topics = got.filter(x => !x[0].startsWith('{')), sent = got.filter(x => x[0].startsWith('{')).map(x => [JSON.parse(x[0]), ...x]);
    ok(got.every(([x, label, text]) => label.includes(x) && (text.includes(x) || text.includes('…/' + x.split('/').pop()))), d.name + ': copied is what is shown', got);
    ok(topics.every(([x]) => /^(tele\/Attic\/[^+# ]+\/\S+|cmnd\/Attic\/ZbSend)$/.test(x)), d.name + ': whole topics', topics);
    ok(topics.some(([x]) => x.startsWith('cmnd/')) === sent.length > 0, d.name + ': a topic for what is sent, and only then');
    for (const [o, line] of sent) {
      const [ieee, ep] = find(o.Device), cmd = Object.keys(o.Send)[0], able = d.eps.filter(e => (e.in || []).includes(CL[cmd]));
      seen[cmd] = (seen[cmd] || 0) + 1;
      ok(ieee === d.ieee && !(ep && o.Endpoint) && (ep || o.Endpoint || able.length === 1) && able.some(e => e.id === (ep || o.Endpoint || able[0].id)), d.name + ': arrives there', line);
    }
    ok(new Set(sent.map(x => x[1])).size === sent.length, d.name + ': no line twice');
  }
  ok(seen.Power > 3 && seen.Dimmer && seen.CT, 'something of each kind', seen);
  // A name that is there twice would switch the wrong one. The page can't make
  // one, but it may have come with the settings of another bridge.
  const hall = devs.find(d => d.ieee === HALL);
  await open('topics/' + HALL);
  await shot('keys');
  await m.poke({called: {[HALL]: {1: devs.find(d => d.ieee === LAMP).name.toUpperCase()}}});
  await p.until(`[...document.querySelectorAll('.tpc')].some(e=>e.innerText.includes('"Endpoint":1'))`, 'by its number then', 8000);
  ok((await all()).some(([x, , text]) => x === JSON.stringify({Device: hall.name, Endpoint: 1, Send: {Power: 1}}) && text.includes(zh ? '：0 關' : ': 0 off')), 'and it says which key', await all());
  await shot('twice');
  await m.poke({called: {[HALL]: {0: devs.find(d => d.ieee === LAMP).name.toLowerCase()}}});
  await p.until(`[...document.querySelectorAll('.tpc')].some(e=>e.innerText.includes('"Device":"0x${HALL}","Endpoint":1'))`, 'by its address when the device\'s name is there twice, too', 8000);
  await m.api('PATCH', '/api/devices/' + HALL, {name: hall.name, eps: {1: hall.eps[0].name || ''}});
  await open('topics/' + LAMP);
  await shot('lamp');
  // Beside a row that opens something, the button only copies.
  await open('topics/' + DOOR);
  await p.run(`(b=>{b.focus();b.click()})(document.querySelector('.lr [data-a=copyMac]'))`);
  await p.until(`document.body.innerText.includes(${JSON.stringify(zh ? '已複製' : 'Copied')})`, 'it says so');
  ok(await p.run(`!document.querySelector('.sheet')&&document.activeElement.dataset.a==='copyMac'`), 'nothing opens, and the button keeps the focus');
  ok(await p.run(`[...document.querySelectorAll('.scr [data-a=copyMac]')].every(b=>b.offsetWidth>=44&&b.offsetHeight>=44)`), 'large enough for a finger');
  await shot('door');
  await p.run(`document.querySelector('.lr [data-a=tpEdit]').click()`);
  await p.until(`!!document.getElementById('tp-on')`, 'and the row opens as before');
  await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
  // Refused: the whole line to copy by hand.
  await p.run(`document.execCommand=()=>false`);
  await p.run(`document.querySelector('.scr [data-a=copyMac]').click()`);
  await p.until(`/^tele\\/Attic\\/.+\\/SENSOR$/.test(document.getElementById('cptext')?.value)`, 'by hand');
  await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
  // The bridge's own, as the field above has it.
  await p.run(`document.execCommand=()=>{window.got=document.activeElement.value;return true}`);
  await open('mqtt');
  ok(JSON.stringify((await all()).map(x => x[0])) === JSON.stringify(['tele/Attic/STATE', 'tele/Attic/LWT', 'cmnd/Attic/State', 'stat/Attic/RESULT']), 'the bridge\'s own', await all());
  await shot('bridge');
};
// The Wi-Fi path: choosing a ZigRouter, trying it, and what says that it is used.
const wifiPath = async (p, m, lang) => {
  const {text} = lampTools(p), zh = lang !== 'en', w = (en, tw) => zh ? tw : en, sheet = `document.querySelector('.sheet')`;
  const ZR = 'FADEC000A55A1A21', ZR2 = 'FADEC000A55A1A22', dev = async id => (await m.get('devices')).devices.find(x => x.ieee === id);
  const pic = async n => {
    for (const [tag, width, dark] of [['', 390, false], ['-dark', 390, true], ['-320', 320, false]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]});
      await sleep(/map/.test(n) ? 500 : 250);
      ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), 'path ' + lang + ' ' + n + tag + ' fits');
      if (SHOTS) await p.shot(join(SHOTS, 'path-' + lang + '-' + n + tag + '.png'), !/sheet|map/.test(n));
    }
    await p.call('Emulation.setDeviceMetricsOverride', {width: 390, height: 844, deviceScaleFactor: 2, mobile: true});
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: 'light'}]});
  };
  const act = async (a, v) => { const at = `document.querySelector('[data-a=${a}]${v === undefined ? '' : `[data-v="${v}"]`}')`; await p.until(`(e=>e&&!e.disabled)(${at})`, a + ' ' + v + ' can be pressed', 8000); await p.run(at + '.click()'); };
  await m.api('PUT', '/api/lang', {lang});
  // Nobody chose one.
  await p.open(m.base + '/?' + lang + '#device/' + LAMP);
  await p.until(`!!document.querySelector('[data-a=rlPick]')`, 'the row for it');
  ok((await text()).includes(w('Zigbee only', '只用 Zigbee')) && !(await text()).includes(w('Reached by Wi-Fi', '目前經 Wi-Fi 路徑')), 'only Zigbee so far');
  await act('rlPick', LAMP);
  await p.until(`${sheet}&&${sheet}.querySelectorAll('[role=radio]').length===3`, 'both, and none');
  await p.until(`${sheet}.querySelectorAll('[role=radio]')[1].innerText.includes('Stairs')`, 'the one that hears it first');
  await p.until(`${sheet}.innerText.includes(${JSON.stringify(w('Good signal', '訊號良好'))})`, 'with how well'); // asked for once the sheet is open
  ok(await p.run(`${sheet}.querySelectorAll('[role=radio]')[0].getAttribute('aria-checked')==='true'`), 'none is chosen');
  await pic('sheet-pick');
  // Chosen: stored at once, given its key, and tried, all in one sheet.
  const before = (await dev(LAMP)).eps[0].values;
  await act('rlSet', ZR);
  await p.until(`!!${sheet}.querySelector('.wpst')`, 'what it is doing');
  await pic('sheet-trying');
  await p.until(`${sheet}.innerText.includes(${JSON.stringify(w('The Wi-Fi path works', 'Wi-Fi 路徑可以用'))})`, 'and that it works', 8000);
  await pic('sheet-works');
  ok((await dev(LAMP)).relay.by === ZR && JSON.stringify((await dev(LAMP)).eps[0].values) === JSON.stringify(before), 'chosen, and nothing was switched');
  await act('close');
  await p.until(`!${sheet}&&document.querySelector('[data-a=rlPick]').innerText.includes('Stairs ZigRouter')`, 'it is in the row');
  ok(!(await text()).includes(w('Reached by Wi-Fi', '目前經 Wi-Fi 路徑')), 'and Zigbee is what is used');
  // What goes wrong, with what to do about it.
  for (const [zigrouter, result, says] of [['ready', 'not_near', w('Move', '移近')], ['ready', 'undelivered', w('power', '通電')], ['ready', 'busy', w('in a moment', '等一下')], ['away', '', w('same network', '同一個網路')], ['off', '', w('Switch it on', '設定頁打開')], ['old', '', w('Update it', '先更新')], ['offline', '', w('Add it again', '重新加入')], ['no_wifi', '', 'Wi-Fi'], ['no_key', '', w('open it', '打開')]]) {
    await m.poke({zigrouter, result: result || 'delivered'});
    await act('rlTry', LAMP);
    if (zigrouter === 'no_key') { await sleep(1500); ok(await p.run(`!!${sheet}.querySelector('.wpst')`), 'a key takes a while'); await act('close'); continue; }
    await p.until(`!!${sheet}.querySelector('.why .bad')`, zigrouter + ' ' + result, 8000);
    ok(await p.run(`${sheet}.innerText.includes(${JSON.stringify(says)})&&!!${sheet}.querySelector('[data-a=rlAgain]')`), 'what to do about ' + zigrouter + ' ' + result, await p.run(sheet + '.innerText'));
    if (result === 'not_near') await pic('sheet-far');
    await act('close');
    await p.until('!' + sheet);
  }
  await m.poke({zigrouter: 'ready', result: 'delivered'});
  // The door closes: no fault, and said where one looks.
  await m.poke({door: true});
  await p.until(`document.body.innerText.includes(${JSON.stringify(w('Reached by Wi-Fi', '目前經 Wi-Fi 路徑'))})`, 'which way it takes');
  ok(!(await text()).includes(w('Not responding', '沒有回應')), 'that is no fault');
  ok(!/100%/.test(await p.run(`document.querySelector('[data-a=nav][data-v^="#map/"]').innerText`)), 'and Zigbee’s signal isn’t told as its own');
  await pic('device');
  await p.open(m.base + '/?' + lang + '#devices');
  await p.until(`[...document.querySelectorAll('.r,.lr')].some(e=>e.innerText.includes('Bedroom lamp'))`);
  ok(await p.run(`[...document.querySelectorAll('.facts')].filter(e=>e.innerText.includes(${JSON.stringify(w('Reached by Wi-Fi', '目前經 Wi-Fi 路徑'))})).length===1`), 'in the list, too');
  await pic('list');
  // The ZigRouter's own page says whom it carries for.
  await p.open(m.base + '/?' + lang + '#device/' + ZR);
  await p.until(`document.body.innerText.includes('Bedroom lamp')&&document.body.innerText.includes('dBm')`, 'its own page');
  ok(!await p.run(`!!document.querySelector('[data-a=rlPick]')`), 'it needs none itself');
  await pic('zigrouter');
  // The map: the arc's words, and both ends of it.
  await p.open(m.base + '/?' + lang + '#map');
  await p.until(`!!document.querySelector('.mkey .air')`, 'the legend');
  await sleep(1200);
  await pic('map');
  ok(!(await text()).includes('0x0000'), 'the coordinator has a name');
  await p.open(m.base + '/?' + lang + '#map/' + ZR);
  await p.until(`!!document.querySelector('.wpg .air')`, 'the ZigRouter tells of its path');
  await sleep(1200);
  await pic('map-zigrouter');
  await p.open(m.base + '/?' + lang + '#map/bridge');
  await p.until(`!!document.querySelector('.wpg')&&document.querySelector('.mpan').innerText.includes(${JSON.stringify(w('Coordinator', '協調器'))})`, 'and so does the bridge');
  await sleep(900);
  await pic('map-bridge');
  await p.open(m.base + '/?' + lang + '#map/' + LAMP);
  await p.until(`!!document.querySelector('.mpan')&&document.querySelector('.mpan').innerText.includes('Stairs ZigRouter')`, 'whom the lamp is reached by');
  await sleep(900);
  ok(!/Living room switch/.test(await p.run(`document.querySelector('.mpan').innerText`)) && !!await p.run(`!!document.querySelector('.route .wf')`), 'by the way it takes now', await p.run(`document.querySelector('.mpan').innerText`));
  await pic('map-lamp');
  await p.open(m.base + '/?' + lang + '#map');
  await act('mapView', 'list');
  await p.until(`!!document.querySelector('.mlist .air')`, 'the same in words');
  await pic('maplist');
  // What it goes over is a cable only when both ends are on one, and each end
  // says how it is connected itself.
  const cable = w('Cable', '網路線'), said = [], rows = () => p.run(`[...document.querySelectorAll('.wpg > div')].map(e=>e.innerText.replace(/\\s+/g,' '))`);
  await act('mapView', '3d');
  for (const wired of [[], ['bridge'], ['zigrouter'], ['bridge', 'zigrouter']]) {
    const both = wired.length === 2, n = 'cable-' + (wired.map(x => x[0]).join('') || 'none'), over = both ? cable : 'Wi-Fi';
    await m.poke({wired});
    // What the picture says is drawn, not written, so the words are caught on their way.
    await p.open(m.base + '/?' + n + '&' + lang + '#map/' + ZR);
    await p.run(`(()=>{const c=CanvasRenderingContext2D.prototype,f=c.fillText;window.drawn=[];c.fillText=function(s){drawn.push(s);return f.apply(this,arguments);};})()`);
    await p.until(`document.querySelectorAll('.wpg > div').length===2`, n + ': both ends');
    await p.until(`drawn.includes(${JSON.stringify(over)})`, n + ': the arc says ' + over);
    ok(!await p.run(`drawn.includes(${JSON.stringify(both ? 'Wi-Fi' : cable)})`), n + ': and nothing else');
    const [there, here] = await rows();
    ok(there.includes('Stairs') && there.includes(wired.includes('zigrouter') ? cable : 'Wi-Fi') && here.includes(wired.includes('bridge') ? cable : 'Wi-Fi'), n + ': how each end is connected', [there, here]);
    said.push(await p.run(`document.querySelectorAll('.wpg svg, .wpg .bars').length`));
    if (wired.length) await pic('map-' + n);
    await p.open(m.base + '/?' + n + '2&' + lang + '#map/bridge');
    await p.until(`document.querySelectorAll('.wpg > div').length===2`, n + ': the bridge has both as well');
    await p.until(`document.querySelector('.wpg > div').innerText.includes(${JSON.stringify(wired.includes('bridge') ? cable : 'Wi-Fi')})`, n + ': itself first');
    if (both) await pic('map-' + n + '-bridge');
    await p.open(m.base + '/?' + n + '3&' + lang + '#map/' + LAMP);
    await p.until(`!!document.querySelector('.route .wf')`, n + ': the way to the lamp');
    await p.until(`document.querySelector('.route .wf').textContent.includes(${JSON.stringify(over)})`, n + ': over ' + over);
    await p.run(`(()=>{const c=CanvasRenderingContext2D.prototype,f=c.fillText;window.drawn=[];c.fillText=function(s){drawn.push(s);return f.apply(this,arguments);};})()`);
    await p.until(`drawn.includes(${JSON.stringify(over)})`, n + ': written on the way that is used');
    if (both) await pic('map-' + n + '-lamp');
    await act('mapView', 'list');
    await p.until(`!!document.querySelector('[data-v="#map/${ZR}"] .air')`, n + ': the list');
    ok(await p.run(`document.querySelector('[data-v="#map/${ZR}"] .t2').innerText.includes(${JSON.stringify(over)})&&document.querySelector('[data-v="#map/${LAMP}"]').innerText.includes(${JSON.stringify(over)})`), n + ': the same in the list', await p.run(`document.querySelector('.mlist').innerText.slice(0,400)`));
    if (both) await pic('map-' + n + '-list');
    await act('mapView', '3d');
  }
  // One that doesn't answer can't say how it is connected, so nothing is made up.
  await m.poke({wired: ['bridge', 'zigrouter']});
  await m.poke({zigrouter: 'away'});
  await p.open(m.base + '/?gone=1&' + lang + '#map');
  await p.run(`(()=>{const c=CanvasRenderingContext2D.prototype,f=c.fillText;window.drawn=[];c.fillText=function(s){drawn.push(s);return f.apply(this,arguments);};})()`);
  await p.until(`drawn.includes(${JSON.stringify(w('Not connected', '未連線'))})`, 'the arc says that it is not connected');
  await pic('map-cable-lost');
  await m.poke({wired: []});
  await m.poke({zigrouter: 'ready'});
  await act('mapView', 'list');
  // Not there any more: grey, and off is no path at all.
  await m.poke({zigrouter: 'away'});
  await act('mapView', '3d');
  await p.open(m.base + '/?lost=1&' + lang + '#map');
  await p.until(`!!document.querySelector('.mkey .air')`);
  await sleep(1200);
  await pic('map-lost');
  await act('mapView', 'list');
  await p.until(`!!document.querySelector('[data-v="#map/${ZR}"] .air.lost')`, 'the list says that it is not connected');
  ok(await p.run(`!document.querySelector('.air.used,.air.ready')`), 'and nothing goes that way');
  await act('mapView', '3d');
  await m.poke({zigrouter: 'off'});
  await p.open(m.base + '/?off=1&' + lang + '#map');
  await p.until(`!!document.querySelector('.mkey')`);
  await sleep(600);
  ok(!await p.run(`!!document.querySelector('.mkey .air')`), 'switched off there is none');
  // None again.
  await m.poke({zigrouter: 'ready'});
  await m.poke({door: false});
  await p.open(m.base + '/?' + lang + '#device/' + LAMP);
  await p.until(`!!document.querySelector('[data-a=rlPick]')`);
  await act('rlPick', LAMP);
  await p.until(`${sheet}&&${sheet}.querySelectorAll('[role=radio]').length===3`);
  await act('rlSet', '');
  await p.until(`document.querySelector('[data-a=rlPick]').innerText.includes(${JSON.stringify(w('Zigbee only', '只用 Zigbee'))})`, 'Zigbee only');
  ok(!(await dev(LAMP)).relay, 'and the bridge knows');
  ok((await m.api('PATCH', '/api/devices/' + REMOTE, {relay: {by: ZR}})).error === 'relay', 'none for what sleeps');
  await p.open(m.base + '/?' + lang + '#device/' + REMOTE);
  await p.until(`document.body.innerText.includes('Bedside remote')`);
  await sleep(500);
  ok(!await p.run(`!!document.querySelector('[data-a=rlPick]')`), 'nor offered to it');
};
// Thread on the second radio: every state, the credentials out and in, and
// what is asked before devices lose their way.
async function threadPages(p, m, lang) {
  const zh = lang === 'zh-Hant', click = (s) => p.run(`document.querySelector(${JSON.stringify(s)}).click()`);
  const type = (id, v) => p.run(`(()=>{const e=document.getElementById('${id}');e.value=${JSON.stringify(v)};e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
  const shot = async (n) => { if (SHOTS) { await sleep(350); await p.shot(join(SHOTS, 'thread-' + n + '-' + lang + '.png')); } };
  const fits = async (n) => ok(await p.run(`document.documentElement.scrollWidth <= innerWidth && [...document.querySelectorAll('main .r .v,.sheet .b,main .b')].every(e => e.scrollWidth <= e.clientWidth + 1)`), lang + ' ' + n + ' fits');
  const says = (re, what) => p.until(`${re}.test(document.body.innerText)`, lang + ': ' + what);
  await m.api('PUT', '/api/lang', {lang});
  await p.open(m.base + '/?' + lang + '#bridge');
  await p.until(`document.querySelectorAll('[role=switch]').length === 3`, lang + ': three radios');
  await says(zh ? '/頻道 25/' : '/Channel 25/', 'and what Thread does');
  await fits('bridge'); await shot('bridge');
  await p.run(`location.hash='#thread'`);
  await p.until(`!!document.querySelector('[data-a=thCred]')`, lang + ': the page');
  await says('/Nami-0A1B/', 'the name of its network');
  await says('/OpenThread 3.1.2.0/', 'the radio, in short');
  await fits('thread'); await shot('on');
  // Out
  await click('[data-a=thCred]');
  await p.until(`/^[0-9a-f]{100,}$/.test(document.querySelector('.sheet textarea')?.value)`, lang + ': the credentials');
  const had = await p.run(`document.querySelector('.sheet textarea').value`);
  ok(await p.run(`document.querySelector('.sheet textarea').readOnly`), 'to read only');
  await fits('credentials'); await shot('credentials');
  await p.run(`document.execCommand=()=>{window.copied=document.activeElement.value;return true}`);
  await click('[data-a=thCopy]');
  await p.until(`!document.querySelector('.sheet')`, 'copied, and gone from the page');
  ok(await p.run('window.copied') === had, 'whole');
  ok(!(await p.run('document.body.innerHTML')).includes(had), 'nothing of them is left');
  // In
  await click('[data-a=thUse]');
  await p.until(`document.activeElement?.id === 'th-ds'`, 'the field is ready');
  await says(zh ? '/3 個裝置會斷線/' : '/The 3 devices/', 'what that costs');
  await type('th-ds', 'abc');
  await click('.sheet [type=submit]');
  await p.until(`!!document.querySelector('.sheet .fe')`, 'half of them is refused, in the sheet');
  await fits('another'); await shot('another');
  await type('th-ds', had.toUpperCase().replace(/(.{40})/g, '$1 '));
  await click('.sheet [type=submit]');
  await p.until(`!document.querySelector('.sheet') && /MyHome/.test(document.body.innerText)`, 'taken with its spaces');
  await p.until(`!document.querySelector('.alert')`, 'and up');
  // A new one, and off, which nobody is asked about without devices
  await click('[data-a=thNew]');
  await p.until(`!!document.querySelector('.sheet [data-a=thNewGo]')`, 'a new one asks first');
  await shot('new');
  await click('[data-a=thNewGo]');
  await p.until(`!document.querySelector('.sheet') && !document.querySelector('.alert')`, 'made');
  await p.run(`location.hash='#bridge'`);
  await p.until(`!!document.querySelector('[data-a=thSet]')`);
  await click('[data-a=thSet]');
  await p.until(`document.querySelector('[data-a=thSet]')?.getAttribute('aria-checked') === 'false'`, 'off without a question');
  await p.run(`location.hash='#thread'`);
  await p.until(`!!document.querySelector('.card.empty [data-a=thSet]')`, 'off says what on does');
  await shot('off');
  await click('.card.empty [data-a=thSet]');
  await p.until(`!!document.querySelector('.alert.w')`, 'it begins');
  await shot('begins');
  await p.until(`!!document.querySelector('[data-a=thCred]') && !document.querySelector('.alert')`, 'and is on');
  await m.poke({thread: 'on'});
  await p.run(`location.hash='#bridge'`);
  await p.until(`document.querySelector('[data-a=thSet]')?.getAttribute('aria-checked') === 'true'`);
  await sleep(5200);
  await click('[data-a=thSet]');
  await p.until(`!!document.querySelector('.sheet [data-a=thOff]')`, 'with devices it asks');
  await shot('stop');
  await click('[data-a=thOff]');
  await p.until(`document.querySelector('[data-a=thSet]')?.getAttribute('aria-checked') === 'false'`, 'off');
  for (const s of ['failed', 'no_firmware', 'new_firmware', 'old_firmware']) {
    await m.poke({thread: s});
    await p.open(m.base + '/?' + s + '&' + lang + '#thread');
    await p.until(`!!document.querySelector('.card.empty ' + ${JSON.stringify(s === 'failed' ? '[data-a=thSet]' : '[data-a=thFw]')})`, lang + ' ' + s);
    await fits(s); await shot(s);
  }
  // Its firmware: a file for the other radio, then the right one.
  const drop = (name, text) => p.run(`(()=>{const d=new DataTransfer();d.items.add(new File([${JSON.stringify(text)}.repeat(9)],${JSON.stringify(name)}));document.querySelector('[data-drop=thread]').dispatchEvent(new DragEvent('drop',{bubbles:true,cancelable:true,dataTransfer:d}))})()`);
  await drop('x.hex', 'no');
  await p.until(`!!document.querySelector('.fe')`, 'not any file');
  await drop('x_zigbee_ncp.gbl', 'for zigbee, and long enough');
  await p.until(`/x_zigbee_ncp/.test(document.querySelector('.sheet')?.innerText)`, 'asks');
  await shot('firmware');
  await click('[data-a=thFwGo]');
  await p.until(`document.querySelector('.alert') && ${zh ? '/Thread 無線模組的韌體/' : '/firmware for the Thread radio/'}.test(document.querySelector('.alert').innerText)`, 'the other radio’s is refused, and it says so');
  await drop('x_openthread_rcp.gbl', 'for thread, and long enough');
  await p.until(`!!document.querySelector('.sheet [data-a=thFwGo]')`);
  await click('[data-a=thFwGo]');
  await p.until(`!!document.querySelector('.pc')`, 'its progress');
  await p.until(`!!document.querySelector('[data-a=thCred]')`, 'and it runs');
}

// HomeKit and Matter: which devices an app shows, from choosing them to the
// pairing code, and back.
async function smartHome(p, m, lang) {
  const zh = lang !== 'en', say = (e, z) => zh ? z : e, D = (n) => 'FADEC000A55A' + n, home = () => m.get('home'), list = (q = '') => m.get('home/devices' + q);
  const at = (h, why) => p.until(`location.hash===${JSON.stringify(h)}`, why || h, 12000), has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x);
  const click = async (q) => { await p.until(`(e=>e&&!e.disabled)(document.querySelector(${JSON.stringify(q)}))`, q); await p.run(`document.querySelector(${JSON.stringify(q)}).click()`); await sleep(80); };
  const tick = (id) => click(`[data-a=hmTick][data-v="${id}"]`), on = (id) => p.run(`document.querySelector('[data-a=hmTick][data-v="${id}"]').getAttribute('aria-checked')==='true'`);
  const dock = () => p.run(`document.querySelector('.hq').innerText`), go = () => p.run(`(b=>[b.innerText,b.disabled])(document.querySelector('[data-a=hmGo]'))`);
  const shot = async (n) => {
    await sleep(350);
    ok(await p.run(`document.documentElement.scrollWidth<=innerWidth&&[...document.querySelectorAll('main .b,.sheet .b,.seg button,.hk .nm,.code b')].every(e=>e.scrollWidth<=e.clientWidth+1)`), lang + ' ' + n + ' fits');
    if (SHOTS) await p.shot(join(SHOTS, 'smart-' + n + '-' + lang + '.png'), !/ask/.test(n));
  };
  await m.api('PUT', '/api/lang', {lang});
  await m.poke({smart: {quiet: {[D('1A03')]: 95, [D('2B05')]: 31}}});
  await p.open(m.base + '/?' + lang + '#bridge');
  await p.until(`/${say('Off', '關閉')}/.test(document.querySelector('[data-v="#smart"]')?.innerText)`, 'off on the Bridge page');
  await click('[data-v="#smart"]');
  await has(say('One of the two at a time', '一次只能開啟一種'));
  await shot('off');
  // First whom, then the restart.
  await click('[data-a=hmPick][data-v=homekit]');
  await at('#shown/homekit');
  await p.until(`!!document.querySelector('.hq')`, 'the devices');
  ok(!await on(D('1A03')) && !await on(D('2B05')) && await on(D('1A04')) && await on(D('2B01') + '/3'), 'who has been silent for long begins without a tick');
  await has(say('Silent for 3 months, so not ticked', '3 個月沒有消息，先不勾選'));
  await has(say('Has nothing to show there.', '沒有可以顯示的東西。'), 'and who can’t be there says why');
  ok(!await p.run(`!!document.querySelector('.hp .t2.bad')`), 'there is nothing to lose yet');
  const n = Number(/\d+/.exec(await dock())[0]);
  await shot('first');
  // All below a heading, then one of them again.
  await click('[data-a=hmAll][data-v=remotes]');
  await p.until(`/\\b${n - 2}\\b/.test(document.querySelector('.hq').innerText)`, 'two remotes less');
  ok(!await on(D('2B01') + '/1') && !await on(D('2B02')), 'with every key');
  await tick(D('2B02'));
  ok(await p.run(`document.querySelector('[data-a=hmAll][data-v=remotes]').getAttribute('aria-checked')`) === 'mixed', 'a heading says that it is some of them');
  await tick(D('1A03'));
  await click('[data-a=hmGo]');
  await has(say(`Once paired, the ${n} devices you ticked`, `勾選的 ${n} 個裝置`));
  await shot('ask-on');
  await click('[data-a=hmOnGo]');
  await at('#pairing', 'after the restart it shows the code');
  let b = await list(), h = await home();
  ok(h.platform === 'homekit' && h.shown === n && !b.first, 'the bridge has the choice', h);
  ok(b.out.join() === [D('2B01'), D('2B05')].join() || b.out.slice().sort().join() === [D('2B01'), D('2B05')].join(), 'a remote without a key is out as a whole', b.out);
  await has('482-19-365');
  ok(await p.run(`document.querySelector('svg.qr path').getAttribute('d').length`) > 500, 'and its QR code');
  const drawn = await p.run(`(()=>{const s=document.querySelector('svg.qr'),v=s.viewBox.baseVal,c=document.createElement('canvas'),n=v.width;c.width=c.height=n;const x=c.getContext('2d');x.translate(4,4);x.fill(new Path2D(s.querySelector('path').getAttribute('d')));
    const d=x.getImageData(0,0,n,n).data;let r='';for(let i=0;i<n*n;i++)r+=d[i*4+3]>127?1:0;return [n,r]})()`);
  const qr = (await m.get('home/pairing')).qr, bits = Buffer.from(qr.modules, 'base64'), rb = Math.ceil(qr.size / 8);
  let same = drawn[0] === qr.size + 8;
  for (let y = 0; y < qr.size; y++) for (let x = 0; x < qr.size; x++) same = same && +drawn[1][(y + 4) * drawn[0] + x + 4] === (bits[y * rb + (x >> 3)] >> (7 - x % 8) & 1);
  ok(same, 'each of its squares where the bridge has it, with white around it');
  await shot('pair');
  await m.poke({smart: {paired: 1}});
  await has(say('Paired', '已配對'), 'it sees the app arrive');
  // What is changed while nobody saves stays on the page.
  await p.run(`location.hash='#smart'`);
  await p.until(`/${n}/.test(document.querySelector('[data-v="#shown"]')?.innerText)`, 'how many are shown');
  await shot('on');
  await click('[data-v="#shown"]');
  await p.until(`!!document.querySelector('.hq')`);
  ok((await go()).join() === say('No Changes', '沒有變更') + ',true', 'nothing to save', await go());
  await tick(D('1A0A') + '/3'); await tick(D('1A08')); await tick(D('2B05'));
  await has(say('Will go', '不再顯示'));
  ok(new RegExp(say('1 device more; 1 device and 1 key no longer shown', '多顯示 1 個裝置；不再顯示 1 個裝置、1 個按鍵')).test(await dock()), 'what saving does, in words', await dock());
  await shot('change');
  await click('[data-a=back]');
  await p.until(`!!document.querySelector('.sheet')`, 'leaving asks');
  await p.run(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))`);
  await p.until(`!document.querySelector('.sheet')`);
  ok(!await on(D('1A08')), 'and the ticks are still there');
  // Listed by what was ticked when the filter was chosen.
  await click('[data-a=hmFlt][data-v=out]');
  const rows = `[...document.querySelectorAll('.hp')].map(r=>r.dataset.k.slice(-4)).sort().join()`;
  ok(await p.run(rows) === '1A08,1A0A,2B01', 'not shown, or not with every key', await p.run(rows));
  await tick(D('1A08'));
  ok(await p.run(rows) === '1A08,1A0A,2B01' && await on(D('1A08')), 'a row stays when it is ticked');
  await tick(D('1A08'));
  await p.type('hm-q', 'study');
  await p.until(rows + `==='1A0A'`, 'found by its name');
  await p.type('hm-q', 'nothing like it');
  await has(say('Nothing matches', '找不到符合'));
  await p.type('hm-q', '');
  // Somebody else changes something before it is saved: it goes on top of that.
  await m.poke({smart: {change: 1}});
  const mid = await list();
  await m.api('PUT', '/api/home/devices', {rev: mid.rev, out: mid.out.concat(D('1A06'))}); // the trick takes this one
  const again = await list();
  ok((await m.api('PUT', '/api/home/devices', {rev: again.rev, out: again.out.concat(D('1A06'))})).error === undefined, 'another phone takes one out meanwhile');
  await click('[data-a=hmGo]');
  await p.until(`document.querySelectorAll('.names div').length===2`, 'who goes is named, once');
  await has(say('as new accessories', '全新的配件'), 'and what goes with them');
  await shot('ask-stop');
  await m.poke({smart: {change: 1}});
  await click('[data-a=hmStopGo]');
  await at('#smart', 'saved, though it had changed twice');
  b = await list(); h = await home();
  ok(b.out.slice().sort().join() === [D('1A06'), D('1A08'), D('1A0A') + '/3', D('2B01')].sort().join(), 'both changes are there', b.out);
  // The limit stops a tick, with HomeKit's count: devices.
  await m.poke({smart: {max: h.shown}});
  await p.run(`location.hash='#shown'`);
  await has(say('Untick one to show another', '要再顯示別的，先取消一個'));
  await tick(D('1A08'));
  await has(say('Untick another first', '先取消別的'));
  ok(!await on(D('1A08')), 'it stays as it was');
  await tick(D('1A0A') + '/3');
  ok(await on(D('1A0A') + '/3'), 'a key of a device that is there takes no room');
  await shot('full');
  await tick(D('1A0A') + '/3');
  // The other one: this choice doesn't fit there, so it is made smaller first.
  await m.poke({smart: {max: 12}});
  await p.run(`location.hash='#smart'`);
  await has(say('The limit of HomeKit is reached', '已達 HomeKit 的上限'));
  await shot('limit');
  await click('[data-a=hmSwitch]');
  await at('#shown/matter');
  await has(say('Matter takes 12 at most', 'Matter 最多 12 個'));
  ok((await go())[1], 'nothing to go on with until it fits', await go());
  await shot('over');
  ok(await p.run(`document.querySelector('[data-a=hmAll][data-v=switches]').getAttribute('aria-checked')`) === 'mixed', 'some of the switches');
  await click('[data-a=hmAll][data-v=switches]');
  ok(!await on(D('1A01') + '/1') && !await on(D('1A06')), 'a heading lets go of them, since not all would fit');
  const used = Number((await dock()).match(/\d+/)[0]);
  ok(used <= 12 && !(await go())[1], 'now it does', await dock());
  await click('[data-a=hmGo]');
  await has(say('Switch to Matter?', '要切換到 Matter 嗎'));
  await click('[data-a=hmOnGo]');
  await at('#pairing');
  await has('3497-011-2332');
  h = await home();
  ok(h.platform === 'matter' && h.shown === used, 'counted as the bridge counts: each key', [h, used]);
  await m.poke({smart: {paired: 2, max: null}});
  await has('Google Home', 'who has it');
  await shot('apps');
  await click('[data-a=hmUnpair1]');
  await has(say('Remove the Pairing with', '要移除與'));
  await click('[data-a=hmUnpairGo]');
  await p.until(`!document.querySelector('.sheet')&&document.querySelectorAll('[data-a=hmUnpair1]').length===1`, 'one is out');
  await click('[data-a=hmUnpair]');
  await shot('ask-unpair');
  await click('[data-a=hmUnpairGo]');
  await p.until(`!document.querySelector('.sheet')&&!document.querySelector('[data-a=hmUnpair]')`, 'and all of them');
  // Nobody who doesn't look keeps Matter's door open.
  await p.run(`window.asked=[];const f=window.XMLHttpRequest.prototype.open;window.XMLHttpRequest.prototype.open=function(a,u){window.asked.push(a+u);return f.apply(this,arguments)};const g=window.fetch;window.fetch=function(u){window.asked.push(String(u));return g.apply(this,arguments)};Object.defineProperty(document,'hidden',{value:true,configurable:true})`);
  await sleep(6500);
  ok(!await p.run(`window.asked.some(x=>x.includes('home/pairing'))`), 'a page nobody looks at doesn’t ask for the code', await p.run('window.asked'));
  await p.run(`delete document.hidden`);
  // New ones, and off.
  await p.run(`location.hash='#smart'`);
  await click('[data-a=hmAuto]');
  await p.until(`document.querySelector('[data-a=hmAuto]')?.getAttribute('aria-checked')==='false'`, 'new ones stay out');
  ok((await list()).auto === false, 'on the bridge as well');
  await click('[data-a=hmOff]');
  await has(say('Turn Off Matter?', '要關閉 Matter 嗎'));
  await shot('ask-off');
  await click('[data-a=hmOffGo]');
  await p.until(`!!document.querySelector('[data-a=hmPick]')`, 'it is off', 12000);
  ok((await home()).platform === 'off', 'and stays so');
  // It didn't start, or is about to.
  await m.poke({smart: {platform: 'homekit', state: 'starting'}});
  await has(say('HomeKit is starting', 'HomeKit 正在啟動'));
  for (const e of ['crashes', 'memory', 'storage', 'start']) {
    await m.poke({smart: {state: 'failed', error: e}});
    await p.open(m.base + '/?' + e + '#smart');
    await has(say('HomeKit Didn’t Start', 'HomeKit 沒有啟動'));
    ok(!await p.run(`document.querySelector('.alert').innerText.includes('hm.')`), 'it says why: ' + e);
  }
  await shot('failed');
  await p.run(`location.hash='#pairing'`);
  await at('#smart', 'there is no code then');
  await p.run(`location.hash='#bridge'`);
  await p.until(`/${say('Didn’t Start', '沒有啟動')}/.test(document.querySelector('[data-v="#smart"]')?.innerText)`, 'and the Bridge page says so');
}
// On a device's own page, and after devices were added.
async function smartDevice(p, m) {
  const D = (n) => 'FADEC000A55A' + n, list = () => m.get('home/devices'), S = `document.querySelector('.sheet')`;
  const click = async (q) => { await p.until(`(e=>e&&!e.disabled)(document.querySelector(${JSON.stringify(q)}))`, q); await p.run(`document.querySelector(${JSON.stringify(q)}).click()`); await sleep(80); };
  const is = (u, on) => p.until(`document.querySelector('[data-a=hmDev][data-v="${u}"]')?.getAttribute('aria-checked')==='${on}'`, u + ' ' + on);
  await p.open(m.base + '/#device/' + D('1A01'));
  await p.until(`/Hall light/.test(document.body.innerText)`);
  await sleep(600);
  ok(!await p.run(`!!document.querySelector('[data-a=hmDev]')`), 'nothing of it while it is off');
  await m.poke({smart: {platform: 'homekit', state: 'on', paired: 0, first: false}});
  await p.open(m.base + '/?on#device/' + D('1A01'));
  await is(D('1A01/1'), true);
  await click(`[data-a=hmDev][data-v="${D('1A01/2')}"]`);
  await is(D('1A01/2'), false);
  ok((await list()).out.join() === D('1A01/2') && !await p.run('!!' + S), 'without an app it goes at once');
  await click(`[data-a=hmDev][data-v="${D('1A01/1')}"]`);
  await is(D('1A01/1'), false);
  ok((await list()).out.join() === D('1A01'), 'without a key left the whole device is out', (await list()).out);
  await click(`[data-a=hmDev][data-v="${D('1A01/1')}"]`);
  await is(D('1A01/1'), true);
  ok((await list()).out.join() === D('1A01/2'), 'one key back, and only that one', (await list()).out);
  await m.poke({smart: {paired: 1}});
  await p.open(m.base + '/?paired#device/' + D('1A01'));
  await click(`[data-a=hmDev][data-v="${D('1A01/1')}"]`);
  await p.until(`/Stop Showing “Hall light \\(Hall switch\\)”/.test(${S}?.innerText)`, 'an app has it: that is asked about');
  await p.tap('Cancel');
  await is(D('1A01/1'), true);
  await click('[data-a=dvRm]');
  await p.until(`/It leaves the Home app as well/.test(${S}?.innerText)`, 'removing it says what goes as well');
  await p.tap('Cancel');
  await p.open(m.base + '/?none#device/' + D('1A05'));
  await p.until(`/Has nothing to show there/.test(document.body.innerText)`, 'a repeater has nothing');
  // No room for another one.
  await m.poke({smart: {out: [D('1A04')], max: 1}});
  await p.open(m.base + '/?full#device/' + D('1A04'));
  await p.until(`document.querySelector('[data-a=hmDev]')?.disabled&&/The limit of 1 is reached/.test(document.body.innerText)`, 'says that there is no room');
  await m.poke({smart: {out: [], max: null}});
  // A new one. There is nothing else to do for a sensor, and the page stays for this.
  await lookOn(p, m, 'en', 'add');
  await m.poke({found: [['sensor', 0x3D01]]});
  await p.until(ROWS + `.join()==='3D01'`, 'one came');
  await m.poke({known: 0x3D01});
  await sleep(1500);
  ok(!await p.run(`!!document.querySelector('[data-a=hmAlso]')`), 'nothing is asked while it looks');
  await click('[data-a=adDone]');
  await p.until(`document.querySelector('[data-a=hmAlso]')?.getAttribute('aria-checked')==='true'||!!${S}`, 'then there is a tick for it', 15000);
  if (await p.run('!!' + S)) await p.run(`document.dispatchEvent(new KeyboardEvent('keydown',{key:'Escape',bubbles:true}))`);
  await p.until(`document.querySelector('[data-a=hmAlso]')?.getAttribute('aria-checked')==='true'`, 'ticked', 15000);
  if (SHOTS) await p.shot(join(SHOTS, 'smart-added.png'), true);
  await click('[data-a=hmAlso]');
  await p.until(`document.querySelector('[data-a=hmAlso]')?.getAttribute('aria-checked')==='false'`, 'which can be taken away');
  ok((await list()).out.length === 1, 'and the bridge knows at once', (await list()).out);
  await click('[data-a=hmAlso]');
  await p.until(`document.querySelector('[data-a=hmAlso]')?.getAttribute('aria-checked')==='true'`, 'and back');
  ok(!(await list()).out.length, 'there again');
}
// The bridge goes away while somebody chooses, and there is nothing to choose from.
async function smartLost(p, m) {
  await m.poke({smart: {platform: 'matter', state: 'on', paired: 1, first: false}});
  await p.open(m.base + '/#shown');
  await p.until(`!!document.querySelector('.hq')`);
  await p.run(`document.querySelector('[data-a=hmTick]').click();window.realXhr=window.XMLHttpRequest;window.realFetch=window.fetch;window.fetch=()=>Promise.reject(new TypeError('gone'));window.XMLHttpRequest=function(){const x=new window.realXhr(),o=x.open;x.open=function(a){return o.call(x,a,'http://127.0.0.1:9/')};return x}`);
  await p.until(`/No answer from the bridge. Your ticks stay/.test(document.querySelector('.hq').innerText)&&document.querySelector('[data-a=hmGo]').disabled`, 'it says so, and saving waits', 25000);
  await p.run(`window.fetch=window.realFetch;window.XMLHttpRequest=window.realXhr`);
  await p.until(`!document.querySelector('[data-a=hmGo]').disabled&&!/No answer/.test(document.querySelector('.hq').innerText)`, 'back, with what was ticked', 15000);
  ok(await p.run(`document.querySelector('[data-a=hmTick]').getAttribute('aria-checked')`) === 'false', 'still there');
  for (const d of await m.get('devices').then(d => d.devices)) await m.api('DELETE', '/api/devices/' + d.ieee + '?force=1');
  await p.run(`window.onbeforeunload=null;S.sheet=null`).catch(() => {});
}

const FLOWS = {
  pathEn: (p, m) => wifiPath(p, m, 'en'),
  pathZh: (p, m) => wifiPath(p, m, 'zh-Hant'),
  copiesEn: (p, m) => mqttCopies(p, m, 'en'),
  copiesZh: (p, m) => mqttCopies(p, m, 'zh-Hant'),
  circuitKeys,
  circuitsEn: (p, m) => circuits(p, m, 'en'),
  circuitsZh: (p, m) => circuits(p, m, 'zh-Hant'),
  async devices(p, m) {
    await p.open(m.base);
    await p.until(`document.body.innerText.includes('Bathroom switch')`);
    const text = await p.run('document.body.innerText');
    ok(/Needs a look\s+Front door\s+Closed[\s\S]{0,60}12%\s+Garage switch\s+(?!On|Off)[\s\S]{0,40}Not responding/.test(text), 'trouble comes first', text.slice(0, 200));
    ok((await p.run(`[...document.querySelectorAll('.facts > .bad')].map(e => e.innerText.trim()).join('|')`)).replace(/\s+/g, ' ') === 'Battery 12%|Signal Weak, 20%|Not responding|Signal Weak, 24%', 'only what needs a look has a colour',
      await p.run(`[...document.querySelectorAll('.facts > .bad')].map(e => e.innerText.trim()).join('|')`));
    ok((await p.run(`document.querySelectorAll('.lr [data-v^="#device/"]').length`)) === 19, 'every device is listed');
    // What one without power last said isn't what it does now.
    const gone = (await m.get('devices')).devices.find(d => d.failed), rowOf = `[...document.querySelectorAll('.lr')].find(r=>r.innerText.includes('Garage switch'))`;
    await m.poke({node: gone.node, ep: 1, attr: 'Power', v: 1});
    await sleep(2400);
    ok(await p.run(`(r=>r.querySelector('[role=switch]').getAttribute('aria-checked')+' '+!!r.querySelector('[fill="var(--lit)"], .lit')+' '+/\\bOn\\b/.test(r.innerText))(${rowOf})`) === 'false false false', 'one that doesn’t answer isn’t shown as on', await p.run(`${rowOf}.innerText`));
    await p.run(`location.hash='#device/${gone.ieee}'`);
    await p.until(`document.querySelector('.rk .so')?.innerText==='State unknown'`, 'nor on its own page');
    ok(await p.run(`document.querySelector('.rk').getAttribute('aria-checked')`) === 'false', 'its key is dark');
    await p.run(`location.hash='#devices'`);
    await p.until(`document.body.innerText.includes('Bathroom switch')`);
    await p.tap('Bathroom switch');
    await p.until(`document.querySelector('[role=switch][aria-label="Bathroom switch"]')?.getAttribute('aria-checked')==='true' || location.hash.includes('${BATH}')`, 'the switch or its page');
    ok((await m.get('devices')).devices.find(d => d.ieee === BATH).eps[0].values.Power === 1, 'the switch in the list switches');
    await p.type('find', 'stu');
    await p.until(`!document.body.innerText.includes('Hall switch')`, 'the search');
    ok(await p.run(`document.body.innerText.includes('Study motion')&&document.body.innerText.includes('Study switch')`), 'the search keeps what fits');
    await p.type('find', 'zzz');
    await p.until(`document.body.innerText.includes('Nothing matches')`);
    await p.type('find', '');
    await m.poke({node: 0x2B05, ep: 1, attr: 'Contact', v: 1});
    await m.poke({node: 0x1A0A, ep: 3, attr: 'Power', v: 1});
    const keys = `[...document.querySelectorAll('.sm [data-v^="${STUDY}/"]')].map(k=>k.innerText.trim()+':'+k.getAttribute('aria-checked')).join()`;
    await p.until(keys + `==='Study light:false,Shelf light:false,Fan:true,Heater:false'`, 'a change shows by itself, on its own key');
    // Each key of a switch with several is in the list, and switches there.
    ok(await p.run(`[...document.querySelectorAll('.plate.sm')].map(e=>e.children.length).join()`) === '2,3,4,2', 'the keys of every switch', await p.run(`[...document.querySelectorAll('.plate.sm')].map(e=>e.children.length).join()`));
    await p.run(`document.querySelector('.sm [data-v="${STUDY}/2"]').click()`);
    await p.until(keys + `==='Study light:false,Shelf light:true,Fan:true,Heater:false'`, 'the key lights at once');
    ok(await p.run('location.hash') !== '#device/' + STUDY, 'and the list stays');
    await sleep(300);
    ok((await m.get('devices')).devices.find(d => d.ieee === STUDY).eps.map(e => e.values.Power).join() === '0,1,1,0', 'only that one was switched');
    // All of them at once, on its page.
    const now = async () => (await m.get('devices')).devices.find(d => d.ieee === STUDY).eps.map(e => e.values.Power).join();
    await p.run(`location.hash='#device/${STUDY}'`);
    await p.tap('Turn all off');
    await p.tap('Turn all on');
    await sleep(300);
    ok(await now() === '1,1,1,1', 'all off, and all on', await now());
  },
  async device(p, m) {
    await p.open(m.base + '/#device/' + HALL);
    await p.until(`document.body.innerText.includes('Porch light')`);
    const key = `[...document.querySelectorAll('.rk')].map(k=>k.getAttribute('aria-checked')).join()`;
    ok(await p.run(key) === 'true,false', 'the plate shows the keys', await p.run(key));
    await p.tap('Porch light');
    await p.until(key + `==='true,true'`, 'the key lights at once');
    await p.until(`fetch('/api/devices').then(r=>r.json()).then(d=>d.devices.find(x=>x.ieee==='${HALL}').eps[1].values.Power===1)`, 'the bridge got it');
    const does = await p.run('document.body.innerText');
    ok(does.includes('樓梯燈') && does.includes('Night light') && does.includes('Downstairs'), 'what it takes part in is listed');
    await sleep(2600);  // the page asks again, and has it from the bridge
    // Names, with the key found by pressing it.
    await p.tap('Names');
    await p.until(`!!document.getElementById('nk2')`);
    await m.poke({node: 0x1A01, ep: 2, attr: 'Power', v: 0});
    await p.until(`document.querySelector('.lbl.hit')?.getAttribute('for')==='nk2'`, 'the pressed key marks its field');
    await p.type('nk2', 'Gate light');
    await p.type('nm', 'Study switch');
    await p.tap('Save');
    await p.until(`document.querySelector('.sheet').innerText.includes('already has this name')`, 'a taken name is refused');
    ok(await p.run(`document.getElementById('nk2').value`) === 'Gate light', 'what was typed stays');
    await p.type('nm', '玄關開關');
    await p.tap('Save');
    await p.until(`!document.querySelector('.sheet')&&document.querySelector('h1').innerText==='玄關開關'&&document.body.innerText.includes('Gate light')`, 'the new names');
    await p.tap('More about this device');
    await p.until(`document.body.innerText.includes('${HALL}')`);
    await p.tap('Remove Device');
    await p.until(`!!document.querySelector('.sheet')`);
    await p.tap('Remove');
    await p.until(`location.hash==='#devices'&&!document.body.innerText.includes('玄關開關')`, 'it is gone from the list');
  },
  async controls(p, m) {
    const values = async ieee => (await m.get('devices')).devices.find(d => d.ieee === ieee).eps[0].values;
    await p.open(m.base + '/#device/' + LAMP);
    await p.until(`document.querySelectorAll('input[type=range]').length===2`, 'brightness and white');
    await p.run(`(()=>{const r=document.querySelector('input[type=range]');r.value=r.max;r.dispatchEvent(new Event('input',{bubbles:true}));r.dispatchEvent(new Event('change',{bubbles:true}))})()`);
    await sleep(700);
    ok((await values(LAMP)).Dimmer === 254, 'full brightness', await values(LAMP));
    await p.until(`document.querySelector('.cs.now .t2').innerText==='Confirmed by the device'`, 'the lamp says so itself');
    // Warm is on the left: all the way right is the lowest mired, the coolest.
    const slide = to => p.run(`(()=>{const r=document.querySelectorAll('input[type=range]')[1];r.value=r.${to};r.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await slide('max');
    await sleep(700);
    ok((await values(LAMP)).CT === 153 && await p.run(`document.querySelectorAll('input[type=range]')[1].getAttribute('aria-valuetext')`) === '6500\u00a0K', 'right is cool', await values(LAMP));
    await slide('min');
    await sleep(700);
    ok((await values(LAMP)).CT === 500 && (await p.run('document.body.innerText')).includes('2000\u00a0K'), 'left is warm', await values(LAMP));
    const lit = (await values(LAMP)).Power;
    await p.run(`document.querySelector('.pwr').click()`);
    await p.until(`document.querySelector('.pwr').getAttribute('aria-checked')==='${lit ? 'false' : 'true'}'`);
    await sleep(600);
    ok((await values(LAMP)).Power === (lit ? 0 : 1), 'the power button');
    await p.until(`document.querySelector('.cs.now .t2').innerText===''`, 'and says nothing more after a while');
    await p.open(m.base + '/#device/' + CURTAIN);
    await p.until(`document.body.innerText.includes('70% open')||document.body.innerText.includes('70%')`, 'how far the curtain is open');
    await p.tap('Close');
    await sleep(500);
    ok((await values(CURTAIN)).CurrentPositionLiftPercentage === 100, 'the curtain closes');
    // One that never answers goes back, and says so.
    await p.open(m.base + '/#device/' + GARAGE);
    await p.until(`!!document.querySelector('.rk')`);
    await p.run(`document.querySelector('.rk').click()`);
    await p.until(`document.querySelector('.rk').getAttribute('aria-checked')==='false'&&document.querySelector('.tell').innerText.includes('Not confirmed')`, 'no answer is said', 15000);
  },
  async link(p, m) {
    await p.open(m.base + '/#link/new');
    await p.until(`!!document.querySelector('.sheet .listen')`, 'it asks for the first switch');
    await p.run(`(()=>{const w=()=>{const e=document.querySelector('.listen .r');if(!e)return requestAnimationFrame(w);window.what=e.innerText;e.click();window.kept=!!document.querySelector('.sheet .listen')};w()})()`);
    await m.poke({node: 0x1A0A, ep: 1, attr: 'Power', v: 1});
    await p.until(`window.kept!=null`, 'the flipped switch comes up');
    ok((await p.run('window.what')).includes('Study light'), 'by its name', await p.run('window.what'));
    ok(await p.run('window.kept'), 'a tap while the list moves chooses nothing');
    await sleep(500);
    await p.run(`document.querySelector('.listen .r').click()`);
    await p.tap('Add');
    await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes('Study light')`);
    ok(await p.run(`![...document.querySelectorAll('button')].some(b=>b.innerText.trim()==='Save')`), 'one switch is not enough');
    await p.tap('Add More');
    await p.until(`!!document.querySelector('.sheet')`);
    await p.type('pk-q', 'bath');
    await p.until(`!document.querySelector('.sheet').innerText.includes('Living room')`);
    await p.tap('Bathroom switch');
    await p.tap('Add');
    await p.until(`!document.querySelector('.sheet')`);
    await p.type('dr-name', 'Study and bath');
    await p.tap('Save');
    await p.until(`location.hash==='#triggers'&&document.body.innerText.includes('Study and bath')`, 'the list with the new link');
    const l = (await m.get('rules')).links;
    ok(l.length === 2 && JSON.stringify(l[1].members) === JSON.stringify([{dev: STUDY, ep: 1}, {dev: BATH, ep: 1}]) && l[1].on, 'the link as saved', l[1]);
    await p.run(`document.querySelector('[role=switch][aria-label*="Study and bath"]').click()`);
    await sleep(500);
    ok((await m.get('rules')).links[1].on === false, 'switched off from the list');
  },
  async trigger(p, m) {
    // Tapped twice before the page has changed is tapped once.
    await p.open(m.base + '/#link/new');
    await p.until(`!!document.querySelector('.sheet [data-a=pkTick]')`);
    await p.run(`document.querySelectorAll('.sheet [data-a=pkTick]')[1].click()`);
    await p.until(`!!document.querySelector('.sheet [data-a=pkGo]:not([disabled])')`);
    await p.run(`(()=>{const e=document.querySelector('.sheet [data-a=pkGo]');e.click();e.click()})()`);
    await p.until(`!document.querySelector('.sheet')&&document.querySelectorAll('[data-a=mbRm]').length===1`, 'one member');
    await p.open(m.base + '/?anew#devices');
    await p.open(m.base + '/#trigger/new');
    await p.until(`!!document.querySelector('.sheet .listen')`, 'it asks what sets it off');
    ok(!/Balcony curtain/.test(await p.run(`document.querySelector('.sheet').innerText`)) && /Hall light/.test(await p.run(`document.querySelector('.sheet').innerText`)), 'only what can set something off');
    await m.poke({node: 0x2B01, ep: 2, press: 'double'});
    await p.until(`!!document.querySelector('.listen .r')`, 'the pressed key comes up');
    await sleep(500);
    await p.run(`document.querySelector('.listen .r').click()`);
    await p.until(`!document.querySelector('.sheet')&&/Key 2 .*is pressed twice/.test(document.body.innerText)`, 'as a phrase');
    await p.tap('Add a Condition');
    await p.tap('Between two times');
    await p.until(`!!document.querySelector('.sheet input[type=time]')`);
    await p.run(`[...document.querySelectorAll('.sheet input[type=time]')].forEach((e,i)=>{e.value=['22:00','06:30'][i];e.dispatchEvent(new Event('input',{bubbles:true}))})`);
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')&&/It is between 22:00 and 06:30/.test(document.body.innerText)`, 'the time window');
    await p.tap('Choose What It Does');
    await p.until(`!!document.querySelector('.sheet')`);
    await p.type('pk-q', 'reading');
    await p.until(`!document.querySelector('.sheet').innerText.includes('Hall')`);
    await p.tap('Reading lamp');
    await sleep(100);
    await next(p);
    await p.until(`document.querySelector('.sheet').innerText.includes('What should happen')`);
    await p.tap('Turn on for a while');
    await p.until(`!!document.getElementById('pk-n')`);
    await p.type('pk-n', '10');
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes('Turn on Reading lamp for 10 minutes')`, 'the action as a phrase');
    await p.tap('And Then');
    await p.tap('MQTT message');
    await p.until(`!!document.querySelector('.sheet form input')`);
    await p.tap('Use This');
    await p.until(`document.querySelector('.sheet').innerText.includes('Something is missing')`, 'an empty topic is refused');
    await p.run(`[...document.querySelectorAll('.sheet input')].forEach((e,i)=>{e.value=['home/reading','on'][i]||'';e.dispatchEvent(new Event('input',{bubbles:true}))})`);
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')`);
    // Leaving now would lose it.
    await p.run(`location.hash='#devices'`);
    await p.until(`document.querySelector('.sheet')?.innerText.includes('Leave Without Saving')`, 'it asks before the draft is lost');
    await p.tap('Cancel');
    await p.until(`!document.querySelector('.sheet')&&location.hash==='#trigger/new'&&document.body.innerText.includes('home/reading')`, 'the draft is still there');
    await p.run(`document.querySelector('[data-a=back]').click()`);
    await p.until(`document.querySelector('.sheet')?.innerText.includes('Leave Without Saving')`, 'the back button asks too');
    await p.tap('Cancel');
    await p.until(`!document.querySelector('.sheet')`);
    await p.tap('Save');
    await p.until(`location.hash==='#triggers'`, 'saved');
    const r = (await m.get('rules')).rules.at(-1);
    ok(JSON.stringify(r.when) === JSON.stringify([{t: 'press', dev: REMOTE, ep: 2, press: 'double'}]), 'what sets it off, as saved', r.when);
    ok(JSON.stringify(r.if) === JSON.stringify([{c: 'time', from: '22:00', to: '06:30'}]), 'the condition, as saved', r.if);
    ok(r.do.length === 2 && r.do[0].cmd === 'PowerOnTimer' && r.do[0].v[1] === 6000 && r.do[1].topic === 'home/reading' && r.do[1].payload === 'on', 'the actions, as saved', r.do);
    ok(await p.run(`/When Key 2 .*is pressed twice, and only if it is between 22:00 and 06:30, turn on Reading lamp for 10 minutes, then publish to home\\/reading\\./.test(document.body.innerText)`), 'it reads as one sentence',
      (await p.run('document.body.innerText')).slice(0, 700));
    // An existing one: change a value, try it, remove it.
    await p.run(`location.hash='#trigger/r1'`);
    await p.until(`document.querySelector('h1').innerText==='Night light'&&document.body.innerText.includes('Front door opens')`);
    await p.tap('Front door opens');
    await p.until(`document.querySelector('.sheet')?.innerText.includes('Closes')`);
    await p.tap('Closes');
    await p.tap('Use This');
    await p.until(`document.body.innerText.includes('Front door closes')`);
    await p.tap('Save');
    await p.until(`location.hash==='#triggers'`);
    ok((await m.get('rules')).rules[0].when[0].v === 0, 'the changed value is saved');
    await p.run(`location.hash='#trigger/r2'`);
    await p.until(`document.body.innerText.includes('Try It Now')`);
    await p.tap('Try It Now');
    await p.until(`document.body.innerText.includes('Set off')`);
    ok((await m.get('rules/status')).r2.count === 1, 'it ran');
    await p.tap('Remove Trigger');
    await p.until(`document.querySelector('.sheet')?.innerText.includes('Remove This Trigger')`);
    await p.tap('Remove');
    await p.until(`location.hash==='#triggers'&&!document.body.innerText.includes('Good night')`);
    const left = await m.get('rules');
    ok(left.rules.length === 2 && left.links.length === 1 && left.place.lat === 25, 'the rest of the document is kept', left);
  },
  async forms(p, m) {
    // From one page to the next before the first has what it asked for.
    await p.open(m.base + '/#triggers');
    await p.run(`(()=>{const f=window.fetch;window.slow=true;window.fetch=(u,o)=>f(u,o).then(r=>window.slow&&/rules$/.test(u)?new Promise(ok=>setTimeout(ok,700,r)):r);location.hash='#trigger/r1'})()`);
    await sleep(100);
    await p.run(`window.slow=false;location.hash='#link/l1'`);
    await sleep(1200);
    // Removed, and gone on to another page before that is answered: what was
    // meant goes, and the page stays where it is, with what is typed there.
    const was = {rules: {...await m.get('rules'), rev: undefined}, groups: await m.get('groups')};
    for (const [list, a, b, rm] of [['groups', 'group/100', 'group/new', 'grRm'], ['links', 'link/l1', 'link/new', 'trRm']]) {
      const before = (await m.get(list === 'groups' ? 'groups' : 'rules'))[list].map(x => String(x.id));
      await p.open(m.base + '/?' + list + '#' + a);
      await p.until(`!!document.querySelector('[data-a=${rm}]')&&!!document.getElementById('dr-name')?.value`);
      await p.run(`(()=>{const f=window.fetch;window.slow=0;window.fetch=(u,o)=>f(u,o).then(r=>window.slow&&/(rules|groups)$/.test(u)?new Promise(ok=>setTimeout(ok,window.slow,r)):r);document.querySelector('[data-a=${rm}]').click()})()`);
      await p.until(`!!document.querySelector('.sheet')`);
      await p.run(`window.slow=500`);
      await p.tap('Remove');
      await p.run(`window.slow=500;location.hash='#${b}'`);
      await p.until(`document.getElementById('dr-name')?.value===''`);
      await p.type('dr-name', 'Something new');
      await sleep(1500);
      ok(await p.run(`location.hash==='#${b}'&&document.getElementById('dr-name').value==='Something new'`), b + ' stays open', await p.run('location.hash'));
      const now = (await m.get(list === 'groups' ? 'groups' : 'rules'))[list].map(x => String(x.id));
      ok(now.join() === before.filter(x => x !== a.split('/')[1]).join(), a + ' is what went', now);
    }
    // A page nobody looks at leaves the bridge alone, and is up to date when it is back.
    await p.open(m.base + '/?away#devices');
    await p.until(`!document.querySelector('.sk')`);
    await p.run(`(()=>{const f=window.fetch;window.asked=0;window.fetch=(u,o)=>{window.asked++;return f(u,o)};Object.defineProperty(document,'hidden',{value:true,configurable:true})})()`);
    await sleep(500);
    await p.run('window.asked=0');
    await sleep(5000);
    ok(await p.run('window.asked') === 0, 'nothing is asked in the background', await p.run('window.asked'));
    await p.run(`Object.defineProperty(document,'hidden',{value:false,configurable:true});document.dispatchEvent(new Event('visibilitychange'))`);
    ok(await p.run('window.asked') > 0, 'but at once in front');
    // Text marked in a sheet and let go beside it closes nothing.
    await p.run(`location.hash='#trigger/r1'`);
    await p.until(`!!document.querySelector('[data-a=trRm]')`);
    await p.run(`document.querySelector('[data-a=trRm]').click()`);
    await p.until(`!!document.querySelector('.sheet')`);
    await p.run(`document.querySelector('.sheet h2').dispatchEvent(new PointerEvent('pointerdown',{bubbles:true}));document.querySelector('.scrim').click()`);
    await sleep(100);
    ok(await p.run(`!!document.querySelector('.sheet')`), 'a press that began in the sheet closes nothing');
    await p.run(`document.querySelector('.scrim').dispatchEvent(new PointerEvent('pointerdown',{bubbles:true}));document.querySelector('.scrim').click()`);
    await p.until(`!document.querySelector('.sheet')`, 'a press beside it does');
    // What the page gave up doesn't reach the bridge any more.
    await p.run(`location.hash='#triggers'`);
    await p.until(`!!document.querySelector('[data-a=trOn]')`);
    await p.run(`(()=>{const f=window.fetch,s=window.setTimeout;window.gone=0;window.setTimeout=(g,t)=>s(g,t===15000?300:t);window.fetch=(u,o)=>o.method==='PUT'?new Promise((_,no)=>o.signal.addEventListener('abort',()=>{window.gone++;no(new Error('given up'))})):f(u,o);document.querySelector('[data-a=trOn]').click()})()`);
    await p.until(`window.gone===1`, 'a request given up is taken back');
    await m.api('PUT', '/api/rules', was.rules);
    await m.api('PUT', '/api/groups', {...await m.get('groups'), groups: was.groups.groups});
    // Two switched one after the other, faster than the bridge stores, and a third while the second is on its way.
    await p.open(m.base + '/#triggers');
    await p.until(`document.querySelectorAll('[data-a=trOn]').length>2`);
    const on = async () => { const r = await m.get('rules'); return [...r.links, ...r.rules].map((x) => x.on !== false).join(); };
    const shown = () => p.run(`[...document.querySelectorAll('[data-a=trOn]')].map((e)=>e.getAttribute('aria-checked')==='true').join()`);
    const want = (await on()).split(',').map((x, i) => (i < 3 ? x !== 'true' : x === 'true')).join();
    await p.run(`(()=>{const f=window.fetch;window.puts=0;window.most=0;let at=0;window.fetch=(u,o)=>{if(o.method!=='PUT')return f(u,o);window.puts++;window.most=Math.max(window.most,++at);return new Promise((y)=>setTimeout(y,500)).then(()=>f(u,o)).finally(()=>at--)}})()`);
    for (let i = 0; i < 3; i++) { await p.run(`document.querySelectorAll('[data-a=trOn]')[${i}].click()`); await sleep(i ? 350 : 100); }
    ok(await shown() === want, 'each shows at once as it was switched', [await shown(), want]);
    await sleep(1500);
    ok(await shown() === want && await on() === want, 'and none undoes another', [await shown(), await on(), want]);
    ok(await p.run('window.most') === 1, 'they are stored one at a time', await p.run('[window.puts,window.most]'));
    // One is removed while the switching of others is still under way.
    await p.run(`(()=>{const f=window.fetch;window.fetch=(u,o)=>o.method==='PUT'?new Promise((y)=>setTimeout(y,1500)).then(()=>f(u,o)):f(u,o)})()`);
    const last = (await m.get('rules')).rules.at(-1).id, lit = (await on()).split(',')[0];
    for (const i of [0, 1]) { await p.run(`document.querySelectorAll('[data-a=trOn]')[${i}].click()`); await sleep(50); }
    await p.run(`location.hash='#trigger/${last}'`);
    await p.until(`!!document.querySelector('[data-a=trRm]')`);
    await p.run(`document.querySelector('[data-a=trRm]').click()`);
    await p.until(`!!document.querySelector('[data-a=trRmGo]')`);
    await p.run(`document.querySelector('[data-a=trRmGo]').click()`);
    await p.until(`document.querySelectorAll('[data-a=trOn]').length>1&&/Removed/.test((document.querySelector('.toast')||{}).innerText||'')`, 'removed after what was under way', 12000);
    ok(!(await m.get('rules')).rules.some((x) => x.id === last) && (await on()).split(',')[0] !== lit, 'it stays removed, and the others switched', await m.get('rules'));
    // Another phone adds one while this page is open: switching here must not take it away.
    await p.open(m.base + '/#triggers');
    await p.until(`!!document.querySelector('[data-a=trOn]')`);
    const mine = await m.get('rules');
    await m.api('PUT', '/api/rules', {...mine, rules: [...mine.rules, {id: 'r77', name: 'From the other phone', on: true, when: [{t: 'start'}], do: [{a: 'wait', s: 1}]}]});
    await p.run(`document.querySelector('[data-a=trOn]').click()`);
    await p.until(`/other phone/.test(document.body.innerText)`, 'what another phone added shows');
    ok((await m.get('rules')).rules.some((x) => x.id === 'r77'), 'and is still there');
    // It stores one between this page's question and its answer: both stay.
    const first = (d) => [...d.links, ...d.rules][0].on !== false, lit0 = first(await m.get('rules'));
    await p.open(m.base + '/?en#triggers');
    await p.until(`!!document.querySelector('[data-a=trOn]')`);
    await p.run(`(()=>{const f=window.fetch;window.puts=0;window.fetch=async(u,o)=>{if(o.method==='PUT'&&/rules$/.test(u)&&!window.puts++){const d=await(await f('/api/rules',{method:'GET'})).json();d.rules.push({id:'r78',name:'In between',on:true,when:[{t:'start'}],do:[{a:'wait',s:1}]});await f('/api/rules',{method:'PUT',headers:{'X-Nami':'1'},body:JSON.stringify(d)})}return f(u,o)};document.querySelector('[data-a=trOn]').click()})()`);
    await p.until(`window.puts===2`, 'what the bridge refused is made again');
    let both;
    for (let i = 0; i < 30; i++) { both = await m.get('rules'); if (first(both) !== lit0) break; await sleep(100); }
    ok(both.rules.some((x) => x.id === 'r78') && first(both) !== lit0, 'stored within the same second, neither is lost', [both.rules.map((x) => x.id), lit0, first(both)]);
    // Left before the answer: nothing is opened for new devices, nobody is taken off another page.
    await p.run(`(()=>{const f=window.fast=window.fetch;window.fetch=(u,o)=>new Promise((y)=>setTimeout(y,400)).then(()=>f(u,o))})()`);
    await p.run(`location.hash='#add'`);
    await sleep(250);
    await p.run(`location.hash='#bridge'`);
    await sleep(2500);
    ok(!(await m.get('devices')).permit, 'left at once, the network stays closed', (await m.get('devices')).permit);
    await p.run(`window.fetch=window.fast`);
    // What is typed and not saved asks first, in the settings as well.
    await p.open(m.base + '/#mqtt');
    await p.until(`!!document.getElementById('mq-host')`);
    await p.type('mq-host', 'broker.example');
    await p.run(`location.hash='#devices'`);
    await p.until(`!!document.querySelector('[data-a=drGo]')`, 'a half-written broker asks before it is lost');
    await p.run(`document.querySelector('[data-a=close].b').click()`);
    await p.until(`!document.querySelector('.sheet')&&/broker/.test(document.getElementById('mq-host').value)`, 'and stays');
    await p.run(`location.hash='#devices'`);
    await p.until(`!!document.querySelector('[data-a=drGo]')`);
    await p.run(`document.querySelector('[data-a=drGo]').click()`);
    await p.until(`document.querySelector('h1').innerText==='Devices'`, 'or goes');
    // Nothing touched, nothing asked, though a condition was begun and dropped.
    await p.run(`location.hash='#trigger/r77'`);
    await p.until(`!!document.querySelector('[data-a=trAdd][data-v=if]')`);
    await p.run(`document.querySelector('[data-a=trAdd][data-v=if]').click()`);
    await p.until(`!!document.querySelector('.sheet')`);
    await p.run(`document.querySelector('.sheet [data-a=close]').click()`);
    await p.until(`!document.querySelector('.sheet')`);
    await p.run(`location.hash='#triggers'`);
    await p.until(`document.querySelector('h1').innerText==='Triggers'&&!document.querySelector('.sheet')`, 'an untouched trigger is left without a question');
    // A switch that can't be stored says so and goes back, also after a trigger was looked at.
    await p.run(`(()=>{const f=window.fast=window.fetch;window.fetch=(u,o)=>o&&o.method==='PUT'&&/rules$/.test(u)?Promise.resolve(new Response('{"ok":false,"error":"memory"}',{status:500,headers:{'Content-Type':'application/json'}})):f(u,o)})()`);
    const before = await p.run(`document.querySelector('[data-a=trOn]').getAttribute('aria-checked')`);
    await p.run(`document.querySelector('[data-a=trOn]').click()`);
    await p.until(`!!document.querySelector('.toast').innerText`, 'a switch that is refused says so');
    await p.until(`document.querySelector('[data-a=trOn]').getAttribute('aria-checked')==='${before}'`, 'and goes back');
    await p.run(`window.fetch=window.fast`);
    // Switched off elsewhere while it is edited here: it stays off.
    await p.run(`location.hash='#trigger/r77'`);
    await p.until(`!!document.getElementById('dr-name')&&document.getElementById('dr-name').value==='From the other phone'`);
    const seen = await m.get('rules');
    seen.rules.find((x) => x.id === 'r77').on = false;
    await m.api('PUT', '/api/rules', seen);
    await p.type('dr-name', 'Renamed here');
    await p.tap('Save');
    await p.until(`location.hash==='#triggers'`);
    ok((await m.get('rules')).rules.some((x) => x.id === 'r77' && x.on === false && x.name === 'Renamed here'), 'a name changed here leaves it off', (await m.get('rules')).rules.find((x) => x.id === 'r77'));
    await m.api('PUT', '/api/rules', was.rules);
    // On a page that asks for nothing by itself, one lost answer must not say for good that the bridge is away.
    await p.open(m.base + '/#restarts');
    await p.until(`!!document.querySelector('.r:not(.sk)')`);
    await p.run(`(()=>{const f=window.fetch;window.off=true;window.fetch=(u,o)=>window.off?Promise.reject(new Error('lost')):f(u,o);location.hash='#drivers'})()`);
    await sleep(500);
    await p.run(`location.hash='#restarts'`);
    await p.until(`/answer/i.test((document.querySelector('.toast')||{}).innerText||'')`, 'a bridge that is away is told', 12000);
    await p.run(`window.off=false`);
    await p.until(`!/answer/i.test((document.querySelector('.toast')||{}).innerText||'')`, 'and no longer once it is back', 9000);
    await m.api('PUT', '/api/rules', was.rules);
    // What is no more says so; a first answer that gets lost is asked for again.
    for (const x of ['trigger/r999', 'link/l999', 'group/65000']) {
      await p.run(`location.hash='#${x}'`);
      await p.until(`document.querySelector('h1').innerText==='It was removed'&&!document.querySelector('.sk')`, x + ' is no more');
    }
    for (const x of ['trigger/r1', 'link/l1', 'group/100']) {
      await p.open(m.base + '/#bridge');
      await p.run(`(()=>{const f=window.fetch;let n=0;window.fetch=(u,o)=>/(rules|groups)$/.test(u)&&n++<2?Promise.reject(new Error('lost')):f(u,o);location.hash='#${x}'})()`);
      await p.until(`!!document.getElementById('dr-name')`, x + ' in the end', 9000);
    }
    // The same for all that ask only once, also when the answer breaks off; and it says why there is nothing.
    for (const [x, u, sign] of [['time', 'timezone', '#tz-r,select,[data-i]'], ['mqtt', 'mqtt', 'input'], ['drivers', 'drivers', '[data-f],[data-a=drPick],.btn,button.b'], ['restarts', 'restarts', '.r:not(.sk)'], ['triggers', 'rules', '[data-a=trOn]']]) {
      await p.open(m.base + '/#info');
      await p.run(`(()=>{const f=window.fetch;let n=0;window.fetch=(q,o)=>q.endsWith('/api/${u}')&&n++<1?Promise.resolve(new Response('{"cut":',{headers:{'Content-Type':'application/json'}})):f(q,o);location.hash='#${x}'})()`);
      await p.until(`!document.querySelector('.sk')&&!!document.querySelector('.main ${sign.split(',')[0]},.scr ${sign.split(',').join(',.scr ')}')`, x + ' in the end', 9000);
    }
    await p.run(`(()=>{window.kept=window.fetch;window.fetch=()=>Promise.reject(new Error('gone'))})()`);
    await p.until(`document.querySelector('.toast').innerText.includes('Trying again')`, 'a bridge that is gone is said to be', 12000);
    await p.run(`window.fetch=window.kept`);
    await p.until(`!document.querySelector('.toast').innerText`, 'until it is back', 9000);
    await p.run(`location.hash='#link/l1'`);
    await sleep(600);
    ok(await p.run(`!!document.getElementById('dr-name')&&location.hash==='#link/l1'&&!document.querySelector('.sk')`) && !p.errors.length, 'an answer that comes late stays out of the next page', p.errors);
    await p.open(m.base + '/#trigger/new');
    await p.until(`!!document.querySelector('.sheet')`);
    await p.tap('Time of day');
    await p.until(`!!document.querySelector('.sheet input[type=time]')`);
    await p.run(`(()=>{const e=document.querySelector('.sheet input[type=time]');e.value='07:15';e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    for (const d of ['Sat', 'Sun']) await p.tap(d);
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')`);
    ok(/It is 07:15 (on weekdays|at weekends)/.test(await p.run('document.body.innerText')), 'a time with its days', (await p.run('document.body.innerText')).slice(0, 200));
    await p.tap('Or When');
    await p.tap('Sunrise or sunset');
    await p.until(`!!document.querySelector('.sheet form')`);
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')&&/The sun (rises|sets)/.test(document.body.innerText)`, 'the sun', 4000);
    for (const [pill, fill, want] of [['Wait', ['5'], 'Wait 5 seconds'], ['Web address', ['https://example.net/hook/abc'], 'Call example.net'], ['Event', ['night', '1'], 'Raise the event night'], ['Yeelight lamp', ['192.0.2.7'], '192.0.2.7']]) {
      await p.run(`[...document.querySelectorAll('.scr button')].find(b=>/Choose What It Does|And Then/.test(b.innerText)).click()`);
      await p.until(`!!document.querySelector('.sheet')`);
      await p.run(`[...document.querySelectorAll('.sheet .pill')].find(b=>b.innerText.trim()===${JSON.stringify(pill)}).click()`);
      await p.until(`!!document.querySelector('.sheet form')`);
      await p.run(`(()=>{const v=${JSON.stringify(fill)};[...document.querySelectorAll('.sheet input:not([type=range])')].forEach((e,i)=>{if(v[i]!==undefined){e.value=v[i];e.dispatchEvent(new Event('input',{bubbles:true}))}})})()`);
      await p.tap('Use This');
      await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes(${JSON.stringify(want)})`, 'the action ' + pill, 4000);
    }
    ok(!(await p.run('document.body.innerText')).includes('hook/abc'), 'the secret part of an address stays out of the list');
    await p.tap('Save');
    await p.until(`location.hash==='#link/l1'`);
    const r = (await m.get('rules')).rules.at(-1);
    ok(r.when.length === 2 && r.when[0].at === '07:15' && r.when[1].t === 'sun' && r.do.map(a => a.a).join() === 'wait,web,event,yeelight', 'all saved', r);
  },
  async groups(p, m) {
    await p.open(m.base + '/#devices');
    await p.until(`document.querySelectorAll('.lr').length===19`);
    ok(!(await p.run('document.body.innerText')).includes('Downstairs'), 'the devices are listed without the groups');
    await p.run(`document.querySelector('.tabs [data-v="#groups"]').click()`);
    await p.until(`location.hash==='#groups'&&document.body.innerText.includes('Downstairs')`, 'they have a tab of their own');
    await p.run(`document.querySelector('[data-a=grKey]').click()`);
    await sleep(600);
    const d = (await m.get('devices')).devices;
    ok(d.find(x => x.ieee === HALL).eps[0].values.Power === d.find(x => x.ieee === LIVING).eps[0].values.Power, 'the whole group switches together');
    await p.run(`document.querySelector('.hdr [data-v="#group/new"]').click()`);
    await p.until(`document.body.innerText.includes('Choose a Switch or Lamp')`);
    // The number is free, and can be another one, but not a taken one.
    ok(await p.run(`document.getElementById('gr-id').value`) === '101', 'the next free number');
    await p.type('gr-id', '100');
    await p.until(`document.body.innerText.includes('Downstairs has this number already')`, 'one that is taken');
    await p.type('gr-id', '70000');
    await p.until(`document.body.innerText.includes('from 1 to 65527')`, 'one there can not be');
    await p.type('gr-id', '205');
    await p.tap('Choose a Switch or Lamp');
    await p.until(`!!document.querySelector('.sheet')`);
    for (const key of ['Shelf light', 'Fan']) await p.tap(key);
    await p.tap('Add 2');
    await p.until(`!document.querySelector('.sheet')`);
    await p.type('dr-name', 'Study');
    await p.tap('Save');
    await p.until(`location.hash==='#groups'&&/Study[^]*2 members[^]*Fan[^]*Shelf light/.test(document.body.innerText)`, 'the new group in the list');
    const all = () => m.get('groups').then(r => r.groups), g = (await all())[1];
    ok(g.id === 205 && g.name === 'Study' && g.members.length === 2, 'the group as saved', g);
    // Its own page: the number stays, the name and the members change.
    await p.run(`document.querySelector('[data-v="#group/205"]').click()`);
    await p.until(`!!document.getElementById('dr-name')&&document.querySelectorAll('[data-a=mbRm]').length===2`);
    ok(!(await p.run(`!!document.getElementById('gr-id')`)) && (await p.run('document.body.innerText')).includes('205'), 'the number can only be read');
    await p.type('dr-name', 'Work');
    await p.run(`document.querySelectorAll('[data-a=mbRm]')[0].click()`);
    // Meanwhile the bridge has found another member on the devices.
    const doc = await m.get('groups');
    doc.groups[1].members.push({dev: LIVING, ep: 2});
    await m.api('PUT', '/api/groups', doc);
    await p.tap('Save');
    await p.until(`location.hash==='#groups'&&document.body.innerText.includes('Work')`);
    const w = (await all())[1];
    ok(w.name === 'Work' && w.members.map(x => x.ep).join() === '3,2' && w.members[1].dev === LIVING, 'the found one stays, the removed one goes', w);
    // On a member's page, and back from there.
    await p.run(`location.hash='#device/${LIVING}'`);
    await p.until(`document.body.innerText.includes('Groups it is in')`);
    ok((await p.run('document.body.innerText')).includes('Wall lights: with Fan'), 'by which key, and with whom', await p.run('document.body.innerText'));
    await p.run(`document.querySelector('[data-v="#group/205"]').click()`);
    await p.until(`!!document.querySelector('[data-a=grRm]')`);
    await p.run(`document.querySelector('[data-a=back]').click()`);
    await p.until(`location.hash==='#device/${LIVING}'&&document.body.innerText.includes('Groups it is in')`, 'back to the device');
    await p.run(`location.hash='#group/205'`);
    await p.until(`!!document.querySelector('[data-a=grRm]')`);
    await p.run(`document.querySelector('[data-a=grRm]').click()`);
    await p.until(`!!document.querySelector('.sheet')`);
    await p.tap('Remove');
    await p.until(`location.hash.startsWith('#device')&&!document.querySelector('.sheet')`);
    ok((await all()).length === 1, 'it is gone');
  },
  // Those of a bridge before: found on the devices, or known to a trigger only.
  async oldgroups(p, m) {
    await p.open(m.base + '/#groups');
    await p.until(`document.body.innerText.includes('Group 20')`);
    const row = id => p.run(`document.querySelector('[data-v="#group/${id}"]').closest('.r').innerText`);
    ok((await row(20)).includes('Wall lights'), 'one that was found, with who is in it', await row(20));
    ok((await row(10)).includes('No name yet, used by 1 trigger') && !await p.run(`!!document.querySelector('[data-a=grKey][data-v="10"]')`), 'one of a trigger, without a switch', await row(10));
    await p.run(`document.querySelector('[data-v="#group/10"]').click()`);
    await p.until(`document.body.innerText.includes('Kitchen button')`, 'what uses it');
    ok(!await p.run(`!!document.querySelector('[data-a=grRm]')`), 'there is nothing to remove yet');
    await m.api('PUT', '/api/zigbee', {on: false});
    // The bridge restarts for it, and answers again after some seconds.
    for (let down = false, i = 0; i < 200; i++) {
      const up = await m.get('info').then(() => true, () => false);
      if (up && down) break;
      down = down || !up;
      await sleep(50);
    }
    await p.until(`!!document.querySelector('.card.rest [data-v="#group/20"]')||(location.hash='#groups',false)`, 'they rest with Zigbee', 25000);
    // A name goes in all the same, but nobody can join or leave.
    await p.run(`document.querySelector('[data-v="#group/20"]').click()`);
    await p.until(`!!document.getElementById('dr-name')`);
    ok(!await p.run(`!!document.querySelector('[data-a=mbRm],[data-a=mbAdd],[data-a=grRm]')`) && (await p.run('document.body.innerText')).includes('Wall lights'), 'its members are only shown');
    await p.type('dr-name', 'Hall');
    await p.tap('Save');
    await p.until(`location.hash==='#groups'&&document.body.innerText.includes('Hall')`);
    await p.run(`location.hash='#group/10'`);
    await p.until(`!!document.getElementById('dr-name')`);
    await p.type('dr-name', 'Kitchen');
    await p.tap('Save');
    await p.until(`location.hash==='#groups'&&!!document.querySelector('.card.rest [data-v="#group/10"]')&&document.querySelector('[data-v="#group/10"]').innerText.startsWith('Kitchen')`);
    const said = async () => (await m.get('groups')).groups.map(x => x.id + (x.name || '') + (x.members || []).length).join();
    ok(await said() === '100Downstairs2,20Hall2,10Kitchen0', 'both have their names', await said());
    // A new one can be made all the same; its members join later.
    await p.run(`document.querySelector('.hdr [data-v="#group/new"]').click()`);
    await p.until(`!!document.getElementById('dr-name')&&document.body.innerText.includes('Members can join once Zigbee is on')`);
    ok(await p.run(`document.querySelector('.r.lnk').disabled&&document.querySelector('[data-a=grSave]').disabled`), 'nobody can be chosen, and it needs a name');
    await p.type('dr-name', 'Garden');
    await p.until(`!document.querySelector('[data-a=grSave]').disabled`, 'a name is enough');
    await p.tap('Save');
    await p.until(`location.hash==='#groups'&&document.body.innerText.includes('Garden')`, 'it is listed');
    ok(await said() === '100Downstairs2,20Hall2,10Kitchen0,101Garden0', 'and stored', await said());
    await p.run(`location.hash='#triggers'`);
    await p.until(`/(switch|flip|toggle)[^.]*Kitchen/.test(document.body.innerText)`, 'and the triggers say them');
    ok((await m.api('PUT', '/api/groups', {groups: []})).error === 'zigbee_off', 'who is in them stays');
    p.errors.length = 0; // the console counts that refusal
  },
  // Devices in several groups: told in each of them, and once in the other view.
  async manygroups(p, m) {
    const text = sel => p.run(`(e=>e&&e.innerText.replace(/\\s+/g,' '))(${sel})`), cell = (id, name) => `[...document.querySelector('[data-v="#group/${id}"]').closest('.card').querySelectorAll('.mems .rk')].find(x=>x.querySelector('.nm').innerText==='${name}')`;
    const power = async (ieee, ep) => (await m.get('devices')).devices.find(d => d.ieee === ieee).eps.find(e => e.id === ep).values.Power;
    await p.open(m.base + '/#groups');
    await p.until(`document.querySelectorAll('.mems').length===4`);
    ok(await text(cell(100, 'Ceiling light')) === 'Ceiling light Also in Evening' && await text(cell(30, 'Ceiling light')) === 'Ceiling light Also in Downstairs', 'the other group stands in each', await text(cell(30, 'Ceiling light')));
    ok(await text(cell(30, 'Corner lamp')) === 'Corner lamp' && (await text(cell(30, 'Garage switch'))).includes('Not responding'), 'one that is in no other, and one that is missing');
    ok((await text(`document.querySelector('[data-v="#group/30"]')`)).includes('6 members, 2 on'), 'how many are on', await text(`document.querySelector('[data-v="#group/30"]')`));
    const before = [await power(LIVING, 1), await power(HALL, 1)];
    await p.run(`${cell(30, 'Ceiling light')}.click()`);
    await p.until(`${cell(100, 'Ceiling light')}.getAttribute('aria-checked')==='true'`, 'its key is lit in both');
    await sleep(500);
    ok(await power(LIVING, 1) === 1 && !before[0] && await power(HALL, 1) === before[1], 'and only this one was switched');
    // The other way round: each once, those in several first.
    await p.run(`document.querySelector('[data-a=grView][data-v=dev]').click()`);
    await p.until(`!!document.querySelector('.tags')`);
    const rows = await p.run(`[...document.querySelectorAll('.card')].map(c=>[...c.querySelectorAll('.r')].map(r=>r.querySelector('.t1').innerText+': '+[...r.querySelectorAll('.bdg')].map(b=>b.innerText).join(', ')))`);
    ok(rows.length === 2 && rows[0].join('; ') === 'Bedroom lamp: Evening, 樓上全部的燈; Ceiling light: Downstairs, Evening; Hall light: Downstairs, Evening; Study light: Evening, 樓上全部的燈', 'those in several groups', rows);
    ok(rows[1].length === 5 && new Set(rows.flat()).size === 9 && rows[1].every(r => !r.includes(', ')), 'the others, and nobody twice', rows);
    await p.run(`[...document.querySelectorAll('.r[data-a=nav]')].find(r=>r.innerText.includes('Ceiling light')).click()`);
    await p.until(`location.hash==='#device/${LIVING}'&&document.body.innerText.includes('Groups it is in')`);
    await p.run(`document.querySelector('[data-a=back]').click()`);
    await p.until(`location.hash==='#groups'&&!!document.querySelector('.tags')`, 'back to the same view');
    // None at all: what they are for, and the way to the first.
    await m.api('PUT', '/api/groups', {groups: []});
    await m.api('PUT', '/api/rules', {links: [], rules: []});
    await p.open(m.base + '/?none#groups');
    await p.until(`document.body.innerText.includes('No groups yet')&&!!document.querySelector('.card.empty [data-v="#group/new"]')&&!document.querySelector('.seg')`);
  },
  // A sheet takes the focus once, keeps it, and gives it back.
  async sheets(p, m) {
    const at = () => p.run(`(e=>e.id||e.tagName+(e.dataset.a||''))(document.activeElement)`);
    const key = async (k, code, mod) => { for (const type of ['keyDown', 'keyUp']) await p.call('Input.dispatchKeyEvent', {type, key: k, code: k, windowsVirtualKeyCode: code, modifiers: mod || 0}); };
    await p.open(m.base + '/#device/' + HALL);
    await p.until(`!!document.querySelector('[data-a=dvRm]')`);
    await p.run(`document.querySelector('[data-a=dvRm]').click()`);
    await p.until(`document.activeElement.id==='sh-t'`, 'the heading of the sheet');
    ok(await p.run(`['header','main','nav.tabs'].every(s=>document.querySelector(s).inert)&&!document.querySelector('.sheet').closest('[inert]')`), 'nothing behind it can be reached');
    const seen = [];
    for (let i = 0; i < 6; i++) { await key('Tab', 9); seen.push(await p.run(`!!document.activeElement.closest('.sheet')||document.activeElement===document.body`)); }
    ok(seen.every(Boolean), 'Tab stays in it', seen);
    await key('Escape', 27);
    await p.until(`!document.querySelector('.sheet')&&document.activeElement.dataset.a==='dvRm'`, 'back to what opened it');
    ok(!await p.run(`!!document.querySelector('[inert]')`), 'and the page is there again');
    // A field that is typed in keeps the focus and the caret through the draws.
    await p.run(`document.querySelector('[data-a=names]').click()`);
    await p.until(`document.activeElement.id==='nm'`);
    await p.type('nm', 'Hallway');
    await p.run(`document.getElementById('nm').focus();document.getElementById('nm').setSelectionRange(2,2)`);
    await sleep(3300);
    ok(await at() === 'nm' && await p.run(`document.getElementById('nm').selectionStart`) === 2, 'the name still has the caret', await at());
    await p.run(`document.querySelector('[data-a=close].b').click()`);
    await p.until(`document.activeElement.dataset.a==='names'`);
    // The next step of a sheet is read out, too.
    await p.run(`location.hash='#trigger/new'`);
    await p.until(`!!document.querySelector('[data-a=trAdd][data-v=when]')`);
    await p.run(`document.querySelector('[data-a=trAdd][data-v=when]').click()`);
    await p.until(`document.activeElement.id==='sh-t'`);
    await p.run(`document.querySelector('.sheet [data-a=pkOther]').focus();document.querySelector('.sheet [data-a=pkOther]').click()`);
    await p.until(`document.activeElement.id==='sh-t'||!!document.activeElement.closest('.sheet form')`, 'the next step has it');
    await p.run(`document.querySelector('.scrim').click()`);
    await p.until(`!document.querySelector('.sheet')`);
    await sleep(1300);
    ok(await p.run(`document.activeElement.matches('[data-a=trAdd],h1')`), 'and it returns', await at());
  },
  async pairing(p, m) {
    await p.open(m.base + '/#add');
    await p.until(`/[23]:\\d\\d/.test(document.body.innerText)`, 'pairing opens with the page');
    ok(await p.run(`document.body.innerText.includes('Switches: hold a key')`), 'how to pair is explained');
    await p.until(`document.body.innerText.includes('Asking what it can do')`, 'a device being asked');
    await p.until(`/Switch\\w* 3C/.test(document.body.innerText)&&[...document.querySelectorAll('button')].some(b=>b.innerText.trim()==='Name It')`, 'the first one is ready');
    await p.until(`document.body.innerText.includes('fell asleep')`, 'the sleeping one says what to do', 12000);
    await p.tap('Name It');
    await p.until(`!!document.getElementById('nm')`);
    await p.type('nm', 'Guest switch');
    await p.tap('Save');
    await p.until(`!!document.querySelector('.sheet .nmp')`, 'then the names of its keys');
    await p.tap('Not Now');
    await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes('Guest switch')`, 'which can be left out');
    await sleep(500); // the button may just have become another
    await p.tap('Done');
    await p.until(`/\\d Devices? Added/.test(document.body.innerText)`, 'what was added');
    ok((await m.get('zigbee')).permit === 0, 'and the network is closed');
    await sleep(500);
    await p.tap('Back to Devices');
    await p.until(`location.hash==='#devices'`);
    await p.open(m.base + '/?again#add');
    await p.until(`/[23]:\\d\\d/.test(document.body.innerText)`);
    await p.run(`location.hash='#devices'`);
    await sleep(600);
    ok((await m.get('zigbee')).permit === 0, 'leaving closes it as well');
  },
  guideEn: (p, m) => guide(p, m, 'en'),
  guideZh: (p, m) => guide(p, m, 'zh-Hant'),
  namesEn: (p, m) => namesTaken(p, m, 'en'),
  namesZh: (p, m) => namesTaken(p, m, 'zh-Hant'),
  padEn: (p, m) => pad(p, m, 'en'),
  padZh: (p, m) => pad(p, m, 'zh-Hant'),
  guideBackEn: (p, m) => guideBack(p, m, 'en'),
  guideBackZh: (p, m) => guideBack(p, m, 'zh-Hant'),
  // Nothing moves for whoever asked for that, nor in a browser that can't.
  async guideStill(p, m) {
    await p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-reduced-motion', value: 'reduce'}]});
    await lookOn(p, m, 'en', 'calm');
    await m.poke({found: [['switch', 0x3D01], ['lamp', 0x3D02]]});
    await p.until(ROWS + `.length===2`, 'they are listed');
    await m.poke({known: 0x3D01});
    await p.until(`!!document.querySelector('.fnd .pill')`, 'and say what they are');
    ok(await p.run(`window.drops===0&&!document.getAnimations().length`), 'and nothing moves');
    if (SHOTS) await p.shot(join(SHOTS, 'guide-calm.png'));
    await m.poke({again: 0x1A01});
    await p.until(`!!document.querySelector('.fnd [data-k$="1A01"].bk')`, 'one that comes back is there as well');
    ok(await p.run(`window.drops===0&&!document.getAnimations().length`), 'as still');
    await m.poke({known: 0x1A01});
    await m.poke({known: 0x3D02}); // or it would be in the list when the page is opened again
    await p.call('Emulation.setEmulatedMedia', {features: []});
    await p.call('Page.addScriptToEvaluateOnNewDocument', {source: 'delete Element.prototype.animate'});
    await lookOn(p, m, 'en', 'bare');
    await m.poke({found: [['one', 0x3D03]]});
    await m.poke({known: 0x3D03});
    await p.until(`!!document.querySelector('.fnd [data-k$="3D03"] .pill')`, 'without animations it is simply there');
  },
  // One sensor, which has nothing left to set: no page in between.
  async guideOne(p, m) {
    await lookOn(p, m, 'en', 'one');
    await m.poke({found: [['sensor', 0x3D01]]});
    await p.until(ROWS + `.length===1`);
    await m.poke({asleep: 0x3D01});
    await p.until(`document.querySelector('.fnd').innerText.includes('fell asleep')&&!!document.querySelector('.drp.zz')`, 'the sleeping one says what to do');
    await m.poke({known: 0x3D01});
    await p.until(`!!document.querySelector('.dock [data-a=names]')`);
    await sleep(500);
    await p.run(`document.querySelector('.dock [data-a=names]').click()`);
    await p.until(`document.activeElement.id==='nm'`);
    ok(await p.run(`!document.querySelector('.sheet .stp,.sheet [data-a=key]')`), 'one thing to say of it: no steps, and nothing to switch');
    await p.type('nm', 'Attic');
    await p.tap('Save');
    await p.until(`!document.querySelector('.sheet')`);
    await sleep(500);
    await p.tap('Done');
    await p.until(`location.hash==='#devices'`, 'then to the list at once');
    await sleep(400);
    ok((await m.get('zigbee')).permit === 0, 'and the network is closed');
  },
  async bluetooth(p, m) {
    await p.open(m.base + '/#add');
    await p.until(`document.body.innerText.includes('Heard nearby')`, 'sensors are heard while pairing is open');
    const t = await p.run('document.body.innerText');
    ok(/24\.1\s°C, 55%/.test(t) && t.includes('4 keys') && t.includes('Its readings are encrypted'), 'each by its readings', t);
    ok(/72\.35\skg/.test(t) && /Locked, Closed/.test(t) && /Finished, 92/.test(t) && /0\.03\smg\/m³/.test(t), 'the scale, the lock, the toothbrush and the air', t);
    ok(await p.run(`document.querySelectorAll('[data-a=btKeep]').length`) === 8, 'an encrypted one can not be kept');
    await p.run(`document.querySelector('[data-a=btKeep]').click()`);
    await p.until(`!!document.getElementById('nm')`, 'its name is asked for at once');
    await p.type('nm', 'Wine shelf');
    await p.tap('Save');
    await p.until(`!document.querySelector('.sheet')&&document.body.innerText.includes('Wine shelf')`);
    ok(await p.run(`document.querySelectorAll('[data-a=btKeep]').length`) === 7, 'and it is out of the list');
    const d = (await m.get('devices')).devices.find(x => x.ble);
    await p.run(`location.hash='#device/${d.ieee}'`);
    await p.until(`/Connected by\\s+Bluetooth/.test(document.body.innerText)`, 'its page says how it is connected');
    ok(!/Ask It Again|See on Map/.test(await p.run('document.body.innerText')), 'and offers nothing a sensor can not do');
    await p.tap('More');
    await p.until(`document.body.innerText.includes('A4:C1:38:00:5A:00')`, 'its address under More');
    // A lock is kept, and a trigger asks it for its two states.
    await m.api('POST', '/api/bluetooth/keep', {id: (await m.get('bluetooth')).heard.find(x => x.model === 'ZNMS16LM').id});
    await p.run(`location.hash='#devices'`);
    await p.until(`/Locked, Closed/.test(document.body.innerText)`, 'the lock says so in the list');
    await p.run(`location.hash='#trigger/new'`);
    await p.until(`!!document.querySelector('.sheet .listen')`);
    await p.type('pk-q', 'ZNMS16LM');
    await p.tapNow('ZNMS16LM');
    await sleep(100);
    await next(p);
    await p.until(`/Is unlocked[\\s\\S]*Is locked/.test(document.querySelector('.sheet').innerText)`, 'a trigger can wait for either');
    await p.tap('Use This');
    await p.until(`!document.querySelector('.sheet')&&/ is unlocked/.test(document.body.innerText)`, 'as a phrase');
    await p.run(`location.hash='#bridge'`);
    await p.tap('Leave');
    await p.until(`document.body.innerText.includes('Listening for sensors')`);
    await p.run(`document.querySelector('[data-a=btSet]').click()`);
    await p.until(`(e=>!e.disabled&&e.getAttribute('aria-checked')==='false')(document.querySelector('[data-a=btSet]'))`, 'off, and told so');
    await p.run(`document.querySelector('[data-a=btSet]').click()`);
    await p.until(`document.body.innerText.includes('Restart the bridge to start Bluetooth')`, 'on again takes a restart, and it says so');
  },
  // A lamp that can't answer: the person says whether it blinked. The mock's
  // lamp takes the third way.
  lampZh: (p, m) => addLamp(p, m, 'zh-Hant'),
  lampEn: (p, m) => addLamp(p, m, 'en'),
  timeEn: (p, m) => time(p, m, 'en'),
  timeZh: (p, m) => time(p, m, 'zh-Hant'),
  async lampNone(p, m) {
    const {act, blink, has, shot} = lampTools(p);
    await p.open(m.base + '/?en2#lamp');
    await act('lmPair');
    for (let n = 1; n < 5; n++) await blink(n);
    await act('lmBlink');
    await has('The Lamp Didn’t React');
    await shot('en', 'none');
    await act('lmPair');
    await p.run(`location.hash='#devices'`);
    await p.until(`!document.querySelector('.ripple')`);
    for (let i = 0; i < 30 && (await m.get('bluetooth')).lamp_left; i++) await sleep(100);
    ok((await m.get('bluetooth')).lamp_left === 0, 'leaving ends the pairing');
  },
  scriptsZh: (p, m) => scripts(p, m, 'zh-Hant'),
  updatesEn: (p, m) => updates(p, m, 'en', 'en'),
  alongEn: (p, m) => along(p, m, 'en', 'en'),
  alongZh: (p, m) => along(p, m, 'zh-Hant', 'zh'),
  wifiEn: (p, m) => wifi(p, m, 'en', 'en'),
  wifiZh: (p, m) => wifi(p, m, 'zh-Hant', 'zh'),
  wifiGone,
  wifiOnly,
  updatesZh: (p, m) => updates(p, m, 'zh-Hant', 'zh'),
  wakeEn: (p, m) => wake(p, m, 'en'),
  wakeZh: (p, m) => wake(p, m, 'zh-Hant'),
  tuyaEn: (p, m) => tuya(p, m, 'en', 'en'),
  tuyaZh: (p, m) => tuya(p, m, 'zh-Hant', 'zh'),
  tuyaWide: (p, m) => tuya(p, m, 'zh-Hant', 'wide'),
  scriptsEn: (p, m) => scripts(p, m, 'en'),
  aroundZh: (p, m) => around(p, m, 'zh-Hant'),
  aroundEn: (p, m) => around(p, m, 'en'),
  keysZh: (p, m) => signIn(p, m, 'zh-Hant', true),
  keysEn: (p, m) => signIn(p, m, 'en', true),
  keysWide: (p, m) => signIn(p, m, 'zh-Hant', false),
  // Sensors that can be added are said on the first page, until one is.
  async aroundCan(p, m) {
    await p.open(m.base + '/?en#devices');
    await p.until(`document.body.innerText.includes('8 sensors can be added')`);
    await p.run(`document.querySelector('.r[data-v="#add"]').click()`);
    await p.until(`!!document.querySelector('[data-a=btKeep]')`);
    await p.run(`document.querySelector('[data-a=btKeep]').click()`);
    await p.until(`!!document.getElementById('nm')`);
    await p.run(`location.hash='#devices'`);
    await p.until(`document.querySelectorAll('.r').length>15`);
    await sleep(400);
    ok(!(await p.run('document.body.innerText')).includes('Bluetooth nearby'), 'a home with a Bluetooth sensor is not told');
  },
  // A page that is open while the bridge is updated becomes the new one.
  async signed(p, m) {
    // With a password. A bridge that restarts forgets who has signed in, and
    // what somebody was writing just then is still there afterwards.
    const write = (id, v) => p.run(`(()=>{const e=document.getElementById('${id}');e.value=${JSON.stringify(v)};e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    const read = id => p.run(`(document.getElementById('${id}')||{}).value`);
    const login = async () => {
      await p.until(`!!document.querySelector('form[data-f=login] input[type=password]')`, 'it asks for the password');
      await p.run(`(()=>{const e=document.querySelector('form[data-f=login] input[type=password]');e.value='nami123';e.dispatchEvent(new Event('input',{bubbles:true}))})()`);
      await p.run(`document.querySelector('form[data-f=login] [type=submit]').click()`);
      await p.until(`!document.querySelector('form[data-f=login]')`, 'signed in');
    };
    const forget = () => p.run(`fetch('/api/logout',{method:'POST',headers:{'X-Nami':'1'}}).then(r=>r.status)`);
    await p.open(m.base + '/?en#trigger/r1');
    await login();
    for (const [page, id, v] of [['trigger/r1', 'dr-name', 'A new name'], ['link/l1', 'dr-name', 'Another'], ['group/100', 'dr-name', 'A third'], ['time', 'pl-lat', '51.5'], ['mqtt', 'mq-host', '192.0.2.77'], ['net', 'hn', 'attic']]) {
      await p.run(`location.hash='#${page}'`);
      await p.until(`!!document.getElementById('${id}')&&!document.querySelector('.sk')`, page);
      await sleep(300);
      await write(id, v);
      await forget();
      if (/^(time|mqtt|net)/.test(page)) await p.tap('Save'); // those ask the bridge seldom
      await login();
      await sleep(700);
      ok(await p.run('location.hash') === '#' + page && await read(id) === v, page + ': what was written is still there', await read(id));
      if (page === 'trigger/r1') {
        await p.tap('Save');
        await p.until(`location.hash==='#triggers'&&document.body.innerText.includes('A new name')`, 'and can be saved');
      } else {
        await p.run(`history.back()`);
        await p.until(`!!document.querySelector('.sheet')`);
        await p.tap('Leave');
        await p.until(`!document.querySelector('.sheet')`);
      }
    }
    // One that only looked gets what is there now.
    await p.run(`location.hash='#trigger/r1'`);
    await p.until(`!!document.getElementById('dr-name')`);
    await forget();
    await login();
    await p.until(`document.getElementById('dr-name')?.value==='A new name'`, 'and nothing else is kept');
  },
  async held(p, m) {
    // While a file goes up the bridge answers nothing else, and that is no fault.
    await p.open(m.base + '/?en#fw');
    await p.until(`document.body.innerText.includes('namibridge32-')`);
    await p.run(`(()=>{window.kept=window.fetch;window.fetch=()=>Promise.reject(new Error('busy'));XMLHttpRequest.prototype.send=function(){window.sent=this};
      const i=document.getElementById('f-bin'),d=new DataTransfer();d.items.add(new File([new Uint8Array([0xE9,1,2,3])],'namibridge32-9.9.9-zbgw03.bin'));i.files=d.files;i.dispatchEvent(new Event('change'))})()`);
    await p.until(`!!window.sent`, 'it is on its way');
    await p.run(`location.hash='#devices'`);
    await sleep(9500);
    ok(!await p.run(`document.querySelector('.toast').innerText`), 'nothing is said to be wrong', await p.run(`document.querySelector('.toast').innerText`));
    await p.run(`sent.onerror()`);
    await p.until(`document.querySelector('.toast').innerText.includes('No answer')`, 'but when it is over', 9000);
  },
  async renewed(p, m) {
    const image = Uint8Array.of(0xE9, 1, 2, 3), old = () => p.run('window.old===1'), mark = () => p.run('window.old=1');
    const update = () => fetch(m.base + '/api/firmware/upload', {method: 'POST', headers: {'X-Nami': '1'}, body: image});
    await p.open(m.base + '/?en#devices');
    await p.until(`document.querySelectorAll('.r').length>5`);
    await mark(); await sleep(2500);
    ok(await old(), 'it stays as long as the version does');
    await update();
    await p.until(`window.old!==1&&document.querySelectorAll('.r').length>5`, 'updated by somebody else', 30000);
    ok(await p.run(`location.hash`) === '#devices', 'on the same page');
    await fetch(m.base + '/api/mock/reset');
    await p.open(m.base + '/?en#time');
    await p.until(`!!document.getElementById('pl-lat')`);
    await mark(); await p.type('pl-lat', '52.5');
    await update(); await sleep(9000);
    ok(await old() && await p.run(`document.getElementById('pl-lat').value`) === '52.5', 'not while a place is being typed');
    await fetch(m.base + '/api/mock/reset');
    await p.type('pl-lat', '25'); // as it was, or leaving would ask
    await p.open(m.base + '/?en#fw');
    await p.until(`document.body.innerText.includes('Installed')||document.body.innerText.includes('namibridge32-')`);
    await mark();
    await p.run(`(()=>{const i=document.getElementById('f-bin'),d=new DataTransfer();d.items.add(new File([new Uint8Array([0xE9,1,2,3])],'namibridge32-9.9.9-zbgw03.bin'));i.files=d.files;i.dispatchEvent(new Event('change'))})()`);
    await p.until(`window.old!==1&&document.querySelector('.alert.g')`, 'updated from here, and it says so', 40000);
    await p.run('window.old=1;location.reload()');
    await p.until(`window.old!==1&&document.body.innerText.includes('namibridge32-')`);
    await sleep(600);
    ok(!await p.run(`!!document.querySelector('.alert.g')`), 'once');
  },
  // A file from the desktop, dragged as a person does it: the browser's own drag
  // events, with real files.
  // Where new versions are looked for: the project's own address is there from
  // the start, another one can be typed in, and the way back is one tap.
  async source(p, m) {
    const own = 'https://updates.example.com/namibridge32/firmware/release.json', other = 'http://10.0.0.2:8000/nami/release.json';
    const tap = a => p.run(`document.querySelector('[data-a=${a}]').click()`), at = async () => (await m.get('firmware')).source_url, row = () => p.run(`document.querySelector('[data-a=fwSrc] .v').textContent`);
    for (const [lang, words, check, back] of [['en', 'official source by default', 'Version 0.2.0', 'Use the Official Source'], ['zh-Hant', '預設是官方的來源', '0.2.0', '改回官方來源']]) {
      await m.get('mock/reset'); await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?src' + lang + '#fw');
      await p.until(`!!document.querySelector('[data-a=fwSrc]')`);
      ok(await row() === 'updates.example.com/namibridge32/firmware', lang + ': the address is there from the start', await row());
      ok(await p.run(`!document.querySelector('[data-a=fwCheck]').classList.contains('b2') && document.querySelector('[data-a=fwPick]').classList.contains('b2')`), 'to look there is the first way, a file the second');
      if (SHOTS) await p.shot(join(SHOTS, 'source-' + lang + '-fw.png'));
      await tap('fwCheck'); await p.until(`document.body.innerText.includes(${JSON.stringify(check)}) && !!document.querySelector('[data-a=fwInstall]')`, 'a new version is found');
      await tap('fwSrc'); await p.until(`document.querySelector('.sheet')?.innerText.includes(${JSON.stringify(words)})`, 'what it is');
      ok(await p.run(`document.getElementById('src').value`) === own && !await p.run(`!!document.querySelector('[data-a=srcOwn]')`), 'all of the address, and nothing to go back to');
      await sleep(400); if (SHOTS) await p.shot(join(SHOTS, 'source-' + lang + '-own.png'));
      await p.type('src', 'updates'); await p.run(`document.getElementById('src').form.requestSubmit()`); await p.until(`!!document.querySelector('.sheet .fe')`, 'no address');
      ok(await at() === own, 'nothing was changed');
      await p.type('src', other); await p.run(`document.getElementById('src').form.requestSubmit()`); await p.until(`!document.querySelector('.sheet') && document.querySelector('[data-a=fwSrc] .v').textContent==='10.0.0.2:8000/nami'`, 'another one');
      ok(await at() === other && !await p.run(`!!document.querySelector('[data-a=fwInstall]')`), 'what was found at the first one is gone');
      await tap('fwSrc'); await p.until(`document.querySelector('[data-a=srcOwn]')?.innerText===${JSON.stringify(back)}`, 'now there is a way back');
      await sleep(400); if (SHOTS) await p.shot(join(SHOTS, 'source-' + lang + '-other.png'));
      await tap('srcOwn'); await p.until(`!document.querySelector('.sheet') && document.querySelector('[data-a=fwSrc] .v').textContent==='updates.example.com/namibridge32/firmware'`, 'one tap');
      ok(await at() === own, 'and it looks there again');
      await m.api('PUT', '/api/firmware/source', {url: other}); await m.api('PUT', '/api/firmware/source', {url: ''});
      ok(await at() === own, 'an empty address is the official one');
    }
    // It can't be read; and a build of somebody's own that has none.
    await m.get('mock?release=failed'); await p.open(m.base + '/?srcbad#fw'); await p.until(`!!document.querySelector('[data-a=fwCheck]')`);
    await tap('fwCheck'); await p.until(`document.body.innerText.includes('讀不到更新來源')`, 'it says what to look at');
    await m.get('mock?release=none'); await p.open(m.base + '/?srcnone#fw'); await p.until(`!!document.querySelector('[data-a=fwSrc]')`);
    ok(await row() === '未設定' && !await p.run(`!!document.querySelector('[data-a=fwCheck]')`), 'without a source there is nothing to look at', await row());
    await tap('fwSrc'); await p.until(`document.querySelector('.sheet')?.innerText.includes('留空')`);
    ok(!await p.run(`!!document.querySelector('[data-a=srcOwn]')`), 'nor an official one');
    p.errors = p.errors.filter(e => !/40[09]|502/.test(e));
  },
  // The bridge looks for a new version by itself, and every page says when there is one.
  async newer(p, m) {
    const dot = () => p.run(`[...document.querySelectorAll('.tabs button')].map(b=>b.querySelector('.nd')?b.dataset.v:'').join('')`), has = x => p.run(`document.body.innerText.includes(${JSON.stringify(x)})`);
    const label = () => p.run(`document.querySelector('.tabs [data-v="#bridge"]').getAttribute('aria-label')`), tab = v => p.run(`document.querySelector('.tabs [data-v="#${v}"]').click()`);
    const checks = () => p.run(`performance.getEntriesByType('resource').filter(e=>e.name.endsWith('/firmware/check')).length`);
    for (const [lang, name, row, install] of [['en', 'Bridge, new firmware', 'Version 0.2.0 is available', 'Install 0.2.0'], ['zh-Hant', '橋接器，有新版韌體', '有新版 0.2.0', '安裝 0.2.0']]) {
      await m.get('mock/reset'); await m.get('mock?looked=no'); await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?newer' + lang + '#devices'); await p.until(`!!document.querySelector('.tabs')`);
      ok(await dot() === '' && await label() === null, lang + ': nothing is said before there is anything');
      await m.get('mock?looked=yes');
      await p.until(`!!document.querySelector('.tabs .nd')`, lang + ': it shows by itself on a page that is open');
      for (const v of ['groups', 'triggers', 'bridge']) { await tab(v); await p.until(`document.querySelector('.tabs [aria-current=page]').dataset.v==='#${v}'`); ok(await dot() === '#bridge', `${lang}: on ${v}, at the tab that leads there`, await dot()); }
      ok(await label() === name, lang + ': it can be heard', await label());
      await p.until(`document.querySelector('[data-a=nav][data-v="#fw"] .t2')?.textContent===${JSON.stringify(row)}`, lang + ': the way there says which');
      ok(await p.run(`(()=>{const c=x=>getComputedStyle(x),d=document.querySelector('.nd'),i=document.querySelector('.tabs [data-v="#bridge"] svg').getBoundingClientRect(),r=d.getBoundingClientRect();
        return c(d).backgroundColor===c(document.querySelector('.t2.ok')).color&&r.left>i.left+i.width/2&&r.left<i.right&&r.top<i.top+4&&r.bottom>i.top})()`), lang + ": green, at the icon's upper right corner");
      await sleep(300); if (SHOTS) await p.shot(join(SHOTS, 'newer-' + lang + '-bridge.png'));
      ok(await checks() === 0, 'and no page has asked for a release');
      await p.run(`document.querySelector('[data-a=nav][data-v="#fw"]').click()`);
      await p.until(`document.querySelector('[data-a=fwInstall]')?.innerText===${JSON.stringify(install)}`, lang + ': what is new and the button, without a tap');
      ok(await checks() === 1 && await has('Updates from the internet'), 'asked once', await checks());
      await sleep(300); if (SHOTS) await p.shot(join(SHOTS, 'newer-' + lang + '-fw.png'));
      // Another channel has another version, or none.
      await p.run(`document.querySelector('[data-a=fwCh][data-v=beta]').click()`); await p.until(`!document.querySelector('.nd')`, 'another channel begins anew');
      await p.until(`document.querySelector('[data-a=fwInstall]')?.innerText.includes('0.3.0-beta.1')`, 'and has its own');
      await m.get('mock?release=same'); await m.api('PUT', '/api/firmware/channel', {channel: 'stable'}); await tab('devices');
      await p.until(`!document.querySelector('.nd')`, 'taken back, it is gone');
      // The source can't be read when the page wants to know more: nobody asked, so nothing is said.
      await m.get('mock?release=newer'); await sleep(1100); await p.until(`!!document.querySelector('.nd')`); await tab('bridge'); await p.until(`!!document.querySelector('[data-v="#fw"]')`);
      await p.run(`window.fetch=(f=>(u,o)=>String(u).endsWith('/check')?Promise.resolve(new Response('{"error":"check_failed"}',{status:502,headers:{'Content-Type':'application/json','X-Nami-Update':'0.2.0'}})):f(u,o))(window.fetch)`);
      await p.run(`document.querySelector('[data-a=nav][data-v="#fw"]').click()`); await p.until(`document.querySelector('[data-a=fwCheck]')?.disabled===false`); await sleep(300);
      ok(!await p.run(`!!document.querySelector('[data-a=fwInstall]')`) && !await has(lang === 'en' ? 'read the update source' : '讀不到'), lang + ': no error for what nobody asked');
      await p.run(`document.querySelector('[data-a=fwCheck]').click()`); await p.until(`document.body.innerText.includes(${JSON.stringify(lang === 'en' ? 'read the update source' : '讀不到')})`, lang + ': but for what somebody did');
    }
    // Found while the page was in the background, where it asks once a minute: it shows on the way back.
    await m.get('mock/reset'); await m.get('mock?looked=no'); await p.open(m.base + '/?newer2#devices'); await p.until(`!!document.querySelector('.tabs')`);
    const away = v => p.run(`Object.defineProperty(document,'hidden',{configurable:true,value:${v}});document.dispatchEvent(new Event('visibilitychange'));1`);
    await away(true); await sleep(1500); await m.get('mock?looked=yes'); await sleep(4000); ok(await dot() === '', 'nothing is asked meanwhile');
    await away(false); await p.until(`!!document.querySelector('.tabs .nd')`, 'back in front, it is there', 1500);
    // Installed, there is nothing newer.
    await m.get('mock/reset'); await m.get('mock?looked=yes&install=ok'); await m.api('PUT', '/api/lang', {lang: 'en'});
    await p.open(m.base + '/?newer3#fw'); await p.until(`!!document.querySelector('[data-a=fwInstall]')&&!!document.querySelector('.nd')`);
    await p.run(`document.querySelector('[data-a=fwInstall]').click()`); await p.until(`document.body.innerText.includes('0.2.0')&&!document.querySelector('.nd')&&!!document.querySelector('.tabs')&&!document.querySelector('.prog')`, 'installed, the dot is gone', 40000);
    await m.get('mock?looked=no');
    // Not on the way in.
    await m.get('mock/reset'); await m.get('mock?looked=yes&admin=set'); await p.open(m.base + '/?newer4#devices'); await p.until(`!!document.querySelector('input[type=password]')`);
    ok(!await p.run(`!!document.querySelector('.nd')`) && !('update' in await (await fetch(m.base + '/api/info')).json()), "a stranger isn't told");
    const q = await b.page({width: 320, dark: true, lang: 'en'});
    await m.get('mock/reset'); await m.get('mock?looked=yes&admin=declined'); await m.api('PUT', '/api/lang', {lang: 'en'}); await q.open(m.base + '/?newer5#bridge'); await q.until(`!!document.querySelector('.nd')&&!!document.querySelector('.t2.ok')`); await sleep(300);
    ok(await q.run('document.documentElement.scrollWidth<=320'), 'nothing sticks out at 320 px'); if (SHOTS) await q.shot(join(SHOTS, 'newer-320.png'));
    p.errors = p.errors.filter(e => !/401|502/.test(e));
  },
  // Stable or Beta: two lists of the project's own source.
  async channel(p, m) {
    const pressed = () => p.run(`document.querySelector('[data-a=fwCh][aria-pressed=true]')?.textContent`), tap = a => p.run(`document.querySelector('${a}').click()`);
    const shows = x => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, x), has = x => p.run(`document.body.innerText.includes(${JSON.stringify(x)})`);
    for (const [lang, stable, beta, note] of [['en', 'Stable', 'Beta', 'have been tested less'], ['zh-Hant', '穩定版', '測試版', '測試得也比較少']]) {
      await m.get('mock/reset'); await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?chan' + lang + '#fw');
      await p.until(`!!document.querySelector('[data-a=fwCh]')`);
      ok(await pressed() === stable && !await has(note), lang + ': the finished versions, unless somebody chooses', await pressed());
      await tap('[data-a=fwCheck]'); await p.until(`!!document.querySelector('[data-a=fwInstall]')`); ok(await has('0.2.0') && !await has('beta.1'), 'one of those is found');
      if (SHOTS) await p.shot(join(SHOTS, 'channel-' + lang + '-stable.png'));
      await tap('[data-a=fwCh][data-v=beta]'); await shows(note);
      ok(await pressed() === beta && !await p.run(`!!document.querySelector('[data-a=fwInstall]')`), 'what was found in the other list is gone');
      const fw = await m.get('firmware'); ok(fw.channel === 'beta' && fw.source_url.endsWith('/beta.json') && fw.source_default === fw.source_url, 'the bridge looks in the other list', fw);
      await tap('[data-a=fwCheck]'); await shows('0.3.0-beta.1'); await sleep(300);
      if (SHOTS) await p.shot(join(SHOTS, 'channel-' + lang + '-beta.png'));
      ok(await p.run(`[...document.querySelectorAll('[data-a=fwCh]')].every(b=>b.scrollWidth<=b.clientWidth&&b.getBoundingClientRect().height<40)`), 'each on one line');
      await p.open(m.base + '/?chan2' + lang + '#fw'); await p.until(`!!document.querySelector('[data-a=fwCh]')`); ok(await pressed() === beta, 'it stays');
      await m.api('PUT', '/api/firmware/source', {url: 'http://10.0.0.2:8000/release.json'});
      await p.open(m.base + '/?chan3' + lang + '#fw'); await p.until(`!!document.querySelector('[data-a=fwSrc]')`); ok(!await p.run(`!!document.querySelector('[data-a=fwCh]')`) && !await has(note), "a server of one's own has no channels");
      await tap('[data-a=fwSrc]'); await p.until(`!!document.querySelector('[data-a=srcOwn]')`); await tap('[data-a=srcOwn]'); await p.until(`!!document.querySelector('[data-a=fwCh]')`); ok(await pressed() === beta, 'and back at the official one it is as it was');
    }
    ok((await m.api('PUT', '/api/firmware/channel', {channel: 'nightly'})).error === 'bad_channel', 'no other channel');
    await m.get('mock?release=none'); await p.open(m.base + '/?chan4#fw'); await p.until(`!!document.querySelector('[data-a=fwSrc]')`);
    ok(!await p.run(`!!document.querySelector('[data-a=fwCh]')`), 'none in a build without a source');
    const q = await b.page({width: 320, dark: true, lang: 'en'});
    await m.get('mock?release=newer'); await m.get('mock/reset'); await m.api('PUT', '/api/lang', {lang: 'en'}); await m.api('PUT', '/api/firmware/channel', {channel: 'beta'});
    await q.open(m.base + '/?chan5#fw'); await q.until(`!!document.querySelector('[data-a=fwCh]')`); await sleep(300);
    ok(await q.run('document.documentElement.scrollWidth<=320'), 'nothing sticks out at 320 px');
    if (SHOTS) await q.shot(join(SHOTS, 'channel-320.png'));
    p.errors = p.errors.filter(e => !/400/.test(e));
  },
  async drop(p, m) {
    const dir = mkdtempSync(join(tmpdir(), 'nami-drop-')), file = (name, text = '\xE9\x01\x02\x03') => { const f = join(dir, name); writeFileSync(f, text, 'latin1'); return f; };
    const bin = file('namibridge32-9.9.9-zbgw03.bin'), ota = file('ncp_uart_sw-9.OTA'), zip = file('radio.zip');
    try {
      for (const [lang, dark] of [['en', false], ['zh-Hant', true]]) {
        const w = (a, b) => lang === 'en' ? a : b, q = await b.page({width: 1100, dark, lang}), pic = n => SHOTS && q.shot(join(SHOTS, 'drop-' + lang + '-' + n + '.png'));
        const drag = async (type, files, x, y) => q.call('Input.dispatchDragEvent', {type, x, y, data: {items: [], files, dragOperationsMask: 1}});
        const place = k => q.run(`(()=>{const e=document.querySelector('[data-drop=${k}]');e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect();return [r.left+r.width/2,r.top+12]})()`);
        const over = async (k, files) => { const at = await place(k); await drag('dragEnter', files, ...at); await drag('dragOver', files, ...at); return at; };
        const put = async (k, files) => { const at = await over(k, files); await drag('drop', files, ...at); };
        const cls = (k, c) => `document.querySelector('[data-drop=${k}]').classList.contains('${c}')`;
        const kept = () => q.run('window.here===1'), shown = x => `document.body.innerText.includes(${JSON.stringify(x)})`;
        await fetch(m.base + '/api/mock/reset');
        await m.poke({radio: 'online'});
        await m.api('PUT', '/api/lang', {lang});
        await q.open(m.base + '/?' + lang + '#fw');
        await q.until(`!!document.querySelector('[data-drop=fw]')`);
        await sleep(400);
        await q.run(`window.here=1;window.sent=[];XMLHttpRequest.prototype.send=function(f){sent.push(f.name)}`);
        ok(await q.run(shown(w('or drag the file here', '也可以把檔案拖到這裡'))), lang + ': it says that a file can be dragged');
        await pic('fw');
        // Beside it: the place shows, nothing is taken, and the page stays.
        await drag('dragEnter', [bin], 20, 300); await drag('dragOver', [bin], 20, 300);
        await q.until(cls('fw', 'aw') + `&&!${cls('fw', 'ov')}`, lang + ': the place shows while a file is over the page');
        await drag('drop', [bin], 20, 300);
        await sleep(900);
        ok(await kept() && !await q.run('sent.length') && !await q.run(cls('fw', 'aw')), lang + ': a file that misses it does nothing');
        await over('fw', [bin]);
        await q.until(cls('fw', 'ov') + '&&' + shown(w('Drop the file here', '在這裡放開檔案')), lang + ': over it');
        await sleep(250); await pic('fw-over');
        await q.until(`!${cls('fw', 'aw')}`, lang + ': and the mark goes when the file is taken away again', 3000);
        await put('fw', [zip]);
        await q.until(shown(w('This takes a .bin file. “radio.zip” wasn’t sent.', '這裡要用 .bin 檔，沒有送出「radio.zip」。')), lang + ': another kind of file is refused');
        await sleep(300); await pic('fw-wrong');
        await put('fw', [bin, ota]);
        await q.until(shown(w('Drop one file at a time', '一次只能放一個檔案')), lang + ': and two at once');
        ok(!await q.run('sent.length'), lang + ': none of them left');
        await put('fw', [bin]);
        await q.until(`sent[0]==='namibridge32-9.9.9-zbgw03.bin'&&!!document.querySelector('.prog')`, lang + ': the right one goes up');
        ok(await kept(), lang + ': still the same page');
        // The radio's, on the network page and on the card of a radio that is too old.
        for (const [hash, old] of [['zigbee', false], ['devices', true]]) {
          if (old) await m.poke({radio: 'old_firmware'});
          await q.open(m.base + '/?' + lang + hash + '#' + hash);
          await q.until(`!!document.querySelector('[data-drop=radio]${old ? '.empty' : ':not(.empty)'}')`);
          await sleep(400);
          await pic('radio-' + hash);
          await put('radio', [zip]);
          await q.until(shown(w('This takes a .ota or .gbl file', '這裡要用 .ota 或 .gbl 檔')), lang + ' ' + hash + ': which kind');
          await over('radio', [ota]);
          await q.until(cls('radio', 'ov'), lang + ' ' + hash + ': over it');
          await sleep(250); await pic('radio-' + hash + '-over');
          await put('radio', [ota]);
          await q.until(`document.querySelector('.sheet')?.innerText.includes('ncp_uart_sw-9.OTA')`, lang + ' ' + hash + ': it asks before it writes');
          ok(!await q.run(`!!document.querySelector('.fe')`), lang + ' ' + hash + ': the fault is gone');
          // Behind a question nothing takes a file.
          await put('radio', [zip]);
          await sleep(200);
          ok(await q.run(`!!document.querySelector('.sheet')&&!document.querySelector('.fe')`), lang + ' ' + hash + ': the question stays');
        }
        ok(!q.errors.length, lang + ': no script errors', q.errors.slice(0, 3));
        await q.close();
      }
      // A phone has the button alone, as before.
      await fetch(m.base + '/api/mock/reset');
      await p.open(m.base + '/?en#fw');
      await p.until(`!!document.querySelector('[data-drop=fw]')`);
      ok(!await p.run(`matchMedia('(hover: hover) and (pointer: fine)').matches`) && await p.run(`document.querySelector('.dh').offsetHeight===0`), 'nothing about dragging without a mouse');
      if (SHOTS) await p.shot(join(SHOTS, 'drop-phone.png'));
    } finally { rmSync(dir, {recursive: true, force: true}); }
  },
  // Somebody's own version: refused, and the way to have it is said there.
  async official(p, m) {
    for (const lang of ['en', 'zh-Hant']) {
      const w = (a, b) => lang === 'en' ? a : b, has = (x, what, ms) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, lang + ': ' + what, ms);
      const own = () => p.run(`(()=>{const i=document.getElementById('f-bin'),d=new DataTransfer();d.items.add(new File([new Uint8Array([0xE9,1,2,3]),'UNSIGNED'],'namibridge32-mine.bin'));i.files=d.files;i.dispatchEvent(new Event('change'))})()`);
      const only = () => p.run(`document.getElementById('fw-only').getAttribute('aria-checked')`), pic = n => SHOTS && p.shot(join(SHOTS, 'official-' + lang + '-' + n + '.png'));
      await fetch(m.base + '/api/mock/reset');
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#fw');
      await p.until(`!!document.getElementById('fw-only')`);
      ok(await only() === 'true', 'only official ones, unless somebody says otherwise');
      await pic('on');
      await own();
      await has(w('first turn off “Official Versions Only”', '先關閉下方的「只安裝官方版本」'), 'refused, and it says what to do');
      await pic('refused');
      await p.run(`document.getElementById('fw-only').click()`);
      await p.until(`document.getElementById('fw-only').getAttribute('aria-checked')==='false'&&!document.querySelector('[role=alert]')`, 'switched off');
      await has(w('Make sure where a file comes from', '請先確認檔案的來源'), 'and what that means');
      await sleep(400);
      ok((await m.get('firmware')).signed_only === false, 'the bridge knows');
      await pic('off');
      // One that doesn't get through goes back.
      await p.run(`window.kept=window.fetch;window.fetch=(u,o)=>/source$/.test(u)?Promise.reject(new Error('lost')):kept(u,o);document.getElementById('fw-only').click()`);
      await p.until(`document.getElementById('fw-only').getAttribute('aria-checked')==='false'&&!!document.querySelector('.toast').innerText`, 'a lost one is said');
      await p.run('window.fetch=window.kept');
      await own();
      await p.until(`!!document.querySelector('.alert.g')`, 'now it is taken', 40000);
    }
  },
  // A ZB-GW03 says as much on the page itself, and has no list.
  async aroundNot(p, m) {
    await m.poke({quiet: true});
    await p.open(m.base + '/?en#add');
    await p.until(`document.body.innerText.includes('about 14 Bluetooth devices')`);
    ok(!await p.run(`!!document.querySelector('[data-v="#around"]')`), 'no list on this board');
    await p.run(`location.hash='#around'`);
    await p.until(`document.querySelector('.scr').getAttribute('data-k')==='devices'`, 'nor a page');
  },
  // The ZB-GW03 serves Zigbee only: nothing there speaks of Bluetooth.
  async zigbeeOnly(p, m) {
    for (const lang of ['en', 'zh-Hant']) {
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#devices');
      await p.until(`document.querySelectorAll('.r').length>5`);
      for (const s of ['devices', 'groups', 'add', 'triggers', 'trigger/new', 'link/new', 'map', 'bridge', 'time', 'info', 'zigbee', 'drivers', 'mqtt', 'logs', 'logs/mqtt', 'fw', 'around', 'keys', 'lamp', 'device/' + LAMP, 'circuit/' + HALL + '-1', 'topics/' + DOOR, 'tuya/' + HALL, 'restarts']) {
        await p.run(`location.hash=${JSON.stringify('#' + s)}`);
        await sleep(300);
        const text = await p.run('document.body.innerText');
        ok(text.length > 40 && !/bluetooth|藍牙/i.test(text), lang + ' ' + s + ' speaks of Bluetooth', text);
        if (s === 'device/' + LAMP) ok(!await p.run(`typeof V!=='undefined'&&!!V.wake||!!document.querySelector('[data-v^="#wake/"]')`), lang + ': no reading of one that sleeps');
        if (s === 'add') ok(/yeelight/i.test(text), lang + ': lamps on Wi-Fi can be added', text);
        // All that has nothing to do with Bluetooth is there.
        const has = {['device/' + LAMP]: ['Power from', '供電來源'], ['circuit/' + HALL + '-1']: ['Choose Lamps', '選擇燈'], ['topics/' + DOOR]: ['Also sent alone', '另外單獨送出'], restarts: ['Earlier Starts', '過去的啟動']}[s];
        if (has) ok(text.includes(has[lang === 'en' ? 0 : 1]), lang + ' ' + s + ' is there', text);
        if (s === 'logs/mqtt') ok(!await p.run(`!!document.querySelector('[data-a=mlTab]')`), lang + ': the log has no tab for the messages', text);
        if (s === 'add' && lang === 'en') ok(/five times/.test(text) && /another bridge/.test(text), lang + ': the other hints are there', text);
        if (s === 'bridge') {
          ok(await p.run(`document.querySelector('[data-a=zbSet]').getAttribute('aria-checked')`) === 'true' && !await p.run(`!!document.querySelector('[data-a=btSet]')`), lang + ': Zigbee has a switch, Bluetooth none');
          if (SHOTS) await p.shot(join(SHOTS, 'gw03-' + lang + '-bridge.png'));
        }
        if (SHOTS && s === 'add') await p.shot(join(SHOTS, 'gw03-' + lang + '-add.png'));
      }
    }
    await zigbeeOff(p, m, 'gw03', 'bridge devices groups add map zigbee triggers drivers mqtt fw info device/' + HALL);
    // And when it is set up.
    await fetch(m.base + '/api/mock', {method: 'POST', headers: {'X-Nami': '1', 'Content-Type': 'application/json'}, body: JSON.stringify({mode: 'setup', admin: 'unset', via: 'hotspot'})});
    for (const lang of ['en', 'zh-Hant']) {
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang);
      await p.until(`!!document.querySelector('.hero.app')`, 'the welcome');
      const text = await p.run('document.body.innerText');
      ok(/Zigbee/.test(text) && !/bluetooth|藍牙/i.test(text), lang + ': the welcome speaks of Bluetooth', text);
    }
  },
  repeaterZh: (p, m) => strengthen(p, m, 'zh-Hant'),
  repeaterEn: (p, m) => strengthen(p, m, 'en'),
  repeaterInZh: (p, m) => strengthens(p, m, 'zh-Hant'),
  repeaterInEn: (p, m) => strengthens(p, m, 'en'),
  repeaterMapZh: (p, m) => strengthMap(p, m, 'zh-Hant'),
  repeaterMapEn: (p, m) => strengthMap(p, m, 'en'),
  // Its screens in every state, on the narrowest phone.
  async repeaterNarrow(p, m) {
    const rp = d => m.poke({rp: d}), HERE = ['repeater', 'map', 'rpnear', 'rpinfo', 'rprest', 'devices', 'triggers', 'trigger/new', 'add', 'bridge', 'zigbee'];
    const STATES = [[{state: 'online', lqi: 214}, HERE], ...['', 'hidden', 'locked'].map(how => [{state: 'online', lqi: 215, names: {how}}, ['rpnear', 'rpnear']]), [{state: 'online', lqi: 0, via: null, direct: false, children: 0}, ['repeater', 'rpinfo']], [{state: 'online', lqi: 40, direct: false, via: '0x1E64'}, ['repeater', 'rpinfo']],
      ...['none', 'closed', 'failed', 'removed', ''].map(error => [{state: 'no_network', error}, ['repeater']]), [{state: 'choosing'}, ['repeater']], [{state: 'joining'}, ['repeater']], [{state: 'searching'}, ['repeater']],
      [{state: 'no_answer'}, ['repeater', 'rpinfo']], [{state: 'old_firmware'}, ['repeater', 'add']]];
    await p.open(m.base);
    await toRepeater(m);
    for (const lang of ['en', 'zh-Hant']) {
      await p.call('Emulation.setDeviceMetricsOverride', {width: 320, height: 844, deviceScaleFactor: 2, mobile: true});
      await m.api('PUT', '/api/lang', {lang});
      for (const [state, screens] of STATES) {
        await rp(state);
        await p.open(m.base + '/?' + lang + state.state + (state.error || '') + (state.lqi || '') + '#repeater');
        for (const s of screens) {
          await p.run(`location.hash=${JSON.stringify('#' + s)}`);
          await sleep(300);
          await fits(p, lang, 320, s + ' ' + state.state + ' ' + (state.error || ''));
          if (SHOTS) await p.shot(join(SHOTS, `${lang}-320-${s.replace(/\//g, '-')}-${state.state}${state.error || ''}${state.lqi ?? ''}.png`));
          await p.run(`S.dr=null;S.sheet=null`).catch(() => {});
        }
      }
    }
  },
  async map(p, m) {
    const back = async hash => { await p.run(`document.querySelector('[data-a=back]').click()`); await p.until(`location.hash==='${hash}'`, 'back to ' + hash); };
    // It is one of the things on the bridge's page.
    await p.open(m.base + '/#bridge');
    await p.until(`!!document.querySelector('.r[data-v="#map"]')`);
    ok(await p.run(`[...document.querySelectorAll('.tabs button')].map(b=>b.innerText.trim()).join()`) === 'Devices,Groups,Triggers,Bridge', 'four tabs');
    await p.run(`document.querySelector('.r[data-v="#map"]').click()`);
    await p.until(`document.querySelector('.tabs [aria-current=page]').innerText.trim()==='Bridge'&&!!document.querySelector('canvas')`);
    await back('#bridge');
    // A device leads to its way on the map, and from there to itself: Back
    // goes the same way out and never round.
    await p.run(`document.querySelector('.tabs [data-v="#devices"]').click()`);
    await p.until(`!!document.querySelector('[data-v="#device/${HALL}"]')`);
    await p.run(`document.querySelector('[data-v="#device/${HALL}"]').click()`);
    await p.until(`!!document.querySelector('[data-v="#group/100"]')`);
    await p.run(`document.querySelector('[data-v="#group/100"]').click()`);
    await p.until(`location.hash==='#group/100'`);
    await back('#device/' + HALL);
    await p.until(`!!document.querySelector('[data-v="#map/${HALL}"]')`);
    await p.run(`document.querySelector('[data-v="#map/${HALL}"]').click()`);
    await p.until(`!!document.querySelector('.mpan .route')`);
    await back('#device/' + HALL);
    await back('#devices');
    await p.run(`location.hash='#map'`);
    await p.until(`!!document.querySelector('canvas')&&document.body.innerText.includes('19 devices')`);
    await sleep(1500);
    // Is something drawn, and does tapping a device choose it?
    ok(await p.run(`(()=>{const c=document.querySelector('canvas'),d=c.getContext('2d').getImageData(0,0,c.width,c.height).data;const s=new Set();for(let i=0;i<d.length;i+=404)s.add(d[i]+','+d[i+1]+','+d[i+2]);return s.size})()`) > 20, 'the map is drawn');
    await p.tap('List');
    await p.until(`document.body.innerText.includes('Weakest first')`);
    ok((await p.run(`document.querySelectorAll('.scr .r').length`)) >= 19, 'the list has every device');
    ok(/Weakest first[^\n]*\s+Garage switch/.test(await p.run('document.body.innerText')), 'the weakest is first', (await p.run('document.body.innerText')).slice(0, 200));
    await p.tap('Sink leak sensor');
    await p.until(`/Sink leak sensor\\s+24%\\s+Weak\\s+Kitchen presence\\s+43%\\s+Fair\\s+NamiBridge32 7F3A/.test(document.body.innerText)`, 'its way to the bridge');
    ok(/(Just now|\d+ min ago)\s+Battery\s+97%/.test(await p.run(`document.querySelector('.mpan .facts').innerText`)), 'and how it is', await p.run(`document.querySelector('.mpan .facts').innerText`));
    ok(await p.run(`!!document.querySelector('canvas')`), 'in the picture');
    await back('#map');
    await p.until(`document.body.innerText.includes('Weakest first')`, 'back to the list');
    // Chosen, let go of in the picture, and chosen again.
    await p.tap('Sink leak sensor');
    await p.until(`!!document.querySelector('.mpan .route')`);
    await p.run(`(()=>{const c=document.querySelector('canvas'),b=c.getBoundingClientRect();for(const t of ['pointerdown','pointerup'])c.dispatchEvent(new PointerEvent(t,{pointerId:7,clientX:b.left+3,clientY:b.top+3,bubbles:true}))})()`);
    await p.until(`location.hash==='#map'&&!document.querySelector('.mpan .route')`, 'nothing is chosen');
    await p.tap('List');
    await p.until(`document.body.innerText.includes('Weakest first')`);
    await p.tap('Sink leak sensor');
    await p.until(`!!document.querySelector('.mpan .route')`, 'the same one again');
    await back('#map');
    await p.until(`document.body.innerText.includes('Weakest first')`, 'and back');
    await p.tap('Sink leak sensor');
    await p.until(`!!document.querySelector('.mpan .route')`);
    await p.tap('Open Device');
    await p.until(`location.hash==='#device/${LEAK}'`);
    await back('#map/' + LEAK);
    await p.until(`!!document.querySelector('.mpan .route')`);
    await back('#map');
    await p.until(`document.body.innerText.includes('Weakest first')`, 'the list again, after the device');
    await back('#devices');
    await p.run(`location.hash='#map'`);
    await p.run(`location.hash='#map'`);
    await p.until(`[...document.querySelectorAll('button')].some(b=>b.innerText.trim()==='Update')`);
    await p.tap('Update');
    await p.until(`/Asking device \\d+ of 12/.test(document.body.innerText)`, 'the scan counts');
    await p.tap('3D');
    await p.until(`document.body.innerText.includes('Drawn')`, 'the scan ends', 16000);
  },
  // The CC2652 counts its signal from another end: what is weak on the EFR32
  // is fine here. What a router tells about its neighbours stays as it is.
  async scale(p, m) {
    const say = `[...document.querySelectorAll('.lr')].find(r=>r.innerText.includes('Garage switch')).querySelector('.facts > span')`;
    await p.open(m.base + '/?en#devices');
    await p.until(`document.querySelectorAll('.lr [data-v^="#device/"]').length===19`);
    ok(await p.run(`${say}.title+' '+${say}.innerText.trim()`) === 'LQI 52 Signal Good, 61%', 'on one scale', await p.run(`${say}.title+' '+${say}.innerText.trim()`));
    await p.run(`location.hash='#device/${GARAGE}'`);
    await p.until(`/Signal\\s+Good, 61%/.test(document.body.innerText)`, 'on its page');
    await p.run(`location.hash='#map/FADEC000A55A1A09'`);
    await p.until(`document.querySelector('.mpan .route')`);
    ok(/100%/.test(await p.run(`document.querySelector('.mpan').innerText`)), 'what the bridge hears itself', await p.run(`document.querySelector('.mpan').innerText`));
    await p.run(`location.hash='#map/${GARAGE}'`);
    await p.until(`document.body.innerText.includes('4 steps to the bridge')`);
    ok(/20%/.test(await p.run(`document.querySelector('.mpan').innerText`)), 'what a router told', await p.run(`document.querySelector('.mpan').innerText`));
  },
  // 55 devices with every kind of reading, as Tasmota's own list has them.
  // Taken over from another bridge, before its battery devices have woken or
  // answered: they are shown by what is known of them, and can be used.
  async taken(p, m) {
    await m.poke({taken: true});
    const row = async name => (await p.run(`[...document.querySelectorAll('.lr')].find(r=>r.querySelector('.t1').innerText===${JSON.stringify(name)})?.innerText||''`)).replace(/\s+/g, ' ');
    for (const lang of ['en', 'zh-Hant']) {
      const zh = lang !== 'en', text = () => p.run('document.body.innerText'), pic = async n => { await sleep(350); ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ' ' + n + ' fits'); if (SHOTS) await p.shot(join(SHOTS, 'taken-' + lang + '-' + n + '.png')); };
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#devices');
      await p.until(`document.querySelectorAll('.lr').length===19`);
      const all = await text(), at = s => all.indexOf(s);
      ok(!/Asking what|正在了解/.test(all), lang + ': nothing claims to be asked', all);
      const look = at(zh ? '需要留意' : 'Needs a look'), rest = at(zh ? '其他裝置' : 'All the others');
      ok(look >= 0 && [at('Bedroom lamp'), at('Dimmer knob'), at('Garage switch'), at('Sink leak sensor')].every(i => i > look && i < rest) && at('Bedside remote') > rest && at('Landing climate') > rest, lang + ': only what needs a look is told so', [look, rest]);
      ok((zh ? /4 個按鍵/ : /4 keys/).test(await row('Bedside remote')), lang + ': a remote has its keys', await row('Bedside remote'));
      ok((zh ? /2 個按鍵/ : /2 keys/).test(await row('Dimmer knob')), lang + ': both at once is no third key', await row('Dimmer knob'));
      ok((zh ? /尚未回報/ : /Not heard yet/).test(await row('Landing climate')), lang + ': a sensor hasn’t measured yet', await row('Landing climate'));
      ok((zh ? /沒有回應/ : /Not responding/).test(await row('Bedroom lamp')) && !/asleep|睡著/.test(await row('Bedroom lamp')), lang + ': a lamp without power doesn’t sleep', await row('Bedroom lamp'));
      ok((zh ? /睡著了/ : /asleep/).test(await row('Sink leak sensor')), lang + ': of one nobody knows it says how to go on', await row('Sink leak sensor'));
      await pic('list');
      await p.run(`location.hash='#device/${REMOTE}'`);
      await p.until(`document.querySelectorAll('.rk').length===4`, lang + ': its keys are on its page');
      const at4 = await p.run(`JSON.stringify([...document.querySelectorAll('.rk')].map(e=>{const r=e.getBoundingClientRect(),b=getComputedStyle(e,'::before').content;return [Math.round(r.left),Math.round(r.top),b!=='none'&&b!=='normal']}))`).then(JSON.parse);
      ok(at4[0][0] === at4[2][0] && at4[1][0] === at4[3][0] && at4[0][1] === at4[1][1] && at4[2][1] > at4[0][1], lang + ': two by two, as on the wall', JSON.stringify(at4));
      ok(at4.map(x => +x[2]).join('') === '0101', lang + ': a line between two, and none before the first', JSON.stringify(at4));
      const page = await text();
      ok(/Ceiling/.test(page) && /壁燈/.test(page) && (zh ? /遙控器/ : /Remote/).test(page) && !(await p.run(`!!document.querySelector('.alert')`)), lang + ': with their names, and nothing to wait for', page);
      await m.poke({node: 0x2B01, ep: 2, press: 'single'});
      await p.until(`!!document.querySelector('.rk.hit')&&document.querySelector('.rk.hit').innerText.includes('壁燈')`, lang + ': and the one that is pressed lights up');
      await pic('remote');
      await p.run(`location.hash='#device/${DOOR}'`);
      await p.until(`document.body.innerText.includes(${JSON.stringify(zh ? '還沒有讀數' : 'No readings yet')})`, lang + ': a sensor without readings says so');
      await pic('door');
      await p.run(`location.hash='#device/${LAMP}'`);
      await p.until(`document.querySelector('.alert')?.innerText.includes(${JSON.stringify(zh ? '請確認它有通電' : 'power')})`, lang + ': a lamp without power says what to look for');
      await pic('lamp');
      await p.run(`location.hash='#device/${LEAK}'`);
      await p.until(`(e=>e&&/asleep|睡著/.test(e.innerText)&&!e.querySelector('.spin'))(document.querySelector('.alert'))`, lang + ': one of no known kind waits, and nothing turns');
      await pic('unknown');
      await p.run(`location.hash='#device/FADEC000A55A2B02'`);
      await p.until(`document.querySelector('.alert')?.innerText.includes(${JSON.stringify(zh ? '還是沒有消息，就更換電池' : 'If it stays silent')})`, lang + ': a silent one is pressed before its battery is thrown away');
      const keys = await p.run(`[...document.querySelectorAll('.rk')].map(e=>e.innerText.trim()).join('|')`);
      ok(keys === (zh ? 'Desk|第 2 鍵|兩鍵同時按' : 'Desk|Key 2|Both keys'), lang + ': two keys, and both at once', keys);
      await pic('two-keys');
      // Its keys can start a trigger as well.
      await p.run(`location.hash='#trigger/new'`);
      await p.until(`[...document.querySelectorAll('.sheet [data-a=pkTick]')].some(e=>e.innerText.includes('壁燈'))`, lang + ': its keys are offered for a trigger');
      await pic('pick');
      await p.run(`[...document.querySelectorAll('.sheet [data-a=pkTick]')].find(e=>e.innerText.includes('壁燈')).click()`);
      await sleep(100);
      await next(p);
      await p.until(`/${zh ? '按一下' : 'pressed'}/i.test(document.querySelector('.sheet').innerText)`, lang + ': with what can be done to it');
      await p.run(`S.dr=null;S.sheet=null`).catch(() => {});
    }
  },
  // Three whites to pick from, on every lamp that has a white.
  async whites(p, m) {
    const on = () => p.run(`[...document.querySelectorAll('.seg [data-a=white]')].map(e=>e.getAttribute('aria-pressed')==='true'?1:0).join('')`);
    const of = async (node, attr) => (await m.get('devices?since=0')).devices.find(d => d.node === node).eps[0].values[attr];
    for (const [lang, names, k] of [['en', 'Warm|Natural|Cool', '4000 K'], ['zh-Hant', '黃光|自然光|白光', '4000 K']]) {
      await m.api('PUT', '/api/lang', {lang});
      await m.poke({node: 0x1A04, ep: 1, attr: 'CT', v: 370});
      await m.poke({node: 0x1A04, ep: 1, attr: 'Power', v: 0});
      await p.open(m.base + '/?' + lang + '#device/' + LAMP);
      await p.until(`document.querySelectorAll('.seg [data-a=white]').length===3`, lang + ': three whites');
      ok(await p.run(`[...document.querySelectorAll('.seg [data-a=white]')].map(e=>e.innerText).join('|')`) === names && await on() === '000', lang + ': named, and none is it at 2700 K', await on());
      await p.run(`window.sent=[];window.was=window.was||fetch;window.fetch=function(u,o){if(/command$/.test(u)){sent.push(JSON.parse(o.body).cmd+'>');return was(u,o).then(r=>{sent.push('<');return r})}return was(u,o)};document.querySelectorAll('.seg [data-a=white]')[1].click()`);
      await p.until(`document.querySelectorAll('.seg [data-a=white]')[1].getAttribute('aria-pressed')==='true'`, lang + ': chosen at once');
      ok((await p.run('document.body.innerText')).replace(/\u00a0/g, ' ').includes(k), lang + ': in kelvin beside the slider');
      for (let i = 0; i < 30 && !(await of(0x1A04, 'CT') === 250 && await of(0x1A04, 'Power') === 1); i++) await sleep(100);
      ok(await of(0x1A04, 'CT') === 250 && await of(0x1A04, 'Power') === 1, lang + ': the lamp has it, and is on', [await of(0x1A04, 'CT'), await of(0x1A04, 'Power')]);
      await p.until(`sent.length===4`);
      ok(await p.run(`sent.join('')`) === 'Power><CT><', lang + ': on first, and the white after it was taken', await p.run(`sent.join('')`));
      ok(await p.run(`document.documentElement.scrollWidth <= innerWidth && [...document.querySelectorAll('.seg button')].every(e => e.scrollWidth <= e.clientWidth)`), lang + ': it fits');
      await sleep(400);
      if (SHOTS) await p.shot(join(SHOTS, 'whites-' + lang + '.png'));
    }
    // One that shows a colour shows no white, until one is chosen.
    await p.run(`location.hash='#device/FADEC000A55A1A08'`);
    await p.until(`document.querySelectorAll('.tint').length===6&&document.querySelectorAll('.seg [data-a=white]').length===3`, 'on one with colours as well');
    await m.poke({node: 0x1A08, ep: 1, attr: 'ColorMode', v: 0});
    await m.poke({node: 0x1A08, ep: 1, attr: 'CT', v: 333});
    await sleep(2500);
    ok(await on() === '000', 'a colour is none of them', await on());
    await p.run(`document.querySelectorAll('.seg [data-a=white]')[0].click()`);
    await p.until(`document.querySelectorAll('.seg [data-a=white]')[0].getAttribute('aria-pressed')==='true'`, 'and then warm');
    if (SHOTS) await p.shot(join(SHOTS, 'whites-colour.png'));
  },
  // One history for the page's Back and the browser's: neither adds an entry,
  // and both lead where one came from.
  async history(p, m) {
    const hall = '#device/FADEC000A55A1A01', at = () => p.run('location.hash'), sheet = () => p.run(`!!document.querySelector('.sheet')`);
    const go = async (v) => { await p.until(`!!document.querySelector('[data-a=nav][data-v="${v}"]')`, 'a way to ' + v); await p.run(`document.querySelector('[data-a=nav][data-v="${v}"]').click()`); await p.until(`location.hash===${JSON.stringify(v)}`); await sleep(150); };
    const act = async (a) => { await p.until(`!![...document.querySelectorAll('[data-a=${a}]')].find(e=>!e.closest('[inert]')&&!e.disabled)`, a); await p.run(`[...document.querySelectorAll('[data-a=${a}]')].filter(e=>!e.closest('[inert]')).pop().click()`); await sleep(200); };
    const back = async () => { await p.run('history.back()'); await sleep(250); };
    const is = async (h, what) => { await p.until(`location.hash===${JSON.stringify(h)}`, what, 3000); ok(true, what); };
    const name = (v) => p.type('dr-name', v);
    await p.open(m.base + '/#devices');
    await p.until(`!!document.querySelector('[data-v="${hall}"]')`);
    const long = await p.run(`(()=>{scrollTo(0,400);return Math.round(scrollY)})()`), entries = await p.run('history.length');
    await go(hall); ok(await p.run('scrollY') === 0, 'a page opens at its top');
    await act('back'); await is('#devices', 'Back in the list');
    ok(Math.round(await p.run('scrollY')) === long && long > 0, 'where one was in it', [await p.run('scrollY'), long]);
    await go(hall); ok(await p.run('history.length') === entries + 1, 'without adding to the history');
    await go('#trigger/r1'); await act('back'); await is(hall, 'from a trigger to the device it was opened from');
    await go('#trigger/r1'); await p.until(`!!document.getElementById('dr-name')`); await name('Night light 2'); await act('trSave'); await is(hall, 'also once it is saved');
    await back(); await is('#devices', 'and the browser goes on from there');
    await go('#devices'); ok(await p.run('scrollY') === 0, 'the tab one is on leads to its top');
    await go(hall); await act('names'); await back();
    ok(await at() === hall && !await sheet(), 'the browser\u2019s Back closes a sheet');
    await act('names'); await p.run(`(()=>{const e=document.querySelector('.sheet input');e.value='Something';e.dispatchEvent(new Event('input',{bubbles:true}))})()`); await back();
    ok(await at() === hall && await sheet(), 'unless something was typed there');
    await act('close');
    await go('#groups'); await go('#triggers'); await go('#trigger/r1'); await p.until(`!!document.getElementById('dr-name')`); await name('Unsaved'); await back();
    ok(await at() === '#trigger/r1' && await sheet(), 'a draft asks first');
    await act('drGo'); await is('#triggers', 'and then goes back');
    await back(); await is('#groups', 'to nothing it had passed twice');
    await p.run(`location.hash='#nothing'`); await is('#devices', 'an address without a page says what is shown');
    await back(); await is('#groups', 'and is one step like any other');
    // Back on the screen that asks for the password: the count is right afterwards.
    await go('#triggers'); await go('#bridge');
    await p.run(`(()=>{const f=window.fetch;window.fetch=(u,o)=>/api\\/bridge$/.test(u)?(window.fetch=f,Promise.resolve(new Response('{"error":"login"}',{status:401,headers:{'Content-Type':'application/json'}}))):f(u,o)})()`);
    await p.until(`!document.querySelector('.tabs')&&!!document.querySelector('input[type=password]')`, 'signed out', 9000);
    await back(); await p.type('apw', 'made-up-1234'); await p.tap('Create Password'); await is('#triggers', 'signed in again, on the page the browser went back to');
    await go('#trigger/r1'); await act('back'); await is('#triggers', 'and Back leads there');
    await back(); await is('#groups', 'and to the one before');
    // Asked before the site is left with a draft, never when the page goes by itself.
    const asks = () => p.run(`(()=>{const e=new Event('beforeunload',{cancelable:true});window.dispatchEvent(e);return e.defaultPrevented})()`);
    await go('#bridge'); await go('#net'); await p.until(`!!document.getElementById('hn')?.value`); ok(!await asks(), 'nothing written, nothing asked');
    await p.type('hn', 'Other-Name'); ok(await asks(), 'a name that isn\u2019t saved asks before the site is left');
  },
  // Several at once, for a group, a link and each part of a trigger.
  async several(p, m) {
    const box = (name) => `[...document.querySelectorAll('.sheet [role=checkbox]')].find(e=>e.querySelector('.t1').innerText.trim()===${JSON.stringify(name)})`;
    const tick = async (...names) => { for (const n of names) { await p.until(`!!${box(n)}`, n + ' to tick'); const was = await p.run(`${box(n)}.getAttribute('aria-checked')`); await p.run(`${box(n)}.click()`); await p.until(`${box(n)}.getAttribute('aria-checked')!=='${was}'`, n); } };
    const go = async () => { await p.until(`!!document.querySelector('.sheet [data-a=pkGo]')`, 'the button'); return p.run(`(()=>{const e=document.querySelector('.sheet [data-a=pkGo]');return e.innerText.trim()+(e.disabled?' (off)':'')})()`); }, text = () => p.run(`document.querySelector('.sheet')?.innerText||''`), gone = why => p.until(`!document.querySelector('.sheet')`, why);
    const pic = async (n) => { ok(await p.run(`document.documentElement.scrollWidth<=innerWidth&&[...document.querySelectorAll('.sheet .b')].every(e=>{const r=document.createRange();r.selectNodeContents(e);return r.getBoundingClientRect().height<30})`), n + ' fits, each button on one line'); if (SHOTS) { await sleep(400); await p.shot(join(SHOTS, 'several-' + n + '.png')); } };
    const wide = (width, dark) => Promise.all([p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true}), p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]})]);
    // A group: three in one go.
    await p.open(m.base + '/#group/new');
    await p.tap('Choose a Switch or Lamp');
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    ok(await go() === 'Nothing Chosen (off)', 'nothing chosen yet', await go());
    await tick('Hall light', 'Reading lamp', 'Bedroom lamp');
    ok(await go() === 'Add 3', 'how many are added', await go());
    await tick('Reading lamp');
    ok(await go() === 'Add 2', 'one taken back', await go());
    await p.type('pk-q', 'read');
    await p.until(`!${box('Hall light')}&&!!${box('Reading lamp')}`);
    ok(await go() === 'Add 2', 'what the search hides stays chosen', await go());
    await p.run(`document.querySelector('.scrim').click()`);
    await sleep(200);
    ok(await go() === 'Add 2', 'a tap beside it throws nothing away');
    await tick('Reading lamp');
    await pic('group');
    await p.tap('Add 3');
    await gone('all three are in');
    await p.tap('Choose a Switch or Lamp');
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    ok(!await p.run(`!!${box('Reading lamp')}`), 'a member isn’t offered again');
    await m.poke({node: 0x1A01, ep: 1, attr: 'Power', v: 1});
    await sleep(1500);
    ok(!await p.run(`!!document.querySelector('.listen .r')`), 'not even when it is switched');
    await p.tap('Cancel');
    await p.type('dr-name', 'Evening');
    await p.tap('Save');
    await p.until(`location.hash!=='#group/new'`, 'saved');
    ok((await m.get('groups')).groups.at(-1).members.length === 3, 'as saved', (await m.get('groups')).groups.at(-1));
    // What sets it off: two sensors, one of which is picked by using it.
    await p.run(`location.hash='#trigger/new'`);
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    await p.tap('Time of day');
    await p.tap('Back');
    await tick('Hall light', 'Porch light');
    ok(await go() === 'Next (2)', 'on to what about them', await go());
    await m.poke({node: 0x2B01, ep: 2, press: 'double'});
    await p.until(`!!document.querySelector('.listen .r')`);
    await sleep(500);
    await p.run(`document.querySelector('.listen .r').click()`);
    await p.until(`!document.querySelector('.listen .r')&&/pressed twice/.test(document.querySelector('.toast').innerText)`, 'a key pressed meanwhile is taken at once');
    ok(await go() === 'Next (2)', 'and the others stay chosen', await go());
    await next(p);
    ok(/^[^\n]+\?\s+Hall light \(Hall switch\), Porch light \(Hall switch\)/.test(await text()), 'the question, and whose it is', await text());
    await p.tap('Back');
    ok(await go() === 'Next (2)', 'Back keeps them, too');
    await next(p);
    await p.tap('Use This');
    await gone();
    // Only if both are on. The browser's Back doesn't lose the ticks either.
    await p.tap('Add a Condition');
    await tick('Hall light', 'Desk plug');
    await p.run('history.back()');
    await sleep(400);
    ok(await go() === 'Next (2)' && await p.run(`location.hash==='#trigger/new'`), 'the browser’s Back throws nothing away', await go());
    await next(p);
    await p.tap('Use This');
    await gone();
    // What it does: lamps and a group, dimmed together. A curtain has no such thing.
    await p.tap('Choose What It Does');
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    ok(!await p.run(`${box('Balcony curtain')}.disabled`), 'a curtain can be chosen');
    await tick('Reading lamp', 'Bedroom lamp', 'Evening');
    ok(await p.run(`${box('Balcony curtain')}.disabled&&${box('Balcony curtain')}.innerText.includes('nothing in common')`), 'but not beside lamps, and it says why');
    await pic('do');
    await wide(320, true);
    await pic('do-320');
    await wide(390);
    await next(p);
    await p.tap('Set the brightness');
    await p.until(`!!document.getElementById('pk-n')`);
    await p.type('pk-n', '40');
    await pic('what');
    await p.tap('Use This');
    await gone();
    await p.tap('And Then');
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    await tick('Hall light', 'Evening');
    await p.run(`document.querySelector('.sheet [data-a=pkGo]').click()`);
    await p.until(`!!document.querySelector('.sheet [data-a=pkSel]')`);
    await p.run(`document.querySelector('.sheet [type=submit]').click()`);
    ok(await p.run(`!!document.querySelector('.sheet [data-a=pkSel]')`), 'a double tap on Next doesn’t take the first thing offered');
    await sleep(450);
    await p.tap('Switch over');
    await p.tap('Use This');
    await gone();
    // One that is there is changed by itself.
    await p.run(`document.querySelector('[data-a=trEdit][data-v="do/0"]').click()`);
    await p.until(`!!document.getElementById('pk-n')&&document.getElementById('pk-n').value==='40'`);
    await p.tap('Back');
    await p.until(`!!document.querySelector('.sheet .listen')`);
    ok(await p.run(`!document.querySelector('.sheet [role=checkbox]')&&!document.querySelector('[data-a=pkGo]')`), 'another one for it is a single one');
    await p.tap('Desk plug');
    await p.until(`!!document.querySelector('[data-a=pkSel]')`);
    await p.tap('Turn off');
    await p.tap('Use This');
    await gone();
    await p.type('dr-name', 'Several');
    await p.tap('Save');
    await p.until(`location.hash==='#groups'`, 'saved, and back where it was opened');
    const r = (await m.get('rules')).rules.at(-1), g = (await m.get('groups')).groups.at(-1).id;
    ok(r.when.map(w => w.t === 'press' ? w.press : w.dev.slice(-4) + w.ep + w.attr + w.v).join() === 'double,1A011Power1,1A012Power1', 'what sets it off, as saved', r.when);
    ok(JSON.stringify(r.do.map(a => [a.a, a.dev || a.group, a.cmd, a.v])) === JSON.stringify([['set', PLUG, 'Power', [0]], ['set', LAMP, 'Dimmer', [102]], ['group', g, 'Dimmer', [102]], ['set', HALL, 'Power', [2]], ['group', g, 'Power', ['alt']]]), 'each with its own command, as saved', r.do);
    ok(r.if.map(w => w.c + w.dev.slice(-4) + w.ep + w.attr + w.op + w.v).join() === 'value1A011Power=1,value1A031Power=1', 'the conditions, as saved', r.if);
    // A link of three in one go.
    await p.run(`location.hash='#link/new'`);
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    await tick('Garage switch', 'Hall light', 'Desk plug');
    await p.tap('Add 3');
    await gone();
    await p.type('dr-name', 'Three');
    await p.tap('Save');
    await p.until(`!/new/.test(location.hash)`, 'the link is saved');
    const l = (await m.get('rules')).links.at(-1);
    ok(l.name === 'Three' && l.members.map(x => x.dev).join() === [GARAGE, HALL, PLUG].join(), 'the link, as saved', l);
    // No more than fit.
    await p.run(`location.hash='#link/new'`);
    await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
    for (let i = 0; i < 8; i++) { await p.run(`document.querySelectorAll('.sheet [role=checkbox]')[${i}].click()`); await sleep(60); }
    ok(await go() === 'Add 8' && await p.run(`(()=>{const l=[...document.querySelectorAll('.sheet [role=checkbox]')];return l.slice(8).every(e=>e.disabled&&e.innerText.includes('No more than 8'))&&l.slice(0,8).every(e=>!e.disabled)})()`), 'eight at the most', await go());
  },
  async severalZh(p, m) {
    await m.api('PUT', '/api/lang', {lang: 'zh-Hant'});
    await p.call('Emulation.setDeviceMetricsOverride', {width: 320, height: 844, deviceScaleFactor: 2, mobile: true});
    for (const at of ['group', 'trigger']) {
      await p.open(m.base + '/?' + at + '#' + at + '/new');
      if (at === 'group') await p.tap('選擇開關或燈');
      for (const n of [0, 12]) {
        await p.until(`!!document.querySelector('.sheet [role=checkbox]')`);
        for (let i = 0; i < n; i++) { await p.run(`[...document.querySelectorAll('.sheet [role=checkbox][aria-checked=false]')].find(e=>!e.disabled)?.click()`); await sleep(50); }
        const b = await p.run(`[...document.querySelectorAll('.sheet .row2 .b')].map(e=>{const r=document.createRange();r.selectNodeContents(e);return e.innerText.trim()+'|'+Math.round(r.getBoundingClientRect().height)})`);
        ok(b.every(x => +x.split('|')[1] < 30) && (n ? /加入 12 個|下一步（\d+）/ : /請先選擇/).test(b[1]), 'on one line at 320 px', b);
        if (n && at === 'trigger') ok(/8/.test(b[1]) && await p.run(`[...document.querySelectorAll('.sheet .pill')].every(e=>e.disabled)`), 'with eight, nothing else can be added', b);
        if (SHOTS) { await sleep(400); await p.shot(join(SHOTS, 'several-zh-' + at + n + '.png')); }
      }
    }
  },
  // The mesh. What is drawn is read off the canvas: every line is one stroke
  // from rim to rim, and one frame of a page that keeps still is always alike.
  async mesh(p, m) {
    const frame = () => p.run(`(async()=>{const P=CanvasRenderingContext2D.prototype,l=P.lineTo,c=P.clearRect;let n=0,t=[];const f=P.fillText;
      P.lineTo=function(){n++;return l.apply(this,arguments)};P.clearRect=function(){n=0;t=[];return c.apply(this,arguments)};P.fillText=function(s){t.push(s);return f.apply(this,arguments)};
      dispatchEvent(new Event('resize'));await new Promise(r=>setTimeout(r,250));P.lineTo=l;P.clearRect=c;P.fillText=f;return {lines:n-288,texts:t,image:document.getElementById('mapc').toDataURL()}})()`);
    const signs = f => f.texts.filter(s => /%$/.test(s)).length;
    await p.open(m.base + '/?en#map');
    await p.until(`document.body.innerText.includes('19 devices')`);
    await sleep(700);
    const one = await frame(), map = await m.get('map');
    const pairs = new Set(map.links.map(l => [l[0], l[1]].sort().join()));
    // Four strokes for each strength that is told as bars. A few links are
    // hidden, where one device stands before another.
    ok(one.lines - 4 * signs(one) >= pairs.size - 5, 'every link is drawn', [one.lines - 4 * signs(one), pairs.size]);
    await p.run(`document.querySelector('[data-a=mapAll]').click()`);
    await sleep(200);
    const ways = await frame();
    ok(ways.lines - 4 * signs(ways) <= 19 && ways.lines < one.lines, 'or only the way of each', ways.lines);
    await p.run(`document.querySelector('[data-a=mapAll]').click()`);
    await p.run(`location.hash='#bridge'`);
    await sleep(200);
    await p.run(`location.hash='#map'`);
    await sleep(900);
    ok((await frame()).image === one.image, 'the same network looks the same');
    // One that relays and is said to sleep, as one taken over may be: what
    // hangs on it has its place all the same, and the drawing ends.
    const strokes = () => p.run(`(async()=>{const P=CanvasRenderingContext2D.prototype,c=P.clearRect;let n=0;P.clearRect=function(){n++;return c.apply(this,arguments)};
      await new Promise(r=>setTimeout(r,1000));P.clearRect=c;return n})()`);
    await m.poke({node: 0x1A01, sleepy: true});
    await p.open(m.base + '/#devices');
    await p.open(m.base + '/?en#map');
    await p.until(`document.body.innerText.includes('19 devices')`);
    await sleep(4500);
    ok(await strokes() < 5, 'the drawing ends, though one that relays is said to sleep');
    const odd = await frame();
    ok(odd.lines - 4 * signs(odd) >= pairs.size - 5, 'and every link is there', [odd.lines - 4 * signs(odd), pairs.size]);
    await m.poke({node: 0x1A01, sleepy: false});
    // While the bridge asks: more and more, and then all.
    await m.poke({map: 'none'});
    await p.open(m.base + '/#devices');
    await p.open(m.base + '/?en#map');
    await p.until(`!!document.querySelector('.mpan .b[data-a=mapScan]')`);
    await sleep(500);
    const none = await frame();
    ok(none.lines === 0 && !signs(none), 'nobody has asked: only devices on the water', [none.lines, signs(none)]);
    if (SHOTS) await p.shot(join(SHOTS, 'mesh-none.png'));
    await p.run(`document.querySelector('[data-a=mapScan]').click()`);
    const seen = [];
    for (let i = 0; i < 60 && !await p.run(`document.body.innerText.includes('19 devices')`); i++) { const f = await frame(); seen.push(f.lines - 4 * signs(f)); await sleep(100); }
    ok(new Set(seen).size > 3 && seen.every((n, i) => !i || n >= seen[i - 1] - 4), 'link by link', seen);
    await sleep(900);
    const end = await frame();
    ok(end.lines - 4 * signs(end) >= pairs.size - 5, 'until all are there', [end.lines, pairs.size]);
    if (SHOTS) await p.shot(join(SHOTS, 'mesh-done.png'));
  },
  // Home Assistant's discovery is one switch among MQTT's settings.
  async discovery(p, m) {
    const wide = (dark, width) => Promise.all([p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true}), p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]})]);
    const on = () => p.run(`document.getElementById('mq-ha').getAttribute('aria-checked')`), tap = () => p.run(`document.getElementById('mq-ha').click()`);
    for (const lang of ['en', 'zh-Hant']) {
      await m.api('POST', '/api/mock/reset', {});
      await m.api('PUT', '/api/lang', {lang});
      for (const [look, w] of [['light', 390], ['dark', 390], ['light', 320]]) {
        await wide(look === 'dark', w);
        await p.open(m.base + '/?' + lang + look + w + '#mqtt');
        await p.until(`!!document.getElementById('mq-ha')`, 'a switch');
        ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), `${lang} fits ${w}`);
        if (SHOTS) { await sleep(300); await p.shot(join(SHOTS, `discovery-${lang}-${look}-${w}.png`)); }
      }
      await wide(false, 390);
      ok(await on() === 'true' && await p.run(`document.getElementById('mq-ha').closest('.f').innerText.trim()`) === (lang === 'en' ? 'Home Assistant discovery' : 'Home Assistant 自動探索'), 'on from the start, and by its name');
      await tap();
      await p.until(`document.getElementById('mq-ha').getAttribute('aria-checked')==='false'`, 'switched off');
      ok((await m.get('mqtt')).ha_discovery === true, 'it waits for Save');
      await p.run(`location.hash='#devices'`);
      await p.until(`!!document.querySelector('[data-a=drGo]')`, 'and asks before it is lost');
      await p.run(`document.querySelector('[data-a=close].b').click()`);
      await p.until(`!document.querySelector('.sheet')`);
      await p.run(`document.querySelector('[data-a=mqSave]').click()`);
      for (let i = 0; i < 60 && (await m.get('mqtt')).ha_discovery; i++) await sleep(80);
      ok((await m.get('mqtt')).ha_discovery === false, 'saved');
      await p.until(`!document.querySelector('[data-a=mqSave]').disabled`);
      await p.open(m.base + '/?again' + lang + '#mqtt');
      await p.until(`!!document.getElementById('mq-ha')`);
      ok(await on() === 'false', 'and still off when it is opened again');
      const was = await m.get('mqtt');
      ok(was.enabled && was.host === '192.0.2.10' && was.password.set, 'with everything else as it was', was);
    }
  },
  // A Bridge Pro has it switched off until somebody wants it.
  async wantsHa(p, m) {
    await p.open(m.base + '/#mqtt');
    await p.until(`!!document.getElementById('mq-ha')`, 'the same switch');
    ok(await p.run(`document.getElementById('mq-ha').getAttribute('aria-checked')`) === 'false' && (await m.get('mqtt')).ha_discovery === false, 'off from the start');
    await p.run(`document.getElementById('mq-ha').click()`);
    await p.run(`document.querySelector('[data-a=mqSave]').click()`);
    for (let i = 0; i < 60 && !(await m.get('mqtt')).ha_discovery; i++) await sleep(80);
    ok((await m.get('mqtt')).ha_discovery === true, 'and on once it is saved');
  },
  // What MQTT brought and took, beside the bridge's own log.
  async messages(p, m) {
    const text = () => p.run('document.body.innerText'), tab = k => p.run(`document.querySelector('[data-a=mlTab][data-v=${k}]').click()`), rows = () => p.run(`[...document.querySelectorAll('.ml')].map(e=>e.innerText.replace(/\\s+/g,' '))`);
    const say = d => m.api('POST', '/api/mock/message', d), DT = 'tele/nami_a1b2c3/';
    for (const lang of ['en', 'zh-Hant']) {
      const zh = lang !== 'en', shot = async n => { if (SHOTS) { await sleep(350); await p.shot(join(SHOTS, 'messages-' + lang + '-' + n + '.png')); } };
      await m.api('POST', '/api/mock/reset', {});
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#mqtt');
      await p.until(`!!document.querySelector('[data-v="#logs/mqtt"]')`, 'a way there from its settings');
      // Until the bridge has answered nothing is said to be wrong.
      await p.run(`window.was0=fetch;window.fetch=async(u,o)=>{if(/api.logs/.test(u))await new Promise(r=>setTimeout(r,500));return was0(u,o)};document.querySelector('[data-v="#logs/mqtt"]').click()`);
      await sleep(250);
      ok(await p.run(`location.hash==='#logs/mqtt'&&!document.querySelector('.st.bad')`), 'no false alarm meanwhile');
      await p.run('window.fetch=was0');
      await p.until(`document.querySelectorAll('.ml').length===8`, 'what came and went');
      ok(await p.run(`document.querySelector('[data-a=mlTab][aria-pressed=true]').innerText`) === 'MQTT' && await p.run(`document.querySelectorAll('[data-a=mlTab]').length`) === 2, 'on a tab of its own');
      const all = await rows();
      ok(all[1].startsWith('Old Door/Contact') && all[1].includes(zh ? '保留' : 'retained') && all[1].endsWith(zh ? '沒有內容' : 'Empty') && all[4].startsWith('stat/') && all[4].endsWith('{"ZbSend":"Done"}') && all[5].includes('日光室燈'), 'the newest first, whole', all.map(s => s.slice(0, 80)));
      ok(!await p.run('window.bad') && !await p.run(`!!document.querySelector('.ml img,.ml script')`) && all[0].includes('<img src=x onerror=window.bad=1>') && all[0].includes('<script>'), 'and what is in them is text');
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth&&[...document.querySelectorAll('.ml svg')].every(e=>e.parentNode.offsetWidth<20)`), 'however long');
      ok((await p.run(`[...document.querySelectorAll('.ml svg')].map(e=>e.getAttribute('aria-label')).join()`)) === (zh ? '收到,送出,送出,送出,送出,收到,送出,送出' : 'Received,Sent,Sent,Sent,Sent,Received,Sent,Sent'), 'which way each went is said, too');
      await shot('all');
      ok(!all[0].includes('ab …') && await p.run(`document.querySelectorAll('[data-a=mlMore]').length`) === 1, 'a long one shows its beginning', all[0].slice(-40));
      await p.run(`document.querySelector('[data-a=mlMore]').click()`);
      await p.until(`!document.querySelector('[data-a=mlMore]')&&/ab …$/.test(document.querySelector('.ml').innerText.trim())`, 'and all of it when asked');
      await p.run(`document.querySelector('[data-a=logF][data-v=in]').click()`);
      await p.until(`document.querySelectorAll('.ml').length===2`, 'only what came');
      await shot('in');
      await p.run(`document.querySelector('[data-a=logF][data-v=out]').click()`);
      await p.until(`document.querySelectorAll('.ml').length===6`, 'only what went');
      await p.run(`document.querySelector('[data-a=logF][data-v=all]').click()`);
      await p.until(`document.querySelectorAll('.ml').length===8`);
      // Held back while paused, there again afterwards; the other log goes on.
      await p.run(`document.querySelector('[data-a=pause]').click()`);
      await say({came: true, topic: 'cmnd/x/State', msg: ''});
      await p.until(`/1/.test(document.querySelector('[data-a=pause]').innerText)`, 'one waits');
      ok((await rows()).length === 8, 'nothing moves meanwhile');
      await tab('sys');
      await p.until(`document.querySelectorAll('.ll').length>1`);
      ok(await p.run(`document.querySelector('[data-a=pause]').getAttribute('aria-pressed')`) === 'false' && !(await rows()).length, 'the bridge’s own log is not paused');
      await shot('own');
      await tab('mqtt');
      await p.run(`document.querySelector('[data-a=pause]').click()`);
      await p.until(`document.querySelectorAll('.ml').length===9`, 'and then it is there');
      ok((await rows())[0].startsWith('cmnd/x/State'), 'on top');
      await p.run(`document.execCommand=c=>{window.copied=document.activeElement.value;return true};document.querySelector('[data-a=copyLogs]').click()`);
      const copied = (await p.run('window.copied')).split('\n');
      ok(copied.length === 9 && / > tele\/\S+\/LWT \(retained\) Online$/.test(copied[0]) && / < cmnd\/x\/State $/.test(copied[8]), 'copied as text, oldest first', copied.map(s => s.slice(0, 60)));
      // The bridge starts anew and counts from one again.
      await m.api('POST', '/api/mock/message', {anew: true});
      await say({came: true, topic: 'cmnd/x/After', msg: 'the restart'});
      await p.until(`document.querySelectorAll('.ml').length===1&&document.querySelector('.ml').innerText.includes('cmnd/x/After')`, 'it goes on after a restart');
      // Without a connection it says so, and where to look.
      await m.api('PUT', '/api/mqtt', {host: 'fail'});
      await p.until(`!!document.querySelector('.st.bad [data-v="#mqtt"]')`, 'not connected');
      await shot('lost');
      // Switched off, tab and messages go.
      await m.api('PUT', '/api/mqtt', {enabled: false});
      await p.until(`!document.querySelector('[data-a=mlTab]')&&document.querySelectorAll('.ll').length>1`, 'and gone with MQTT');
      ok(await p.run(`document.querySelectorAll('.seg [data-a=logF]').length`) === 3, 'as on a bridge without');
      await m.api('PUT', '/api/mqtt', {enabled: true, host: '192.0.2.10'});
      await p.until(`!!document.querySelector('[data-a=mlTab]')`, 'there again');
      await tab('mqtt');
      await p.until(`document.querySelectorAll('.ml').length===8`, 'with what is new');
      await p.run(`document.querySelector('[data-a=back]').click()`);
      await p.until(`location.hash==='#mqtt'`, 'Back leads where one came from');
    }
  },
  async large(p, m) {
    const rowOf = async name => (await p.run(`[...document.querySelectorAll('.lr')].find(r=>r.querySelector('.t1').innerText===${JSON.stringify(name)})?.innerText||''`)).replace(/\s+/g, ' ');
    const says = async (name, re) => { const r = await rowOf(name); ok(re.test(r), name + ' says it all', r); };
    await p.open(m.base + '/?en#devices');
    await p.until(`document.querySelectorAll('.lr [data-v^="#device/"]').length===55`, 'every device');
    await says('Radiator valve', /20\.5 °C, set to 21\.5 °C, valve 35%.*Weak, 24%.*(Just now|min ago).*44%/);
    await says('Freezer probes', /冷凍 -18\.2 °C, 冷藏 4\.1 °C/);
    await says('Office air', /24\.6 °C, 47\.5%, 1009 hPa, 812 ppm.*9 h ago/);
    await says('Desk plug', /On, 48 W, 112 V/);
    await says('Hall colour lamp', /On, 47%, 4000 K/);
    await says('Shelf strip', /On, 100% /);
    await says('Bedroom lamp', /On, 60%, 2700 K/);
    await says('Room 6 climate', /3 h ago/);
    await says('Pantry lamp', /On, 16%, 5000 K/);         // for white only, whatever its mode says
    await says('Loft strip', /On, 100% \D*Signal/);       // no warmth told
    await says('Cabinet lights', /Upper shelf 80%, 2700 K Counter 25%, 4000 K$/);
    // The bar is as long as the lamp is bright, in the colour it shows.
    const bar = name => p.run(`(e=>e?getComputedStyle(e).backgroundImage:'')([...document.querySelectorAll('.lr')].find(r=>r.querySelector('.t1').innerText===${JSON.stringify(name)}).querySelector('.tile .bar'))`);
    const lit = 'rgb(255, 194, 71)', long = async n => ((await bar(n)).match(/\) (\d+)%/) || [])[1];
    ok((await bar('Hall colour lamp')).includes(lit) && (await bar('Bedroom lamp')).includes(lit) && (await bar('Pantry lamp')).includes(lit), 'a white lamp has no colour', await bar('Pantry lamp'));
    ok([await long('Hall colour lamp'), await long('Bedroom lamp'), await long('Pantry lamp'), await long('Shelf strip')].join() === '47,60,16,100', 'how bright', await bar('Hall colour lamp'));
    ok(await bar('Reading lamp') === 'none', 'and dark when off', await bar('Reading lamp'));
    const [r, g, bl] = (await bar('Shelf strip')).match(/\d+/g).slice(1).map(Number);
    ok(bl === 255 && r < 80 && g < 80, 'a colour from X and Y', [r, g, bl]);
    await m.poke({node: 0x1A08, ep: 1, attr: 'Power', v: 1});
    await p.until(`(e=>e&&getComputedStyle(e).backgroundImage!=='none')([...document.querySelectorAll('.lr')].find(r=>r.querySelector('.t1').innerText==='Reading lamp').querySelector('.tile .bar'))`, 'the lamp goes on');
    const hs = (await bar('Reading lamp')).match(/\d+/g).slice(1).map(Number);
    ok(hs[0] === 255 && hs[0] > hs[1] && hs[1] > hs[2], 'and from hue and saturation', hs);
    // A controller with two lamps on it: each has its own.
    await p.run(`location.hash='#device/FADEC000A55A3C07'`);
    await p.until(`document.querySelectorAll('input.rng').length===4`, 'brightness and warmth for each');
    ok(await p.run(`new Set([...document.querySelectorAll('input.rng')].map(e=>e.id)).size===4&&!document.querySelector('.tint')`), 'one label each, and no colours');
    await p.run(`(e=>{e.value=50;e.dispatchEvent(new Event('input',{bubbles:true}))})(document.getElementById('sl-dim2'))`);
    await p.until(`fetch('/api/devices').then(r=>r.json()).then(d=>d.devices.find(x=>x.ieee==='FADEC000A55A3C07').eps.map(e=>e.values.Dimmer).join()==='203,127')`, 'only that one is dimmed');
    await p.tap('Turn all off');
    await p.until(`fetch('/api/devices').then(r=>r.json()).then(d=>d.devices.find(x=>x.ieee==='FADEC000A55A3C07').eps.every(e=>e.values.Power===0))`, 'both off');
    await p.run(`location.hash='#devices'`);
    await p.until(`document.querySelectorAll('.lr [data-v^="#device/"]').length===55`);
    ok(/^0x3C01 TS0601 Made up$/.test(await p.run(`[...document.querySelectorAll('.lr .t1')].find(e=>e.innerText==='Radiator valve').title`)), 'its address and model, for a mouse');
    ok(await p.run(`[...document.querySelectorAll('.facts')].every(f=>f.scrollWidth<=f.clientWidth+1&&f.getBoundingClientRect().height<20)`), 'on one line each');
    // One column below the other, whatever a row says.
    ok(await p.run(`new Set([...document.querySelectorAll('.facts > :nth-child(3)')].filter(e=>!e.parentNode.querySelector('.bad:nth-child(2)')).map(e=>Math.round(e.getBoundingClientRect().left))).size`) === 1, 'the batteries are in a column');
    // It was heard again without a new value: only the time changes.
    await m.poke({node: 0x3C03, heard: true});
    await p.until(`[...document.querySelectorAll('.lr')].find(r=>r.querySelector('.t1').innerText==='Office air').innerText.includes('Just now')`, 'the time follows by itself');
    await p.run(`location.hash='#device/FADEC000A55A3C02'`);
    await p.until(`/冷凍 Temperature\\s+-18\\.2\\s°C\\s+冷藏 Temperature\\s+4\\.1\\s°C/.test(document.body.innerText)`, 'both probes on its page');
    ok(/Battery\s+71%, 7 h ago/.test(await p.run('document.body.innerText')), 'how old the battery reading is');
    // How well this one is heard, nobody has told: that isn't a weak signal.
    const odd = `/undefined|NaN|\\b0%/.test(document.body.innerText)`;
    await p.run(`location.hash='#devices'`);
    await p.until(`document.querySelectorAll('.lr [data-v^="#device/"]').length===55`);
    const row = await rowOf('Room 1 switch');
    ok(/^Room 1 switch O(n|ff)\S* .*(Just now|min ago)$/.test(row) && !/Signal/.test(row) && !await p.run(odd), 'no signal in its row', row);
    await p.run(`location.hash='#device/FADEC000A55A4D01'`);
    await p.until(`/Signal\\s+—/.test(document.body.innerText)`, 'nor on its page');
    ok(!await p.run(odd), 'and nothing odd there');
    await p.run(`location.hash='#map/FADEC000A55A4D01'`);
    await p.until(`document.querySelector('.mpan .route')`);
    ok(!await p.run(odd), 'nor on the map', await p.run(`document.querySelector('.mpan').innerText`));
    // On the map: the numbers that are drawn are the links' own.
    await p.run(`(()=>{const f=CanvasRenderingContext2D.prototype.fillText;window.drawn=[];CanvasRenderingContext2D.prototype.fillText=function(s){window.drawn.push(s);return f.apply(this,arguments)}})()`);
    await p.run(`location.hash='#map'`);
    await p.until(`document.body.innerText.includes('55 devices')`);
    await sleep(1500);
    const all = (await m.get('map')).links.filter(l => l[2]).map(l => Math.min(100, Math.round(l[2] / 2.54)) + '%'), drawn = [...new Set((await p.run('window.drawn')).filter(s => /%$/.test(s)))];
    ok(drawn.length > 12 && drawn.every(s => all.includes(s)), 'the map says how strong the links are', drawn);
    // A chosen device: every step on its way, whatever is drawn faintly behind.
    await p.run(`location.hash='#map/${GARAGE}'`);
    await p.until(`document.body.innerText.includes('4 steps to the bridge')`);
    // It no longer turns once one is chosen, and a name or a number that lies over
    // another is left out from there: whoever turns it once sees them all.
    const steps = ['20%', '53%', '70%', '85%', 'Garage switch', 'Study switch', 'Landing repeater', 'NamiBridge32 7F3A'];
    await p.run('window.drawn=[]');
    for (let i = 0; i < 42; i++) {
      await p.run(`document.querySelector('canvas').dispatchEvent(new KeyboardEvent('keydown',{key:'ArrowRight',bubbles:true}));new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))`);
    }
    const unseen = await p.run(`${JSON.stringify(steps)}.filter(s=>!window.drawn.includes(s))`);
    ok(!unseen.length, 'the strength and the name of every step', unseen);
    ok(/Signal\s+Good\s+Fair\s+Weak/.test(await p.run(`document.querySelector('.mkey').innerText`)), 'and what the colours mean');
  },
  async bridge(p, m) {
    // What a file chooser would do: the page asks for a file, and gets one.
    const give = (name, text) => p.run(`(()=>{const f=document.getElementById('f-any'),t=new DataTransfer();t.items.add(new File([${JSON.stringify(text)}],${JSON.stringify(name)}));f.files=t.files;f.dispatchEvent(new Event('change',{bubbles:true}))})()`);
    await p.open(m.base + '/#bridge');
    await p.until(`document.body.innerText.includes('Channel 20')`);
    await p.run(`HTMLInputElement.prototype.click=function(){}`);
    await p.run(`document.querySelector('[data-v="#zigbee"]').click()`);
    await p.until(`document.body.innerText.includes('0x147D')`);
    await p.tap('Use a Saved Copy');
    await give('x.json', '{"type":"other"}');
    await p.until(`document.body.innerText.includes('isn’t a copy of a Zigbee network')`, 'a wrong file is refused');
    await p.tap('Use a Saved Copy');
    await give('x.json', '{"type":"namibridge32-zigbee","channel":15}');
    await p.until(`document.querySelector('.sheet')?.innerText.includes('channel 15')`, 'it asks before it switches');
    await p.tap('Cancel');
    await p.tap('Bring Its Names Over');
    await p.until(`!!document.getElementById('nt-host')`);
    await p.type('nt-host', 'http://192.0.2.9/');
    await p.tap('Read Names');
    await p.until(`document.body.innerText.includes('Still at the old bridge')`, 'the old names are read');
    await p.tap('Still at the old bridge');
    await p.until(`document.querySelectorAll('.sheet .r').length === 12`, 'and listed');
    await p.until(`(c => c.scrollHeight <= c.clientHeight + 1)(document.querySelector('.sheet .card'))`, 'none cut off');
    await p.tap('Done');
    await p.tap('Update Radio Firmware');
    await give('router.bin', 'not one');
    await p.until(`document.querySelector('.sheet')?.innerText.includes('router.bin')`, 'it asks before the radio is updated');
    await p.tapNow('Update');
    await p.until(`document.querySelector('[role=alert]')?.innerText.includes('isn’t firmware for this bridge’s Zigbee radio')`, 'a wrong file says so');
    await p.tap('Update Radio Firmware');
    await give('ncp.gbl', '\u00eb');
    await p.until(`!!document.querySelector('.sheet')`);
    await p.tap('Cancel');
    await p.run(`location.hash='#drivers'`);
    await p.until(`document.body.innerText.includes('TS0044_buttons.zb')`);
    await p.tap('Add a .zb File');
    await give('bad.zb', 'nothing');
    await p.until(`document.querySelector('[role=alert]')?.innerText.includes('bad.zb')`, 'a bad driver says why');
    await p.tap('Add a .zb File');
    await give('My plug.zb', '#Z2Tv1\n:TS011F,*\n');
    await p.until(`document.body.innerText.includes('My_plug.zb')`, 'the driver is in the list');
    ok(!/\.zb\.zb|Built in/.test(await p.run('document.body.innerText')), 'named as its file is, and this board has none built in');
    await p.run(`document.querySelector('[data-a=drRm][data-v=My_plug]').click()`);
    await p.until(`document.querySelector('.sheet')?.innerText.includes('Remove My_plug.zb')`, 'it asks');
    await p.run(`document.querySelector('.sheet [data-a=drRmGo]').click()`);
    await p.until(`!document.body.innerText.includes('My_plug.zb')`, 'and out of it again');
    // Two names in Chinese are two files, and the same one again takes its own place.
    const mine = async () => (await m.get('drivers')).drivers.map((x) => x.name).filter((x) => /-\d+/.test(x)), had = (await mine()).length;
    await give('插座.zb', '#Z2Tv1\n:TS011F,*\n');
    await sleep(700);
    await give('開關.zb', '#Z2Tv1\n:TS011F,*\n');
    await sleep(700);
    await give('插座.zb', '#Z2Tv1\n:TS011F,*\n');
    await sleep(700);
    ok((await mine()).length === had + 2, 'each of two files with Chinese names is kept', await mine());
    // The bridge's name keeps its capitals; an address knows no difference.
    await p.run(`location.hash='#net'`);
    await p.until(`!!document.getElementById('hn')?.value`);
    const named = await p.run('document.title');
    // Under the icon on a phone's home screen: the name somebody gave, or the product.
    const under = () => p.run(`['apple-mobile-web-app-title','application-name'].map(n=>document.querySelector('meta[name='+n+']').content).join()`), icon = await under();
    ok(await p.run(`(async()=>{const i=new Image();i.src=document.querySelector('link[rel=apple-touch-icon]').href;await i.decode();return i.src.startsWith('data:image/png;')&&i.width===180&&i.height===180})()`), 'the page has a picture for a phone\'s home screen');
    // While it is being stored the button can't be pressed either, but says so.
    const stored = v => `document.getElementById('hn')?.value==='${v}'&&(b=>b.disabled&&b.innerText.trim()==='Save')(document.querySelector('[data-a=hnSave]'))`;
    await p.type('hn', 'Nami_Bridge');
    ok(await p.run(`document.getElementById('hn-e')?.innerText.includes('Use letters, digits')&&document.querySelector('[data-a=hnSave]').disabled`), 'a character no name can have');
    await p.type('hn', 'NamiBridge-Hall');
    ok(await p.run(`!document.getElementById('hn-e')&&document.body.innerText.includes('http://NamiBridge-Hall.local')`), 'capitals are fine');
    await p.tap('Save');
    await p.until(stored('NamiBridge-Hall'), 'and kept');
    ok((await m.get('network')).hostname === 'NamiBridge-Hall', 'by the bridge as well');
    ok(named === 'NamiBridge32 - 7F3A' && await p.run('document.title') === 'NamiBridge32 - NamiBridge-Hall', 'the tab of the browser has the name, too', [named, await p.run('document.title')]);
    ok(icon === 'NamiBridge32,NamiBridge32' && await under() === 'NamiBridge-Hall,NamiBridge-Hall', 'and so has the icon on a home screen', [icon, await under()]);
    await p.type('hn', 'namibridge32');
    await p.tap('Save');
    await p.until(stored('namibridge32'), 'named like the product');
    ok(await p.run('document.title') === 'NamiBridge32', 'which the tab then says once', await p.run('document.title'));
    // Left right after it was stored, before the bridge has told it once more: nothing is lost, so nothing is asked.
    await p.run(`window.fetch=(f=>async(u,o)=>{if(!o||!o.method||o.method==='GET')await new Promise(r=>setTimeout(r,1500));return f(u,o)})(window.fast=window.fetch)`);
    await p.type('hn', 'namibridge32-2'); await p.tap('Save');
    await p.until(stored('namibridge32-2'), 'stored');
    await p.run(`location.hash='#fw'`); await sleep(400);
    ok(!await p.run(`!!document.querySelector('.sheet')`) && (await m.get('network')).hostname === 'namibridge32-2', 'no question about what is stored');
    // Stored twice in a row, and what was asked in between is answered late, with the first name.
    await p.run(`window.fetch=(f=>async(u,o)=>{const r=await f(u,o);if(/api.(info|bridge)$/.test(u))await new Promise(x=>setTimeout(x,900));return r})(window.fast);location.hash='#net';1`);
    await p.until(`document.getElementById('hn')?.value==='namibridge32-2'`, 'the page again');
    await p.type('hn', 'First'); await p.tap('Save'); await p.until(stored('First'), 'the first name');
    await sleep(300); await p.type('hn', 'Second'); await p.tap('Save'); await p.until(stored('Second'), 'the second');
    ok(await p.run(`(async()=>{const was=new Set();for(let i=0;i<50;i++){was.add(document.title+' '+document.getElementById('hn').value+' '+document.querySelector('[data-a=hnSave]').disabled);await new Promise(r=>setTimeout(r,50))}return [...was].join()})()`) === 'NamiBridge32 - Second Second true', 'the first name does not come back');
    await p.run(`window.fetch=window.fast;location.hash='#fw';1`); await m.api('PUT', '/api/network', {hostname: 'namibridge32'});
    await p.until(`document.body.innerText.includes('Back to Tasmota')`);
    ok(await p.run(`document.body.innerText.includes('Tasmota’s rescue system starts')&&!document.body.innerText.includes('goes back to this one')`), 'one slot: no promise it can not keep');
    await p.tap('Rescue System');
    await p.until(`document.querySelector('.sheet')?.innerText.includes('NamiBridge32 stops')`, 'it asks first');
    await p.tap('Start Rescue System');
    await p.until(`document.body.innerText.includes('Over to Tasmota')`);
  },
  rescueGoneEn: (p, m) => rescueGone(p, m, 'en'),
  // Whoever opens the page before the last restart of an installation.
  async finishing(p, m) {
    const {shot} = lampTools(p);
    for (const lang of ['en', 'zh-Hant']) {
      await m.api('PUT', '/api/lang', {lang});
      await m.api('POST', '/api/mock', {flash: 'finishing'});
      await p.open(m.base + '/?' + lang);
      const text = lang === 'en' ? 'Keep the power on' : '請不要斷電';
      await p.until(`document.body.innerText.includes(${JSON.stringify(text)})`, 'it says that the installation goes on');
      ok(await p.run(`!document.querySelector('nav')&&!document.querySelector('main [data-a]')`), 'and offers nothing else', await p.run('document.body.innerText'));
      await shot(lang, 'finishing');
      await p.until(`!!document.querySelector('nav')`, 'then the page goes on by itself', 40000);
      const fw = await m.get('firmware');
      ok(fw.layout === 'two' && !fw.can_split && !(await m.get('info')).finishing, 'with two slots', fw);
    }
  },
  rescueGoneZh: (p, m) => rescueGone(p, m, 'zh-Hant'),
  // Drivers that come with the firmware, on the board that has them.
  async driversOwn(p, m) {
    const {shot} = lampTools(p);
    const give = (name, text) => p.run(`(()=>{const f=document.getElementById('f-any'),t=new DataTransfer();t.items.add(new File([${JSON.stringify(text)}],${JSON.stringify(name)}));f.files=t.files;f.dispatchEvent(new Event('change',{bubbles:true}))})()`);
    const row = name => `[...document.querySelectorAll('.main .r')].find(r=>r.innerText.includes('${name}.zb'))?.innerText||''`;
    for (const lang of ['en', 'zh-Hant']) {
      const w = (en, zh) => lang === 'en' ? en : zh, add = w('Add a .zb File', '加入 .zb 檔案');
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#drivers');
      await p.until(`(${row('TS0044_buttons')}).length>0`, 'the file that is there');
      const text = await p.run('document.body.innerText');
      ok(await p.run(`document.querySelectorAll('.main .r').length`) === 1 && !/_TZE200_68nvbio9|ZBMicro|SNZB-06P/.test(text), lang + ': what is built in isn\'t listed', text);
      await shot(lang, 'drivers');
      await p.run(`HTMLInputElement.prototype.click=function(){}`);
      await p.tap(add);
      await give('plug.zb', '#Z2Tv1\n:TS011F,*\n');
      await p.until(`document.querySelector('.toast')?.innerText.includes('${w('Driver added', '已加入驅動')}')`, lang + ': another one is added');
      ok(!/built-in|內建/.test(await p.run(row('plug'))), lang + ': and says nothing of what is built in', await p.run(row('plug')));
      await p.tap(add);
      await give('ZBMicro.zb', '#Z2Tv1\n:ZBMicro,SONOFF\n');
      await p.until(`document.querySelector('.toast')?.innerText.includes('${w('the same driver is built in', '和內建的驅動重複')}')`, lang + ': the same as a built-in one says so at once');
      ok((await p.run(row('ZBMicro'))).includes(w('You can remove this file', '可以移除')), lang + ': and in its row', await p.run(row('ZBMicro')));
      await shot(lang, 'drivers-same');
      for (const f of ['plug', ...(lang === 'en' ? ['ZBMicro'] : [])]) await m.api('DELETE', '/api/drivers/' + f + '.zb');
    }
    // While Zigbee is off nothing is said about devices, but which one counts is.
    await fetch(m.base + '/api/drivers/_TZE200_68nvbio9.zb', {method: 'PUT', headers: {'X-Nami': '1', 'Content-Type': 'text/plain'}, body: '#Z2Tv1\n:TS0601\n'});
    await m.api('PUT', '/api/zigbee', {on: false});
    // It restarts then, and may not answer for a while.
    const put = async lang => { for (let i = 0; ; i++) try { return await m.api('PUT', '/api/lang', {lang}); } catch (e) { if (i > 100) throw e; await sleep(100); } };
    for (const lang of ['en', 'zh-Hant']) {
      await put(lang);
      await p.open(m.base + '/?' + lang + '#drivers');
      await p.until(`document.querySelectorAll('.main .ib').length===3`, 'three files');
      const text = await p.run('document.body.innerText');
      ok(!text.includes(lang === 'en' ? 'Used by' : '使用中'), 'no count of devices that rest', text);
      ok(text.includes(lang === 'en' ? 'What this file says counts' : '以這個檔案為準'), 'a file that differs says that it counts');
      await shot(lang, 'drivers-off');
      await p.run(`location.hash='#net'`);
      await p.until(`!!document.getElementById('hn')?.value`, 'the name, even if the bridge was just starting', 20000);
      await p.type('hn', 'NamiBridge-Living-Room-Upstairs1');
      await shot(lang, 'info');
    }
  },
  // An address stands beside a button that copies it alone (the guide's 8.4).
  async macs(p, m) {
    const {shot} = lampTools(p);
    for (const lang of ['en', 'zh-Hant']) {
      const zh = lang !== 'en', cp = `document.querySelector('.ib.cp')`;
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#info');
      await p.until(`!!${cp}`, lang + ': at the bridge');
      const mac = await p.run(`${cp}.dataset.v`);
      ok(/^([0-9A-F]{2}:){5}[0-9A-F]{2}$/i.test(mac) && await p.run(`${cp}.previousSibling.innerText`) === mac, lang + ': the address', mac);
      ok(await p.run(`${cp}.getAttribute('aria-label')`) === (zh ? '複製 MAC 位址' : 'Copy the MAC address'), lang + ': says what it does');
      const over = e => `${e}.offsetHeight-${e}.querySelector('.v').offsetHeight`; // the row beyond its text
      const high = await p.run(`${over(cp + '.parentNode')}-(${over(cp + '.parentNode.nextSibling')})`);
      ok(high <= 0 && await p.run(`${cp}.offsetHeight>=44&&${cp}.offsetWidth>=44`), lang + ': large to touch, and the row no higher', high);
      await p.run(`${cp}.scrollIntoView({block:'center'})`);
      await shot(lang, 'mac-info');
      // What the browser is given, and one that refuses.
      await p.run(`document.execCommand=()=>{window.got=document.activeElement.value;return true}`);
      await p.run(`${cp}.focus();${cp}.click()`);
      await p.until(`document.body.innerText.includes(${JSON.stringify(zh ? '已複製' : 'Copied')})`, lang + ': says so');
      ok(await p.run('window.got') === mac && await p.run(`document.activeElement===${cp}`), lang + ': the address alone, and the focus stays');
      await p.run(`document.execCommand=()=>false`);
      await p.run(`${cp}.click()`);
      await p.until(`document.activeElement?.id==='cptext'&&document.activeElement.value===${JSON.stringify(mac)}&&getSelection().toString()===${JSON.stringify(mac)}`, lang + ': shown and marked, to be copied by hand');
      await p.run(`document.querySelector('[data-a=close]').click()`);
      // What goes into a bug report says nothing of the home.
      await p.run(`document.execCommand=()=>{window.got=document.activeElement.value;return true}`);
      await p.run(`document.querySelector('[data-a=copyInfo]').click()`);
      const report = JSON.parse(await p.run('window.got'));
      ok(report.version && report.network.rssi && !/ssid|"mac"|"ip"|gateway|hostname|\d+\.\d+\.\d+\.\d+|([0-9a-f]{2}:){5}/i.test(JSON.stringify(report)), lang + ': the report', report);
      await p.run(`location.hash='#device/${HALL}'`);
      await p.until(`!!document.querySelector('[data-a=more]')`, lang + ': a device');
      await p.run(`document.querySelector('[data-a=more]').click()`);
      await p.until(`${cp}?.dataset.v===${JSON.stringify(HALL)}`, lang + ': a device has one too');
      await p.run(`location.hash='#around'`);
      await p.until(`document.querySelectorAll('.ib.cp').length>1`, lang + ': of several around', 8000);
      const said = await p.run(`[...document.querySelectorAll('.ib.cp')].map(e=>e.getAttribute('aria-label')).join('|')`);
      ok(new Set(said.split('|')).size === said.split('|').length && said.includes('TV'), lang + ': each says whose', said);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth`), lang + ': and fits');
      await shot(lang, 'mac-around');
      // The longest row of choices there is, on the narrowest phone.
      await p.run(`location.hash='#tuya/${PLUG}'`);
      await p.until(`!!document.querySelector('[data-v="led/0/3"]')`, lang + ': a plug', 8000);
      const tight = await p.run(`[...document.querySelectorAll('.seg button')].filter(e=>e.scrollWidth>e.clientWidth||e.getBoundingClientRect().right>e.parentNode.getBoundingClientRect().right).map(e=>e.innerText).join()`);
      ok(!tight && await p.run(`document.documentElement.scrollWidth<=innerWidth`), lang + ': its choices fit', tight);
      await shot(lang, 'plug-narrow');
    }
  },
  // Over Wi-Fi a ZB-GW03 runs Zigbee or Bluetooth: from one to the other and
  // back, and what every screen says meanwhile.
  async radios(p, m) {
    const text = () => p.run('document.body.innerText'), has = (x, why) => p.until(`document.body.innerText.includes(${JSON.stringify(x)})`, why || x, 20000);
    const checked = a => p.run(`document.querySelector('[data-a=${a}]').getAttribute('aria-checked')`);
    await m.poke({tight: true});
    await p.open(m.base + '/#bridge');
    await has('Over Wi-Fi only one of the two can run');
    ok(await checked('zbSet') === 'true' && await checked('btSet') === 'false', 'the switches show what runs');
    if (SHOTS) await p.shot(join(SHOTS, 'radios-en-zigbee.png'));
    await p.run(`document.querySelector('[data-a=btSet]').click()`);
    await has('Use Bluetooth instead?');
    ok(/19 devices keep their pairing and names but stop answering/.test(await text()), 'the question names the cost', (await text()).slice(-400));
    await sleep(400);
    if (SHOTS) await p.shot(join(SHOTS, 'radios-en-ask.png'));
    await p.tapNow('Use Bluetooth');
    await has('The bridge is restarting');
    await has('Listening for sensors', 'Bluetooth runs after one restart');
    // The two switches come with answers of their own, one after the other.
    await p.until(`document.querySelector('[data-a=zbSet]').getAttribute('aria-checked')==='false'`, 'and Zigbee is off', 20000);
    ok(await checked('btSet') === 'true', 'and Bluetooth is on');
    for (const [lang, off, on] of [['zh-Hant', 'Zigbee 已關閉', '開啟 Zigbee'], ['en', 'Zigbee is off', 'Turn On Zigbee']]) {
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#bridge');
      for (const s of ['bridge', 'devices', 'add', 'groups', 'map', 'zigbee', 'triggers', 'device/' + LEAK]) {
        await p.run(`location.hash='#${s}'`);
        await p.until(`location.hash==='#${s}'`, lang + ' ' + s);
        if (s !== 'bridge') await has(off, lang + ' ' + s + ': says that Zigbee is off');
        await sleep(400);
        if (s !== 'bridge' && s !== 'triggers') ok((await text()).includes(on), lang + ' ' + s + ': and offers to turn it on');
        ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ' ' + s + ' fits');
        if (SHOTS) await p.shot(join(SHOTS, 'radios-' + lang + '-' + s.split('/')[0] + '.png'));
      }
    }
    await p.run(`location.hash='#triggers'`);
    await has('Night light');
    ok(/Hall light/.test(await text()) && !/that was removed/.test(await text()), 'triggers still know the devices by name');
    ok((await m.get('zigbee')).permit === 0, 'nothing tried to open the network');
    // The sensors are what there is to see.
    await p.run(`location.hash='#add'`);
    await has('Heard nearby');
    await p.run(`document.querySelector('[data-a=btKeep]').click()`);
    await p.until(`!!document.getElementById('nm')`);
    await p.type('nm', 'Wine shelf');
    await p.tap('Save');
    await p.until(`!document.querySelector('.sheet')`);
    await p.run(`location.hash='#devices'`);
    await has('Wine shelf');
    await sleep(400);
    const rest = await p.run(`(()=>{const c=[...document.querySelectorAll('.card.rest')].at(-1);return {n:c.querySelectorAll('.r').length,does:c.querySelectorAll('[data-a],button,a').length,text:c.innerText,free:[...document.querySelectorAll('.card:not(.rest) .lrb')].map(x=>x.innerText).join(' ')}})()`);
    ok(rest.n === 19 && rest.does === 0 && rest.text.includes('Hall switch') && /19 devices keep/.test(await text()), 'the devices that are off are listed under a veil, and nothing there works', rest);
    ok(!rest.text.includes('Wine shelf') && rest.free.includes('Wine shelf') && !/°C|%|min ago/.test(rest.text), 'the sensor isn’t, and nobody reads old values there', rest.free);
    await p.run(`(()=>{const i=document.getElementById('find');i.value='hall sw';i.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await p.until(`document.querySelectorAll('.card.rest .r').length===1&&!document.body.innerText.includes('Wine shelf')`, 'they can be searched');
    await p.run(`(()=>{const i=document.getElementById('find');i.value='';i.dispatchEvent(new Event('input',{bubbles:true}))})()`);
    await p.until(`document.querySelectorAll('.card.rest .r').length===19`);
    if (SHOTS) await p.shot(join(SHOTS, 'radios-en-sensors.png'));
    await p.tap('Turn On Zigbee');
    await has('Use Zigbee instead?');
    await p.tapNow('Use Zigbee');
    await p.until(`!document.querySelector('.card.rest')&&[...document.querySelectorAll('.lrb[data-a=nav]')].some(x=>x.innerText.includes('Hall switch'))`, 'the devices are back', 20000);
    await p.run(`location.hash='#bridge'`);
    await has('Channel 20');
    ok(await checked('zbSet') === 'true' && await checked('btSet') === 'false', 'as it was');
    // With room for both, each has its own switch and question.
    await m.poke({tight: false});
    await p.until(`document.querySelector('[data-a=btSet]').getAttribute('aria-checked')==='true'`, 'a cable was plugged in', 8000);
    await p.run(`document.querySelector('[data-a=zbSet]').click()`);
    await has('Turn off Zigbee?');
    await p.tapNow('Cancel');
    // Bluetooth that somebody has switched off stays off, whatever Zigbee does.
    await p.run(`document.querySelector('[data-a=btSet]').click()`);
    await p.until(`document.querySelector('[data-a=btSet]').getAttribute('aria-checked')==='false'`, 'Bluetooth is off');
    for (const [now, go] of [['false', 'Turn Off'], ['true', 'Turn On Zigbee']]) {
      await p.run(`document.querySelector('[data-a=zbSet]').click()`);
      await p.until(`!!document.querySelector('.sheet')`);
      await p.tapNow(go);
      await p.until(`document.querySelector('[data-a=zbSet]')?.getAttribute('aria-checked')==='${now}'&&!document.querySelector('.sheet')`, go, 20000);
      ok((await m.get('bluetooth')).on === false && await checked('btSet') === 'false', go + ' leaves Bluetooth off');
    }
  },
  // A ZB-GW03 as it is sold: its radio needs an update before anything else.
  movingEn: (p, m) => moving(p, m, 'en'),
  movingZh: (p, m) => moving(p, m, 'zh-Hant'),
  aheadEn: (p, m) => ahead(p, m, 'en'),
  aheadZh: (p, m) => ahead(p, m, 'zh-Hant'),
  backupEn: (p, m) => backup(p, m, 'en'),
  backupZh: (p, m) => backup(p, m, 'zh-Hant'),
  // The SLZB-MR5U: everything the Bridge Pro has, a cable, and no way back
  // to a Tasmota that was never there.
  async mr5u(p, m) {
    for (const lang of ['zh-Hant', 'en']) {
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#devices');
      await p.until(`document.querySelectorAll('.r').length>5`);
      for (const s of ['devices', 'groups', 'add', 'around', 'triggers', 'trigger/new', 'map', 'bridge', 'time', 'info', 'zigbee', 'drivers', 'mqtt', 'fw', 'logs', 'restarts', 'lamp', 'device/' + HALL]) {
        await p.run(`location.hash=${JSON.stringify('#' + s)}`);
        await p.until(`location.hash===${JSON.stringify('#' + s)}`, lang + ' ' + s);
        await sleep(300);
        const text = await p.run('document.body.innerText');
        // Its topics, its drivers and the names of an old bridge are Tasmota's anywhere.
        ok(text.length > 40 && (/^(zigbee|drivers|mqtt)$/.test(s) || !/tasmota/i.test(text)), lang + ' ' + s + ' speaks of Tasmota', text);
        ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ' ' + s + ' fits');
        if (s === 'bridge') await p.until(`!!document.querySelector('[data-a=zbSet]') && !!document.querySelector('[data-a=btSet]')`, lang + ': both radios have a switch');
        if (s === 'info') await p.until(`/ESP32-S3/.test(document.body.innerText) && /16 MB/.test(document.body.innerText)`, lang + ': its chip');
        if (SHOTS) await p.shot(join(SHOTS, 'mr5u-' + lang + '-' + s.split('/')[0] + '.png'));
      }
    }
    await p.run(`location.hash='#zigbee'`);
    await p.until(`!!document.querySelector('[data-a=zbFw]')`);
    await p.run(`document.querySelector('[data-a=zbFw]').click()`);
    await p.until(`!!document.querySelector('input[type=file]')`);
    await p.run(`(()=>{const i=[...document.querySelectorAll('input[type=file]')].pop(),d=new DataTransfer();d.items.add(new File(['no'],'x.gbl'));i.files=d.files;i.dispatchEvent(new Event('change',{bubbles:true}))})()`);
    await p.until(`/EFR32MG24/.test(document.querySelector('.sheet')?.innerText)`, 'the question names its radio');
    await m.poke({radio: 'old_firmware'});
    await p.open(m.base + '/?en#zigbee');
    await p.until(`/slzbmr5u_zigbee_ncp/.test(document.querySelector('.card.empty')?.innerText)`, 'and which file is the right one');
    ok(await p.run(`[...document.querySelectorAll('.card.empty a')].some(a => a.href === 'https://github.com/Nerivec/silabs-firmware-builder/releases')`), 'and where it is');
    if (SHOTS) await p.shot(join(SHOTS, 'mr5u-old-radio.png'));
  },
  threadZh(p, m) { return threadPages(p, m, 'zh-Hant'); },
  threadEn(p, m) { return threadPages(p, m, 'en'); },
  smartEn(p, m) { return smartHome(p, m, 'en'); },
  smartZh(p, m) { return smartHome(p, m, 'zh-Hant'); },
  smartDevice,
  smartLost,
  async oldRadio(p, m) {
    await m.poke({radio: 'old_firmware'});
    for (const [lang, title, pick] of [['en', 'Update the Zigbee radio first', 'Choose the File'], ['zh-Hant', '請先更新 Zigbee 無線模組', '選擇檔案']]) {
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + '#devices');
      for (const s of ['devices', 'add', 'zigbee']) {
        await p.run(`location.hash='#${s}'`);
        await p.until(`document.querySelector('.card.empty h2')?.innerText===${JSON.stringify(title)} && location.hash==='#${s}'`, lang + ' ' + s + ': the first step');
        await p.until(`[...document.querySelectorAll('#app .b')].map(e => e.innerText).join('|').startsWith(${JSON.stringify(pick)})`, lang + ' ' + s + ': one next step');
        ok(await p.run(`document.documentElement.scrollWidth <= innerWidth`), lang + ' ' + s + ' fits');
        if (SHOTS) await p.shot(join(SHOTS, 'old-radio-' + lang + '-' + s + '.png'));
      }
      await p.until(`document.body.innerText.includes('EZSP 13')`, lang + ': what it has now');
      await p.run(`location.hash='#bridge'`);
      await p.until(`document.body.innerText.includes(${JSON.stringify(lang === 'en' ? 'Needs an update' : '需要更新')})`, lang + ': and in the overview');
      await sleep(400);
      if (SHOTS) await p.shot(join(SHOTS, 'old-radio-' + lang + '-bridge.png'));
    }
    // From the list, what happens to the file is shown on the Zigbee page.
    await m.api('PUT', '/api/lang', {lang: 'en'});
    await p.open(m.base + '/?en#devices');
    await p.until(`!!document.querySelector('.card.empty')`);
    await p.tap('Choose the File');
    await p.run(`(()=>{const i=[...document.querySelectorAll('input[type=file]')].pop(),d=new DataTransfer();d.items.add(new File(['no'],'x.bin'));i.files=d.files;i.dispatchEvent(new Event('change',{bubbles:true}))})()`);
    await p.until(`document.querySelector('.sheet')?.innerText.includes('x.bin')`, 'it asks first');
    await p.tapNow('Update');
    await p.until(`location.hash==='#zigbee' && !!document.querySelector('[role=alert]')`, 'and says there what came of it');
  },
  // The ways to support the project, the same as on GitHub and the website.
  async support(p, m) {
    const want = [...readFileSync(join(ROOT, '.github/FUNDING.yml'), 'utf8').matchAll(/^ {2}- (\S+)$/gm)].map(x => x[1]);
    ok(want.length === 2, 'two of them', want);
    const at = `[...document.querySelectorAll('.sup a')]`;
    for (const [lang, width, dark] of [['en', 390, false], ['zh-Hant', 390, true], ['en', 320, true], ['zh-Hant', 320, false]]) {
      await Promise.all([p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true}), p.call('Emulation.setEmulatedMedia', {features: [{name: 'prefers-color-scheme', value: dark ? 'dark' : 'light'}]})]);
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + width + '#fw');
      await p.until(`${at}.length===2`, `${lang} ${width}: at the end of the Firmware page`);
      const r = await p.run(`${at}.map(e=>{const b=e.getBoundingClientRect(),i=e.querySelector('svg').getBoundingClientRect();return {href:e.getAttribute('href'),target:e.target,rel:e.rel,text:e.innerText.trim(),high:b.height,left:b.left,right:b.right,top:b.top,pic:i.width>=24&&i.right<=b.right&&i.left>=b.left,mute:e.querySelector('svg').getAttribute('aria-hidden')}})`);
      ok(JSON.stringify(r.map(x => x.href)) === JSON.stringify(want), `${lang}: the addresses`, r);
      ok(r.every(x => x.target === '_blank' && /noopener/.test(x.rel) && /noreferrer/.test(x.rel)), `${lang}: in a new tab that isn't told where from`, r);
      ok(r.every(x => x.text && x.pic && x.mute === 'true' && x.high >= 44 && x.left >= 0 && x.right <= width), `${lang} ${width}: a picture and a text on each, large to touch`, r);
      ok(r[0].top === r[1].top ? r[0].right < r[1].left : r[0].left === r[1].left, `${lang} ${width}: beside or below each other`, r);
      ok(width < 390 || r[0].top === r[1].top, `${lang} ${width}: beside each other`, r);
      ok(await p.run(`!!(document.getElementById('fw-only').compareDocumentPosition(document.querySelector('.sup'))&4)&&!document.querySelector('.sup~.card,.sup~.hd')`), `${lang}: after everything about firmware`);
      ok(await p.run(`!performance.getEntriesByType('resource').some(x=>!x.name.startsWith(location.origin))`), `${lang}: nothing is loaded from elsewhere`);
      await p.run(`document.querySelector('.sup').scrollIntoView({block:'center'})`);
      await sleep(300);
      if (SHOTS) await p.shot(join(SHOTS, `support-${lang}-${width}.png`));
    }
    // By the hotspot there is no internet to follow them with.
    const spot = await mock('mode=normal,admin=declined,via=hotspot');
    try {
      await p.open(spot.base + '/#fw');
      await p.until(`document.querySelectorAll('#app h1').length>0`, 'by the hotspot');
      await sleep(400);
      ok(!await p.run(`document.querySelector('.sup')`), 'not by the hotspot');
    } finally { spot.stop(); }
  },
  usageEn: (p, m) => statistics(p, m, 'en'),
  usageZh: (p, m) => statistics(p, m, 'zh-Hant'),
  // The bridge is still finding out whose version it runs, somebody else has
  // answered, and a version without any of it.
  // Adding the page to a home screen: who gets the mark, and whose steps.
  async homescreen(p, m) {
    const IPHONE = 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_7 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.3 Mobile/15E148 Safari/604.1';
    const DROID = 'Mozilla/5.0 (Linux; Android 10; K) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Mobile Safari/537.36';
    const MAC = 'Mozilla/5.0 (Macintosh; Intel Mac OS X 10_15_7) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/27.3 Safari/605.1.15';
    const PC = 'Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36';
    const IOS = 'Opens like an app', TAB = 'opens this page in the browser';
    let script, nth = 0;
    // The page in another browser. info: what the bridge says differently.
    const as = async (ua, touch, {lang = 'en', standalone = false, info = {}, width = 390, hash = ''} = {}) => {
      if (script) await p.call('Page.removeScriptToEvaluateOnNewDocument', {identifier: script});
      script = (await p.call('Page.addScriptToEvaluateOnNewDocument', {source: `(()=>{
        Object.defineProperty(navigator,'maxTouchPoints',{get:()=>${touch}});Object.defineProperty(navigator,'standalone',{get:()=>${standalone}});
        const mm=window.matchMedia.bind(window);window.matchMedia=q=>q==='(hover: none)'?{matches:${touch > 0},addEventListener(){},addListener(){}}:mm(q);
        const f=window.fetch.bind(window);window.fetch=async(u,o)=>{const r=await f(u,o);if(!String(u).endsWith('/api/info'))return r;const d=await r.json().catch(()=>null);if(!d)throw new TypeError('left');return new Response(JSON.stringify({...d,lang:'${lang}',...${JSON.stringify(info)}}),{status:r.status,headers:r.headers})}})()`})).identifier;
      await p.call('Emulation.setUserAgentOverride', {userAgent: ua, acceptLanguage: lang === 'en' ? 'en-US' : 'zh-TW'});
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await p.open(m.base + '/?' + ++nth + hash); // another address each time, or it would only move within the page
      await p.until(`(k=>k&&k!=='boot')(document.querySelector('.scr')?.dataset.k)`, 'the page has asked the bridge');
    };
    const mark = () => p.run(`!!document.getElementById('hsbtn')`), sheet = () => p.run(`document.querySelector('.sheet')?.innerText||''`);
    const read = () => p.run(`[...document.querySelectorAll('.sheet ol.steps li')].map(l=>l.lastChild.textContent)`);
    const drawn = () => p.run(`[...document.querySelectorAll('.sheet .gl')].every(g=>g.querySelector('svg')?.innerHTML&&g.offsetHeight===20)`);
    for (const [what, ua, touch, lead, ...want] of [
      ['an iPhone', IPHONE, 5, IOS, 'Tap the menu', 'Scroll down', 'Tap Add.'],
      ['an iPhone with version 26', IPHONE.replace('27.3', '26.1'), 5, IOS, 'Tap the menu', 'Scroll down', 'Tap Add.'],
      ['an older iPhone', IPHONE.replace('27.3', '18.6'), 5, IOS, 'Tap Share', 'Scroll down', 'Tap Add.'],
      ['Chrome on an iPhone', IPHONE.replace('Version/27.3', 'CriOS/143.0.0.0'), 5, IOS, 'Tap Share', 'Scroll down', 'Tap Add.'],
      ['an iPad, which says that it is a Mac', MAC, 5, IOS, 'Tap Share', 'Scroll down', 'Tap Add.'],
      ['Chrome on Android', DROID, 5, TAB, 'Tap the menu', 'If asked'],
      ['an Android tablet that asks for desktop pages', PC, 5, TAB, 'Tap the menu', 'If asked'],
      ['Samsung\'s browser', DROID.replace('Chrome/', 'SamsungBrowser/28.0 Chrome/'), 5, TAB, 'Open the browser', 'Find the entry'],
      ['Firefox on Android', 'Mozilla/5.0 (Android 16; Mobile; rv:146.0) Gecko/146.0 Firefox/146.0', 5, TAB, 'Open the browser', 'Find the entry'],
      ['a Mac', MAC, 0], ['a computer with Linux', PC, 0],
      ['LINE on an iPhone', IPHONE.replace(' Version/27.3', '') + ' Line/15.1', 5],
      ['Facebook on Android', DROID.replace('; K)', '; K; wv)') + ' [FB_IAB/FB4A;FBAV/500.0;]', 5],
      ['another app on an iPhone', IPHONE.replace(' Version/27.3', '').replace(' Safari/604.1', ''), 5],
      ['the page started from the home screen', IPHONE, 5, {standalone: true}],
      ['the bridge\'s own hotspot', IPHONE, 5, {info: {via: 'hotspot'}}],
      ['the demo', IPHONE, 5, {info: {demo: true}}]]) {
      await as(ua, touch, typeof lead === 'object' ? lead : {});
      ok(await mark() === !!want.length, `${what}: ${want.length ? 'the mark' : 'no mark'}`);
      if (!want.length) continue;
      await p.tap('Add to Home Screen');
      await p.until(`!!document.querySelector('.sheet ol.steps')`);
      const got = await read();
      ok(got.length === want.length && got.every((s, i) => s.startsWith(want[i])) && !got.some(s => /[{}]/.test(s)) && await drawn(), what + ': its steps', got);
      ok((await sheet()).includes(lead), what + ': promises what it can do');
    }
    // Beside the language, and only where the icon should open.
    await as(IPHONE, 5);
    ok(await p.run(`document.getElementById('hsbtn').nextElementSibling.id==='langbtn'&&(r=>r.width>=44&&r.height>=44)(document.getElementById('hsbtn').getBoundingClientRect())`), 'beside the language, large enough for a finger');
    for (const h of ['groups', 'triggers', 'bridge', 'info']) { await p.run(`location.hash='#${h}'`); await p.until(`document.querySelector('.scr').dataset.k.startsWith('${h}')`); ok(!await mark(), 'not on #' + h); }
    // Open at an address, the sheet offers the name, and looks for it only then.
    const HOST = 'http://namibridge32-7f3a.local', asked = [];
    let there = null;
    await p.serve(HOST, async (url, r) => { asked.push(url.slice(HOST.length)); return there && there(url, r); });
    await as(IPHONE, 5);
    await p.tap('Add to Home Screen');
    await p.until(`!!document.querySelector('.sheet ol.steps')`);
    ok((await sheet()).includes('127.0.0.1') && !asked.length, 'names the address it keeps, and asks nobody', asked);
    await p.tap('Use namibridge32-7f3a.local');
    await p.until(`document.querySelector('.sheet').innerText.includes('can’t find namibridge32-7f3a.local')`, 'says that the name isn\'t found');
    ok(await p.run(`!document.getElementById('hsuse').disabled&&location.href.startsWith(${JSON.stringify(m.base)})`), 'and stays, for another try');
    // Found: it goes there, and on with the steps. The other address is the
    // same bridge. A Mac takes 5 seconds to find a name that has no IPv6.
    const from = Date.now();
    there = async (url, r) => { if (url.endsWith('/reach')) await sleep(5000); const a = await fetch(m.base + url.slice(HOST.length), {method: r.method, headers: {'X-Nami': '1', 'Content-Type': 'application/json'}, body: r.postData}); return {status: a.status, type: a.headers.get('content-type'), body: Buffer.from(await a.arrayBuffer())}; };
    await p.tap('Use namibridge32-7f3a.local');
    await p.until(`location.hostname==='namibridge32-7f3a.local'&&!!document.querySelector('.sheet ol.steps')`, 'the steps at the other address', 12000);
    ok(Date.now() - from > 5000, 'also after a slow answer');
    ok(await p.run(`location.hash==='#devices'&&!document.getElementById('hsuse')`), 'there with the address of the list, and nothing left to change');
    await p.tap('Close');
    await p.until(`!document.querySelector('.sheet')&&!!document.getElementById('hsbtn')`, 'closed again');
    // Where the steps can't be shown, that address is the list's.
    await as(MAC, 0, {hash: '#devices/homescreen'});
    await p.until(`document.body.innerText.includes('Bathroom switch')`, 'on a computer the list');
    ok(await p.run(`location.hash==='#devices'&&!document.querySelector('.sheet')`), 'on a computer the list alone');
    for (const lang of ['en', 'zh-Hant']) for (const [n, ua] of [['iphone', IPHONE], ['ipad', MAC], ['chrome', DROID], ['firefox', DROID.replace('Chrome/', 'EdgA/1 Chrome/')]]) for (const width of [390, 320]) {
      await as(ua, 5, {lang, width});
      if (SHOTS && n === 'iphone') await p.shot(join(SHOTS, `${lang}-${width}-hs-list.png`));
      await p.tap(lang === 'en' ? 'Add to Home Screen' : '加入主畫面');
      await p.until(`!!document.querySelector('.sheet ol.steps')`);
      await sleep(400);
      ok(await p.run(`document.documentElement.scrollWidth<=innerWidth&&(s=>s.scrollWidth<=s.clientWidth)(document.querySelector('.sheet'))`), `${lang} ${n} at ${width}: nothing is wider than the screen`);
      if (SHOTS) await p.shot(join(SHOTS, `${lang}-${width}-hs-${n}.png`));
    }
  },
  async usageLater(p, m) {
    await m.api('POST', '/api/mock', {usage: 'checking'});
    await p.open(m.base + '/#devices');
    await sleep(800);
    ok(!await p.run(`!!document.querySelector('.sheet,[data-a=usAsk]')`), 'nothing before it knows');
    await p.until(`!!document.querySelector('.sheet [data-a=usNo]')`, 'asked once it does', 30000);
    await p.run(`document.querySelector('.scrim').click()`);
    await p.until(`!document.querySelector('.sheet')&&!!document.querySelector('[data-a=usAsk]')`, 'a tap beside it closes it');
    ok((await m.get('usage')).share === null, 'and is no answer');
    await m.api('PUT', '/api/usage', {share: true});
    await p.run(`document.querySelector('[data-a=usAsk]').click()`);
    await p.until(`!document.querySelector('.sheet')&&!document.querySelector('[data-a=usAsk]')`, 'somebody else has answered');
    ok((await m.get('usage')).share === true, 'which stays');
    const none = await mock('mode=normal,admin=declined,usage=none');
    try {
      await p.open(none.base + '/#info');
      await p.until(`!!document.querySelector('[data-a=erAsk]')`);
      ok(!await p.run(`!!document.querySelector('#us-sw')`), 'no switch in a version without it');
    } finally { none.stop(); }
  },
  // A report counts a device as what the page shows it as: the bridge's own
  // test reads the same file.
  async kinds() {
    const any = () => new Proxy(function () {}, {get: (t, k) => k === Symbol.toPrimitive ? () => '' : any(), set: () => true, apply: any}), all = JSON.parse(readFileSync(join(ROOT, 'test/fixtures/kinds.json'), 'utf8'));
    const js = readFileSync(join(ROOT, 'web/src/devices.js'), 'utf8'), {kindOf, guess} = new Function('V', 'A', 'I', 'F', 'S', 'SHEETS', 'POLL', 'ENTER', 'AFTER', 'BACK', 'LEAVE', 'TAB_OF', 'ICONS', js + ';return {kindOf: kindOf, guess: guess}')(...Array.from({length: 13}, any));
    for (const {kind, ...d} of all) {
      const x = {model: '', ...structuredClone(d)};
      guess(x);
      ok(kindOf(x) === kind, 'the page takes it for a ' + kind, [kindOf(x), d]);
    }
  },
  // Every screen at the narrowest width in both languages: nothing wider
  // than the screen, no control without a name, no key instead of a text.
  async everywhere(p, m) {
    const screens = ['devices', 'groups', 'group/100', 'group/new', 'add', 'triggers', 'trigger/r1', 'trigger/new', 'link/l1', 'link/new', 'map', 'map/' + LEAK, 'bridge', 'time', 'info', 'zigbee', 'drivers', 'mqtt', 'fw', 'logs',
      'device/' + HALL, 'device/' + LAMP, 'device/' + REMOTE, 'device/' + CURTAIN, 'device/' + DOOR, 'device/' + STAIRS];
    for (const [lang, width] of [['en', 390], ['zh-Hant', 390], ['en', 320], ['zh-Hant', 320]]) {
      await p.call('Emulation.setDeviceMetricsOverride', {width, height: 844, deviceScaleFactor: 2, mobile: true});
      await m.api('PUT', '/api/lang', {lang});
      await p.open(m.base + '/?' + lang + width + '#devices');
      for (const s of screens) {
        await p.run(`location.hash=${JSON.stringify('#' + s)}`);
        await sleep(260);
        await fits(p, lang, width, s);
        if (SHOTS) await p.shot(join(SHOTS, lang + (width === 390 ? '-' : '-320-') + s.replace(/\//g, '-') + '.png'));
        await p.run(`S.dr=null;S.sheet=null`).catch(() => {});
      }
    }
  }
};

const b = await browser(), t0 = Date.now();
try {
  const arg = n => { const i = process.argv.indexOf(n); return i > 0 && process.argv[i + 1]; };
  const some = Object.keys(FLOWS).filter(n => process.argv.includes(n)), [part, parts] = (arg('--part') || '1/1').split('/').map(Number);
  if (!(part >= 1 && part <= parts)) throw new Error('--part is like 1/3');
  const left = Object.entries(FLOWS).filter(([n]) => !some.length || some.includes(n)).filter((x, i) => i % parts === part - 1);
  const one = async ([name, flow]) => {
    const m = await mock(/^repeater/.test(name) ? 'mode=normal,admin=declined,board=zbgw03' : /^path/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,relay=near' : /^wifi/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,lamp=' + {wifiEn: 'none', wifiZh: 'blocked', wifiGone: 'gone', wifiOnly: 'on,bluetooth=no'}[name] : /^guide/.test(name) ? 'mode=normal,admin=declined,board=zbbpro' : /^(updates|along|wantsHa)/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,updates=on' : /^keys/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,keys=on' : /^(tuya|copies)/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,home=large' : /^(wake|moving|ahead|backup|taken|scale|scripts|driversOwn|macs|forms|messages|mesh|around[ZEC])/.test(name) ? 'mode=normal,admin=declined,board=zbbpro' : name === 'oldgroups' ? 'mode=normal,admin=declined,board=zbbpro,groups=old' : name === 'manygroups' ? 'mode=normal,admin=declined,board=zbbpro,groups=many' : /^circuit/.test(name) ? 'mode=normal,admin=declined,board=zbbpro,circuits=' + (name === 'circuitKeys' ? 'many' : 'set') : /^smart/.test(name) ? 'mode=normal,admin=declined,board=mr5u,circuits=' + (name === 'smartLost' ? 'none' : 'set') : name === 'mr5u' || /^thread/.test(name) ? 'mode=normal,admin=declined,board=mr5u' : name === 'zigbeeOnly' || name === 'discovery' ? 'mode=normal,admin=declined,board=zbgw03' : name === 'signed' ? 'mode=normal,admin=set,board=zbbpro' : name === 'large' && 'mode=normal,admin=declined,home=large'), p = await b.page({width: name === 'everywhere' || name === 'threadZh' || name === 'smartZh' || name === 'driversOwn' || name === 'macs' || name === 'wakeZh' || name === 'tuyaZh' || name === 'updatesZh' || name === 'wifiZh' || name === 'whites' || name === 'circuitsZh' || name === 'usageZh' || name === 'rescueGoneZh' || name === 'copiesZh' ? 320 : name === 'tuyaWide' || name === 'keysWide' || name === 'circuitKeys' ? 1100 : 390, calm: name === 'forms' || name === 'mesh', dark: name === 'groups' || name === 'threadZh' || name === 'smartZh' || name === 'wakeZh' || name === 'circuitsZh' || name === 'tuyaZh' || name === 'updatesZh' || name === 'wifiZh' || name === 'driversOwn' || name === 'keysEn' || name === 'scriptsEn' || name === 'movingZh' || name === 'backupZh' || name === 'taken' || name === 'copiesZh' || name === 'usageZh' || name === 'rescueGoneZh'});
    try { await flow(p, m); } catch (e) { ok(false, name, e.message); }
    ok(!p.errors.length, name + ': no script errors', p.errors.slice(0, 3));
    m.stop();
  };
  await Promise.all(Array.from({length: Math.min(left.length, Number(arg('--at-once')) || left.length)}, async () => { while (left.length) await one(left.shift()); }));
} finally { await b.end(); }
console.log(`test_page: ${checks} checks, ${failed} failed (${Math.round((Date.now() - t0) / 1000)} s)`);
process.exit(failed ? 1 : 0);
