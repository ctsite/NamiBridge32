# site

The project's website, published with GitHub Pages at <https://namibridge32.ctsite.cc/>: English at the root, Traditional Chinese in `zh-TW/`, the web installer in `install/` and a demo in `demo/`.

| Path | What it is | Changed |
|---|---|---|
| `index.html`, `zh-TW/index.html`, `sitemap.xml`, `robots.txt` | The pages | Generated: `python3 tools/build_site.py` |
| `../i18n/site.json` | All text, with the same keys in both languages | By hand |
| `parts/hero.svg` | The wave with the wall switch | By hand |
| `assets/site.css`, `assets/site.js`, `assets/icon.svg` | Look, the keys of the drawing, the mark | By hand |
| `assets/demo.js` | The demo's bridge, which runs in the browser | By hand |
| `assets/boba.png` | The picture on the button of Buy Me a Coffee | By hand |
| `assets/family/` | The marks of the two sister projects, from their repositories | By hand |
| `assets/img/` | The bridge's own page with a made-up home | `node tools/site_images.mjs --shots`, after the page changed |
| `assets/og-*.jpg` | The pictures shown with a link | `node tools/site_images.mjs --og`, after a new headline or drawing |
| `assets/font/` | Zen Antique with only the characters of the headlines, and its licence (OFL) | `node tools/site_images.mjs --font`, after a new headline |

After any of these run `python3 tools/build_site.py` and commit what it wrote. CI fails when the pages are out of date (`--check`), when a language lacks a text, or when a headline has a character that the font lacks.

- **The installer isn't here.** `tools/pages.py` puts the one of the latest release into the deployed copy (`docs/installer.md`). As long as there is no release, `install/` says so.
- **The demo isn't here either.** `tools/build_demo.py` makes it for the deployed copy: the bridge's own page, as `web/src/` has it, with `assets/demo.js` in the place of a bridge. Its home is the one of `tools/mock_home.py`. Every request goes to that script and none to a server. When the page asks a bridge for something new, `demo.js` has to answer it; the test looks for that.
- **The pages say which release there is**, but only when deployed: `--version` and `--beta` go with `--out`.
- The pages load nothing from elsewhere, count nothing and set no cookie. Cloudflare, through which the domain goes, puts scripts of its own into them on the way, one that checks for bots and one that counts visits. The browser remembers which language was picked.
- Amber is only where a light is on.

To look at it:

```sh
python3 tools/build_site.py --out /tmp/site
python3 -m http.server -d /tmp/site 8000
```

Tests: `node test/web/test_site.mjs [--shots folder]`, and `node test/web/test_demo.mjs [--shots folder]` for the demo.
