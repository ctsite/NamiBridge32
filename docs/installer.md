# The web installer

A page that brings NamiBridge32 onto a ZB-GW03, a Sonoff Zigbee Bridge Pro or an SLZB-MR5U, and the firmware from before back onto it, in English and Traditional Chinese. It is a folder of files for any https website; nothing runs on the server.

**It has not been tried on a board yet**, nor has the file it writes. What was tested, and how, is at the end.

## The ways in

Only the SLZB-MR5U has a USB port for data. The other two have none, so the usual "plug it in and click" doesn't exist for them.

| What runs on the bridge now | Way | Case |
|---|---|---|
| Tasmota | Over the network. The page hands out a kit (the backup tool and the firmware), and fills the bridge's address into the two commands of [import.md](import.md). Without a backup: the file, and a link to Tasmota's main page, where *Firmware Upgrade* is pressed. A link straight to `/up` gives an empty page since Tasmota 15.4.0.2, unless its `SetOption128` is on | stays closed |
| Something else, or nothing that starts | A USB-to-serial adapter with 3.3 V signals on the pads inside, and the browser writes the chip | open |
| SLZB-OS, on an SLZB-MR5U | Its own USB-C port, with the button held while it is plugged in, and the browser writes the chip | stays closed |

A page from https can't talk to a bridge at home (browsers block it), so the first way explains and links, and the commands run on the user's computer.

**By a cable the whole chip is erased, and a bootloader and a partition table of our own are written**, the ones in `partitions.csv`, or `partitions_16mb.csv` for the SLZB-MR5U. It is the only case in which NamiBridge32 writes a bootloader; everywhere else Tasmota's stays, and only the partition table is changed, at the end of the installation ([firmware-update.md](firmware-update.md#from-one-slot-to-two)). For the first two boards it is meant for one that has to be opened anyway; one that runs Tasmota or NamiBridge32 is updated over the network. Tasmota's rescue system, its settings and the maker's firmware are gone afterwards, so the page offers a copy of the whole chip first. Two slots are what the board has then, of 1856 KB, or 4 MB on the SLZB-MR5U: the layout with ordinary A/B updates.

**The SLZB-MR5U isn't written without that copy**, unless NamiBridge32 is on it already: its maker's firmware is nowhere to be had as a whole.

How it goes: wire by the names on the pads, GPIO0 on GND, power on; the page checks the chip (an ESP32, its revision, 4 MB), erases, writes, and has the chip compare its MD5. Then GPIO0 comes off, the power goes off and on, and the page listens to the bridge's own log at 115200 for its version, the name of its hotspot, or its address on a cable. It also hears when GPIO0 was forgotten.

**Nothing tells the two boards apart** over the serial line, so the user picks theirs by the sockets on its back. The SLZB-MR5U has another chip, which the page tells from theirs. Only a chip older than revision 3 gives a wrong choice away. The wrong firmware runs, but its radio doesn't answer; the right one can be uploaded from the Firmware page.

## The way back

**A copy that was saved here can be written back here**: *Go Back to What Ran Before*, reached by saying that NamiBridge32 runs on the bridge now. There are two kinds of copy, and the page asks which one it is:

| What was saved | Way back | Case |
|---|---|---|
| A folder, by `tasmota_backup.py` over the network | `tasmota_backup.py back`, whose command the page fills in ([import.md](import.md)) | stays closed |
| One `.bin` file of the whole chip, by this page or `esptool`; `flash.bin` in that folder is one, too | By the cable, as at the installation: check, choose the file, erase, write, compare | open; closed on the SLZB-MR5U |

The file is looked at before anything is erased: it must be as large as the chip's memory and begin with a bootloader for this chip. That it is a copy of *this* bridge can't be seen in it, and another's would bring that one's address and keys along, so the question says so. Everything is as it was at the time of the copy then, Wi-Fi and passwords included. **The Zigbee radio has a memory of its own, which isn't in the copy**: devices paired since then have to be paired again.

A copy holds the home's passwords and Zigbee keys, which the page says when it saves one. It stays on the user's computer. **The page sends nothing of what it reads or is told.** For visitors who allowed the site to count visits it tells the site's own relay that an installation began, worked or failed, for which board and version and with which error ([usage-statistics.md](usage-statistics.md#the-relay)). It doesn't ask about that itself, and on another host nobody has allowed it.

## Try it on this computer

```sh
tools/build.sh zbgw03 && tools/build.sh zbbpro && tools/build.sh mr5u
tools/release.py --out ~/esp/build/namibridge32/release
tools/build_installer.py --serve
```

Then http://localhost:8033. Browsers allow a serial port only on https and on localhost, so another computer can't use this address.

## Put it on a website

`tools/build_installer.py` writes the folder `~/esp/build/namibridge32/installer/` (`--out` for another). All of it goes to the site as it is, at any path:

| File | |
|---|---|
| `index.html` | the whole page, styles and scripts included |
| `firmware/` | both Tasmota boards' `.bin` for its upload page, and every board's `-factory.bin` for the empty chip |
| `kit/` | one zip for each of the two boards that Tasmota runs on: `tasmota_backup.py`, `tasmota_convert.py` and the firmware |
| `esptool-js-0.7.1/` | Espressif's flasher, unchanged, with its license (Apache-2.0) |
| `THIRD_PARTY_NOTICES.md` | |

- **https with a valid certificate**, and an address that ends in `/` or `index.html`.
- `index.html` holds the names, sizes and SHA-256 of the other files, so all of them come from one run. **Upload it last**, and keep caches from holding on to it.
- A site that sends a `Permissions-Policy` must not turn `serial` off. The page's own policy allows its own script and its own site, and nothing else.
- **Upload this folder only, never the repository**: the signing key is in there. The build stops when a file has the key in it, the kits' contents included.
- **It gives the firmware to everyone who finds the page.** The firmware is GPL-3.0, so whoever gets it must also be able to get its source.

For a new version, build, release and make the folder again, then upload it all. Bridges that run NamiBridge32 don't come back to this page: where they look for updates is in [firmware-update.md](firmware-update.md#later-updates).

## On the project's site

<https://namibridge32.ctsite.cc/install/>. `tools/pages.py` puts it there with every release ([firmware-update.md](firmware-update.md#making-a-release)), beside the project's own pages. It offers the latest release and never a beta; before the first release there is a page that says so.

## Browsers

The cable needs Web Serial: Chrome or Edge on a computer. The page asks the browser for the feature, not for its name; without it, it says so and offers the file and the `esptool` command. The way over the network works in any browser.

## Files

| Path | |
|---|---|
| `installer/install.js`, `style.css`, `index.html` | the screens, on top of `core.js`, `views.js` and `style.css` of `web/src/` |
| `installer/board.js` | the serial line: check, copy, write, and listening |
| `i18n/install/` | its texts |
| `tools/build_installer.py` | puts the folder together, fetches esptool-js once and checks it against a pinned SHA-512 |
| `test/web/test_installer.mjs` | the tests |
| `tools/pages.py`, `.github/workflows/pages.yml`, `test/host/test_pages.py` | the way to the project's site |

For another version of esptool-js, change `TOOL` and `TOOL_SHA512` there and run the tests with `--qemu`. Four things the page does because of the library: it asks for MD5 itself (the library compares only when it is given a function), it stops the library's writing when an adapter is pulled out (it would send old blocks into the next try), it restarts the board itself when the adapter has the lines for it, and it tells the library how to read an ESP32-S3's revision: 0.7.1 looks where an ESP32 has it, which crashes the chip's loader.

## What was tested

- **With a pretended adapter** (`node test/web/test_installer.mjs`): every way in and back, every screen in both languages, light and dark, 320 to 1100 pixels wide; every error; that nothing but an address gets into a command; that the page asks nobody but its own site; and that the kit, the firmware and the copy of a board arrive on the disk as they should.
- **With the real esptool-js against Espressif's QEMU** (`--qemu`): a chip that doesn't answer (said after 6 seconds), a copy of 4 MB of noise, an adapter pulled out halfway and the next try on it, one wrong bit in the MD5, and the whole way: written over noise, the flash equal to the file and empty behind it, GPIO0 forgotten, started, its version and address heard, `/api/info` answering in setup mode. That is the emulator's build. **The same whole way with an ESP32-S3 of 16 MB** (`--qemu s3`): 27 seconds to write and compare, the button still held, started, its version and address heard. And the way back: a copy of 4 MB written over noise and compared, the flash equal to the file to the last byte, and untouched until the question was answered. The first two boards' own files start there as well, from our bootloader to the line with the version; then they need a radio or a LAN8720, which QEMU doesn't have. The SLZB-MR5U's own file was let past a clock that QEMU never calls ready, by hand with a debugger: it starts, has its PSRAM, writes its settings and gets as far as setting up the W5500, where QEMU has nothing on the other end. `--pace` leaves the line at its real speed: 94 seconds to erase, write and compare.
- **Different there:** QEMU's ESP32 doesn't run the second generation of the program that esptool puts into the chip, not from Espressif's own `esptool` either, so it gets the first one. The one the page really sends has not run in a test. Everything after the chip check goes through it, and the copy also reads an MD5 behind each piece, which is the page's own addition: if that failed, no copy would be saved and nothing written.
- **Not tested:** a board, a real adapter and its driver, an SLZB-MR5U's USB port, which goes and comes when the chip starts anew, the factory files and our bootloader on hardware, Windows; and the backup tool on a real ZB-GW03, which the first way uses.

**The first try belongs on a test unit, with the copy**, and with that copy written back once before anybody relies on it.
