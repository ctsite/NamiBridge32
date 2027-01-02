#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run the emulator build in Espressif's QEMU, on either of Tasmota's layouts.

    tools/build.sh emulator
    tools/emulator.py [--layout two-slot|safeboot|small-slot|middle-slot] [--tasmota factory.bin]
                      [--fresh] [--board emulator-s3]

The bridge's page is then at http://127.0.0.1:8032. The flash is a file in the
build directory and keeps what the bridge stores, until --fresh or another
layout. It has Ethernet but neither Wi-Fi nor a radio.

With --tasmota, a tasmota32.factory.bin, the bootloader, the partition table
and the safeboot app are Tasmota's own, as on a bridge that was updated from
Tasmota's page; without it the bootloader is ours. --board emulator-s3 is an
ESP32-S3 with the flash of the SLZB-MR5U, which never had Tasmota.

ESP-IDF's environment must be set (see README.md). Ctrl-A X ends QEMU, and
Ctrl-C right after it ends the emulator: QEMU doesn't reset the timers when the
chip restarts itself, so it is started anew each time instead.
"""
import argparse
import hashlib
import os
import signal
import struct
import subprocess
import sys
import time
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
FLASH = 0x400000
TABLE = 0x8000
# name, type, subtype, offset, size
LAYOUTS = {
    "two-slot": [
        ("nvs", 1, 0x02, 0x9000, 0x5000), ("otadata", 1, 0x00, 0xE000, 0x2000),
        ("app0", 0, 0x10, 0x10000, 0x1D0000), ("app1", 0, 0x11, 0x1E0000, 0x1D0000),
        ("spiffs", 1, 0x82, 0x3B0000, 0x50000)],
    "safeboot": [
        ("nvs", 1, 0x02, 0x9000, 0x5000), ("otadata", 1, 0x00, 0xE000, 0x2000),
        ("safeboot", 0, 0x00, 0x10000, 0xD0000), ("app0", 0, 0x10, 0xE0000, 0x2D0000),
        ("spiffs", 1, 0x82, 0x3B0000, 0x50000)],
    "small-slot": [
        ("nvs", 1, 0x02, 0x9000, 0x5000), ("otadata", 1, 0x00, 0xE000, 0x2000),
        ("safeboot", 0, 0x00, 0x10000, 0xD0000), ("app0", 0, 0x10, 0xE0000, 0x1D0000),
        ("spiffs", 1, 0x82, 0x2B0000, 0x150000)],
    "middle-slot": [
        ("nvs", 1, 0x02, 0x9000, 0x5000), ("otadata", 1, 0x00, 0xE000, 0x2000),
        ("safeboot", 0, 0x00, 0x10000, 0xD0000), ("app0", 0, 0x10, 0xE0000, 0x200000),
        ("spiffs", 1, 0x82, 0x2E0000, 0x120000)],
}


def read_table(image):
    rows = []
    for at in range(TABLE, TABLE + 0xC00, 32):
        magic, kind, sub, offset, size, name = struct.unpack("<HBBII16s", image[at:at + 28])
        if magic != 0x50AA:
            break
        rows.append((name.rstrip(b"\0").decode("ascii", "replace"), kind, sub, offset, size))
    return rows


def write_table(rows):
    out = b"".join(struct.pack("<HBBII16sI", 0x50AA, kind, sub, offset, size, name.encode(), 0)
                   for name, kind, sub, offset, size in rows)
    out += b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(out).digest()
    return out.ljust(0xC00, b"\xff")


def otadata(slot_seq):
    """One valid record that selects ota slot (seq - 1) % slots."""
    seq = struct.pack("<I", slot_seq)
    crc = zlib.crc32(seq, 0xFFFFFFFF) & 0xFFFFFFFF
    return seq + b"\xff" * 20 + struct.pack("<II", 0xFFFFFFFF, crc)


def make_flash(build, layout, tasmota, app):
    flash = bytearray(b"\xff" * FLASH)
    if tasmota:
        image = Path(tasmota).read_bytes()
        # A factory image starts at 0x1000 on the ESP32 or at 0, by its maker.
        base = 0 if image[0] == 0xFF or image[0x1000:0x1001] == b"\xe9" else 0x1000
        flash[base:base + len(image)] = image
        rows = read_table(flash)
        if not rows:
            sys.exit("No partition table at 0x8000 in that image")
    else:
        loader = (build / "bootloader/bootloader.bin").read_bytes()
        flash[0x1000:0x1000 + len(loader)] = loader
        rows = LAYOUTS[layout]
        table = write_table(rows)
        flash[TABLE:TABLE + len(table)] = table
    places = {name: (offset, size) for name, _, _, offset, size in rows}
    offset, size = places["app0"]
    if len(app) > size:
        sys.exit("The image is larger than app0")
    flash[offset:offset + size] = app.ljust(size, b"\xff")
    if "safeboot" in places or tasmota:
        # Tasmota's updater selects the slot it wrote.
        at, length = places["otadata"]
        flash[at:at + length] = otadata(1).ljust(length, b"\xff")
    for name, _, _, offset, size in rows:
        print(f"  {name:10} 0x{offset:06X} {size // 1024:5} KB", file=sys.stderr)
    return flash


def make_flash_s3(build, app):
    """As the web installer writes it: 16 MB, with our own table."""
    flash = bytearray(b"\xff" * (16 << 20))
    for at, name in ((0, "bootloader/bootloader.bin"), (TABLE, "partition_table/partition-table.bin"), (0x20000, None)):
        data = (build / name).read_bytes() if name else app
        flash[at:at + len(data)] = data
    for name, _, _, offset, size in read_table(flash):
        print(f"  {name:10} 0x{offset:06X} {size // 1024:5} KB", file=sys.stderr)
    return flash


def efuse_of(flash, chip="esp32"):
    """The chip's fuses, a file beside its flash; made when missing."""
    efuse = flash.with_suffix(".efuse")
    if not efuse.exists():
        sys.path.insert(0, os.environ["IDF_PATH"] + "/tools")
        from idf_py_actions.qemu_ext import QEMU_TARGETS
        efuse.write_bytes(QEMU_TARGETS[chip].default_efuse)
    return efuse


def command(flash, serial, nic, download=False, chip="esp32"):
    """download: GPIO0 is on GND, so the chip's own downloader waits on its
    serial port and nothing in the flash starts."""
    return [
        "qemu-system-xtensa", "-M", chip, "-m", "4M" if chip == "esp32" else "2M", "-no-reboot", *serial,
        "-drive", f"file={flash},if=mtd,format=raw",
        "-drive", f"file={efuse_of(flash, chip)},if=none,format=raw,id=efuse",
        "-global", f"driver=nvram.{chip}.efuse,property=drive,value=efuse",
        "-global", f"driver=timer.{chip}.timg,property=wdt_disable,value=true",
        *(["-global", f"driver={chip}.gpio,property=strap_mode,value=0x{'0f' if chip == 'esp32' else '07'}"] if download else []),
        "-nic", nic, *os.environ.get("NB_QEMU", "").split(),
    ]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--layout", choices=LAYOUTS, default="two-slot")
    p.add_argument("--tasmota", metavar="FACTORY.BIN")
    p.add_argument("--board", choices=("emulator", "emulator-s3"), default=os.environ.get("NB_EMULATOR", "emulator"),
                   help="also from NB_EMULATOR")
    p.add_argument("--app", help="another image than the emulator build's")
    p.add_argument("--flash", help="the flash file (default: in the build directory)")
    p.add_argument("--fresh", action="store_true", help="start with an erased bridge")
    p.add_argument("--port", type=int, default=8032)
    p.add_argument("--radio", type=int, metavar="PORT",
                   help="the radio's serial port as a TCP server, for test/host/build/fake_home")
    p.add_argument("--no-net", action="store_true", help="a cable that leads nowhere")
    p.add_argument("--log", help="write the serial console here instead of to the terminal")
    a = p.parse_args()

    build = Path(os.environ.get("NB_BUILD_ROOT", Path.home() / "esp/build/namibridge32")) / a.board
    chip = "esp32s3" if a.board == "emulator-s3" else "esp32"
    name = "tasmota" if a.tasmota else a.layout
    flash = Path(a.flash) if a.flash else build / f"flash-{name}.bin"
    app = Path(a.app or build / "namibridge32.bin").read_bytes()
    if a.fresh or not flash.exists():
        flash.write_bytes(make_flash_s3(build, app) if chip == "esp32s3" else make_flash(build, a.layout, a.tasmota, app))

    if a.log:
        Path(a.log).write_bytes(b"")
    serial = ["-chardev", f"file,id=con,path={a.log},append=on", "-serial", "chardev:con", "-monitor", "none",
              "-display", "none"] if a.log else ["-nographic"]
    if a.radio:
        serial += ["-serial", f"tcp:127.0.0.1:{a.radio},server=on,wait=off,nodelay=on"]
    args = command(flash, serial, f"socket,model=open_eth,listen=127.0.0.1:{a.port}" if a.no_net else
                   f"user,model=open_eth,hostfwd=tcp:127.0.0.1:{a.port}-:80,"
                   # Bluetooth advertisements, see nb_ble.c; and what a repeater carries.
                   f"hostfwd=udp:127.0.0.1:{a.port}-:5683,hostfwd=udp:127.0.0.1:{a.port + 1}-:64672,"
                   # HomeKit and Matter.
                   f"hostfwd=tcp:127.0.0.1:{a.port + 3}-:51827,hostfwd=udp:127.0.0.1:{a.port + 3}-:5540", chip=chip)
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    q = None
    try:
        while True:
            q = subprocess.Popen(args, stdout=subprocess.DEVNULL if a.log else None)
            if q.wait():
                sys.exit(q.returncode)
            print("The bridge restarts", file=sys.stderr)
            time.sleep(0.3 if a.log else 1.5)
    except KeyboardInterrupt:
        pass
    finally:
        if q and q.poll() is None:
            q.terminate()
            q.wait()


if __name__ == "__main__":
    main()
