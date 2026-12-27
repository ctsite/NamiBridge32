// SPDX-License-Identifier: GPL-3.0-or-later
//
// The board on the serial adapter: what it is, a copy of its flash, what is
// written, and what the firmware says when it starts. The chip's downloader
// is spoken to by Espressif's esptool-js, which this site has beside it.
//
// A plain adapter has no lines to the chip's reset and GPIO0. So the user
// puts the chip into its downloader and takes it out again, and this code
// never counts on a restart it asked for. The SLZB-MR5U needs no adapter: its
// ESP32-S3 has the USB port itself, and there the button does what the wire
// on GPIO0 does.

var LINE = {baudRate: 115200, bufferSize: 8192};

// What the page has words for (x.<code>). Known by its mark: the browser's
// own errors have a code as well.
function fault(code, data) {
  var e = new Error(code);
  e.known = true;
  e.code = code;
  e.data = data || {};
  return e;
}
function pause(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
function hex(b) { return Array.from(new Uint8Array(b), function (x) { return x.toString(16).padStart(2, '0'); }).join(''); }

// The chip tells the MD5 of what is in its flash, and browsers have none.
var TURNS = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];
var SINES = Array.from({length: 64}, function (_, i) { return Math.floor(Math.abs(Math.sin(i + 1)) * 4294967296) | 0; });
function md5(data) {
  var all = new Uint8Array((data.length + 72 >> 6) * 64), v = new DataView(all.buffer);
  var s = [0x67452301, 0xefcdab89 | 0, 0x98badcfe | 0, 0x10325476], i, at;
  all.set(data);
  all[data.length] = 128;
  v.setUint32(all.length - 8, data.length * 8, true);
  for (at = 0; at < all.length; at += 64) {
    var a = s[0], b = s[1], c = s[2], d = s[3];
    for (i = 0; i < 64; i++) {
      var r = i >> 4;
      var f = r === 0 ? b & c | ~b & d : r === 1 ? d & b | ~d & c : r === 2 ? b ^ c ^ d : c ^ (b | ~d);
      var word = v.getInt32(at + 4 * ((r === 0 ? i : r === 1 ? 5 * i + 1 : r === 2 ? 3 * i + 5 : 7 * i) & 15), true);
      var x = a + f + SINES[i] + word | 0, n = TURNS[r][i & 3];
      a = d;
      d = c;
      c = b;
      b = b + (x << n | x >>> 32 - n) | 0;
    }
    s = [s[0] + a | 0, s[1] + b | 0, s[2] + c | 0, s[3] + d | 0];
  }
  var out = new DataView(new ArrayBuffer(16));
  for (i = 0; i < 4; i++) out.setInt32(4 * i, s[i], true);
  return hex(out.buffer);
}

// The file that belongs to this very page, checked before a board is touched.
var coming = {};
function firmware(board) {
  var f = INSTALL.boards[board].factory;
  if (!coming[board]) {
    coming[board] = (async function () {
      var d = null;
      try {
        var r = await fetch('./firmware/' + f.file);
        if (r.ok) d = new Uint8Array(await r.arrayBuffer());
      } catch (e) { /* no network */ }
      if (!d) throw fault('download');
      if (d.length !== f.size || hex(await crypto.subtle.digest('SHA-256', d)) !== f.sha256) throw fault('damaged');
      return d;
    })();
    coming[board].catch(function () { coming[board] = null; });
  }
  return coming[board];
}

// Where each chip starts from, and its number in the head of an image.
var CHIPS = {'ESP32': {start: 0x1000, id: 0}, 'ESP32-S3': {start: 0, id: 9}};
// Whether a file is a copy of all that such a board has in its flash.
function copyOf(data, chip, size) {
  if (data.length !== size) throw fault('bkSize', {n: num(Math.round(data.length / 104857.6) / 10), want: size / (1 << 20)});
  var at = CHIPS[chip].start;
  if (data[at] !== 0xe9 || (data[at + 12] | data[at + 13] << 8) !== CHIPS[chip].id) throw fault('bkOther');
  return data;
}

class Loader {
  constructor(port, board) {
    var me = this;
    this.port = port;
    this.want = INSTALL.boards[board];
    this.gone = new Promise(function (_, no) { me.left = function (e) { if (e.target === port) no(fault('portGone')); }; });
    this.gone.catch(function () {});
    navigator.serial.addEventListener('disconnect', this.left);
  }
  during(work) { return Promise.race([work, this.gone]); }
  // What a call threw, as something the page has words for.
  why(e, code) {
    if (e.known) return e;
    console.warn(e);
    return this.port.connected === false ? fault('portGone') : fault(code, {why: String(e.message || e).slice(0, 120)});
  }
  // Which chip it is. Nothing is written.
  async look() {
    var me = this, lib;
    try { lib = await import(INSTALL.tool); } catch (e) { throw fault('download'); }
    this.transport = new lib.Transport(this.port, false);
    // One speed all the way: changing it closes the port, and jumper wires
    // are happier at this one.
    this.tool = new lib.ESPLoader({transport: this.transport, baudrate: LINE.baudRate, romBaudrate: LINE.baudRate,
      serialOptions: {bufferSize: LINE.bufferSize}, terminal: {clean: function () {}, write: function () {}, writeLine: function () {}}});
    // Before the library puts its program into a chip that can't be meant.
    var detect = this.tool.detectChip.bind(this.tool), rev = null;
    this.tool.detectChip = async function (mode, tries) {
      await detect(mode, tries);
      if (me.tool.chip.CHIP_NAME !== me.want.chip) throw fault('wrongChip', {chip: me.tool.chip.CHIP_NAME, want: me.want.chip});
      if (me.want.chip === 'ESP32-S3') {
        // esptool-js 0.7.1 asks an S3 for its revision where an ESP32 has it,
        // several times on its way, and the chip crashes over that address.
        me.tool.chip.getChipRevision = async function (t) { return 100 * await this.getMajorChipVersion(t) + await this.getMinorChipVersion(t); };
      }
      rev = await me.tool.chip.getChipRevision(me.tool);
      if (me.want.chip === 'ESP32-S3') rev /= 100;
      if (rev * 100 < me.want.min_rev) throw fault('oldChip', {n: rev, want: Math.floor(me.want.min_rev / 100)});
    };
    try {
      await this.during(this.tool.main());
    } catch (e) {
      if (e.known) throw e;
      if (e instanceof lib.UnexpectedChipIdError || e instanceof lib.UnexpectedChipMagicError) throw fault('otherChip');
      throw this.port.readable ? this.why(e, rev === null ? 'noBoard' : 'stopped') : fault(this.port.connected === false ? 'portGone' : 'portBusy');
    }
    var m = /^(\d+)(KB|MB)$/.exec(await this.during(this.tool.detectFlashSize()).catch(function (e) { if (e.known) throw e; return ''; }) || '');
    if (!m) throw fault('noFlash');
    this.flash = m[1] * (m[2] === 'MB' ? 1 << 20 : 1024);
    if (this.flash < this.want.min_flash) throw fault('smallFlash', {n: this.flash / (1 << 20), want: this.want.min_flash / (1 << 20)});
    var mac = await this.during(this.tool.chip.readMac(this.tool)).catch(function () { return ''; });
    return {rev: rev, flash: this.flash / (1 << 20), id: mac.replaceAll(':', '').slice(-4).toUpperCase(), ours: await this.ours()};
  }
  // A piece of its flash. The chip sends the MD5 behind it.
  async piece(at, n, say) {
    var part = await this.during(this.tool.readFlash(at, n, say || function () {}));
    if (part.length !== n || hex(await this.during(this.transport.read(3000))) !== md5(part)) throw new Error('MD5 at ' + at);
    return part;
  }
  // Whether NamiBridge32 is on it, in one of the slots of our own table: the
  // project's name in the description of an app. Asked only where a copy has
  // to come before the first installation.
  async ours() {
    if (!this.want.usb) return false;
    try {
      for (var at of [0x20000, 0x420000]) {
        if (new TextDecoder().decode((await this.piece(at, 4096)).subarray(80, 92)) === 'namibridge32') return true;
      }
    } catch (e) { throw this.why(e, 'stopped'); }
    return false;
  }
  // All of its flash.
  async copy(say) {
    var all = new Uint8Array(this.flash), step = 0x10000;
    try {
      for (var at = 0; at < all.length; at += step) {
        var from = at;
        all.set(await this.piece(at, step, function (_, n) { say((from + n) / all.length); }), at);
      }
    } catch (e) { throw this.why(e, 'copy'); }
    return all;
  }
  // Erases everything, writes from the start of the flash, and has the chip
  // read it back. say(stage, part of it)
  async write(image, say) {
    try {
      say('erase', 0);
      await this.during(this.tool.eraseFlash());
      say('write', 0);
      await this.during(this.tool.writeFlash({fileArray: [{data: image, address: 0}], flashMode: 'keep', flashFreq: 'keep', flashSize: 'keep',
        eraseAll: false, compress: true, calculateMD5Hash: md5, reportProgress: function (_, n, all) { say(n < all ? 'write' : 'verify', n / all); }}));
    } catch (e) { throw /MD5/.test(e.message) ? fault('verify') : this.why(e, 'write'); }
  }
  // Lets go of the port. An adapter that has the lines to it restarts the
  // board, and with the others nothing happens.
  async close(restart) {
    var me = this;
    // The library sends a block again when no answer came, also long after
    // the adapter was pulled out: into the next try, on the same port.
    if (this.transport) this.transport.write = async function () { throw new Error('closed'); };
    var own = async function () {
      if (restart) {
        await me.transport.setRTS(true);
        await pause(100);
        await me.tool.after();
      }
      await me.transport.disconnect();
    };
    if (this.transport) await Promise.race([own().catch(function (e) { console.warn(e); }), pause(3000)]);
    navigator.serial.removeEventListener('disconnect', this.left);
    this.transport = null;
  }
}

// What a line of the board's says, or null. The chip itself writes the first
// one, the firmware's log the others.
var SAYS = [
  [/boot:0x\w+ \((?:DOWNLOAD|UART\d?_BOOT)|wait\w* (for|uart\d) download/, function () { return {held: true}; }],
  [/NamiBridge32 (\d[\w.-]*) on /, function (m) { return {version: m[1]}; }],
  [/Setup hotspot (NamiBridge32-\w+) is on/, function (m) { return {hotspot: m[1]}; }],
  [/[Aa]ddress ((?:10|192\.168|172\.(?:1[6-9]|2\d|3[01]))(?:\.\d{1,3}){2,3})\b/, function (m) { return /^\d+(\.\d+){3}$/.test(m[1]) ? {ip: m[1]} : null; }]
];
function meaning(line) {
  for (var i = 0; i < SAYS.length; i++) {
    var m = SAYS[i][0].exec(line);
    if (m) return SAYS[i][1](m);
  }
  return null;
}

// Listens to the board while it is switched off and on. heard(what) gets
// what meaning() makes of its lines, and {gone: true or false} when the
// adapter is pulled out or comes back.
class Ear {
  constructor(port, heard) {
    var me = this;
    this.port = port;
    this.heard = heard;
    // A chip with USB of its own is gone and back within a moment when it
    // starts anew, before the end of the old stream was seen.
    this.back = function (e) { me.port = e.target; if (me.on) me.again = true; else me.open(); };
    navigator.serial.addEventListener('connect', this.back);
  }
  async open() {
    var text = '', utf8 = new TextDecoder();
    if (this.shut || this.on) return;
    this.on = true;
    try {
      if (!this.port.readable) await this.port.open(LINE);
      this.heard({gone: false});
    } catch (e) { /* told below */ }
    // Without power the board pulls the line low, which ends the stream as a
    // break. The port stays open then and has a new one.
    while (!this.shut && this.port.readable) {
      this.reader = this.port.readable.getReader();
      try {
        for (;;) {
          var got = await this.reader.read();
          if (got.done) break;
          text += utf8.decode(got.value, {stream: true});
          var lines = text.split(/[\r\n]+/);
          text = lines.pop().slice(-400);
          lines.map(meaning).filter(Boolean).forEach(this.heard);
        }
      } catch (e) { /* a break, or unplugged */ }
      this.reader.releaseLock();
      if (!this.shut) await pause(20);
    }
    this.on = false;
    if (this.again && !this.shut) { this.again = false; return this.open(); }
    if (!this.shut) this.heard({gone: true});
  }
  async close() {
    this.shut = true;
    navigator.serial.removeEventListener('connect', this.back);
    try {
      if (this.on && this.reader) await this.reader.cancel();
      for (var i = 0; this.on && i < 20; i++) await pause(20);
      await this.port.close();
    } catch (e) { /* unplugged */ }
  }
}
