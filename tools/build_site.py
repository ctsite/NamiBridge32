#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build the project's website from i18n/site.json (standard library only).

  python3 tools/build_site.py
      Write the committed pages in site/ again: index.html and
      privacy/index.html, the same in zh-TW/, sitemap.xml and robots.txt.
  python3 tools/build_site.py --check
      Fail if they are out of date.
  python3 tools/build_site.py --out _site [--version 1.2.3] [--beta 1.3.0-beta.1]
      Write what is deployed: the pages, saying which release there is, and the
      files they need. What is in _site/firmware/ and _site/install/ already
      stays: the web installer of a release (tools/build_installer.py) goes
      there first. Without one, install/ says that there is none yet. demo/
      is written by tools/build_demo.py.

All text is in i18n/site.json, with the same keys in every language. In it
`code`, *what the bridge's page says*, **bold** and [text](address) are the only
markup, {name} is a value, {ui:key} what the bridge's page calls something,
{home:name} a name in the demo's home, and \\n in a headline is where it breaks. The
drawings are site/parts/hero.svg and path.svg; styles and scripts are edited in
site/assets/. The film is in site/assets/film/, and its section is left out as
long as it isn't.
Headlines are set in a font that has only the characters of
site/assets/font/chars.txt: tools/site_images.mjs --font fetches another.
"""
import argparse
import hashlib
import html
import json
import re
import shutil
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SITE = ROOT / "site"
BASE = "https://namibridge32.ctsite.cc/"
REPO = "https://github.com/ctsite/NamiBridge32"
REPO_NAME = REPO.split("github.com/")[1]
# GitHub's mark, as its own site has it.
GH_MARK = ('<svg viewBox="0 0 24 24" width="26" height="26" aria-hidden="true"><path fill="currentColor" d="M10.226 17.284c-2.965-.36-5.054-2.493-5.054-5.256 0-1.123.404-2.336 1.078-3.144-.292-.741-.247'
           '-2.314.09-2.965.898-.112 2.111.36 2.83 1.01.853-.269 1.752-.404 2.853-.404 1.1 0 1.999.135 2.807.382.696-.629 1.932-1.1 2.83-.988.315.606.36 2.179.067 2.942.72.854 1.101 2 1.101 3.167 0 2.763-2.089 4.852-5.098 '
           '5.234.763.494 1.28 1.572 1.28 2.807v2.336c0 .674.561 1.056 1.235.786 4.066-1.55 7.255-5.615 7.255-10.646C23.5 6.188 18.334 1 11.978 1 5.62 1 .5 6.188.5 12.545c0 4.986 3.167 9.12 7.435 10.669.606.225 1.19-.18 '
           '1.19-.786V20.63a2.9 2.9 0 0 1-1.078.224c-1.483 0-2.359-.808-2.987-2.313-.247-.607-.517-.966-1.034-1.033-.27-.023-.359-.135-.359-.27 0-.27.45-.471.898-.471.652 0 1.213.404 1.797 1.235.45.651.921.943 1.483.943'
           '.561 0 .92-.202 1.437-.719.382-.381.674-.718.944-.943"/></svg>')
# Google Analytics for this site alone, asked about first (assets/analytics.js).
# Every page shows it, so it is no secret; "" builds the site without it.
GA_ID = "G-4CPXP3PELD"
BOBA, PAYPAL = "https://tasict.bobaboba.me", "https://paypal.me/tasict"
PLAY = '<svg viewBox="0 0 20 20" width="22" height="22" aria-hidden="true"><path fill="currentColor" d="M6 3.6v12.8L16.5 10z"/></svg>'
# The film, in site/assets/film/: for a language <name>-16x9.mp4 and, for
# phones, <name>-4x5.mp4, each with its first picture as a .jpg of the same
# name. <name> is the language's code in the texts or its folder, zh-Hant or
# zh-TW. FILM_DATE is when it came out, for search engines, with time and zone
# as in 2027-01-01T12:00:00+08:00.
FILM_SHAPES = ("16x9", "4x5")
FILM_DATE = "2026-12-31T21:30:00+08:00"


def languages():
    """Code in the texts, folder, html lang, hreflang and what browsers call it,
    the default first. The default is at the top, any other in the folder that
    its hreflang names, which is its html lang without the script."""
    d = json.loads((ROOT / "i18n/languages.json").read_text("utf8"))
    out = []
    for x in sorted(d["languages"], key=lambda x: x["code"] != d["default"]):
        short = re.sub(r"-[A-Z][a-z]{3}\b", "", x["html"])
        out.append((x["code"], "" if x["code"] == d["default"] else short + "/", x["html"], short, sorted({short.lower(), *x.get("match", [])})))
    return out


LANGS = languages()
NOT_DEPLOYED = {"chars.txt", ".DS_Store"}
STAND_IN = "<!-- In the place of the installer: tools/build_site.py -->"


class Failed(Exception):
    pass


def esc(s):
    return html.escape(s, quote=True)


def words(s):
    """Text on the page: names with a hyphen in them stay on one line."""
    return re.sub(r"Wi-Fi|USB-C|ZB-GW03|SLZB-MR5U|ZBBridge-P|zigbee-herdsman-converters", r'<span class="nb">\g<0></span>', esc(s))


def stamp(name):
    """An asset's name with its content's hash, so that no new page is shown
    with an older copy that a browser kept."""
    return f"assets/{name}?v={hashlib.sha256((SITE / 'assets' / name).read_bytes()).hexdigest()[:10]}"


def jpeg_size(f):
    """Width and height of a JPEG."""
    b, i = f.read_bytes(), 2
    while i + 9 < len(b) and b[i] == 0xFF:
        if 0xC0 <= b[i + 1] <= 0xCF and b[i + 1] not in (0xC4, 0xC8, 0xCC):
            return int.from_bytes(b[i + 7:i + 9], "big"), int.from_bytes(b[i + 5:i + 7], "big")
        i += 2 + int.from_bytes(b[i + 2:i + 4], "big")
    raise Failed(f"{f.name} is no JPEG")


def mp4_seconds(f):
    """How long an MP4 plays, from its movie header."""
    try:
        return movie_seconds(f)
    except (struct.error, IndexError):
        raise Failed(f"{f.name} is cut short") from None


def movie_seconds(f):
    with f.open("rb") as h:
        def boxes(end):
            while h.tell() + 8 <= end:
                at = h.tell()
                n, kind = struct.unpack(">I4s", h.read(8))
                n = struct.unpack(">Q", h.read(8))[0] if n == 1 else n or end - at
                if n < 8:
                    return
                yield kind, at + n
                h.seek(at + n)
        for kind, end in boxes(f.stat().st_size):
            if kind == b"moov":
                for inner, _ in boxes(end):
                    if inner == b"mvhd":
                        wide = h.read(4)[0] == 1
                        h.read(16 if wide else 8)
                        scale, long = struct.unpack(">IQ" if wide else ">II", h.read(12 if wide else 8))
                        if scale:
                            return round(long / scale)
    raise Failed(f"{f.name} doesn't say how long it plays")


def film_of(lang):
    """The film in a language, or else in the default one: whose it is, how
    long it plays and, for each shape, the video, its first picture and that
    one's size. None as long as there is no film."""
    for code, _, tag, short, _ in (lang, LANGS[0]):
        for name in (code, short):
            files = {shape: [SITE / f"assets/film/{name}-{shape}.{ext}" for ext in ("mp4", "jpg")] for shape in FILM_SHAPES}
            if all(f.is_file() for pair in files.values() for f in pair):
                return {"lang": tag, "seconds": mp4_seconds(files["16x9"][0]),
                        **{shape: (f"film/{video.name}", f"film/{still.name}", *jpeg_size(still)) for shape, (video, still) in files.items()}}
    return None


def same(a, b, at):
    """Every language says the same things, in the same places."""
    if type(a) is not type(b):
        raise Failed(f"i18n/site.json: {at} differs in kind between the languages")
    if isinstance(a, dict):
        if set(a) != set(b):
            raise Failed(f"i18n/site.json: {at} has {', '.join(sorted(set(a) ^ set(b)))} in one language only")
        for k in a:
            same(a[k], b[k], f"{at}.{k}")
    elif isinstance(a, list):
        if len(a) != len(b):
            raise Failed(f"i18n/site.json: {at} has {len(a)} and {len(b)} entries")
        for i, (x, y) in enumerate(zip(a, b)):
            same(x, y, f"{at}[{i}]")
    elif sorted(re.findall(r"\{\w+\}", a)) != sorted(re.findall(r"\{\w+\}", b)):
        raise Failed(f"i18n/site.json: {at} doesn't have the same values in it")


def texts():
    t = json.loads((ROOT / "i18n/site.json").read_text("utf8"))
    for code, *_ in LANGS[1:]:
        same(t[LANGS[0][0]], t[code], code)
    have = set((SITE / "assets/font/chars.txt").read_text("utf8"))
    for code, *_ in LANGS:
        for k, v in t[code].items():
            if k == "h1" or k.endswith("_h2") or k.endswith("_h1"):
                lost = set(v) - have - set(" \n")
                if lost:
                    raise Failed(f"The headline font lacks {''.join(sorted(lost))} ({code}, {k}): run node tools/site_images.mjs --font")
    return t


class Page:
    def __init__(self, t, lang, release, installer=False, path=""):
        self.t, self.lang, (self.code, self.dir, self.html, self.hreflang, _) = t, lang, lang
        self.release, self.path = release, path
        self.up = "../" * (self.dir + path).count("/")      # to the site's top
        # The web installer picks its language itself, what stands in for it doesn't.
        self.install_at = f"{self.up}{'' if installer else self.dir}install/"

    def text(self, k, **more):
        return self.mark(self.t[k], **more)

    def mark(self, s, **more):
        # What the bridge's page calls something, and the names in the demo's home.
        s = re.sub(r"\{ui:([^}]+)\}", lambda m: self.ui()[m.group(1)], s)
        s = re.sub(r"\{home:([^}]+)\}", lambda m: self.t["pic_names"][m.group(1)], s)
        v = {"build": f"{REPO}#building", "privacy": f"{self.up}{self.dir}privacy/", "google": "https://policies.google.com/technologies/partner-sites", "source": f"{REPO}/blob/main/relay/usage/worker.mjs", "issues": f"{REPO}/issues", "license": f"{REPO}/blob/main/LICENSE", **self.release, **more}
        s = re.sub(r"\{(\w+)\}", lambda m: v[m.group(1)], s)
        s = words(s).replace("\n", "<br>")
        s = re.sub(r"`([^`]+)`", r"<code>\1</code>", s)
        s = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", s)
        s = re.sub(r"\*([^*]+)\*", r"<em>\1</em>", s)
        return re.sub(r"\[([^\]]+)\]\(([^)]+)\)", r'<a href="\2">\1</a>', s)

    def ui(self):
        return json.loads((ROOT / f"i18n/ui/{self.code}.json").read_text("utf8"))

    def asset(self, name):
        return self.up + stamp(name)

    def head(self, title, desc, index=True, more=()):
        o, addr = [], lambda d: BASE + d + self.path
        o += [f'<html lang="{self.html}">', "<head>", '<meta charset="utf-8">', '<meta name="viewport" content="width=device-width, initial-scale=1">',
              f"<title>{esc(title)}</title>", f'<meta name="description" content="{esc(desc)}">']
        if index:
            og = f"{BASE}{stamp(f'og-{self.hreflang}.jpg')}"
            o += [f'<link rel="canonical" href="{addr(self.dir)}">']
            o += [f'<link rel="alternate" hreflang="{h}" href="{addr(d)}">' for _, d, _, h, _ in LANGS] + [f'<link rel="alternate" hreflang="x-default" href="{addr("")}">']
            o += [f'<meta property="og:{k}" content="{esc(v)}">' for k, v in (
                ("site_name", "NamiBridge32"), ("type", "website"), ("title", title), ("description", desc), ("url", addr(self.dir)), *([("locale", self.hreflang.replace("-", "_"))] if "-" in self.hreflang else []),
                ("image", og), ("image:type", "image/jpeg"), ("image:width", "1200"), ("image:height", "630"), ("image:alt", self.t["og_alt"]))]
            o += ['<meta name="twitter:card" content="summary_large_image">']
        else:
            o += ['<meta name="robots" content="noindex">']
        o += ['<meta name="theme-color" content="#0B2443">', '<meta name="color-scheme" content="light dark">',
              f'<link rel="icon" href="{self.asset("icon.svg")}" type="image/svg+xml">',
              f'<link rel="preload" href="{self.up}assets/font/title.woff2" as="font" type="font/woff2" crossorigin>',
              f'<link rel="stylesheet" href="{self.asset("site.css")}">', f'<script src="{self.asset("site.js")}" defer></script>', *self.analytics(), *more, "</head>"]
        # A first visit from elsewhere gets the browser's language; a link on
        # the site, or a language that was picked before, is followed.
        if not self.dir:
            to = json.dumps([[m, d] for _, d, _, _, match in LANGS for m in match], separators=(",", ":"))
            o.insert(3, f"<script>try{{if(!localStorage.lang&&!document.referrer.startsWith(location.origin)){{const to={to};for(const l of navigator.languages){{"
                        f"const m=to.find(x=>l.toLowerCase().startsWith(x[0]));if(m){{if(m[1])location.replace('{self.up}'+m[1]+'{self.path}'+location.search+location.hash);break}}}}}}}}catch(e){{}}</script>")
        return "\n".join(o)

    def analytics(self):
        if not GA_ID:
            return []
        return [f'<script src="{self.asset("analytics.js")}" data-id="{GA_ID}" data-host="{BASE.split("/")[2]}" data-lang="{self.hreflang}" data-page="{self.path.strip("/") or "home"}" defer></script>']

    def question(self):
        """In a template, from which analytics.js takes it: whoever runs no
        scripts isn't asked, and search results don't show it."""
        t = self.t
        if not GA_ID:
            return ""
        return f'''<template id="consent-bar"><section class="consent" aria-label="{esc(t['ga_label'])}" data-nosnippet>
  <p>{esc(t['ga_text'])} <a href="{self.up + self.dir}privacy/#website">{esc(t['foot_privacy'])}</a></p>
  <div><button type="button" class="btn quiet" data-consent="denied">{esc(t['ga_no'])}</button><button type="button" class="btn quiet" data-consent="granted">{esc(t['ga_yes'])}</button></div>
</section></template>
'''

    def ask_again(self, hidden=" hidden"):
        return f'<button type="button" class="link-btn" data-consent-reset{hidden}>{esc(self.t["foot_analytics"])}</button>' if GA_ID else ""

    def masthead(self):
        t = self.t
        other = next(x for x in LANGS if x[0] != self.code)
        now = self.release.get("version") or self.release.get("beta")
        return f'''<header class="wrap mast">
  <a class="mark" href="{self.up + self.dir or './'}"><img src="{self.asset('icon.svg')}" alt="" width="30" height="30">NamiBridge32</a>
  <nav>
    <a class="some" href="{self.install_at}">{esc(t['nav_install'])}</a>
    <a class="wide" href="{REPO}/tree/main/docs">{esc(t['nav_docs'])}</a>
    <a href="{self.up + other[1] + self.path or './'}" hreflang="{other[3]}" lang="{other[2]}" data-lang="{other[3]}">{esc(t['other'])}</a>
    <a class="gh" href="{REPO}" aria-label="{esc(self.t['gh_label'].replace('{repo}', REPO_NAME))}">{GH_MARK}<span><b>{REPO_NAME}</b>{f'<i>{now}</i>' if now else ''}</span></a>
  </nav>
</header>'''

    def foot(self):
        t = self.t
        return f'''<footer class="wrap foot">
  <p>{self.text('foot')}</p>
  <p class="links"><a href="{REPO}">GitHub</a><a href="{REPO}/releases">{esc(t['foot_releases'])}</a><a href="{REPO}/issues">{esc(t['foot_issues'])}</a><a href="{REPO}/blob/main/THIRD_PARTY_NOTICES.md">{esc(t['foot_notices'])}</a><a href="{self.up + self.dir}privacy/">{esc(t['foot_privacy'])}</a>{self.ask_again()}</p>
  <p>{self.text('tm')}</p>
</footer>
{self.question()}'''.rstrip()

    def picture(self, name, w, h, alt, cls="", dark_only=False):
        n = f"img/{name}-{self.hreflang}"
        light = "" if dark_only else f'<source srcset="{self.asset(n + "-dark.webp")}" media="(prefers-color-scheme: dark)">'
        src = self.asset(n + ("-dark.webp" if dark_only else "-light.webp"))
        return f'<picture class="shot {cls}">{light}<img src="{src}" width="{w}" height="{h}" loading="lazy" decoding="async" alt="{esc(alt)}"></picture>'

    def sister(self, name, for_, text, url, go):
        """One of the author's other projects, with its own mark."""
        return (f'    <div><h3><img src="{self.asset(f"family/{name.lower()}.svg")}" alt="" width="40" height="40" loading="lazy">{esc(name)}</h3>'
                f'<p class="for">{words(for_)}</p><p>{words(text)}</p><p><a class="go" href="{url}">{esc(go)}</a></p></div>')

    def hero_art(self):
        t = self.t
        s = (SITE / "parts/hero.svg").read_text("utf8")
        s = re.sub(r"<!--.*?-->\s*", "", s, flags=re.S)
        for i, k in enumerate(t["keys"], 1):
            s = s.replace("{k%d}" % i, esc(k))
        s = s.replace("{label}", esc(t["art_label"])).replace("{hint}", esc(t["art_hint"]))
        return s.strip()

    def path_art(self):
        """The way over Wi-Fi: the drawing, what it says of the last message,
        and a key and a door for it, which only site.js shows."""
        t = self.t
        s = re.sub(r"<!--.*?-->\s*", "", (SITE / "parts/path.svg").read_text("utf8"), flags=re.S)
        s = s.replace("{label}", esc(t["wifi_art"])).replace("{bridge}", esc(t["wifi_bridge"])).strip()
        says = " ".join(f'data-{k}="{esc(v)}"' for k, v in t["wifi_says"].items())
        return f'''<div class="path-art shut by-wifi" {says} data-open="{esc(t['wifi_open'])}" data-close="{esc(t['wifi_shut'])}">
{s}
      <p class="says" role="status">{esc(t['wifi_says']['wifi'])}</p>
      <p class="try" hidden><span class="plate"><button type="button" class="pkey on"><i></i>{esc(t['wifi_key'])}</button></span><button type="button" class="btn quiet" data-gate>{esc(t['wifi_open'])}</button></p>
    </div>'''

    def film_ld(self, film):
        """The film for search engines."""
        t, (video, still, *_) = self.t, film["16x9"]
        d = {"@context": "https://schema.org", "@type": "VideoObject", "name": t["film_title"], "description": t["film_desc"],
             "thumbnailUrl": BASE + stamp(still), "contentUrl": BASE + stamp(video), "duration": f"PT{film['seconds']}S", "inLanguage": film["lang"]}
        if FILM_DATE:
            d["uploadDate"] = FILM_DATE
        return '<script type="application/ld+json">' + json.dumps(d, ensure_ascii=False).replace("</", "<\\/") + "</script>"

    def film_part(self, film):
        """The film: a link to the video with its first picture as part of the
        page. site.js puts the player in its place, so nothing of the video is
        loaded before somebody asks for it, and without scripts the link opens
        the video itself. What it says on screen is on the page as well."""
        t = self.t
        (wide, wide_still, w, h), (tall, tall_still, tw, th) = film["16x9"], film["4x5"]
        words = "".join(f"<li>{self.mark(w)}</li>" for w in t["film_words"])
        return f'''
<section class="wrap film" id="film" aria-labelledby="film-h">
  <h2 id="film-h">{self.text('film_h2')}</h2>
  <div class="stage">
    <a class="film-play" href="{self.asset(wide)}" data-tall="{self.asset(tall)}" data-title="{esc(t['film_title'])}">
      <picture><source media="(max-width: 640px)" srcset="{self.asset(tall_still)}" width="{tw}" height="{th}"><img src="{self.asset(wide_still)}" width="{w}" height="{h}" alt="" decoding="async"></picture>
      <span class="btn">{PLAY}<span>{esc(t['film_play'])}<small>{self.text('film_len', seconds=str(film['seconds']))}</small></span></span>
    </a>
  </div>
  <p class="note">{self.text('film_note')}</p>
  {f'<details class="said"><summary>{esc(t["film_words_h"])}</summary><ol>{words}</ol></details>' if words else ''}
</section>
'''

    def release_line(self):
        r = self.release
        return self.text("rel_stable" if "version" in r else "rel_beta" if "beta" in r else "rel_none")

    def landing(self):
        t, T = self.t, self.text
        h2 = lambda k, i: f'<h2 id="{i}-h">{T(k)}</h2>'
        dl = lambda k, tag="h3": "\n".join(f"<div><{tag}>{self.mark(a)}</{tag}><p>{self.mark(b)}</p></div>" for a, b in t[k])
        board = lambda b: (f'<tr><th scope="row"><b>{words(b[0])}</b>' + (f"<span>{words(b[1])}</span>" if b[1] else "") +
                           f'</th><td data-h="{esc(t["boards_head"][1])}">{words(b[2])}</td><td data-h="{esc(t["boards_head"][2])}">{words(b[3])}</td></tr>')
        doc = f"{REPO}/blob/main/docs/"
        film = film_of(self.lang)
        demo = f"{self.up}demo/?l={self.code}"
        return f'''<!doctype html>
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Made by tools/build_site.py from i18n/site.json. Don't edit it here. -->
{self.head(t['title'], t['desc'], more=[self.film_ld(film)] if film else ())}
<body>
<a class="skip" href="#main">{esc(t['skip'])}</a>
{self.masthead()}
<main id="main">
<section class="hero" aria-labelledby="top-h">
<div class="wrap top">
  <div class="say">
    <h1 id="top-h">{T('h1')}</h1>
    <p class="lede">{T('lede')}</p>
    <p class="act"><a class="btn" href="{self.install_at}">{esc(t['cta_install'])}</a><a class="btn quiet" href="#demo">{esc(t['cta_demo'])}</a></p>
    <p class="rel">{self.release_line()}</p>
  </div>
  <div class="art" data-on="{esc(t['art_on'])}" data-off="{esc(t['art_off'])}">
{self.hero_art()}
    <p class="vh" role="status"></p>
  </div>
</div>
</section>
{self.film_part(film) if film else ''}
<section class="wrap" id="brands" aria-labelledby="brands-h">
  {h2('brands_h2', 'brands')}
  <p>{T('brands_p')}</p>
  <div class="grid">
  {dl('brands')}
  </div>
</section>

<section class="deep above" id="wifi" aria-labelledby="wifi-h">
  <div class="wrap path">
    <div class="path-say">
      {h2('wifi_h2', 'wifi')}
      <p>{T('wifi_p')}</p>
    </div>
    {self.path_art()}
    <ol class="path-steps">
{chr(10).join(f'      <li>{self.mark(x)}</li>' for x in t['wifi_steps'])}
    </ol>
  </div>
  <div class="wrap grid">
  {dl('wifi_list')}
  </div>
</section>

<section class="deep below" id="map" aria-labelledby="map-h">
  <div class="wrap two pic">
    <div>
      {h2('map_h2', 'map')}
      <p>{T('map_p')}</p>
    </div>
    {self.picture('map', 560, 620, t['map_alt'], 'big', True)}
  </div>
</section>

<section class="wrap" id="local" aria-labelledby="local-h">
  {h2('local_h2', 'local')}
  <p>{T('local_p')}</p>
  <div class="grid">
  {dl('local')}
  </div>
</section>

<section class="wrap two pic demo" id="demo" aria-labelledby="demo-h">
  <div>
    {h2('demo_h2', 'demo')}
    <p>{T('demo_p')}</p>
    <div class="facts">
    {dl('demo_tips')}
    </div>
    <p class="note">{T('demo_note')}</p>
    <p class="act"><a class="btn" href="{demo}">{esc(t['demo_open'])}</a><button type="button" class="btn quiet" data-reset hidden>{esc(t['demo_reset'])}</button></p>
  </div>
  <div class="phone"><iframe src="{demo}" title="{esc(t['demo_frame'])}" loading="lazy"></iframe></div>
</section>

<section class="wrap two pic left" id="keys" aria-labelledby="keys-h">
  <div>
    {h2('keys_h2', 'keys')}
    <p>{T('keys_p')}</p>
    <div class="facts">
    {dl('keys_list')}
    </div>
  </div>
  {self.picture('devices', 390, 780, t['keys_alt'])}
</section>

<section class="wrap two pic" id="triggers" aria-labelledby="triggers-h">
  <div>
    {h2('trig_h2', 'triggers')}
    <p>{T('trig_p')}</p>
    <div class="facts">
    {dl('trig_list')}
    </div>
    <p>{T('trig_after')}</p>
  </div>
  {self.picture('triggers', 390, 560, t['trig_alt'])}
</section>

<section class="wrap boards" id="boards" aria-labelledby="boards-h">
  {h2('boards_h2', 'boards')}
  <table>
    <thead><tr>{''.join(f'<th scope="col">{esc(x)}</th>' for x in t['boards_head'])}</tr></thead>
    <tbody>
{chr(10).join(board(b) for b in t['boards'])}
    </tbody>
  </table>
  <p class="note">{T('boards_note')}</p>
</section>

<section class="wrap" id="installing" aria-labelledby="installing-h">
  {h2('inst_h2', 'installing')}
  <p>{T('inst_p')}</p>
  <div class="grid">
  {dl('ways')}
  </div>
  <p class="act"><a class="btn" href="{self.install_at}">{esc(t['cta_page'])}</a><a class="btn quiet" href="{doc}import.md">{esc(t['cta_guide'])}</a></p>
</section>

<section class="wrap" id="safety" aria-labelledby="safety-h">
  {h2('safe_h2', 'safety')}
  <p>{T('safe_p')}</p>
  <div class="grid three">
  {dl('safe')}
  </div>
  <p>{T('safe_after')}</p>
</section>

<section class="wrap" id="docs" aria-labelledby="docs-h">
  {h2('docs_h2', 'docs')}{f'''
  <p class="note">{T("docs_note")}</p>''' if t['docs_note'] else ''}
  <ul class="docs">
{chr(10).join(f'    <li><a href="{doc}{f}">{esc(a)}</a> <span>{esc(b)}</span></li>' for f, a, b in t['docs'])}
  </ul>
</section>

<section class="wrap" id="family" aria-labelledby="family-h">
  {h2('family_h2', 'family')}
  <p>{T('family_p')}</p>
  <div class="grid family">
{chr(10).join(self.sister(*x) for x in t['family'])}
  </div>
</section>

<section class="wrap two last" id="support" aria-labelledby="support-h">
  <div>
    {h2('support_h2', 'support')}
    <p>{T('support_p')}</p>
  </div>
  <div>
    <p class="act"><a class="btn" href="{BOBA}"><img src="{self.asset('boba.png')}" alt="" width="26" height="26">{esc(t['support_boba'])}</a><a class="btn quiet" href="{PAYPAL}">{esc(t['support_paypal'])}</a></p>
    <p class="note">{T('support_note')}</p>
  </div>
</section>
</main>

{self.foot()}
</body>
</html>
'''

    def privacy(self):
        """What the bridge and this site send. The bridge's page links to
        #statistics, the question about analytics to #website."""
        t, T = self.t, self.text
        # The button is no text: a mark holds its place through the markup.
        ps = lambda k: "\n".join("<p>" + self.mark(s, choice="\0", allow=t["ga_yes"]).replace("\0", self.ask_again("")) + "</p>" for s in t[k])
        ul = lambda k: "<ul>\n" + "\n".join(f"  <li>{self.mark(s)}</li>" for s in t[k]) + "\n</ul>"
        return f'''<!doctype html>
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
<!-- Made by tools/build_site.py from i18n/site.json. Don't edit it here. -->
{self.head(t['pv_title'], t['pv_desc'])}
<body>
<a class="skip" href="#main">{esc(t['skip'])}</a>
<div class="hero low">
{self.masthead()}
<div class="wrap say">
  <h1>{T('pv_h1')}</h1>
  <p class="lede">{T('pv_lead')}</p>
  <p class="rel">{T('pv_date')}</p>
</div>
</div>
<main id="main" class="wrap doc">
<h2 id="bridge">{T('pv_bridge_h2')}</h2>
{ps('pv_bridge')}
<h3 id="statistics">{T('pv_stats_h')}</h3>
{ps('pv_stats')}
{ul('pv_stats_list')}
{ps('pv_stats_more')}
<h2 id="website">{T('pv_site_h2')}</h2>
{ps('pv_site')}
{ul('pv_site_list')}
{ps('pv_site_ga') if GA_ID else ''}
{ps('pv_site_more')}
<h2 id="questions">{T('pv_end_h2')}</h2>
{ps('pv_end')}
</main>

{self.foot()}
</body>
</html>
'''

    def install(self):
        """In the place of the web installer, as long as there is no release."""
        t, T = self.t, self.text
        return f'''<!doctype html>
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
{STAND_IN}
{self.head(t['in_title'], t['desc'], False)}
<body>
<a class="skip" href="#main">{esc(t['skip'])}</a>
{self.masthead()}
<main id="main" class="hero small">
  <div class="wrap say">
    <h1>{T('in_h1')}</h1>
    <p class="lede">{T('in_beta' if 'beta' in self.release else 'in_none')}</p>
    <p class="act"><a class="btn" href="{REPO}/blob/main/docs/import.md">{esc(t['in_guide'])}</a><a class="btn quiet" href="{self.up + self.dir}">{esc(t['in_home'])}</a></p>
  </div>
</main>
{self.foot()}
</body>
</html>
'''


def pages(release, installer=False):
    t = texts()
    out = {f"{l[1]}index.html": Page(t[l[0]], l, release, installer).landing() for l in LANGS}
    out.update({f"{l[1]}privacy/index.html": Page(t[l[0]], l, release, installer, "privacy/").privacy() for l in LANGS})
    alt = lambda path: "".join(f'<xhtml:link rel="alternate" hreflang="{l[3]}" href="{BASE}{l[1]}{path}"/>' for l in LANGS)
    out["sitemap.xml"] = ('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">\n'
                          + "".join(f"<url><loc>{BASE}{l[1]}{path}</loc>{alt(path)}</url>\n" for path in ("", "privacy/") for l in LANGS) + "</urlset>\n")
    out["robots.txt"] = f"User-agent: *\nAllow: /\n\nSitemap: {BASE}sitemap.xml\n"
    return out


def deploy(out, release):
    """Everything the site needs, beside what is there of a release."""
    for f in sorted(SITE.rglob("*")):
        name = f.relative_to(SITE)
        if f.is_file() and name.parts[0] == "assets" and f.name not in NOT_DEPLOYED:
            (out / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(f, out / name)
    # One that this tool wrote before doesn't count.
    page = out / "install/index.html"
    installer = page.exists() and STAND_IN not in page.read_text("utf8")
    made = pages(release, installer)
    if not installer:
        t = texts()
        made.update({f"{l[1]}install/index.html": Page(t[l[0]], l, release, path="install/").install() for l in LANGS})
    for name, page in made.items():
        (out / name).parent.mkdir(parents=True, exist_ok=True)
        (out / name).write_text(page, "utf8")
    from build_demo import build
    build(out)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--check", action="store_true")
    p.add_argument("--out", type=Path)
    p.add_argument("--version", help="the latest release, a bare version")
    p.add_argument("--beta", help="the latest beta")
    a = p.parse_args()
    release = {}
    for k in ("version", "beta"):
        v = getattr(a, k)
        if v:
            if not re.fullmatch(r"\d+\.\d+\.\d+(-beta\.\d+)?", v):
                raise Failed(f"--{k} {v} isn't a version")
            release.update({k: v, k + "_url": f"{REPO}/releases/tag/{v}"})
    if a.out:
        deploy(a.out, release)
        return
    if release:
        raise Failed("the committed pages name no release: --version and --beta go with --out")
    old = [n for n, page in pages({}).items() if not (SITE / n).exists() or (SITE / n).read_text("utf8") != page]
    if a.check:
        if old:
            raise Failed(f"out of date: {', '.join(old)}. Run python3 tools/build_site.py")
        return
    for n, page in pages({}).items():
        (SITE / n).parent.mkdir(parents=True, exist_ok=True)
        (SITE / n).write_text(page, "utf8")


if __name__ == "__main__":
    try:
        main()
    except Failed as e:
        sys.exit(f"build_site: {e}")
