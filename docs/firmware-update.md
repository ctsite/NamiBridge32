# Firmware updates

The ZB-GW03 and the Bridge Pro have no USB, so every way in and out goes through a web page. The bootloader and the partition table on them are Tasmota's and stay as they are, but for one change of the table at the end of the installation: [from one slot to two](#from-one-slot-to-two). The other exception is a board that doesn't run Tasmota or doesn't start: with its case open and a serial adapter, [the web installer](installer.md) writes everything anew. The SLZB-MR5U never ran Tasmota: [below](#the-slzb-mr5u).

## From Tasmota

**Save the old bridge first**, and have it all taken over: [import.md](import.md). By hand it goes like this:

1. `tools/build.sh <board>`, then `tools/release.py --out <folder>`. The file is `namibridge32-<version>-<board>.bin`: `zbgw03` for the ZB-GW03, `zbbpro` for the Sonoff Zigbee Bridge Pro.
2. In Tasmota: Firmware Upgrade › Upgrade by file upload, in newer versions *Use file upload*. Start from its main page: since 15.4.0.2 `/up` is empty for anybody who doesn't come from there. Tasmota checks only that it is an ESP32 image and fits, **not which board it is for**: with the wrong one the radio doesn't answer, and the right one can be uploaded from the Firmware page.
3. The bridge restarts as NamiBridge32. It takes over Tasmota's Wi-Fi network and fills in its MQTT server (off until it is turned on). With a cable, or when that network is there, it is found under `namibridge32-xxxx.local` or its address; otherwise it opens its setup hotspot.

The names of another Tasmota Zigbee bridge are brought over with Names from a Tasmota Bridge, on the Zigbee network page. On the Bridge Pro its whole network can be: Take Over a Tasmota Bridge, on the same page.

## Later updates

Firmware page: a file, dragged there or chosen, or the newest release from an **update source**, the address of a `release.json`. **It is the project's own site from the start**: `https://namibridge32.ctsite.cc/firmware/release.json`, or `beta.json` beside it while the [channel](#channels) is Beta. Another address can be typed in; an empty one is the project's again. Nothing is installed until somebody says so.

For a server of one's own `tools/release.py --base-url` writes the file; put it and the images on any web server that needs no sign-in. The image must be signed with the project's key whatever the server, unless that is switched off (below), so plain http is fine at home. An image that isn't newer is refused from a source but taken as a file.

Before anything is written the image must be an ESP32 image, NamiBridge32, and for this board: the build's name stands right behind ESP-IDF's description, at 0x120 of the file. The signature is checked when all of it is there.

### Looking once a day

The bridge asks its source by itself, so that every page can say that there is a newer version: a green dot at the *Bridge* tab, and *Version 1.2.3 is available* at the way to the Firmware page, which then shows what is new with the button to install it. No page asks for that.

- **When**: 5 to 20 minutes after the start, at random, so that after a power cut not all bridges ask at once; then every 24 hours. An hour later when nobody answered. Ten minutes later when it isn't the moment: no network, an update or its self-test under way, devices joining, a scan of the map, the radio's own update, or too little memory free (72 KB, or 40 with PSRAM). A check from the Firmware page counts as that day's. Another source or channel is asked within seconds.
- **What counts**: a version newer than the one that runs, with a file for this board. Once it is installed or taken back, or the channel changes, the dot goes. An official version in the place of one's own isn't news. A source that can't be read changes nothing.
- **What it tells**: it is one `GET` of the source's address, with the name NamiBridge32 and nothing about the bridge, its version or its devices. As with any website, the server sees the address the home has on the internet. With an update source of one's own only that one is asked. What a bridge tells of itself, after its owner agreed, goes another way: [usage-statistics.md](usage-statistics.md).
- It is kept in memory only. In a build without a source nothing is asked.

### Channels

**Channel** on the Firmware page says which list of the project's own source counts: *Stable* reads `release.json`, *Beta* reads `beta.json` in the same folder (`CONFIG_NB_OTA_BETA_URL`). It is Stable until somebody chooses.

- `beta.json` is the newest beta while that is newer than the latest release, and the latest release otherwise. So a bridge on a beta is offered the release that follows it, whatever its channel.
- A beta is tagged `<next version>-beta.<n>`, for example `0.10.0-beta.1`. It is older than `0.10.0`, and `-beta.10` is newer than `-beta.9`.
- Both follow the same rules: signed by the project unless that is switched off, and newer than what runs. Going back from Beta to Stable therefore offers nothing until a release is newer than the installed beta. A file still installs any version.
- With an address of one's own there are no channels. The choice is kept, and counts again when the source is the project's.
- 0.9.8 and before know no channels.

### A version of your own

**Official Versions Only** on the Firmware page is on by default. Switched off, the bridge also takes an image without the project's signature, or with another's, by file and from an update source. It must still be whole (its own SHA-256, or the checksum), NamiBridge32, and for this board, and it is on trial like any other. What nobody checks then is who made it: whoever can sign in to the page can put anything on the bridge.

**A build with an update server of its own has it off**: `CONFIG_NB_OTA_URL` isn't the project's then, and so `CONFIG_NB_OTA_SIGNED_ONLY` is `n`; an empty one leaves it on. Another address typed in on the page doesn't move the switch. Stored is only what differs from the build's default, so a version without the entry goes by its own.

`tools/build.sh` without `keys/signing_key_ecdsa.pem` makes such an image, `namibridge32.bin` in the build directory. It carries the project's public key, `certs/signing_key_public.bin`, so **a bridge that runs somebody's own version takes an official one with the switch as it is**, on or off. `tools/release.py` needs the private key. For the SLZB-MR5U it is another key and another file, see there.

| Tasmota's layout | How an update goes in |
|---|---|
| Two slots, 1856 KB each | Into the other slot; the bootloader switches over. |
| One slot beside Tasmota's `safeboot`: 2880 KB, or 1856 KB with a file system of 1344 KB behind it (Tasmota's build for the Bridge Pro), or 2048 KB with one of 1152 KB (found on a ZB-GW03 with Tasmota 13.2) | Behind the running image in the same slot. After a restart, code in RAM copies it over the old one. Tasmota's safeboot is selected first and our slot again only when every byte was read back, so a power cut in between ends in Tasmota's safeboot, which takes an upload. The new image must fit beside the old one, see below. With the smaller slot the new image waits in the front of that file system, which this firmware doesn't use: ours is its last 320 KB. |

**The one-slot limit:** two images must fit in the 2880 KB before our file system, so an image can be 1,441,792 bytes at most, in steps of 64 KB. **No build has to stay below it any more**: `zbbpro` has outgrown it with 0.12.0, and `zbgw03` may after 0.13.0; `tools/build.sh` says how much is left. A bridge that still has one slot refuses a larger version as too large, and takes 0.11.0 first, which gives it two. A larger one still goes in through Tasmota's rescue system, or after the change below. What counts for every version is the slot of 1856 KB, less the 4 KB Tasmota keeps from an upload.

## From one slot to two

A board with one slot gets the partition table of a new installation (`partitions.csv`): two slots of 1856 KB. A version that fails then gives way to the one before it instead of Tasmota's rescue system, and an image may be larger than the one-slot limit.

**It is the end of every installation over Tasmota, and of an update on a board that still has one slot** (`finish()` in `nb_ota.c`). The version first has to pass its self-test. Then it waits until the network is up, nobody is on the setup hotspot, nothing is being updated, and the counters for short times of power and crashes are at rest, so that nobody is just then pulling the plug for the rescue system. `GET info` says `finishing` meanwhile, for which the page waits, and the bridge restarts once more. It is tried three times at most for one version; a board that isn't on the list below, or whose image doesn't check out, keeps its one slot. Firmware › Remove Tasmota's Rescue System is the same by hand, where a board still has one slot.

**The way back to Tasmota is a backup made before the installation** ([import.md](import.md)). Whoever uploads the file on Tasmota's own page sees no reminder of that.

Settings, the bootloader's choice and our files are at the same places in all of these tables, so only the running image moves. After a restart, before anything else runs, `slot_apply()` in `nb_ota_slot.c` checks that image, takes the bootloader's choice away, copies the image to where the second slot begins, from its end to its beginning since the two overlap, writes the table, and then the choice. Each sector is read back. The bootloader is never written.

| The power fails | What starts |
|---|---|
| while the image is copied | Tasmota's rescue system, which takes an upload |
| **while the table is written: one sector, a tenth of a second or so** | **Nothing. The board has to be opened and written by its serial pads.** Settings and files are still there |
| after that, before the choice | Tasmota's rescue system, which is still in the first slot |

- The rescue system stays in the first slot until the next update is written over it, so a version that crashes before that still leads back to it.
- **Only on a board that this was tried with**: the bootloader and the table are compared with a list by their checksums (`BOOTLOADERS`, `TABLES`), and `can_split` in `GET /api/firmware` says whether they are on it. A bootloader that takes such a table in another way would leave a board that can't start. Whoever adds one has to run `split_large`, `split_middle` and `split_small` of `test/emulator/test_update.py` with it first.
- **A Tasmota file then has to fit into 1856 KB.** Tasmota's build for the Bridge Pro does (`tasmota32-zbbrdgpro.bin`, 1578 KB in 16.1.0), its `tasmota32.bin` for the ZB-GW03 doesn't (1872 KB in 13.2.0, 2190 KB in 16.1.0). There the way back is `flash.bin` of the backup, by a cable, or a smaller build of Tasmota.
- A board with one slot can only install what stays within the one-slot limit. 0.11.0 does, for every board, so it is the way for a bridge with an older version. Straight from Tasmota any version goes in, up to 1852 KB.

## The SLZB-MR5U

An ESP32-S3 with 16 MB, on which the web installer writes a bootloader and a table of our own once, by USB and after a copy of all that was there. **No update ever touches those two.** `partitions_16mb.csv` has two slots of 4 MB, so an update always goes into the other one, and 1 MB of files.

- **It has a key of its own**, `keys/signing_key_rsa3072.pem`: this chip's bootloader and ESP-IDF know only RSA for it, where an ESP32 has only ECDSA here. The bridge has the SHA-256 of its public half, `certs/signing_key_rsa_digest.bin`, and `nb_ota_slot.c` compares: ESP-IDF itself would take any image with the key of the one that runs, and so a version of somebody's own could never go back to an official one.
- A version without a signature would be stopped by ESP-IDF at its start (`esp_secure_boot_init_checks`), which is meant for chips that can't be opened again. It is left out here, since the switch decides that.
- An image for another chip is refused, and there is no Tasmota to go back to. The way back is the copy, by the web installer.
- **The PSRAM gets its addresses at the very start** (`CONFIG_SPIRAM_BOOT_INIT`). Flash and PSRAM share one table in this chip; given them later, as on the Bridge Pro, whatever maps a piece of the flash next is put over the PSRAM. In the emulator every update was taken back for that reason: the bridge crashed while it marked the new version as good.

## When a version doesn't work

- **With two slots and the bootloader of a cable installation a new version has one start on trial.** Without its self-test the bootloader takes the version before, and that stays so however many fail one after the other: the record of a failed one is written over, never the one of the version that works (`otar_next_record()`, as ESP-IDF does it itself). A file that was refused can't be started by accident either, since the beginning of it is erased.
- **It crashes at every start**, or its start stands still for 45 seconds, or the voltage breaks down: after 6 times in a row, none of them more than a minute after its start, the previous version runs again, or with one slot Tasmota's safeboot.
- **It runs and can't be reached**: cut the power 6 times in a row, each time within 10 seconds after it came on. That does the same, and needs no network.
- **It finds no network within 3 minutes**, though it knows one: it starts once more, since one start in many doesn't find a network that is there. Not with a bootloader that has the version on trial (two slots of our own layout), which would take that for a failure.
- **Nor within 8 minutes after that**: the previous version runs again, or with one slot Tasmota's safeboot, which has the Wi-Fi network from Tasmota's settings. This holds until a version has had a network once, and anew whenever the bridge was handed to Tasmota or its rescue system, even if the very same version comes back from there; otherwise a router that is off changes nothing. Until then the file system isn't formatted either, so Tasmota's files are still there after a failed change-over. The setup hotspot opens after 5 minutes, and while someone is on it, the 8 minutes wait.
- **Within those minutes it doesn't lean on one access point**: each attempt starts with the strongest, and goes on to the next when that one refuses. On a network that gives no address for 30 seconds it leaves and connects again. The log says both, with the reason.
- **By hand**, with one slot: Firmware › Start Tasmota's Rescue System.

## Back to Tasmota

With two slots: Firmware › Install Tasmota from a File, and a `.bin` of Tasmota's of 1856 KB at most, not a `factory` file: `tasmota32-zbbrdgpro.bin` for the Bridge Pro; the `tasmota32.bin` of today is larger. A board that still has one slot has no room beside ours: Start Tasmota's Rescue System and upload it there. **That system takes a firmware only after its Upgrade page (`/up`) was opened**, which a browser does by itself and a script has to. `tools/tasmota_backup.py back` does all of it, files included. A board that never had Tasmota doesn't show these on its page.

## The Zigbee radio of the ZB-GW03 (EFR32)

Zigbee network › radio firmware takes the `.ota` or `.gbl` file of an NCP for the SM-011, sent to the radio's own bootloader by XMODEM. That bootloader takes only images signed by the maker, so a wrong file is refused and the old one is gone by then: the radio waits in its bootloader for the next try, and the bridge itself keeps running. The recommended file is in [hardware.md](hardware.md#firmware-for-the-zigbee-radio).

**The bootloader's "Serial upload complete" is not the end.** It then installs the image for about 10.5 seconds without a word, and starts it; an NCP announces itself with an ASH RSTACK. A reset in that time leaves the old firmware running and nothing says so: on the ZB-GW03 two uploads ended as a success with 7.4.5.0 still there. So the bridge waits for the announcement, 30 seconds at most, before it resets the radio, and what the bootloader prints is in the log.

## The Zigbee radio of the Bridge Pro (CC2652P)

The same page takes the `.hex` file of Koenkk's Z-Stack coordinator for the **CC1352P2_CC2652P launchpad**. The chip's ROM bootloader takes anything, so `zb_bsl.c` looks for itself. Before it erases: that the chip is the board's, and that the file begins like Intel HEX and has a firmware's size. While it writes: every line's checksum, that all of it is in this chip's memory, a last line, and a CCFG. At the end it compares the chip's own checksum. If any of that fails the memory is erased again, so half a firmware never starts: the chip waits in its bootloader for the next file. **It can't tell what the firmware does**: a router's build, or one for other pins, is written like the right one.

**One word of the file is changed on the way.** The CCFG names the pin that brings the bootloader back, DIO15 in the file and DIO8 on this board (`C5 0F FE C5` to `C5 08 FE C5` at 0x57FD8). Unchanged, no program could reach the bootloader again.

The update erases the network and the keys as well. The devices' own keys are read out first, and the network comes back from the bridge's settings with a frame counter further on, so nothing is paired again. It takes about 32 seconds, and the restore after it up to 8.

## What was tested

On a Sonoff Zigbee Bridge Pro with one slot: the way in from Tasmota 13 with its Wi-Fi kept, updates by upload, the rescue system and the same version back from there, back to Tasmota with settings, files and Zigbee network, and forth again; the CC2652P updated twice, with a paired router that stayed. **Not on that board:** devices with keys of their own.

**On a ZB-GW03 with Tasmota 13.2** (0.9.7): 9.5 KB of memory free under Tasmota, which crashed about once a minute. In the seconds after a start it was told where our image is (`OtaUrl`, `Upgrade 1`); its safeboot then fetched and wrote it. Wi-Fi and address stayed, and it answered 53 of 53 requests in the two minutes after. Its slot of 2048 KB is a layout no board had shown before; the same one ran in QEMU first (`middle_slot`).

**Looking once a day:** in QEMU, where a day is a second (`daily` in `test/emulator/test_update.py`): a newer version, none, one without a file for the board, one taken back, a source that fails, another channel, not while a device may join, and 24 looks that left the memory as it was. On boards (0.10.0): three Bridge Pros looked within a quarter of an hour of their start and found nothing newer, with 5.8 KB of the task's stack left; a ZB-GW03 found a newer version, in some 3 seconds. The second look, a day later, has been seen on none.

**The project's own source:** a ZB-GW03 installed 0.10.0 from there, over https by the button on its page, and passed its self-test 10 seconds after the start. No Bridge Pro has done that yet; theirs were uploaded. 0.9.8 and before looked at another address, which one of them asked over https and got an answer from.

In QEMU, with Tasmota's own bootloader, table and safeboot from `tasmota32.factory.bin` (`test/emulator/test_update.py`): both layouts, with one slot at the size of a board's image, a release from a server, damaged, unsigned and foreign images, one for the other board, the power cut during the copy, a version that crashes at every start, one that stands still, erasing everything, and the way back. With two and with one slot, and with the small slot of the Bridge Pro: unsigned and foreign versions refused, taken once the switch is off, and from such a version back to an official one with the switch on. The same with the bootloader, table and safeboot read from a real ZB-GW03 (Tasmota 13, ESP-IDF 4.4.6), on which a board's image was also started, and 6 short times of power led to its safeboot. **From one slot to two**, with that ZB-GW03's bootloader and safeboot and each of the three tables, once with an image of the largest size: the power cut during the copy and after the table, a version that crashes there, settings and files kept, updates afterwards, and Tasmota by its file. On boards: a ZB-GW03 with the slot of 2048 KB, by hand and then an update into each slot, and three Bridge Pros that run homes, by itself at the end of an update, each with its devices, triggers and settings as before, some 40 seconds after the update's own restart. The table of 2880 KB, a power cut, a version that fails afterwards and the way back to Tasmota were only in QEMU. The radio's bootloader is a fake one there. On QEMU's ESP32-S3 with the SLZB-MR5U's table and key: two slots, a release from a server, the refusals, versions of one's own and back, one that crashes, one that stands still, and erasing everything. On a ZB-GW03 with one slot: the way in from Tasmota 15.3, updates by upload over Wi-Fi, an image with a bad signature, and Tasmota's rescue system and back. The EFR32's own bootloader took 9.1.2.0 there as well. A version that found no network on a ZB-GW03 gave way to Tasmota's rescue system there. **Not tested on a board:** the second start before a version gives up for that, and how it tells a crash: QEMU can't, so there every start that nobody asked for counts as one.

## Release files

| File | |
|---|---|
| `namibridge32-<version>-<board>.bin` | the signed image, for Tasmota, an upload and the update source |
| `namibridge32-<version>-<board>-factory.bin` | bootloader, partition table and the image in one, for an erased chip at address 0: the web installer, or `esptool`. Never for an upload |
| `manifest.json` | both files of each board with size and SHA-256, the notes and where its bridges look for updates, for `tools/build_installer.py` |
| `release.json` | `{"tag_name", "body", "assets": [{"name", "browser_download_url", "size"}]}`, the shape of GitHub's release API. Lines of `body` starting with `- ` are shown on the bridge (`--notes`). The images are said to be beside it, at the address the builds have (`CONFIG_NB_OTA_URL`) |

**The address in the firmware and the place of the files must be one.** It is in `components/nb_ota/Kconfig` alone, and everything goes by that: `tools/release.py` refuses builds with different ones, `tools/build_installer.py` writes `firmware/release.json` for it, and `tools/pages.py` puts nothing on the site whose list names another address. A bridge keeps the address it was built with, so the old one has to go on answering when it ever changes.

### Making a release

1. `version.txt` says the version, `0.10.0` or `0.10.0-beta.1`. Commit and push it.
2. `git tag -a <version>` with the notes as its message, one line starting with `- ` for each thing that changed: the bridge shows those lines. Push the tag.

The tag starts `.github/workflows/release.yml`. It builds all boards in ESP-IDF's own container and signs them. It refuses when the tag isn't what `version.txt` says, when the notes are missing, when a key isn't the one whose public half is in `certs/`, and when the page wasn't made small. Then it publishes the release at GitHub, a beta as a pre-release. `.github/workflows/pages.yml` follows by itself and builds the [website](https://namibridge32.ctsite.cc/) anew: `tools/pages.py` fetches the latest release and the newest beta, compares them with their `SHA256SUMS`, and lays out `firmware/` and `install/`. The relay for usage statistics isn't part of it: a report of a new shape needs it deployed first.

A release at GitHub has the files above, `SHA256SUMS`, and `symbols-<version>-<board>.elf.gz`, which turn the addresses of a crash into source lines ([usage-statistics.md](usage-statistics.md#where-it-crashed)).

What it needs, once: the repository's secrets `NB_SIGNING_KEY_ECDSA` and `NB_SIGNING_KEY_RSA3072` with the text of the two keys, and Pages with *GitHub Actions* as its source. A fork has keys of its own, and their public halves in `certs/`.

The version is `version.txt`. The key is `keys/signing_key_ecdsa.pem`, not in the repository: **without it a bridge takes updates only after somebody has switched off Official Versions Only on it**, so keep the backup.
