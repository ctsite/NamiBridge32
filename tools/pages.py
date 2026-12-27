#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Lay out the website with what GitHub has released.

    tools/pages.py --repo OWNER/NAME --out DIR

.github/workflows/pages.yml runs it and puts DIR on GitHub Pages. It asks gh,
GitHub's command line tool, for the latest release and the newest beta, fetches
their files and compares them with SHA256SUMS. In DIR are then

    firmware/       the images that bridges fetch, with release.json for the
                    Stable channel and beta.json for the Beta channel
    install/        the web installer with the latest release
    and the pages of tools/build_site.py.

beta.json is the newest beta while that is newer than the latest release, and
the latest release otherwise, so a bridge on a beta finds the release that
follows it (docs/firmware-update.md, "Channels").
"""
import argparse
import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import build_installer  # noqa: E402
import release as releases  # noqa: E402

VERSION = re.compile(r"(\d+)\.(\d+)\.(\d+)(?:-beta\.(\d+))?")


class Failed(Exception):
    pass


def order(version):
    """What sorts versions as the bridge does: a beta is before its release."""
    m = VERSION.fullmatch(version)
    if not m:
        raise Failed(f"{version!r} isn't a version like 0.10.0 or 0.10.0-beta.1")
    a, b, c, beta = m.groups()
    return int(a), int(b), int(c), beta is None, int(beta or 0)


def gh(*args):
    r = subprocess.run(["gh", *args], capture_output=True, text=True)
    if r.returncode:
        raise Failed(f"gh {' '.join(args)}: {r.stderr.strip() or r.returncode}")
    return r.stdout


def newest(repo):
    """The versions for Stable and Beta, None for what there is none of."""
    stable, beta = [], []
    for x in json.loads(gh("api", f"repos/{repo}/releases?per_page=100")):
        if not x["draft"]:
            (beta if x["prerelease"] else stable).append(x["tag_name"])
    stable, beta = (max(x, key=order, default=None) for x in (stable, beta))
    if stable and beta and order(beta) < order(stable):
        beta = None
    return stable, beta


def fetched(repo, version, to):
    """The release's files, whole."""
    gh("release", "download", version, "--repo", repo, "--dir", str(to), "--pattern", f"{releases.PROJECT}-{version}-*.bin",
       "--pattern", "manifest.json", "--pattern", "release.json", "--pattern", "SHA256SUMS")
    sums = dict(reversed(x.split("  ", 1)) for x in (to / "SHA256SUMS").read_text().splitlines())
    for f in to.iterdir():
        if f.name != "SHA256SUMS" and hashlib.sha256(f.read_bytes()).hexdigest() != sums.get(f.name):
            raise Failed(f"{version}: {f.name} isn't the one in SHA256SUMS")
    return to


def feed(release, version, out, name):
    """The images and their list, where the firmware looks for them."""
    m, told = (json.loads((release / n).read_text("utf8")) for n in ("manifest.json", "release.json"))
    if (m["version"], told["tag_name"]) != (version, version):
        raise Failed(f"{version}: its files are those of {m['version']}")
    base = releases.folder(m["source"])
    want = {x["image"]["file"] for x in m["boards"].values()}
    if not base or {x["name"]: x["browser_download_url"] for x in told["assets"]} != {n: base + n for n in want}:
        raise Failed(f"{version}: release.json doesn't have every board's image at {base}")
    out.mkdir(parents=True, exist_ok=True)
    for n in want:
        (out / n).write_bytes((release / n).read_bytes())
    (out / name).write_bytes((release / "release.json").read_bytes())


def lay_out(repo, out, site=True):
    if out.exists() and any(out.iterdir()):
        raise Failed(f"{out} isn't empty")
    stable, beta = newest(repo)
    print(f"Stable: {stable or 'none yet'}. Beta: {beta or stable or 'none yet'}")
    more = []
    with tempfile.TemporaryDirectory() as d:
        if stable:
            at = fetched(repo, stable, Path(d) / "stable")
            feed(at, stable, out / "firmware", "release.json")
            (out / "firmware/beta.json").write_bytes((out / "firmware/release.json").read_bytes())
            build_installer.build(at, out / "install")
            more += ["--version", stable]
        if beta:
            feed(fetched(repo, beta, Path(d) / "beta"), beta, out / "firmware", "beta.json")
            more += ["--beta", beta]
    if site:
        subprocess.run([sys.executable, str(ROOT / "tools/build_site.py"), "--out", str(out), *more], check=True)
    return stable, beta


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--repo", required=True)
    p.add_argument("--out", type=Path, required=True)
    a = p.parse_args()
    lay_out(a.repo, a.out)


if __name__ == "__main__":
    try:
        main()
    except Failed as e:
        sys.exit(f"pages: {e}")
