#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Release files, from what tools/build.sh built (standard library only).

    tools/release.py --out FOLDER [--base-url URL] [--notes FILE] [board ...]

Copies each board's signed image as namibridge32-<version>-<board>.bin, the
name bridges look for, and writes release.json beside them, the file a
bridge's update source points to (docs/firmware-update.md). The files are
said to be at the address the builds look at by themselves
(CONFIG_NB_OTA_URL), where tools/pages.py puts them, or at a base
URL: then put the folder's files there. Boards: all unless some are named.

-factory.bin is the same image with a bootloader and a partition table in
front, for a board on a cable, and manifest.json describes
the files for tools/build_installer.py.
"""
import argparse
import hashlib
import json
import os
import shutil
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PROJECT = "namibridge32"
APP_MAGIC, BUILD_MAGIC = 0xABCD5432, 0x4E425244
BOARDS = ["zbgw03", "zbbpro", "mr5u"]
SECTOR = 4096


class Chip:
    """What the two chips have of their own. By the number in the image's header."""
    def __init__(self, name, bootloader, flash, table, limit):
        self.name, self.bootloader, self.flash, self.table, self.limit = name, bootloader, flash, table, limit


CHIPS = {0: Chip("ESP32", 0x1000, 4 << 20, "partitions.csv", 1896448),  # what Tasmota offers an upload
         9: Chip("ESP32-S3", 0, 16 << 20, "partitions_16mb.csv", 4 << 20)}


def chip(image):
    return CHIPS.get(struct.unpack_from("<H", image, 12)[0])


def signed(image):
    """An ECDSA block of 68 bytes after an image of a multiple of 16; on the
    S3 a sector of its own, which begins with 0xE7 and version 2."""
    if chip(image).name == "ESP32":
        return len(image) % 16 == 4
    return len(image) % SECTOR == 0 and image[-SECTOR:][:2] == b"\xe7\x02"


def text(raw):
    return raw.split(b"\0", 1)[0].decode("ascii", "replace")


def problem(image, board, version):
    """Why an image can't be released, or None."""
    if len(image) < 0x200 or image[0] != 0xE9 or struct.unpack_from("<I", image, 0x20)[0] != APP_MAGIC:
        return "not an app image"
    found = text(image[0x50:0x70]), text(image[0x30:0x50])
    if found != (PROJECT, version):
        return "is %s %s, expected %s %s" % (*found, PROJECT, version)
    if struct.unpack_from("<I", image, 0x120)[0] != BUILD_MAGIC or text(image[0x124:0x134]) != board:
        return "is not for %s" % board
    if not chip(image):
        return "is for another chip"
    if not signed(image):
        return "is not signed"
    if len(image) > chip(image).limit:
        return "is %d bytes, more than its slot takes" % len(image)
    return None


def layout(table):
    """{name: (type, offset, size)}"""
    out = {}
    for line in (ROOT / table).read_text().splitlines():
        if line.strip() and not line.startswith("#"):
            name, kind, _, offset, size = (x.strip() for x in line.split(","))
            out[name] = (kind, int(offset, 0), int(size, 0))
    return out


def factory(build):
    """Everything from the start of the flash to the end of app0, as ESP-IDF
    would write it. What is between the parts is erased flash: no settings."""
    parts = json.loads((build / "flasher_args.json").read_text())
    is_for = chip((build / parts["app"]["file"]).read_bytes())
    if 1 << 20 << ((build / parts["bootloader"]["file"]).read_bytes()[3] >> 4) != is_for.flash:
        sys.exit(f"{build}: not built for {is_for.flash >> 20} MB")
    rows = layout(is_for.table)
    at = {name: int(parts[name]["offset"], 0) for name in ("bootloader", "partition-table", "otadata", "app")}
    ends = {"bootloader": at["partition-table"], "partition-table": rows["nvs"][1],
            "otadata": sum(rows["otadata"][1:]), "app": sum(rows["app0"][1:])}
    if at["bootloader"] != is_for.bootloader or (at["otadata"], at["app"]) != (rows["otadata"][1], rows["app0"][1]):
        sys.exit(f"{build}: its parts aren't where {is_for.table} has them")
    out = bytearray(b"\xff" * at["app"])
    for name in ("bootloader", "partition-table", "otadata", "app"):
        data = (build / parts[name]["file"]).read_bytes()
        if at[name] + len(data) > ends[name]:
            sys.exit(f"{build}: {name} is too large")
        out[at[name]:at[name] + len(data)] = data
    return bytes(out)


def setting(build, name):
    """A text of a build's sdkconfig."""
    for line in (build / "sdkconfig").read_text().splitlines():
        if line.startswith(name + "="):
            return line.split("=", 1)[1].strip('"')
    return ""


def listing(manifest, base):
    """release.json, for files that are at the address `base`."""
    return (json.dumps({"tag_name": manifest["version"], "body": manifest["notes"], "assets": [
        {"name": x["image"]["file"], "browser_download_url": base + x["image"]["file"], "size": x["image"]["size"]}
        for x in manifest["boards"].values()]}, indent=2, ensure_ascii=False) + "\n").encode("utf8")


def folder(source):
    """Where the files are whose list is at the address `source`, or None."""
    base, name = source[:source.rfind("/") + 1], source.rsplit("/", 1)[-1]
    return base if name == "release.json" and base.startswith("https://") else None


def described(path, **more):
    data = path.read_bytes()
    return {"file": path.name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest(), **more}


def release(boards, out, builds, version, notes=""):
    """What manifest.json says, with the files in out."""
    out.mkdir(parents=True, exist_ok=True)
    told, sources = {}, set()
    for board in boards:
        source = builds / board / f"{PROJECT}.bin"
        if not source.is_file():
            sys.exit(f"{source}: missing; run tools/build.sh {board}")
        image = source.read_bytes()
        why = problem(image, board, version)
        if why:
            sys.exit(f"{source}: {why}")
        # With an update source of its own a build takes anybody's versions unless
        # told otherwise, and a bridge goes by the default of what it runs.
        if "CONFIG_NB_OTA_SIGNED_ONLY=y" not in (builds / board / "sdkconfig").read_text().splitlines():
            sys.exit(f"{source}: Official Versions Only is off by default in it (CONFIG_NB_OTA_SIGNED_ONLY)")
        sources.add(setting(builds / board, "CONFIG_NB_OTA_URL"))
        app, whole = out / f"{PROJECT}-{version}-{board}.bin", out / f"{PROJECT}-{version}-{board}-factory.bin"
        shutil.copyfile(source, app)
        whole.write_bytes(factory(builds / board))
        # min_rev: the oldest chip that starts it, 300 for revision 3.0.
        told[board] = {"build": board, "image": described(app), "factory": described(whole),
                       "chip": chip(image).name, "min_rev": struct.unpack_from("<H", image, 15)[0], "min_flash": chip(image).flash}
    if len(sources) > 1:
        sys.exit("The builds look for updates at different addresses (CONFIG_NB_OTA_URL): " + ", ".join(sorted(sources)))
    source = sources.pop()
    if source and not folder(source):
        sys.exit(f"{source}: CONFIG_NB_OTA_URL has to be https and end in /release.json")
    manifest = {"product": PROJECT, "version": version, "source": source, "notes": notes, "boards": told}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=1, ensure_ascii=False) + "\n", "utf8")
    return manifest


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("boards", nargs="*", default=BOARDS)
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--base-url", help="another address for the files than the builds' own, ending in /")
    p.add_argument("--notes", type=Path, help="what changed; lines starting with '- ' are shown on the bridge")
    a = p.parse_args()
    if a.base_url and not (a.base_url.startswith(("http://", "https://")) and a.base_url.endswith("/")):
        p.error("--base-url: an http or https address ending in /")
    version = (ROOT / "version.txt").read_text().strip()
    builds = Path(os.environ.get("NB_BUILD_ROOT", Path.home() / "esp/build/namibridge32"))
    manifest = release(a.boards, a.out, builds, version, a.notes.read_text("utf8") if a.notes else "")
    for x in manifest["boards"].values():
        print(a.out / x["image"]["file"])
        print(a.out / x["factory"]["file"])
    base, told = a.base_url or folder(manifest["source"]), a.out / "release.json"
    told.unlink(missing_ok=True)        # of a release before
    if base:
        told.write_bytes(listing(manifest, base))
        print(told)


if __name__ == "__main__":
    main()
