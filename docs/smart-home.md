# Smart Home: HomeKit and Matter

The SLZB-MR5U shows the bridge's devices in the app of a smart home: in Apple's Home app by **HomeKit**, or by **Matter** in any app that knows it, Apple's, Google's and Amazon's among them. One of the two at a time, and neither until somebody chooses one. The other boards haven't the memory for it.

These are the features `homekit` and `matter`, `CONFIG_NB_HOMEKIT` and `CONFIG_NB_MATTER`, `USE_HOME` for what they share. The code is `components/nb_home`, and `zb_home.c` in `components/nb_zigbee` says what each device is there.

## Which devices

- **Somebody chooses first, and switches it on after that.** What a device is ticked for is asked before the restart that switching on needs, so nothing turns up in the app only to go again.
- The unit is a **device**, and of a switch with several keys each **key**. A remote is one, and so is a sensor with all it measures.
- Until somebody has chosen, all of them are shown but those silent for 30 days.
- **New devices are shown by themselves**, unless that is switched off: once they were read to the end and have a name, or ten minutes later.
- HomeKit and Matter share the choice.
- There is room for 149 devices with HomeKit and for 130 parts with Matter, where each key counts. A new device that finds none isn't shown.

**An app knows a device by its number alone**, and keeps its room, its scenes and its automations by it. So each number is given once: one that is taken out and comes back is who it was, and no device ever gets the number of another. They are in `/fs/nami/home.json`, written before they are used. Where to go on counting is in the settings as well, 32 numbers ahead, so that a lost file costs the app its rooms but never mixes two devices up.

## What a device is there

| Device | HomeKit | Matter |
|---|---|---|
| a lamp | Lightbulb | On/Off, Dimmable, Color Temperature or Extended Color Light |
| a key of a wall switch | Switch | On/Off Plug-in Unit |
| an outlet | Outlet | On/Off Plug-in Unit |
| a curtain or a blind | Window Covering | Window Covering |
| a button of a remote | Stateless Programmable Switch | Generic Switch |
| a door or window, movement, vibration, water, smoke, CO | its sensor; vibration is movement | its sensor; vibration is movement |
| temperature, humidity, light | its sensor | its sensor |
| pressure | not shown | Pressure Sensor |
| CO2, PM2.5 | its sensor | not shown |
| a battery | Battery | Power Source |

A device of which nothing fits isn't in the list to choose from, and the page says why: `none`, there is nothing to it, or `kind`, the app has no such thing.

**Presses** of a remote or a scene switch have three names in both apps:

| In the app | What the device said |
|---|---|
| once | `single`, `on`, `toggle`, a scene, turned up |
| twice | `double`, `off`, turned down |
| long | `hold` and its like, shaken |

**A lamp behind a wall switch** ([circuits.md](circuits.md)) is off while its key is, and not called broken. Switched on in the app, its key goes on first.

**What the app asks for always goes to the device**, also when the bridge has it that way already: after a power cut, or a message that got lost, what it has may be old. Matter's SDK compares the two and does nothing when they are the same, so that is done before it (`on_command()`).

**It stays in the app** until the device says that it is so, for three seconds at the most (a curtain gets a minute and a half), so that a slider doesn't jump back. Then the app is told how things are.

## Pairing

The page shows a code and its QR code. Each platform's is made up on the bridge when it is switched on for the first time, and stays the same. Whoever has the code can add the bridge, so it is only in the answer of `GET home/pairing`, for somebody signed in, and never in a log line.

- **HomeKit** lets one app pair, which then invites others itself.
- **Matter** lets several apps have the bridge. It can be added for as long as a page shows the code, and a quarter of an hour longer.
- An app that removes the bridge is forgotten. The page can put out one of them (Matter) or all.
- Switching between the two, or off, needs a restart and keeps the pairings of both.
- A factory reset makes new codes and forgets everybody.

Neither was certified by Apple or the Connectivity Standards Alliance. The apps say so when the bridge is added, and go on when somebody confirms it.

## How it is built

- **One task, `home`, makes every call into the SDKs.** The bridge's own task and the web server only leave a note for it. Nobody who holds the bridge's lock may call into an SDK: both have locks of their own, and call the bridge from within.
- It fetches a copy of each device that changed, decides whether it is shown, and tells the app what is different from what it told last.
- **A device whose shape changes is made anew** under its number: one more endpoint, or a lamp that turns out to have colours. HomeKit does the same for a name, since its server may be sending the old one just then.
- **Matter's network is ours.** The SDK's own code sets Wi-Fi up, changes its mode and connects by itself. That is wrapped away (`CMakeLists.txt`), and an app that asks for the bridge's network is told of a cable that is plugged in.
- **A bridged device's values aren't stored.** The SDK would write the flash at every switching of a lamp, and keep four entries for each endpoint in `nvs`, which a large home would fill.
- **An app sends a scene as one command for each lamp, all at once**, and Matter's SDK is made for a device that is one lamp. Five of its limits are wider here, each found by a scene that went wrong (`boards/sdkconfig.matter`, `chip_project_config.h`):

  | | the SDK's | here | what happened at the limit |
  |---|---|---|---|
  | commands under way | 8 | 64 | the others were refused, and the app's subscription ended with it, so that it heard nothing more |
  | answers that wait to be confirmed | 15 | 64 | the lamp was switched, and the app never told |
  | things that have changed since the last report | 8 | 192 | everything was told anew, which took 7 seconds with 80 parts |
  | how far behind the newest a message may be | 32 | 256 | one that got lost was confirmed when it was sent again, and not carried out |
  | messages that wait for their turn | 40 | 96 | the SDK ends the program when there is no room, so packets beyond 64 are dropped before that |

- **Matter's packets are in the PSRAM** (`__wrap_memp_malloc()`, `our_udp_came()`). Each answer takes 1.6 KB until it was confirmed, and what came in kept one of Wi-Fi's 32 buffers until its turn: a scene for 45 lamps left 1.5 KB of the internal memory.
- **HomeKit's other hubs and phones hear of a scene as a whole.** What changes waits for them in a queue, and the SDK drops what finds no room there: of 44 lamps they heard of 16. It holds 255 now (`NEWS_WAITING`). Eight of them can be connected at a time, which is as many as the SDK keeps sessions for.
- **What a device was isn't told once somebody has asked for something else** (`home_held()`). Both are looked at under one lock, or a lamp that was switched off just then is on again in the app for three seconds.
- **Matter's clusters are found by a table** (`known()`). The SDK goes through a list of them all, twice for each, whenever something is to be reported.
- Most of the memory both need comes from the PSRAM.
- Three crashes in a row within the first five minutes, and it stays off (`failed`, `crashes`) until the power was away or somebody restarts the bridge.

**Who answers in the network has to be known there.** A bridge that had just started didn't know the hardware address of who wrote to it over IPv6, and on some access points its question for it got lost, for up to a minute. So `neighbors.c` in `components/nb_net` takes it from the packet that came in. Without that, pairing with Matter soon after a start mostly failed there.

## Building it

Both come from SDKs that aren't part of ESP-IDF: Espressif's [HomeKit Accessory Development Kit](https://github.com/espressif/esp-homekit-sdk) and [ESP-Matter](https://github.com/espressif/esp-matter). `tools/setup_sdks.sh` fetches the versions this was made with and puts them into the folder of `NB_SDK_DIR`, which is `~/esp` when it isn't set. Matter's takes several GB.

Without them `tools/build.sh mr5u` says what is missing. `NB_OPTIONS='CONFIG_NB_HOMEKIT=n CONFIG_NB_MATTER=n'`, with a build directory of its own (`NB_BUILD_ROOT`), builds the rest.

**In the emulator**, with both:

```sh
NB_OPTIONS='CONFIG_NB_HOMEKIT=y CONFIG_NB_MATTER=y' NB_BUILD_ROOT=<a folder> tools/build.sh emulator-s3
NB_EMULATOR=emulator-s3 NB_BUILD_ROOT=<the same> test/emulator/test_home.py homekit matter
```

They add the bridge as an app does, by its address instead of looking for it. What they need is at the beginning of `test/emulator/home_apps.py`.

Most of what is listed above only shows in a large home, so run them with `NB_COPIES=3` before it as well: three homes in one, 44 devices, 78 parts with Matter. Up to 16 commands are sent at once there and five at a time beyond that, as Matter's rules ask of an app. `NB_AT_ONCE` sets another number, and `NB_APP_LOG=<file>` with `DEBUG=1` keeps what matter.js says.

QEMU's hardware for SHA doesn't read from the PSRAM as the chip's does, so Matter's packets stay in internal memory there. That they are in the PSRAM only runs on a board.
