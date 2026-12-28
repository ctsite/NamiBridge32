# Moving in from Tasmota, with a way back

`tools/tasmota_backup.py` saves everything a Tasmota Zigbee bridge has, turns it into one file for NamiBridge32, and can put Tasmota back later. It needs Python 3 and the bridge's web page, nothing else. [The web installer](installer.md) hands it out together with the firmware, and leads through the steps below, the way back included.

**The folder it writes holds passwords and the Zigbee network's keys.** Keep it on your own computer and out of any repository. The files in it are readable by their owner only.

## The same board: Tasmota out, NamiBridge32 in

```sh
tools/tasmota_backup.py save 192.0.2.7 --out ~/backups/bridge      # --password …, when Tasmota's page has one
tools/tasmota_backup.py install ~/backups/bridge 192.0.2.7 namibridge32-<version>-<board>.bin
```

1. `save` takes some minutes. Tasmota goes on working; only the level of its logs is changed, and put back.
2. Read `REPORT.md` in the folder: what comes along, and what is left to do by hand.
3. `install` refuses an image for another board, a backup of another bridge, and one without the firmware. Which board it is, it reads from the template in the backup (the pin of the Zigbee radio), and it refuses one it doesn't know. Then Tasmota fetches the image from this computer and installs it, in one to two minutes. Its Wi-Fi network is kept.
4. On the new bridge's page: Zigbee network › Take Over a Tasmota Bridge › Use Its Backup, and `namibridge-import.jsonl` from the folder. Triggers, drivers and the MQTT server are set at once, the devices after Take Over. Nothing has to be paired again.

**Step 4 is for the Sonoff Zigbee Bridge Pro.** The radio of the ZB-GW03 can't be given another coordinator's address and keys, so there the devices are paired anew. The backup is worth having all the same, as the way back.

A device that says something before step 4 is asked who it is and listed without its name. That is no harm: the backup's list takes its place.

## Another board

`save` as above. The new bridge can also read the old one itself while it runs (Take Over a Tasmota Bridge, with its address): that brings the network, devices, names and keys, and no triggers. Either way **the old bridge must be off for good before the new one's Zigbee runs in its network**: two coordinators in one network lose devices. The new bridge doesn't check that: its page asks you whether the old one is unplugged. If you plug it in again later, turn off Zigbee on the new one first.

**To get the new bridge ready while the old one still runs the home**, switch the new one's Zigbee off first, then give it the backup: triggers, drivers and MQTT are set. **Take Over** then puts the devices and their names in place as well, while the old bridge goes on: they are listed, greyed out, and nothing is sent. Leave its MQTT off as long as the old one is on, or both answer on one topic. When the old one is unplugged: Zigbee on, MQTT on. The question before that names the old bridge. What was paired or renamed on the old bridge since the backup is missing, so save it anew and take over once more when that was long ago.

## Back to Tasmota

```sh
tools/tasmota_backup.py back ~/backups/bridge 192.0.2.7
```

It starts Tasmota's rescue system, uploads `tasmota.bin` there, compares the settings with the backup, and brings back the files, which NamiBridge32's own file system has replaced. Tasmota's settings are never touched by NamiBridge32, so Wi-Fi, rules and names are there at once. It takes about five minutes. Restart Tasmota once afterwards, so that its scripts run.

- With **two slots**, which every installation ends with since 0.11.0, there is no rescue system, and `back` has NamiBridge32 itself install `tasmota.bin`. It has to fit into 1856 KB.
- **On a ZB-GW03 it usually doesn't**: Tasmota's `tasmota32.bin` has 1872 KB in 13.2 and 2190 KB in 16.1. `save` says so before anything is installed. What is left then is `flash.bin`, written by a cable with the case open, or a smaller build of Tasmota.
- **Tasmota's file system has 320 KB then**, on a Bridge Pro 1344 KB before. The smallest files go back first, so scripts and drivers do; a radio's firmware (`.hex`, some 500 KB) stays in the backup. Tasmota runs without it.
- If the page has an admin password, start with Firmware › Start Tasmota's Rescue System (or Install Tasmota from a File) by hand. `back` goes on from there.
- The Zigbee network is in the radio. It is the same one as long as NamiBridge32 continued it; what was paired in the meantime is in the network, and Tasmota asks for its name.
- **An update of the CC2652P erases its memory.** NamiBridge32 puts the network back from its own settings, so Tasmota finds it there afterwards as well.
- `flash.bin` is for the case that nothing answers any more: the whole flash, for a programmer on the open board.

## The folder

| File | |
|---|---|
| `flash.bin` | all 4 MB |
| `tasmota.bin` | the firmware cut out of it, as Tasmota's upload takes it |
| `config.dmp` | the settings, Tasmota's own format |
| `files/` | the file system: Berry scripts, drivers, data |
| `commands.json` | the answers to the commands that show settings, rules and timers |
| `zigbee.jsonl` | the answers about the Zigbee network and its keys |
| `namibridge-import.jsonl`, `REPORT.md` | made from all of these by `convert`, which can run again |

## What is converted

| Tasmota | Here |
|---|---|
| Zigbee network, devices, names and names of endpoints | the same |
| What an alarm sensor is about (`Config` in Tasmota's list, such as `A01.2`) | the same, so that a door is told as `Contact` before the sensor has answered a single question. Where Tasmota doesn't tell, Tuya's `TS0202`, `TS0203`, `TS0205` and `TS0207` go by their model, until the sensor says |
| Devices' own link keys and frame counters | the same, only with a radio that speaks ZNP |
| `.zb` files | drivers |
| MQTT server and topic | the same, on if Tasmota was connected |
| Latitude and longitude | the place for sunrise and sunset, unless they are Tasmota's default |
| `Rule1` to `Rule3`: `ZbReceived`, `Event`, `Time#Minute`, `Time#Sunrise`, start, with `ZbSend`, `Publish`, `Event`, `Delay`, `Backlog` | triggers |
| `_persist.json` of `zb_two_way_switch.be`, `zb_group_switch.be` | two-way switches, triggers for groups |
| Remotes named `#lamp`, `g_100`, `e_event` (`zb_remote_switch.be`) | triggers, `e_` with 1 and 0 in turn |
| Lamps in `yeelight.be` | names for the `YeeLight` command, and triggers for the events it waits for, on with full brightness |
| `tasmota.add_rule()` in scripts that `autoexec.be` loads, when it only does known things | triggers. A pattern is a trigger for every report, a list of them one for all in one message, as Tasmota runs them. A device's name stands for those of its keys that have no name of their own, since the others are told under theirs. A list, and an action that takes turns (`{alt}`), need firmware with the feature `messages` |
| Everything else: other Berry code, timers, rules with conditions in them | a note with its line, in `REPORT.md` and on the page |

Berry scripts are programs. What isn't understood for certain is never guessed, only noted.

## `namibridge-import.jsonl`

One JSON object per line, UTF-8, in this order:

| Line | |
|---|---|
| `{"namibridge32":"import","v":1,"host","name","tasmota","at","devices"}` | the head. `host` is the old bridge's address |
| `{"cmd","answer"}` | a command of the old bridge and its answer: `Status 0`, `ZbConfig`, `ZbStatus1`, `ZbStatus3 <n>`, `ZbZNPSend …`. The firmware reads them as if it asked the bridge (`nb_move.c`) |
| `{"put","body"}` or `{"put","text"}` | a document for the [HTTP API](http-api.md): `mqtt`, `rules`, `drivers/<name>.zb`. The page sends these; triggers are added to those already there |
| `{"note","name","line","text","why"}` | what has to be done by hand |

The page sends the head and the `cmd` lines to `POST zigbee/move/file`, and the rest to where it belongs. A reader ignores lines and keys it doesn't know.
