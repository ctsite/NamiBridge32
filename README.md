# NamiBridge32

Firmware that turns an ESP32 Zigbee gateway into a bridge that runs by itself: Zigbee and Bluetooth devices, a web page to run them, triggers, and MQTT. No server beside it, no account, no cloud.

It installs from Tasmota's own upgrade page, without opening the case, and speaks Tasmota's MQTT: topics, names and JSON stay as they were, so what listens to a Tasmota Zigbee bridge goes on working. On the Sonoff Zigbee Bridge Pro it takes over the whole Zigbee network, and nothing has to be paired again.

Website: <https://namibridge32.ctsite.cc/>, also in [繁體中文](https://namibridge32.ctsite.cc/zh-TW/), with a [demo](https://namibridge32.ctsite.cc/demo/) of the bridge's page. Firmware: [Releases](https://github.com/ctsite/NamiBridge32/releases).

## Boards

| | |
|---|---|
| Sonoff Zigbee Bridge Pro (ZBBridge-P) | Zigbee, Bluetooth, Wi-Fi |
| ZB-GW03 V1.2 (eWeLink Zigbee gateway) | Zigbee, Ethernet, Wi-Fi |
| SMLIGHT SLZB-MR5U | Zigbee, Bluetooth, Ethernet, Wi-Fi, a [Thread](docs/thread.md) border router on its second radio, and [HomeKit or Matter](docs/smart-home.md). Tried on one board, over Wi-Fi, without a device or a network cable |

Pins, radio firmware and partition layouts: [docs/hardware.md](docs/hardware.md).

## Status

| | |
|---|---|
| Runs in homes | Three Bridge Pros since December 2026, the largest with some 55 Zigbee devices. All three took over a Tasmota bridge's network from its backup |
| Works on a board | Installing over Tasmota with its Wi-Fi kept, from one slot to two on both boards, updates from a file and from the project's site, the rescue system and back, updating both kinds of Zigbee radio, triggers and webhooks, groups, the map, MQTT, a LampSmart Pro lamp, a Yeelight lamp, requests that wait for news of the devices, reading the model of battery sensors when they wake (most answered the first time, one the sixth, and one woke and missed the question), a ZigRouter set up for a lamp and reading it over Wi-Fi when the page tests that, and a ZB-GW03 that strengthens another NamiBridge32's Zigbee network, with its devices' names and its map, and on a network cable takes a ZigRouter's place for a lamp, in that same test and when the bridge's radio said that Zigbee hadn't delivered a message, and on the SLZB-MR5U Zigbee, Thread, Bluetooth and Wi-Fi beside each other for hours, with a computer in the home's network that reached the bridge through its Thread network |
| Tested in QEMU and on a computer only | Links between switches, lamps behind a wall switch and groups from before on a ZB-GW03, putting the page on a phone's home screen (a simulated iPhone), Home Assistant's discovery (against its documented rules, not a real one), going back to Tasmota from a board that has two slots, a ZigRouter that a device reports to as well, encrypted Xiaomi sensors, Tuya's `TS0601` devices, and since 0.16.0 that only a cable or a Wi-Fi with an address leads to the internet (of the boards, the SLZB-MR5U alone had that before the release, over Wi-Fi) |
| Never tried | The web installer on a board, a Zigbee device on a ZB-GW03, updating a Zigbee device's own firmware, pulling the network cable while the bridge runs, the SLZB-MR5U on a cable or with a device, Thread with a device or with Home Assistant, HomeKit and Matter with a real app: only with aiohomekit and matter.js, and made-up devices |

Versions like `0.10.0-beta.1` are betas. They are among the [releases](https://github.com/ctsite/NamiBridge32/releases) marked as pre-releases, and bridges are offered them only when *Channel* on their Firmware page is set to Beta.

## What it does

- **Devices.** Switches and lamps are run from the list, key by key. Every device has a name, and so has every key of a wall switch. One that has to be paired again, after a new battery for example, keeps its names and triggers. Readings are shown as Tasmota's list has them.
- **Battery devices that sleep** are read the moment they wake: say what you want to know, and the bridge asks when it hears the device. The page shows each question and what came of it, which helps to find out why one doesn't answer. Not on the ZB-GW03.
- **Triggers.** When something happens, do something: switch a device, call a webhook, send a message over MQTT. By a device, the time, sunrise and sunset, or a start.
- **Links** for two-way switches, which don't set each other off for ever.
- **Circuits.** Lamps that a wall switch cuts off from power are bound to its key: whoever turns the lamp on turns on the key first ([docs/circuits.md](docs/circuits.md)).
- **Over Wi-Fi when Zigbee doesn't get through.** A [ZigRouter](https://github.com/ctsite/ZigRouter) beside a device sends it the command, and so does another NamiBridge32 that strengthens the network, over Wi-Fi or a cable ([docs/wifi-backup.md](docs/wifi-backup.md)). It needs ZigRouter 0.8.0 or later.
- **Groups** with names, those that were in the network before included.
- **A map of the network** in 3D, with how strong each link is.
- **Bluetooth**, on boards with room for it: sensors of Xiaomi, Qingping, BTHome, ATC and pvvx, and LampSmart Pro lamps.
- **Yeelight lamps** on Wi-Fi, beside the Zigbee ones.
- **Tuya devices**, the `TS0601` family included, by the definitions of zigbee-herdsman-converters. Tasmota's `.zb` files can be uploaded for others ([docs/drivers.md](docs/drivers.md)).
- **New firmware for Zigbee devices**: when a device is read again, the page looks in Zigbee2MQTT's public list and asks before it installs anything.
- **MQTT** as Tasmota has it ([docs/mqtt.md](docs/mqtt.md)). The devices show up in Home Assistant by themselves. On the Bridge Pro that is switched on among the MQTT settings.
- **HomeKit or Matter**, on the SLZB-MR5U: the devices in Apple's Home app, or in any app that knows Matter. You choose which of them, and which keys of a wall switch ([docs/smart-home.md](docs/smart-home.md)).
- **The web page** is in English and 繁體中文, and comes from the bridge.

## Installing

**Save the old bridge first.** Installing NamiBridge32 removes Tasmota, its rescue system included. A copy of Tasmota, its settings and its Zigbee network is the only way back, and what the new bridge takes over from:

```sh
tools/tasmota_backup.py save 192.0.2.7 --out ~/backups/bridge
tools/tasmota_backup.py install ~/backups/bridge 192.0.2.7 namibridge32-<version>-<board>.bin
```

Then, on the new bridge's page: Zigbee network › Take Over a Tasmota Bridge › Use Its Backup. The whole way, and the way back: [docs/import.md](docs/import.md).

**Two bridges must never run in one Zigbee network.** After the new one took over, the old one stays unplugged.

The network can't be taken over on a ZB-GW03: its devices are paired anew.

For a board without Tasmota, and for the SLZB-MR5U, there is a [web installer](https://namibridge32.ctsite.cc/install/) that writes the chip by USB or a serial adapter. It has the latest release, never a beta ([docs/installer.md](docs/installer.md)).

**Keep the power on until the page opens**: after the installation the bridge restarts once more by itself, to use Tasmota's space for its own second version. Six short times of power in a row bring back the version before (it has one after the first update). Tasmota's bootloader stays. On a ZB-GW03 today's `tasmota32.bin` is too large to go back to over the network; that takes a cable ([docs/firmware-update.md](docs/firmware-update.md)).

## Updates

The bridge looks for a new version on the project's website once a day, or when somebody presses *Check for Updates*. The page then says so, and installs it only when told to. It takes only versions signed by this project, unless **Official Versions Only** is off. A file can be uploaded as well. **A bridge with 0.10.0 or older installs 0.11.0 first**, which makes the room for later versions. [docs/firmware-update.md](docs/firmware-update.md) has the rest, and how a release is made.

## Usage statistics

From 0.11.0 on the bridge's page asks once whether the bridge may report, once a day, its version and board, the kinds of its devices with maker and model of the Zigbee ones, and its restarts and crashes. Nothing is sent without a yes, and never a name, an address or a reading. The [privacy page](https://namibridge32.ctsite.cc/privacy/) says it all, and [docs/usage-statistics.md](docs/usage-statistics.md) how it works. A build with `CONFIG_NB_USAGE_URL=""` hasn't got it; whoever publishes builds of their own should set that.

## Building

With [ESP-IDF](https://docs.espressif.com/projects/esp-idf/) v6.1.1 and its Python environment:

```sh
. ~/esp/esp-idf-v6.1.1/export.sh
tools/build.sh zbbpro        # or zbgw03, mr5u
```

The image is `~/esp/build/namibridge32/<board>/namibridge32.bin`; `NB_BUILD_ROOT` changes the folder. With Node.js the web page inside is made smaller; without it, it is only larger.

The SLZB-MR5U also needs the SDKs of HomeKit and Matter, which `tools/setup_sdks.sh` fetches, several GB of them. [docs/smart-home.md](docs/smart-home.md#building-it) says how to build without.

Without the project's signing key the image is unsigned. Tasmota takes it as it is. A bridge that runs NamiBridge32 takes it once **Official Versions Only** on its Firmware page is off, and takes the project's versions again afterwards.

## Trying it without a bridge

| | |
|---|---|
| `tools/mock_server.py --port 8090` | The page with a made-up home, at <http://127.0.0.1:8090/>. `--help` lists what can be set |
| `tools/build.sh emulator && tools/emulator.py --fresh` | The whole firmware in Espressif's QEMU, at <http://127.0.0.1:8032/> |

## Tests

| | |
|---|---|
| `make -j4 -C test/host` | The firmware's logic on this computer, with made-up radios and devices. Needs one earlier build, which fetches cJSON |
| `tools/i18n.py check` | The texts of the page in both languages |
| `node test/web/test_page.mjs` | The page, in a Chrome without a window |
| `node test/web/test_installer.mjs` | The web installer, the same way |
| `node test/web/test_site.mjs`, `test_demo.mjs` | The website and its demo, the same way |
| `node --test test/relay/worker_test.mjs` | The relay for usage statistics |
| `test/emulator/test_home.py` | The firmware in QEMU with a made-up home. After `make -C test/host fake_home && tools/build.sh emulator` |
| `test/emulator/test_update.py` | Updates, and the way in from Tasmota and back. Needs the signing keys `tools/build.sh` looks for in `keys/`; for your own, `espsecure generate-signing-key` makes them |

## Documents

[Web page](docs/web-ui.md), [HTTP API](docs/http-api.md), [MQTT](docs/mqtt.md), [triggers](docs/triggers.md), [circuits](docs/circuits.md), [over Wi-Fi](docs/wifi-backup.md), [Thread](docs/thread.md), [Smart Home](docs/smart-home.md), [drivers](docs/drivers.md), [moving in from Tasmota](docs/import.md), [updates](docs/firmware-update.md), [usage statistics](docs/usage-statistics.md), [web installer](docs/installer.md), [boards](docs/hardware.md).

## Licence

GPL-3.0-or-later, see [LICENSE](LICENSE). What others made and the firmware or the installer contains is in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

NamiBridge32 isn't connected with Sonoff, ITead, SMLIGHT, Xiaomi, Tuya or Tasmota.
