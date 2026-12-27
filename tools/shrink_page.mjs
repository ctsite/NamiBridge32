// SPDX-License-Identifier: GPL-3.0-or-later
//
// Two tools of others for tools/build_web.py, which hands over their source
// from archives it has checked, so nothing is installed and nothing unpacked:
//
//   {"tool": "terser", "files": {…}, "text": script}   short names inside the
//       page's one function, and no spaces. Nothing is written differently
//       otherwise (compress is off): some 600 bytes aren't worth a script that
//       says something else than its source.
//   {"tool": "zopfli", "files": {…}, "text": page}     a gzip that takes long
//       to make and is read like any other, in base64
//
// as JSON on stdin; the result goes to stdout.
import {readFileSync} from 'node:fs';

const {tool, files, text} = JSON.parse(readFileSync(0, 'utf8'));
const others = {
  '@jridgewell/source-map': {},         // for maps, which nobody asks for
  'base64-js': {toByteArray: s => new Uint8Array(Buffer.from(s, 'base64'))}
};
const loaded = {};
function load(name) {
  if (name in others) return others[name];
  const file = ['', '.js', '.json'].map(end => name.replace(/^\.\//, '') + end).find(f => f in files);
  if (!file) throw new Error(tool + ' asks for ' + name);
  if (file.endsWith('.json')) return JSON.parse(files[file]);
  if (!loaded[file]) {
    const module = loaded[file] = {exports: {}};
    new Function('module', 'exports', 'require', '__dirname', '__filename', files[file])(module, module.exports, load, '/', '/' + file);
  }
  return loaded[file].exports;
}

if (tool === 'terser') {
  const r = await load('bundle.min.js').minify(text, {ecma: 5, compress: false, mangle: true, format: {comments: false}});
  process.stdout.write(r.code);
} else {
  const out = await load('index.js').gzipAsync(Buffer.from(text), {numiterations: 15});
  process.stdout.write(Buffer.from(out).toString('base64'));
}
