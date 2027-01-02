#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Bundle the web UI into one gzipped HTML file.

    python3 tools/build_web.py [--out DIR] [--i18n DIR] [--langs CODES] [--default-lang CODE] [--without PART] [--limit KB] [--warn-size] [--quick]

Reads web/src/ and the language data in i18n/ (the registry languages.json
and the string tables ui/<code>.json, through tools/i18n.py), inlines the
CSS, the JavaScript, every language's strings and what the page needs from
the registry into one HTML file, and writes DIR/index.html and
DIR/index.html.gz (default DIR: web/dist/). --langs builds in only the
listed languages, and --default-lang picks the one the page falls back to.
The build fails when the language data is inconsistent, a script uses a
key no table has, a key is used by no script, or the gzipped page is
larger than --limit, 160 KB unless told (only a warning with --warn-size,
which tools/i18n.py selftest uses).

Standard library only, so the firmware build needs nothing beyond the Python
that ESP-IDF already provides. With Node.js the page gets a seventh smaller:
terser and zopfli are fetched once, compared with a checksum that is written
down here, and kept in the build directory's downloads/. --quick leaves
zopfli out, for the mock. Works from any working directory and writes nothing
else outside DIR.
"""

import argparse
import base64
import gzip
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.request
import zlib
from pathlib import Path

# The shared language module; no bytecode cache in the source tree.
sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import i18n  # noqa: E402

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "web" / "src"
DEFAULT_OUT = ROOT / "web" / "dist"

# KB gzipped: the page is sent from flash, so its size costs no RAM, only flash
# and load time over the setup hotspot. A board of 4 MB has the room for that
# since it has two slots, and one with more flash may have a larger page
# (--limit).
LIMIT = 160
# Concatenated in this order inside one function scope.
JS_FILES = ("core.js", "views.js", "setup.js", "settings.js", "devices.js", "triggers.js", "map.js", "bridge.js",
            "time.js", "move.js", "around.js", "keys.js",
            "topics.js", "tuya.js", "updates.js", "yeelight.js", "circuits.js", "restarts.js", "mqttlog.js", "ha.js", "usage.js", "relay.js", "wake.js", "repeater.js", "thread.js", "home.js",
            "homescreen.js", "main.js")
# What some boards can't do, and their page leaves out: the script and the
# prefix of its strings. Other scripts ask can('move') before they use it.
PARTS = {"move": ("move.js", "mv."), "around": ("around.js", "ar."), "keys": ("keys.js", "ky."),
         "topics": ("topics.js", "tp."), "tuya": ("tuya.js", "tu."), "updates": ("updates.js", "up."),
         "yeelight": ("yeelight.js", "yl."), "restarts": ("restarts.js", "rs."),
         "mqttlog": ("mqttlog.js", "ml."), "circuits": ("circuits.js", "ci."), "ha": ("ha.js", "ha."),
         "usage": ("usage.js", "us."), "relay": ("relay.js", "wp."), "wake": ("wake.js", "wk."),
         "repeater": ("repeater.js", "rp."), "thread": ("thread.js", "th."),
         "home": ("home.js", "hm.")}

# String lookups: t('key'), T(), tl(); tn('key', n) / Tn(), which pick
# key0 (when present) or the plural form's key (key1, keyN, keyFew...) by
# count; and te('prefix.', code), a family of keys chosen by a code the
# bridge reports.
LOOKUP = re.compile(r"\b(t|T|tl|tn|Tn|te)\(")
LITERAL = re.compile(r"'((?:[^'\\\n]|\\.)*)'")
# 'rr.' + code anywhere: a family of keys chosen at run time.
FAMILY = re.compile(r"'([a-z][A-Za-z0-9]*\.)'\s*\+")
# Keys handed to helpers (steps('pairSteps'), ago('srcApp', s)) count as
# used, with the suffixes those helpers add.
SUFFIXES = ("", "0", "S", "M", "H") + tuple(i18n.PLURAL_SUFFIX.values())


class BuildError(Exception):
    pass


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


# Archive at npm, its SHA-512, and the files of it that tools/shrink_page.mjs runs.
NPM = "https://registry.npmjs.org/"
TOOLS = {
    "terser": ("terser/-/terser-5.51.4.tgz", "VPi1CkDvCWLGUVIToctNBG+NdHbSXwOPjHJnQ3pdB0XknaldnI76wSkAFOGxV2ZdkzOP5d6gpQ5c58XvDghRvw==",
               ("bundle.min.js",)),
    "zopfli": ("@gfx/zopfli/-/zopfli-1.0.15.tgz", "7mBgpi7UD82fsff5ThQKet0uBTl4BYerQuc+/qA1ELTwWEiIedRTcD3JgiUu9wwZ2kytW8JOb165rSdAt8PfcQ==",
               ("index.js", "libzopfli.js", "libzopfli-wasm.json")),
}
DOWNLOADS = Path(os.environ.get("NB_BUILD_ROOT", Path.home() / "esp/build/namibridge32")) / "downloads"


def tool_files(name):
    """What Node.js runs, out of the pinned archive."""
    path, sha512, files = TOOLS[name]
    at = DOWNLOADS / path.rsplit("/", 1)[1]
    data = at.read_bytes() if at.exists() else None
    if data is None:
        with urllib.request.urlopen(NPM + path, timeout=60) as r:
            data = r.read()
    if base64.b64encode(hashlib.sha512(data).digest()).decode() != sha512:
        raise BuildError("%s isn't the pinned one%s" % (at.name, "; delete %s" % at if at.exists() else ""))
    if not at.exists():
        at.parent.mkdir(parents=True, exist_ok=True)
        part = at.with_name("%s.%d" % (at.name, os.getpid()))   # several builds may run at once
        part.write_bytes(data)
        os.replace(str(part), str(at))
    with tarfile.open(fileobj=io.BytesIO(data)) as z:
        return {n: z.extractfile("package/dist/" + n).read().decode("utf-8") for n in files}


def shrink(name, text):
    """What the tool makes of it, or None without Node.js or a way to fetch it:
    the page is larger then, and that is all."""
    node = shutil.which("node")
    try:
        if not node:
            raise OSError("Node.js isn't installed")
        files = tool_files(name)
    except (OSError, tarfile.TarError) as e:
        if os.environ.get("NB_SMALL_PAGE") == "required":
            raise BuildError("%s: %s" % (name, e))    # a release isn't made with the larger one
        print("build_web: warning: a larger page, without %s: %s" % (name, e), file=sys.stderr)
        return None
    r = subprocess.run([node, str(ROOT / "tools/shrink_page.mjs")], input=json.dumps({"tool": name, "files": files, "text": text}),
                       capture_output=True, text=True, encoding="utf-8")
    if r.returncode or not r.stdout:
        raise BuildError("%s:\n  %s" % (name, r.stderr.strip()[-900:]))
    return r.stdout


def minify_css(css):
    css = re.sub(r"/\*.*?\*/", "", css, flags=re.S)
    css = re.sub(r"\s+", " ", css)
    css = re.sub(r"\s*([{};,>])\s*", r"\1", css)
    css = re.sub(r":\s+", ":", css)
    return css.replace(";}", "}").strip()


def minify_js(name, src):
    """Drop indentation, blank lines and whole-line comments, nothing else.

    Lines stay separate, so automatic semicolon insertion is unaffected, and
    nothing inside a line is touched, so strings such as "http://" are safe.
    Multi-line template literals would be changed by this, so they are
    rejected.
    """
    out = []
    in_comment = False
    for n, line in enumerate(src.splitlines(), 1):
        s = line.strip()
        if in_comment:
            if "*/" in s:
                if not s.endswith("*/"):
                    raise BuildError("%s:%d: code after a block comment" % (name, n))
                in_comment = False
            continue
        if not s or s.startswith("//"):
            continue
        if s.startswith("/*"):
            if "*/" in s[2:]:
                if not s.endswith("*/"):
                    raise BuildError("%s:%d: code after a block comment" % (name, n))
            else:
                in_comment = True
            continue
        if len(re.findall(r"(?<!\\)`", s)) % 2:
            raise BuildError("%s:%d: multi-line template literal" % (name, n))
        if re.search(r"</script", s, re.I):
            raise BuildError("%s:%d: '</script' inside the script" % (name, n))
        out.append(s)
    return "\n".join(out)


def first_arg(src, i):
    """The text of a call's first argument, from just after its '('."""
    depth, j, quote = 0, i, None
    while j < len(src):
        c = src[j]
        if quote:
            if c == "\\":
                j += 2
                continue
            if c == quote:
                quote = None
        elif c in "'\"`":
            quote = c
        elif c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                break
            depth -= 1
        elif c == "," and depth == 0:
            break
        j += 1
    return src[i:j]


def lookup_keys(arg):
    """The literals of a lookup's first argument that name keys: the whole
    argument or a branch of ?:, as (literal, is_prefix). Comparison
    operands, defaults after ||, and everything after a prefix's '+' are
    not keys."""
    out = []
    for m in LITERAL.finditer(arg):
        before = arg[:m.start()].rstrip()
        after = arg[m.end():].lstrip()
        if any(p for _, p in out):
            break
        if re.search(r"(===|!==|==|!=|\|\||&&|\+|\()$", before) or re.match(r"(===|!==|==|!=)", after):
            continue
        out.append((m.group(1), after.startswith("+")))
    return out


def used_keys(sources, table):
    """The keys the scripts ask for, and what is wrong with their asking."""
    used, errors = set(), []
    for name, src in sources:
        for m in LOOKUP.finditer(src):
            plural = m.group(1) in ("tn", "Tn")
            for key, prefix in lookup_keys(first_arg(src, m.end())):
                prefix = prefix or m.group(1) == "te"
                if prefix:
                    hits = [k for k in table if k.startswith(key)]
                    if not hits:
                        errors.append("%s: no key starts with %r" % (name, key))
                    used.update(hits)
                elif plural:
                    if key + "N" not in table:
                        errors.append("%s: missing key %sN" % (name, key))
                    used.update(k for k in [key + "0"] + [key + s for s in i18n.PLURAL_SUFFIX.values()]
                                if k in table)
                elif key in table:
                    used.add(key)
                else:
                    errors.append("%s: missing key %s" % (name, key))
        for m in FAMILY.finditer(src):
            used.update(k for k in table if k.startswith(m.group(1)))
        for m in LITERAL.finditer(src):
            used.update(k for k in (m.group(1) + s for s in SUFFIXES) if k in table)
    return used, errors


def check_keys(sources, table):
    """Every key a script asks for exists, and every key is asked for."""
    used, errors = used_keys(sources, table)
    for key in sorted(set(table) - used):
        errors.append("key %s is not used by any script" % key)
    # A trigger puts the names of a reading's two states together.
    states = re.search(r"var STATES = \{(.*?)\};", "".join(src for _, src in sources), re.S)
    for name, *two in re.findall(r"(\w+): \[(\d), (\d)\]", states.group(1) if states else ""):
        for key in (p + name + v for p in ("bs.", "be.", "bi.", "bt.", "bc.") for v in two):
            if key not in table:
                errors.append("key %s is missing, STATES has %s" % (key, name))
    return errors


def check_names(sources):
    """The scripts share one scope: a function defined twice silently
    replaces the first."""
    seen, errors = {}, []
    for name, src in sources:
        for m in re.finditer(r"^(?:function (\w+)\(|([VAI]|ENTER|LEAVE|POLL|SHEETS|AFTER)\.(\w+) = )", src, re.M):
            key = m.group(1) or m.group(2) + "." + m.group(3)
            if key in seen:
                errors.append("%s: %s is already defined in %s" % (name, key, seen[key]))
            seen[key] = name
    return errors


def js_literal(value, sort_keys=True):
    text = json.dumps(value, ensure_ascii=False, separators=(",", ":"), sort_keys=sort_keys)
    # Safe inside <script>, and in engines older than ES2019.
    return (text.replace("<", "\\u003c")
                .replace("\u2028", "\\u2028")
                .replace("\u2029", "\\u2029"))


def js_literal_ordered(value):
    return js_literal(value, sort_keys=False)


def subset(reg, strings, langs=None, default=None):
    """Keep only some languages, in the registry's (menu) order.

    Every table was checked against the others already, so any of them can
    be the page's default. The default is `default`, else the registry's
    when it is kept, else the first one listed.
    """
    codes = [lang["code"] for lang in reg["languages"]]
    langs = [c for c in (langs or []) if c] or codes
    unknown = [c for c in langs if c not in codes]
    if unknown:
        raise BuildError("--langs: %s not in languages.json (%s)" % (", ".join(unknown), ", ".join(codes)))
    if default and default not in langs:
        raise BuildError("--default-lang: %s is not one of the languages built in" % default)
    default = default or (reg["default"] if reg["default"] in langs else langs[0])
    keep = [lang for lang in reg["languages"] if lang["code"] in langs]
    reg = dict(reg, languages=keep, default=default, by_code={lang["code"]: lang for lang in keep})
    return reg, {c: strings[c] for c in langs}


def build(i18n_dir=i18n.I18N_DIR, langs=None, default_lang=None, without=(), quick=False):
    try:
        reg = i18n.load_registry(i18n_dir)
        strings = i18n.load_ui(reg, i18n_dir)
    except i18n.I18nError as e:
        raise BuildError("language data:\n  %s" % e)
    # Keys are checked against the registry's default table, which every
    # other table matches, before languages are left out.
    keys_table = strings[reg["default"]]
    reg, strings = subset(reg, strings, langs, default_lang)
    default = reg["default"]
    template = read(SRC / "index.html")
    css = read(SRC / "style.css")
    if css.count("/*@FONTS@*/") != 1:
        raise BuildError("style.css must contain /*@FONTS@*/ exactly once")
    css = minify_css(css.replace("/*@FONTS@*/", i18n.font_css(reg)))

    sources = [(name, read(SRC / name)) for name in JS_FILES]
    errors = check_keys(sources, keys_table) + check_names(sources)
    if errors:
        raise BuildError("string keys (the default table in i18n/ui/):\n  %s" % "\n  ".join(errors))
    for script, prefix in (PARTS[w] for w in without):
        sources = [x for x in sources if x[0] != script]
        strings = {c: {k: v for k, v in table.items() if not k.startswith(prefix)} for c, table in strings.items()}
    parts = [minify_js(name, src) for name, src in sources]
    js = page_script(reg, strings, parts)
    check_script(js)
    js = shrink("terser", js) or js

    html = re.sub(r">\s+<", "><", template.strip())
    if html.count('<html lang="@LANG@">') != 1:
        raise BuildError('index.html must contain <html lang="@LANG@"> exactly once')
    html = html.replace('<html lang="@LANG@">', '<html lang="%s">' % reg["by_code"][default]["html"])
    for marker, body in (("@ICON@", icon(read(SRC.parent / "icon.svg"))), ("@TOUCH@", touch_icon()), ("/*@CSS@*/", css), ("/*@JS@*/", js)):
        if html.count(marker) != 1:
            raise BuildError("index.html must contain %s exactly once" % marker)
        html = html.replace(marker, body)
    raw = html.encode("utf-8")
    return raw, pack(raw, quick)


def pack(raw, quick=False):
    """The page gzipped, a kilobyte smaller than gzip.compress() makes it:
    each part begins a block, with codes of its own, and memLevel says how
    many more there are."""
    cuts = sorted(x for x in (raw.find(b) for b in (b"<style", b"</style>", b"<script")) if x > 0)
    best = None
    for level in range(5, 10):
        deflate = zlib.compressobj(9, zlib.DEFLATED, 31, level)
        out = b"".join(deflate.compress(raw[a:b]) + deflate.flush(zlib.Z_BLOCK) for a, b in zip([0] + cuts, cuts + [len(raw)]))
        out += deflate.flush()
        best = out if best is None or len(out) < len(best) else best
    small = None if quick else shrink("zopfli", raw.decode("utf-8"))
    if small:
        best = min(best, base64.b64decode(small), key=len)
    if gzip.decompress(best) != raw:
        raise BuildError("the page doesn't come out of its gzip as it went in")
    return best


def js_tables(strings):
    """The string tables with every key written once, which leaves a twentieth
    of the packed page out: {language: {key: text}} is made when it opens."""
    keys = sorted(set().union(*strings.values()))
    return ("function(k,t){for(var l in t)t[l]=k.reduce(function(o,x,i){if(t[l][i]!==0)o[x]=t[l][i];return o},{});return t}"
            "(%s.split(' '),%s)" % (js_literal(" ".join(keys)),
                                    js_literal({c: [t.get(k, 0) for k in keys] for c, t in strings.items()})))


def page_script(reg, strings, parts):
    """The page's one script, from the registry's part the page needs, the
    tables and the minified sources. Object keys keep the registry's order,
    which is the language menu's order."""
    head = ("var LANG_DEFAULT=%s,LANGS=%s,DETECT=%s,TEXT_SCRIPTS=%s,I18N=%s;"
            % (js_literal(reg["default"]), js_literal_ordered(i18n.page_languages(reg)),
               js_literal(i18n.detect_table(reg)), js_literal(i18n.text_scripts(reg)),
               js_tables(strings)))
    return "(function(){\"use strict\";\n" + head + "\n" + "\n".join(parts) + "\n})();"


def check_script(js):
    """A page that doesn't parse shows nothing at all, and with it the bridge
    can't be updated from its page. Only where Node.js is installed."""
    node = shutil.which("node")
    if not node:
        return
    r = subprocess.run([node, "--check", "-"], input=js, capture_output=True, text=True, encoding="utf-8")
    if r.returncode:
        raise BuildError("the page's script doesn't parse:\n  %s" % "\n  ".join(x[:200] for x in r.stderr.strip().splitlines() if x.strip() and not x.startswith("    at "))[:900])


def icon(svg):
    """web/icon.svg as the page's own icon, in the page itself."""
    svg = re.sub(r">\s+<", "><", re.sub(r"<!--.*?-->", "", svg, flags=re.S)).strip().replace('"', "'")
    return "data:image/svg+xml," + svg.replace("%", "%25").replace("#", "%23").replace("<", "%3C").replace(">", "%3E")


def touch_icon():
    """The same for a phone's home screen, drawn by tools/touch_icon.mjs:
    phones take no SVG there."""
    return "data:image/png;base64," + base64.b64encode((SRC.parent / "touch-icon.png").read_bytes()).decode("ascii")


def write_if_changed(path, data):
    if path.exists() and path.read_bytes() == data:
        return
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_bytes(data)
    os.replace(str(tmp), str(path))


def main(argv=None):
    ap = argparse.ArgumentParser(description="Bundle the web UI into one gzipped HTML file.")
    ap.add_argument("--out", default=str(DEFAULT_OUT),
                    help="output directory (default: web/dist)")
    ap.add_argument("--i18n", default=str(i18n.I18N_DIR),
                    help="language data directory (default: i18n)")
    ap.add_argument("--langs", default="",
                    help="comma- or space-separated language codes to build in (default: all)")
    ap.add_argument("--default-lang", default="",
                    help="the language the page falls back to (default: the registry's, if built in)")
    ap.add_argument("--without", action="append", default=[], choices=sorted(PARTS),
                    help="leave out what the board can't do")
    ap.add_argument("--limit", type=int, default=LIMIT, metavar="KB",
                    help="how large the gzipped page may be (default: %d)" % LIMIT)
    ap.add_argument("--warn-size", action="store_true",
                    help="only warn when the page is over the budget")
    ap.add_argument("--quick", action="store_true",
                    help="don't take the time for the smallest gzip")
    args = ap.parse_args(argv)
    try:
        raw, packed = build(Path(args.i18n), re.split(r"[\s,]+", args.langs.strip()) if args.langs.strip() else None,
                            args.default_lang or None, args.without, args.quick)
    except (BuildError, OSError) as e:
        print("build_web: error: %s" % e, file=sys.stderr)
        return 1
    limit = args.limit << 10
    print("build_web: index.html %d bytes, gzip %d bytes (%.1f%% of %d)"
          % (len(raw), len(packed), 100.0 * len(packed) / limit, limit))
    if len(packed) > limit:
        print("build_web: %s: the gzipped page is over the %d byte budget"
              % ("warning" if args.warn_size else "error", limit), file=sys.stderr)
        if not args.warn_size:
            return 1
    out = Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    write_if_changed(out / "index.html", raw)
    write_if_changed(out / "index.html.gz", packed)
    return 0


if __name__ == "__main__":
    sys.exit(main())
