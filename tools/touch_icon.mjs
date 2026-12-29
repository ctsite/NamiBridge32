#!/usr/bin/env node
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Draws web/touch-icon.png, the page's icon on a phone's home screen, from
// web/icon.svg. Phones take no SVG there and round the corners themselves, so
// the plate fills the whole square. The picture is part of the page, so it has
// few colours. Needs Chrome; run it after a change of icon.svg:
//
//   node tools/touch_icon.mjs

import {readFileSync, writeFileSync} from 'node:fs';
import {dirname, join} from 'node:path';
import {fileURLToPath} from 'node:url';
import {crc32, deflateSync} from 'node:zlib';
import {browser} from '../test/web/browser.mjs';

const WEB = join(dirname(fileURLToPath(import.meta.url)), '../web'), SIZE = 180, COLOURS = 64;

// Only the plate's own corners go: the ground's, and the water's at the bottom.
let svg = readFileSync(join(WEB, 'icon.svg'), 'utf8');
for (const [round, square] of [
  ['viewBox="0 0 100 100" width="100" height="100"', `viewBox="2 2 96 96" width="${SIZE}" height="${SIZE}"`],
  ['<rect x="2" y="2" width="96" height="96" rx="22"', '<rect x="2" y="2" width="96" height="96"'],
  ['V76A22 22 0 0 1 76 98H24A22 22 0 0 1 2 76Z', 'V98H2Z']]) {
  if (svg.split(round).length !== 2) throw new Error('icon.svg is drawn differently now: no ' + round);
  svg = svg.replace(round, square);
}

const b = await browser(), p = await b.page();
const px = await p.run(`(async()=>{const i=new Image();i.src='data:image/svg+xml,'+encodeURIComponent(${JSON.stringify(svg)});await i.decode();
  const c=document.createElement('canvas');c.width=c.height=${SIZE};const x=c.getContext('2d');x.drawImage(i,0,0);
  return Array.from(x.getImageData(0,0,${SIZE},${SIZE}).data)})()`);
await b.end();

const at = i => px.slice(i * 4, i * 4 + 3), count = new Map();
for (let i = 0; i < SIZE * SIZE; i++) {
  if (px[i * 4 + 3] !== 255) throw new Error('the plate leaves a gap at ' + i % SIZE + ', ' + Math.floor(i / SIZE));
  count.set(at(i).join(), (count.get(at(i).join()) || 0) + 1);
}
// The colours there are most of; every other pixel gets the one nearest to it.
const palette = [...count].sort((a, c) => c[1] - a[1] || (a[0] < c[0] ? -1 : 1)).slice(0, COLOURS).map(x => x[0].split(',').map(Number));
const nearest = new Map();
const index = c => {
  const k = c.join();
  if (!nearest.has(k)) {
    const far = palette.map(q => q.reduce((s, v, i) => s + (v - c[i]) ** 2, 0));
    nearest.set(k, far.indexOf(Math.min(...far)));
  }
  return nearest.get(k);
};
const rows = Buffer.alloc((SIZE + 1) * SIZE);
for (let i = 0; i < SIZE * SIZE; i++) rows[Math.floor(i / SIZE) * (SIZE + 1) + 1 + i % SIZE] = index(at(i));

const chunk = (type, data) => {
  const body = Buffer.concat([Buffer.from(type), data]), out = Buffer.alloc(body.length + 8);
  out.writeUInt32BE(data.length); body.copy(out, 4); out.writeUInt32BE(crc32(body), body.length + 4);
  return out;
};
const head = Buffer.alloc(13);
head.writeUInt32BE(SIZE, 0); head.writeUInt32BE(SIZE, 4); head.set([8, 3, 0, 0, 0], 8);
const png = Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', head), chunk('PLTE', Buffer.from(palette.flat())),
  chunk('IDAT', deflateSync(rows, {level: 9, memLevel: 9})), chunk('IEND', Buffer.alloc(0))]);
writeFileSync(join(WEB, 'touch-icon.png'), png);
console.log(`touch-icon.png: ${png.length} bytes, ${count.size} colours drawn as ${palette.length}`);
