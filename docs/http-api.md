# HTTP API

What the page uses, at `http://<bridge>/api/`. JSON both ways unless noted.

## Access rules

- Every request that changes something needs the header `X-Nami: 1`.
- With an admin password: `POST login` gives a session cookie, 30 minutes idle, 7 days at most. Without one, requests from the home network count as signed in, if `Host` is the bridge's address or name.
- Errors are `{"error": "<code>"}`. Codes are stable; the page has a text for each (`e.<code>` in `i18n/ui/`). 400 the request, 401 `login_required`, 403 not from here, 404 `no_…` or `not_found`, 409 not now, 429 `too_many_attempts` with `retry_s`, 5xx the bridge.
- JSON nested deeper than 32 is `bad_request`, and a body has to be there within 20 seconds, files excepted: the bridge serves one request at a time.
- Every JSON answer has the running version in the header `X-Nami-Version`, so that a page from before an update notices.
- Every answer to whoever is signed in has `X-Nami-Update`: a newer version the bridge knows of, or nothing. `GET info` has the same as `update`, `null` for none ([firmware-update.md](firmware-update.md#looking-once-a-day)).
- `info`, `reach`, `lang` and `login` are open. During setup, on the hotspot, so are `wifi/…`, `time` and `setup/finish`.

## For those who ask a Tasmota bridge

`GET /cm?cmnd=<command>` answers as Tasmota's web server does, so that ZigRouter and other tools find out what the devices are called without knowing which bridge it is: `ZbStatus1` lists every Zigbee device with its short address and name, `ZbStatus2 <device>` one with its keys' names, IEEE address, model and endpoints, `ZbStatus3 <device>` its values as well. `<device>` is a name, `0x1A2B` or its place in the list, from 1. A list is never cut short, however long it is. Bluetooth devices aren't on it.

It only reads: every other command answers `{"Command":"Unknown"}`, and so do these while Zigbee is off or strengthens another network. With an admin password it takes that one by basic authentication, user `admin`; 401 without. Not from the setup hotspot.

## Zigbee

| Request | |
|---|---|
| `GET zigbee` | `on`, `state` (`online`, `starting`, …, `disabled` while switched off), `firmware`, `firmware_file` (the kind of file `zigbee/firmware` takes: `gbl` or `hex`), `devices`, `permit` seconds left, `channel`, `pan`, `ieee` |
| `PUT zigbee` | `{"on"}` switches Zigbee on or off, on every board; `restart` tells whether the bridge restarts for it. While it is off, `devices` still lists its devices as they were, and what needs them answers `zigbee_off`. After taking over from a bridge while Zigbee was off (`after` in `GET zigbee`), switching it on needs the same address, `{"on":true,"after":"…"}`: whoever sends it says that this bridge is unplugged. `changed` without it. Nobody asks that bridge |
| `POST zigbee/permit` | `{"seconds"}`, 0 closes |
| `POST zigbee/new-network` | leaves the network and forms another |
| `GET zigbee/network` | the network **with its keys**, a backup file. `PUT` continues it here |
| `POST zigbee/firmware` | the radio's image as the body. `no_bootloader`, `not_radio_firmware`, `upload_failed`, … |
| `GET zigbee/names` | names from a Tasmota bridge: `running`, `done`, `total`, `waiting`, `error`; with `?list=1` also `names` |
| `POST zigbee/names` | `{"host","password"}` starts reading; `DELETE` forgets what waits |
| `… zigbee/move` | take the place of a Tasmota bridge, see below |

## Devices

| Request | |
|---|---|
| `GET devices?since=<rev>` | `rev`, `all`, `state`, `permit`, `presses` and the `devices` that changed since, were heard (told at most once a minute) or stopped answering; all of them without `since`. With `&wait=<seconds>` it waits until there is something new: [Waiting for news](#waiting-for-news) |
| `PATCH devices/<ieee>` | `{"name","eps":{"2":"Fan"}}`, an empty name removes it. `name_taken` when somebody else has it, a key of the same device included; only keys of two remotes may share one. Then nothing is changed, and `names` has each one that was refused: `{"error":"name_taken","names":[{"ep":5,"dev":"<ieee>","at":2}]}`, where `ep` is the key it was for, 0 for the device, and `dev` and `at` who has it, the same way; without `dev` it isn't known. `name`, for one that is too long (64 bytes), has `names` with `ep` alone; `no_endpoint` for a key it doesn't have. `mqtt`, with the feature `topics`: what is sent alone, under what name, and what the server keeps ([mqtt.md](mqtt.md)); it replaces the whole object, `null` removes it. `topic` for a name that can't be one, `too_many`. With the feature `circuits` ([circuits.md](circuits.md)): `{"fed":{"dev","ep"}}` for a lamp, the key of a wall switch that cuts it off from power, `{"fed":{"plain":true}}` for a switch the bridge doesn't know, `null` for none; `{"others":[1]}` for a switch, its keys that have ordinary bulbs as well. Refused with `fed`. With the feature `relay` ([wifi-backup.md](wifi-backup.md)): `{"relay":{"by":"<ieee>"}}`, the ZigRouter that carries what Zigbee doesn't deliver, `null` for none. The device is bound to it as well, which is written into the device, unless `"reports": false` goes along: then nothing is written there, and what it says by itself while Zigbee doesn't reach it isn't heard. Refused with `relay`: that is no ZigRouter of this network, or the device can't have one; `too_many` after 8 of them |
| `DELETE devices/<ieee>` | asks it to leave and forgets it |
| `POST devices/<ieee>/interview` | asks it again what it can do |
| `POST devices/<ieee>/command` | `{"ep","cmd","v":[…]}` with Tasmota's command names, or `{"ep","read":[…]}` |
| `POST devices/<ieee>/reads` | Only with the feature `read_later`, for a device that sleeps (`sleepy`), though any Zigbee device is taken: asks it for `{"read":[…]}`, names or `{"name","ep"}`, or `"0402/0000"` for cluster and attribute, 8 at most, once at once and then whenever it says something, for a day (`components/nb_zigbee/src/zb_reads.c`). `"often":true` asks every 6 seconds as well, for 5 minutes. It takes the place of what was asked of the same device before; four devices at a time. It marks nobody as not answering, and nothing of it survives a restart. `unknown_attribute`, `bad_request` for none or more than 8, `too_many` devices, `busy` (a device is updated, or another is asked often), `not_supported`, `zigbee_off` |
| `GET devices/<ieee>/reads` | `state`: `none`, `waiting`, `done`, `expired` (a day went by), kept for an hour after its end; `since`, the seconds since it was asked for; `often`, how many seconds more, only while it does; how many times it was `asked`, `got` a question and `woke`; `items`: `[{"name","ep","state","value","status"}]`, `state` one of `waiting`, `value`, `none` (it says that it doesn't have it, with ZCL's `status`), `silent` (it got the question and said nothing; it is asked again when it wakes, three times in all); `log`: `[{"ago","what","name"}]`, the newest first, 20 at most, `what` one of `asked`, `got`, `lost` (it never fetched the question), `woke`, `value`, `none`, `silent`. The device in `GET devices` has the same state as `reads` while there is one |
| `PATCH devices/<ieee>/reads` | `{"often"}`. `not_running` when nothing waits |
| `DELETE devices/<ieee>/reads` | ends it and forgets what came of it |
| `POST devices/<ieee>/settings` | Only with the feature `tuya`, for devices with `"settings": true`: asks it what it can set (`components/nb_zigbee/src/zb_tuya.c`). One device at a time: the one before is forgotten. What a maker's model in one version has is kept in the bridge's flash, so for the next like it only the values are read. `{"anew":true}` asks for everything all the same, and so does a request after `interview`. `not_supported`, `zigbee_off` |
| `GET devices/<ieee>/settings` | `state`: `none` (nobody asked, or another device was), `asking`, `ready`, `silent`; `items`: `[{"key","ep","value","busy","refused"}]`, `ep` only where each key has its own. `busy` until the device has said what it is now, `refused` when it stayed as it was. Without `value` it is known only that the device has it: with `busy` that is being read, without it the device didn't say, and it can be set all the same. Keys: `backlight` and `lock` 0 or 1; `led` 0 off, 1 while on, 2 while off, 3 always; `level` 0 to 2; `start`, after a power cut, 0 off, 1 on, 2 as before; `mode` 0 switch, 1 scene; `reverse`, `stay_off` 0 or 1; `turbo` 0 or 1, more power for the radio of SONOFF's ZBMicro |
| `PUT devices/<ieee>/settings` | `{"key","ep","value"}`. `no_setting`, `value` |
| `POST devices/<ieee>/relay` | Only with the feature `relay`: whether the device's ZigRouter reaches it. The ZigRouter reads whether it is on; nothing is switched. `relay` when none is chosen, `busy` |
| `GET devices/<ieee>/relay` | `state`: `none` (nobody asked), `working`, `done`; then `result`: `delivered` (it can be reached), `undelivered`, `not_near`, `busy`, `refused`, or what a ZigRouter's `state` may be, below |
| `GET relays` | Only with the feature `relay`: the ZigRouters in the network, `[{"ieee","state","host","ip","rssi","used"}]`, all but `ieee` only for those a device uses. `rssi`: of its Wi-Fi in dBm, 0 when it is on a cable, while there is a link. `used`: how many seconds ago it delivered something last; missing for never since the bridge started. To see which way packets get lost when a link won't come back, compared with what the ZigRouter counts itself: `hellos`, how often the bridge called it to begin a link, copies too, and `hello_ago` in seconds; of these `unsent` that the bridge's own network refused, with the last `errno`, and `no_arp` for which it had no hardware address, so that they waited for one; `welcomes`, the answers that came, and `welcome_ago`. All since the bridge started, and missing until the first. `state`: `ready`, `unknown` (not looked at yet), `no_key` (it hasn't taken its key yet), `off` (switched off on its page), `old` (its firmware can't), `no_wifi`, `away` (no answer over Wi-Fi), `offline` (not in its Zigbee network) |
| `POST devices/<ieee>/firmware` | Only with the feature `device_updates`, for devices with `"firmware": true`: asks it what it runs. `busy` while another one is updated |
| `GET devices/<ieee>/firmware` | `state`: `none` (with `busy` when another one is updated), `asking`, `silent`, `known`, `offered`, `sending`, `installing`, `done`, `failed`; `version`, `manuf`, `type` and, if it tells, `hw` (its hardware) as it says them, `to`, and while sending `sent`, `size`, `left` (seconds), `stopping`. `why` it failed: `stopped`, `silent`, `refused` (by the device), `bridge` (it was updated itself), `unsure` (taken, but no word of the new version). `room`: how many bytes a file may have, by what is free at that moment (since 0.12.0) |
| `PUT devices/<ieee>/firmware` | a Zigbee OTA file as the body, from its `1E F1 EE 0B` on. It is kept while the device fetches it, in PSRAM, or without that in flash behind the running firmware, and is gone with a restart. `ask_first`, `busy`, `not_ota_file`, `other_device`, `other_hardware`, `not_newer_device`, `too_large`, `flash` |
| `DELETE devices/<ieee>/firmware` | stops it, until the device installs. `not_running` |

A device has `ieee`, `node`, `name`, `model`, `manuf`, `type`, `sleepy`, `ready`, `battery` with `battery_at`, `seen` (both times UTC), `lqi` (of the last hop to the bridge; missing while unknown) and `eps`, each with `id`, `name`, `in`, `out` (clusters) and `values` under Tasmota's attribute names. While it is asked, `step` and `asleep`. `paired_again`, how often it joined though it was in the list already, since the bridge started; missing for not once (since 0.12.0). With the feature `circuits` `fed` and `others` as they were set, and for a lamp on a key `power`, `off` or `waking`, while it has none or starts, and `held`, the `Dimmer` and `CT` it will be told then. With the feature `relay`, and a ZigRouter chosen for it, `relay`: `by`, its `state` as in `GET relays`, and `now`, whether the device is reached that way at present, since Zigbee doesn't. A Bluetooth sensor has `"ble": true`, `rssi`, no `node`, and `0000` before its address; it answers `receive_only` to commands. A Bluetooth lamp has `lamp` instead of `rssi`, the number of apps and remotes it follows, and `0001` before a made-up address; it takes `Power`, `Dimmer`, `CT` and the `Dimmer…` steps, and its values are what it was last told. A lamp with `lan` is [one of Yeelight's](#yeelight-lamps). With the feature `tuya_devices` a `TS0601` device may have more `eps` than it says itself ([drivers.md](drivers.md)).

### Waiting for news

For programs that show the devices elsewhere and shouldn't ask every second. Since 0.13.0, where `features` of `GET info` has `devices_wait`; a version without it ignores `wait` and answers at once.

`GET devices?since=<rev>&wait=<seconds>` is answered as soon as there is news after `since`, or when the time is up, with what `GET devices?since=<rev>` would say at that moment. Then ask again with the `rev` of the answer. More than 25 seconds count as 25; without `wait`, or with 0, nothing waits.

- **What is news**: a device said a value, whether or not it is another one; a key was pressed; a device stopped answering or answers again; one was added, removed, renamed or set up differently; `state` changed; the network was opened for new devices or closed.
- **What isn't**: that a device was heard and said nothing of that. Its `seen` and `lqi` are in the next answer, 25 seconds later at the most. Nor do the seconds left of `permit` count.
- A press is told at once, everything else 0.1 seconds after the first of it, so that what comes together is told together. The bridge keeps the last 12 presses.
- **At once** as well with `since=0`, or when `since` is from before a restart or before a device was removed: `all` is true then, and `devices` is the whole list, which replaces the old one.
- **Two may wait at a time.** For a third, or when the bridge is short of memory, the answer comes at once with `"waited": false`, which is there only then. Ask again a second later, with `wait` as before: there may be room again.
- Whoever closes the connection makes room within a second or two. One connection can be used for one request after the other. Commands need one of their own, since the bridge reads nothing from a connection whose request waits.
- 401 `login_required` when a password was set meanwhile. When the bridge restarts there is no answer, so give a request up after some 40 seconds, or better, let TCP find out (keep-alive).
- Somebody who waits doesn't count as somebody who looks: Yeelight lamps, which only answer when they are asked, are asked every 30 seconds and not every 3.

### In place of a Tasmota bridge

Where `features` of `GET info` has `move`; `not_supported` elsewhere. The other bridge is asked over its web server and only read, except that its `WebLog` is 3 for the time of reading. What was read, keys included, waits in files here, also through a restart, and is never in an answer or the log.

| Request | |
|---|---|
| `GET zigbee/move` | `state`: `none`, `reading` or `ready`; `own`, how many Zigbee devices this bridge has; `error` of the last try. Reading: `step` (`network`, `devices`, `keys`), `done`, `total`, `devices` read so far. Ready: `host`, `devices`, `links` (devices with a key of their own), `channel`, `at`, `file` (it came from a backup), `here` (this very board was the old bridge), `same` (this bridge is in that network already, so nothing has to be paired again) |
| `POST zigbee/move` | `{"host","password"}` starts reading. Errors, here or later in `error`: `host`, `busy`, `no_answer`, `no_reply` (it was cut short), `password`, `not_tasmota`, `no_zigbee` (its Zigbee isn't running), `option66` (its `SetOption66` is on, so the keys would go to its MQTT server), `storage`, `memory` |
| `POST zigbee/move/file` | the backup of a bridge as the body, `namibridge-import.jsonl` ([import.md](import.md)), 192 KB at most. Only its head and its `cmd` lines are used here. Errors as above, and `bad_file` |
| `PUT zigbee/move` | `{"replace":true}` takes over and restarts the bridge. While Zigbee is off here, the old bridge may go on: its devices are listed from then on, and `GET zigbee` has its address in `after`. `not_read`, `has_devices` (without `replace` while there are devices here), `storage`. Whether the old bridge is unplugged isn't checked: with Zigbee on here it has to be before this is sent |
| `DELETE zigbee/move` | forgets what was read |

### As a repeater

With `{"repeater": true}` the radio strengthens another Zigbee network, and the bridge's own rests. `role` says `repeater` or `coordinator`, in `GET zigbee` and for whoever is signed in in `GET info`, also while Zigbee is off. `GET zigbee` then has `"repeater": true` and:

- `state`: besides the radio's own states `searching`, `choosing` and `joining`; `no_network` and `online` are about the other network.
- `error`, why it is on none: `""`, `none` (no network heard), `closed` (only ones that take no new devices), `failed`, `removed` (by its coordinator).
- `left`: seconds the search goes on.
- `networks` while choosing: `pan`, `channel`, `lqi`.
- `online`: `pan`, `channel`, `node` and `ieee` of this one there, `via`, the short address of the first hop to the coordinator (`null`: not known yet), `direct` when that is the coordinator, `lqi` of that hop (0: not known yet), `rssi` of the last message from it in dBm (`null`: none yet), `power` in dBm, `near`, how many devices it hears directly, `children`, how many of them are battery devices that go through it, and `silent_s`, how many seconds ago the coordinator said or confirmed anything (`null`: not yet). `online_s` counts since it is on that network, and `via_name` is what the first hop is called, once the names were read.
- `names`, what is known of the devices' names there: `running` while they are read, `host`, where they are from, `count` devices with `named` of them having one, `age` in seconds (`null`: not known). `error` of the last try, or `null`: `not_found` (no NamiBridge32 in the home knows this one), `password`, `no_answer`, `no_reply`, `not_tasmota`, `other` (the coordinator of another network), `memory`, `offline`; what was read before stays. `locked`: it takes a password each time. `due`: they are missing or old, and a page that shows them may ask now. After three tries without finding the coordinator that is over, until somebody asks.
- `test`, once there was one: `running`, `sent`, `answered`, and with an answer `avg`, `min`, `max` in milliseconds.
- `devices`: how many of its own rest. The list of devices has `"state": "repeater"`.
- `carrier`, whether it carries messages for the other network's bridge ([wifi-backup.md](wifi-backup.md)): `on`, the switch; `key`, that bridge has set it up; `linked`, and since then `bridge`, its address. Once it was used, since the start: `sent`, `failed`, `heard` (what devices said), and `used`, how many seconds ago.

| Request | |
|---|---|
| `PUT zigbee` | `{"repeater"}`, like `{"on"}` with a restart when it changes. `offline`: the bridge's own network isn't in the settings yet, so joining another would lose it |
| `POST zigbee/repeater` | `{"do":"search"}` looks for up to 30 seconds and joins when just one network is open; `{"do":"join","pan":"0x…"}` picks one of several; `{"do":"leave"}`. `{"do":"test"}` asks the first hop four times who it is, which switches nothing and takes some seconds; the result is in `GET zigbee`. `offline`: not now. `{"do":"carry","on":false}` switches off that it carries messages, at any time |
| `GET zigbee/near` | `devices` it hears directly in that network: `node`, `ieee`, `type` (`coordinator`, `router`, or `end` for a battery device that goes through it), `lqi` (0: not known, as of the last kind), and `name` when their coordinator told one. `offline`: it is on none |
| `POST zigbee/near/names` | Reads what the devices of that network are called from its coordinator, a NamiBridge32 or Tasmota (`GET /cm`). `{}` looks for a NamiBridge32 in the home that knows this repeater: where it was the last time, then every device that says by mDNS that it has a web page is asked `GET /api/reach`. `{"auto": true}` is the same for a page that asks because they are `due`, and asks the whole home no more after three failures. `{"host","password"}` asks that one, and the password isn't stored. It answers at once, how it goes is in `names` of `GET zigbee`. `busy`: it is reading already; `offline`: it is on no network |

What needs the bridge's own network answers `repeater`. The other network's key is never read from the radio.

## Bluetooth

Only with the feature `bluetooth`, which the ZB-GW03 doesn't have: there `state` is `none`, and the rest answers `not_supported`. Zigbee can be switched off there as well since 0.9.2.

| Request | |
|---|---|
| `GET bluetooth` | `on`, `state`, `lamp_left` (seconds of pairing or of listening for an app), `around` (about how many Bluetooth devices of any kind were heard in a minute) and `heard`: `id`, `model`, `name`, `rssi`, `age`, `encrypted`, `buttons`, `values`; `key`, in a build with the feature `keys`, when a key would help: `none`, or `wrong` when the one there is doesn't fit. A kept device has the same `key` in `GET devices` while it can't be read |
| `GET bluetooth/around` | Only with the feature `around`. `devices`, those heard that are neither sensors the bridge can read nor known to it: `mac`, `fixed` (false: it changes its address all the time), `name`, `model` (of a Xiaomi device), `company` and `service` (numbers of the Bluetooth SIG), `product` (Xiaomi's number for the model), `rssi`; 0 and `""` where it doesn't say. They are gathered for 15 seconds after each request, up to 48, the closest; ask again every few seconds, the first answer is empty. Meanwhile the bridge asks the devices for their names |
| `PUT bluetooth` | `{"on"}`. On takes a restart |
| `POST bluetooth/keep` | `{"id"}` from `heard`. `encrypted`, `too_many_sensors` |
| `PUT bluetooth/keys` | Only with the feature `keys`, as the next three; a build has it when `CONFIG_NB_BLUETOOTH_KEYS=y`, as the SLZB-MR5U does and the Bridge Pro by default does not. `{"id","key"}`, the key of a sensor that encrypts its readings, 32 or 24 hex digits. It is tried at once on what was heard last: `bad_key`, `wrong_key`, `no_device` (nothing encrypted heard from it). It is stored when the sensor is kept. No answer of this API ever has a key |
| `POST bluetooth/keys` | `{"view","locale"}` begins to fetch all keys of a Xiaomi account. `view` is a word of 16 to 32 characters that the page makes up, `locale` the language of Xiaomi's page (`zh_TW`). `busy`, `no_clock`, `memory`, `bluetooth_off` |
| `GET bluetooth/keys?view=` | `state`: `off`, `start`, `wait` (for somebody to scan the code, with `left` seconds), `fetch`, `done`, `failed` with `error`: `offline`, `expired`, `refused`, `changed` (Xiaomi answered something unknown), `memory`. `region` of `regions`, `found`, and `devices`, whose keys wait in memory for an hour: `id`, `name`. `qr`, the address of a picture, and `link`, which it holds, are there only for the `view` that began, since whoever has them can take over the sign-in |
| `DELETE bluetooth/keys` | Ends it, or forgets the keys that wait |
| `POST bluetooth/lamp` | `{"do":"pair"}` calls a LampSmart Pro lamp for 40 seconds in all four encodings, `{"do":"blink","way":0…3}` turns it off and on in one of them, `{"do":"keep","way"}` adds it and answers with its `id`, `{"do":"stop"}` ends any of it. `{"do":"follow","id"}` listens 30 seconds for an app or remote nearby, `unfollow` forgets them all. `no_pairing`, `too_many_lamps`, `bluetooth_off` |

`one_radio`: without a network cable only one of Zigbee and Bluetooth can run. `state`: `on`, `off`, `restart` (starts after one), `cable` (needs the network cable, or Zigbee switched off), `memory`, `failed` (it crashed at the last try), `none` (this board has none).

Who knows the id a Bluetooth lamp listens to controls it, so no answer, message or log line has it. It is in `sensors.jsonl` only.

## Yeelight lamps

Only with the feature `yeelight`, which the ZB-GW03 has since 0.12.0. The lamps are on the home's network, with *LAN Control* switched on in Yeelight's app.

| Request | |
|---|---|
| `POST yeelight` | calls for lamps for four seconds, or asks one alone with `{"host":"192.0.2.7"}`. `bad_address` |
| `GET yeelight` | `searching`, and `found`: `id`, `model`, `host`, `known` (it is a device already; its address is put right by being found) |
| `PUT yeelight` | `{"id"}` of a found one makes it a device. `no_device`, `too_many_lamps` (8), `memory` |

A lamp is then in `GET devices` with `"ble": true`, `0002` before its id, and `lan`, its address; it takes `Power`, `Dimmer`, `CT` and the `Dimmer…` steps, and `failed` says that it didn't answer.

## Thread

Only with the feature `thread` ([thread.md](thread.md)).

| Request | |
|---|---|
| `GET thread` | `on`, `state` (`off`, `starting`, `running`, `updating`, `no_firmware`, `old_firmware` and `new_firmware` for one that OpenThread doesn't work with, `failed` with `error`: `crashes` or `memory`), `firmware` of its radio once it has answered. While it runs also `role` (`detached`, `child`, `router`, `leader`; the first means no network yet), `name`, `channel`, `pan`, `devices` that have registered with this border router, `routers`, `children`, `via` (`wifi`, `ethernet`; missing while the border router isn't up, which is tried again after half a minute, then ever more rarely up to every 16 minutes), `others` (border routers in the same network), the prefixes `omr` and `on_link`, and `address`, the bridge's own within `omr`. Who can reach that from the home's network can reach Thread's devices |
| `PUT thread` | `{"on"}`. It needs no restart. On also ends `failed` |
| `GET thread/network` | `{"dataset"}`, the active dataset in hex: the network **with its keys** |
| `PUT thread/network` | `{"dataset"}` leaves the network and joins that one. `bad_dataset` unless it has everything a network needs |
| `POST thread/new-network` | leaves the network and makes another |
| `POST thread/firmware` | the second radio's image as the body, with the errors of `zigbee/firmware`. Thread stops for it and starts again after it |

`thread_offline`: Thread doesn't run. `busy`: an update, or the request before, isn't done.

## Smart Home

Only with the feature `homekit` or `matter` ([smart-home.md](smart-home.md)), and for somebody signed in.

| Request | |
|---|---|
| `GET home` | `platform` (`off`, `homekit`, `matter`) and `state` (`off`, `starting`, `on`, `failed` with `error`: `crashes`, `memory`, `storage` or `start`). Once it is on also `shown` and `max`, devices with HomeKit and parts with Matter, and `paired`, how many apps have the bridge |
| `PUT home` | `{"platform"}`. The answer's `restart` says whether the bridge restarts for it |
| `GET home/devices` | what can be shown, for the platform that is on, or for `?for=homekit` or `?for=matter` before it is |
| `PUT home/devices` | `{"rev", "out", "auto"}`, each of the last two only when it is to change, and `"for"` as above. `changed`: the devices or the choice aren't what they were at `rev`; read them again. Nothing has to restart |
| `GET home/pairing` | `platform`, `paired`, the `code`, what its QR code says (`uri`) and that one as a picture (`qr`: `size` and `modules`, in base64, row by row, one bit for each, the highest first, each row in whole bytes), with Matter also the apps that have the bridge (`apps`: `id`, `vendor`, its number at the Connectivity Standards Alliance, and `name`). Asking opens Matter's pairing for a quarter of an hour |
| `DELETE home/pairing` | puts every app out; `removed`, and `restart` when one follows |
| `DELETE home/pairing/<id>` | puts out one of Matter's `apps` |

`not_running`: it isn't on. `GET home/devices`:

```json
{"rev": 1186312, "platform": "homekit", "paired": 1, "max": 149, "auto": true, "out": ["a4c1380000000003", "a4c1380000000007/2"],
 "items": [{"id": "a4c1380000000003", "n": 1}, {"id": "a4c1380000000007", "n": 1},
           {"id": "a4c1380000000007/1", "n": 0}, {"id": "a4c1380000000007/2", "n": 0}, {"id": "a4c1380000000009", "no": "none"}, {"id": "a4c138000000000b", "n": 1, "quiet": 41}]}
```

- `out` are those that aren't shown: a device, or one key of it. `first` is there until somebody has chosen. Of a device nobody has decided about yet it says what would become of it by itself: it isn't shown when it is `quiet`, when there is no room for it, or without `auto`.
- `n` is how much of `max` it takes. Of a device with several keys there is a line for each: with HomeKit the device counts and its keys don't, with Matter each key counts, and the device for what it has besides. `no` says why it can't be shown: `none`, there is nothing to it, `kind`, the app knows no such thing, or `wait`, it wasn't read to the end yet.
- `quiet`: days without a word from it, from 30 on.
- `auto`: new devices are shown by themselves.

## Map, triggers, groups, drivers

| Request | |
|---|---|
| `GET map`, `GET map?live=1` | `running`, `asked`, `total`, `at`, `live`, `silent`, `links` `[from, to, lqi, relation]` (`lqi` 0: not told), `routes` `[from, to, via]`, by node. While the bridge asks, this is the last map that was finished; with `live=1` it is what has been told so far, and `live` is true. As a repeater it is the map of the other network, and has `self`, the repeater's own node, and `nodes` `[node, kind, name]` besides: `kind` is `coordinator`, `router`, `end` or `unknown`, and the name is there when it was read |
| `POST map/scan` | asks every router for its neighbors and routes. As a repeater it begins with whom it hears, goes on to whomever those name, and asks two at a time. `offline` without a network |
| `GET`, `PUT rules` | [triggers.md](triggers.md). A refused document says `where`. One with a `rev` that isn't the current one any more gets `changed` (409): get it and make the change again |
| `GET rules/status`, `POST rules/run` | when each ran and how often, `loop` while it rests, links as `link/<id>`; `{"id"}` runs one now |
| `GET`, `PUT groups` | [Groups](#groups) |
| `POST groups/command` | `{"id","cmd","v"}` to the whole group. `group`: there is none with this number |
| `GET drivers`, `PUT`, `DELETE drivers/<name>.zb` | [drivers.md](drivers.md), the text as the body. A refused file says `line`. A file for a device whose driver is built in has `builtin`: `same` when all its rules are, or `other`. The list `builtin` beside `drivers` has those devices (`model`, `manuf`), and `devices` is missing while Zigbee is off |

### Groups

`{"groups":[{"id":100,"name":"Upstairs","members":[{"dev":"<ieee>","ep":1}]}],"rev":7}`, all of them at once. `id` is the group's number on the air, 1 to 65527, and stays the same: a changed one is another group. `name` may be missing. `PUT` tells the devices that join and leave.

- **`rev`** goes back with the changed list. When it isn't the current one any more the answer is `changed` (409): get the list and make the change again. Without `rev` the list is taken as it is.
- **Groups from before** (feature `groups_found`, on the ZB-GW03 since 0.13.0): 20 seconds after the network is up the bridge asks every key of every device that listens which groups it is in, one every two seconds, and lists what it hears, without a `name` when it knew nothing of the group. Such an answer only ever adds. Who doesn't answer is asked again later, and battery devices are never asked.
- **While Zigbee is off or strengthens another network** names can be changed, and groups without members added and removed. What would need a device answers `zigbee_off` or `repeater`.
- `group` (a number there can't be), `twice`, `name`, `device`, `too_many` (32 groups, 24 KB), `storage`, `memory`.

## Bridge

| Request | |
|---|---|
| `GET info` | what the page needs before anyone signs in. `finishing: true` while an installation over Tasmota isn't at its end: the bridge is about to restart once more by itself ([firmware-update.md](firmware-update.md#from-one-slot-to-two)), so nothing should be set up or sent until it is gone |
| `GET reach` | `{"via": "home", "product": "NamiBridge32", "name": "namibridge32-7f3a", "version": "0.9.8"}`. `via` is `hotspot` for a phone on the setup hotspot, and setup changes networks by it; `name` is the hostname without `.local`. Any website may read this answer (`Access-Control-Allow-Origin: *`), so that a page can list the bridges at home: no address, network or device belongs in it |
| `GET restarts` | Only with the feature `restarts`. The last 20 starts, the newest last: `[{"boot","at","why","version"}]`, `at` in UTC and missing when the clock wasn't set |
| `GET bridge` | the Bridge information page. `heap_…` counts the PSRAM as well; on a board with it `internal_free` and `internal_min` are what the radios have left. The lowest ones add up the low marks of several regions, reached at different times, so there was never less than they say. Before 0.9.1 `…_min` left out what joined the heap after the start, the PSRAM and 32 KB of the internal memory: it said up to 32 KB too little. `longest_ms`: the longest time since the start in which nothing went on, as while files are written |
| `GET`, `PUT network` | `hostname`, `ipv4`. `bad_hostname`, `bad_address`. A name's capitals are kept as they were sent |
| `POST wifi/scan`, `GET wifi/scan`, `POST wifi/connect`, `GET wifi/status` | |
| `GET`, `PUT timezone`, `PUT time` | [Time and place](#time-and-place) |
| `GET`, `PUT lang` | |
| `GET`, `PUT mqtt` | `enabled`, `host`, `port`, `user`, `password`, `topic`, `telemetry_s`, and with the feature `ha` also `ha_discovery` ([mqtt.md](mqtt.md#home-assistant)). The password is never given back. Since the start: `unsent`, messages there was no memory for; `queued_max`, the most bytes that waited to be sent; `free_min`, the least internal memory that was free when a message was queued, 0 before the first |
| `POST`, `DELETE admin/password`, `POST admin/decline`, `POST login`, `POST logout` | |
| `GET logs?since=<seq>` | `lines` of `seq`, `t`, `lv`, `tag`, `msg`, 1000 at most: ask again with the last `seq` for the rest. After a restart the numbers begin at 1 again, and a `since` beyond the newest gives all lines. `mqtt`, how the connection stands, is there only while the messages of MQTT are kept (feature `mqtt_log`, MQTT on) |
| `GET logs?of=mqtt&since=<seq>` | those messages: `lines` of `seq`, `t`, `in` (it came; else it went), `retained`, `topic`, `msg`. A longer one than 1020 bytes ends in `…`. Bytes that aren't UTF-8 are given as they came |
| `GET`, `PUT usage` | [Usage statistics](#usage-statistics) |
| `POST setup/finish`, `POST restart`, `POST factory-reset` | the last with `{"bridge_id","password"}` |

### Usage statistics

What it is about is in [usage-statistics.md](usage-statistics.md). `GET info` has `usage` for whoever is signed in: `{"share","seen"}`, or `{"ready":false}` for some seconds after a start, until the bridge knows whose version it runs. A build without them has no `usage` there and answers `not_supported`.

`GET usage` answers with

- `share`: `true`, `false`, or `null` while nobody has answered; `seen`: whether the question has opened by itself.
- `host`: whom the reports go to; `last_sent`: when the last one went, UTC, or `null`.
- `report`: the whole report as it would be sent now. Its `id` is `null` as long as there is none.

`PUT usage` takes `{"share"}`, `true` or `false`, and `{"seen": true}`, each alone or both, and answers like `GET`. `bad_request`, `storage`.

### Time and place

`GET timezone` answers with

| | |
|---|---|
| `auto`, `name`, `rule`, `offset_min` | whether it follows the browser, the zone's IANA name, its POSIX TZ rule and its offset now, east of UTC |
| `now` | the bridge's clock, UTC. Missing until it is set |
| `change` | `at` (UTC) and `offset_min`: when daylight saving next begins or ends, and the offset from then on. Missing in a zone without |
| `place` | `lat`, `lon`, the ones of the triggers' document. Missing until somebody sets it |
| `sunrise`, `sunset` | today's, in minutes after midnight, as triggers use them. Missing without a clock or a place, and where the sun doesn't rise or set today |

`PUT timezone` takes `{"auto":true}`, or `{"auto":false,"name","rule"}`, and `{"place":{"lat","lon"}}`, each alone or both, and answers like `GET`. `bad_request`, `place`. The bridge has no table of zones: the page makes the rule from the browser's own data (`tzRule()` in `web/src/time.js`), such as `<+01>-1<+02>,M3.5.0,M10.5.0/3` for Berlin.

`PUT time` with `now`, `tz_offset_min`, `tz_name` and `tz_rule` is what the page sends once when it opens. The clock counts only until the bridge has the internet's, the zone only while `auto` is on.

## Firmware

| Request | |
|---|---|
| `GET firmware` | version, `build`, `layout` (`two`, `single`), `room`, `rescue`, `can_split` (one slot can become two), `tasmota` (it has run here), `previous`, `source_url` where it looks for updates, `source_default` the build's own address, empty in one without, `channel` (`stable`, `beta`) and the `channels` there are, `signed_only` and the progress in `ota` |
| `POST firmware/check`, `POST firmware/install` | the newest release of the source |
| `PUT firmware/source` | `{"url"}`, empty for the build's own, or `{"signed_only"}`: `false` lets versions in that don't have the project's signature, by file and from the source ([firmware-update.md](firmware-update.md)) |
| `PUT firmware/channel` | `{"channel"}`, one of `channels`: which list of the build's own source counts. Answers like `GET`. `bad_channel`, `busy` |
| `POST firmware/upload` | the image as the body. `?other=1` takes another firmware such as Tasmota's. `not_firmware`, `wrong_chip`, `wrong_build`, `unsigned`, `bad_signature`, `damaged` (while `signed_only` is off), `too_large`, `no_slot` |
| `POST firmware/rescue` | restarts into Tasmota's safeboot, where there is one |
| `POST firmware/split` | restarts and gives the board two slots in the place of Tasmota's safeboot, where `can_split` says so ([firmware-update.md](firmware-update.md), "From one slot to two"). `busy`, `not_supported` |
