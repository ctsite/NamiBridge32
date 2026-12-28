# Usage statistics

From 0.11.0 on a bridge can report, once a day and only after its owner agreed, which version and board it runs, what devices it has, how often it restarts or crashes, and where. That is for making the project more stable: it shows what is in use and where it fails.

What owners of a bridge and visitors of the website are told is on the [privacy page](https://namibridge32.ctsite.cc/privacy/) (`pv_*` in `i18n/site.json`). It and this document change together.

## Principles

- **Nothing is sent before somebody chooses Share.** The question comes without an answer filled in, closing it is no answer, and *Don't Share* is as easy to reach as *Share*.
- **What is asked for is what is sent.** *Details* in the question, and *What Is Sent* on the Information page, show this bridge's own numbers and the whole report as the bridge would send it now.
- **No secret on the bridge.** Google Analytics takes reports from whoever has its API secret. The bridge has none: it posts to a relay on the project's own host, and only the relay has the secret.
- **Every build asks**, on every board. A build of one's own needs the same yes, and its reports say that it isn't an official one.
- **Asked once per bridge, not per version.** The answer is on the bridge and outlives every change of firmware.
- **A version that tells more has to ask again**, everybody, also those who said no, and sends nothing until somebody says yes to it: an answer covers what was in the question. So a new field takes a record of what the answer was for; without that record it was for the report of 0.11.0, the one below.
- **A yes is for one address.** A build that reports to another host than the one agreed to sends nothing.
- **Less important than anything else the bridge does.** It sends no report while it updates, tests itself, pairs devices or draws the map, nor while memory is short.

## Which bridges ask

All but builds with `CONFIG_NB_USAGE_URL=""` (`components/nb_usage/Kconfig`). There the page has no question and no switch, and the API no trace of it.

A report says whether the running image has the project's signature (`official`). The bridge finds that out once after each start by reading its own image. Until it knows, some seconds, `GET info` says `"usage": {"ready": false}`, and the page asks again later.

`CONFIG_NB_USAGE_URL` is where the reports go. **Whoever publishes builds for other people changes it** to a relay of their own or to nothing, so that those bridges don't report to this project.

## The choice

Where it is asked and changed is in [web-ui.md](web-ui.md#usage-statistics). It is kept in system records, not in the settings:

| Record | |
|---|---|
| `use_share` | `1` or `0`; missing: not answered |
| `use_seen` | `1` once the question has opened by itself, which it does only once |
| `use_host` | the host the yes was given for |
| `use_id` | the random number the reports carry, two numbers and a dot, such as `1804289383.846930886` |
| `use_at`, `use_fw` | when the last `first` or `daily` report was sent, and the version in the last report |
| `starts` | restarts by cause since the last `first` or `daily` report, and which image they belong to. They are counted at every start, whether or not anybody shares |

- **Turning it on** makes a new number. **Turning it off** deletes the number and what is noted of the last report, so that a later yes can't be connected with an earlier one. Both clear the counted restarts: nothing from before a yes is ever told.
- **Another address.** When the running build reports to another host than `use_host`, sharing is off there: nothing is sent, the page says so, and nobody is asked. The records stay, and a build that reports to the first host goes on where it stopped. Whoever turns the switch on there replaces the earlier yes. The port and the path don't matter.
- **In no backup**, so the number never reaches another bridge.
- **Erase All Settings** takes everything away, and the question comes again. So does writing a `-factory.bin`, which erases the chip.

## When

| `report` | |
|---|---|
| `first` | some 15 seconds after somebody chose Share |
| `daily` | once a day |
| `update` | once after the version changed, besides that day's `daily` |

- The first check comes 10 to 20 minutes after a start, at random, so that after a power cut not all bridges report at once; then one every 15 minutes.
- A day begins at midnight UTC+8, the time zone of the Analytics property, so that a bridge counts once in each of its days. Without a clock a report goes out after an hour, then every 24 hours.
- A connection that fails is tried again at the next check, three times a day at most. An answer that the report itself is refused (`4xx` but `429`) ends the tries for that day.
- The [daily look for a new version](firmware-update.md#looking-once-a-day) and a report take turns: one connection at a time, under the same conditions.
- The log says what happened, with the tag `usage`: `Usage statistics sent (12 devices, 7 models; 5120 bytes of stack left)`, or why not.

## The report

`POST` to `CONFIG_NB_USAGE_URL`, `Content-Type: application/json`, 8 KB at most:

```json
{
  "schema": 1,
  "report": "daily",
  "id": "1804289383.846930886",
  "firmware": "0.11.0",
  "official": true,
  "board": "zbbpro",
  "channel": "stable",
  "layout": "single",
  "psram": true,
  "network": "wifi",
  "zigbee": "online",
  "radio": "Z-Stack 20250321",
  "bluetooth": true,
  "mqtt": true,
  "uptime_h": 17,
  "restarts": {"power": 0, "planned": 1, "rollback": 0, "low_voltage": 0, "crash": 2, "watchdog": 0, "zigbee": 0, "other": 0},
  "crash_after_h": 5,
  "crash_at": "400d8b2e 400d91c4 40085a10",
  "triggers": 12,
  "links": 2,
  "zigbee_groups": 3,
  "circuits": 1,
  "devices": 7,
  "models": [
    {"via": "zigbee", "kind": "lamp", "maker": "_TZ3000_abcdefgh", "model": "TS0502B", "devices": 4},
    {"via": "zigbee", "kind": "switch", "maker": "_TZ3000_abcdefgh", "model": "TS0002", "devices": 2},
    {"via": "bluetooth", "kind": "climate", "maker": null, "model": null, "devices": 1}
  ]
}
```

| Field | |
|---|---|
| `report`, `updated_from` | which of the three; with `update` only, the version in the report before |
| `id` | the random number |
| `firmware` | `1.2.3` or `1.2.3-beta.4`. What a build of one's own adds to it is left out, since it may say whose it is; `0.0.0` when it is no such version |
| `official` | whether the running image has the project's signature. The bridge says so itself; the relay can't check it |
| `board` | `zbgw03`, `zbbpro`, `mr5u`; `other` for one of somebody's own |
| `channel` | `stable` or `beta` |
| `layout` | how the flash is divided: `two` slots, a `single` one beside Tasmota's rescue system, or `none` that can take an update |
| `psram`, `bluetooth`, `mqtt` | whether it is there, or on |
| `network` | `wifi` or `ethernet` |
| `zigbee` | `online`, `offline`, `repeater` while it strengthens another network, or `off` |
| `radio` | the radio's firmware, `null` while it isn't known |
| `uptime_h` | whole hours since the last start |
| `restarts` | how often it restarted since the last `first` or `daily` report, by cause |
| `crash_after_h` | whole hours it had run when it last crashed or hung. `null` without a crash in `restarts`, or when that isn't known |
| `crash_at` | where in the firmware that was: up to eight addresses, the crash first, then its callers ([below](#where-it-crashed)). `null` when it isn't known, and always in a build of one's own |
| `triggers`, `links`, `zigbee_groups`, `circuits` | how many there are |
| `devices` | how many devices |
| `models` | the same devices by connection, kind, maker and model, each combination once, the most numerous first; 48 at most, and `devices` counts those left out as well |

**Maker and model** are told for Zigbee devices only, as the device says them: `_TZ3000_…` and `TS0002` are the same for every device of that kind. Whoever builds a device can write anything there, though. So one with characters that makers don't use, or with 16 hex digits in a row, which could be its address, is `other`, and one that never said it `unknown`.

**What is never in it:** names of the bridge, devices, keys, triggers or groups; IP, MAC and Zigbee addresses; the Wi-Fi network; keys, passwords and accounts; readings, or when something was used; the log, and the text and the task of a crash. The relay refuses a field that isn't in the table, so a new one takes a new version of the relay, this document and the privacy page first.

### Restarts and crashes

| Cause | |
|---|---|
| `power` | the power was connected again, or somebody pressed the reset button |
| `planned` | somebody asked for it, or an update was installed |
| `rollback` | an update went back to this version |
| `low_voltage` | the supply dropped too low |
| `crash` | the firmware crashed |
| `watchdog` | a watchdog ended something that hung |
| `zigbee` | the bridge itself, since no Zigbee device was heard any more |
| `other` | anything else |

- They are counted at the very beginning of a start, so a bridge that crashes a few seconds later, over and over, counts every time. It reports once it stays up for 10 to 20 minutes.
- **They belong to one image**, told apart by its hash: a new version doesn't answer for the crashes of the one before. What the old one had counted since its last report is lost, a day's worth at most.
- A report that arrived but whose answer got lost is sent again with the same counts.

### Where it crashed

The counts say which version and board to look at, `crash_at` which line. `nb_crash.c` keeps what the panic handler knows in memory that a restart leaves alone.

- **One address isn't enough.** After `abort()`, a failed check or a bad pointer handed to `memcpy`, the crash itself is always in the same few functions, and only the callers tell one from another.
- **Only addresses of code.** A damaged stack can hold anything, a password included, so an address counts only when it lies in this image's code or the chip's ROM, and nothing behind the first one that doesn't is taken (`nb_crash_where()`).
- After `watchdog` it is what ran when the hang was ended, which often is the cause, but not always.
- An update that crashed and went back leaves none: the addresses belong to the other version. A build of one's own leaves it out, since only whoever built it has the file to look it up in.

Every release has that file for each board. With the version and board of the event:

```sh
gh release download 0.11.0 -R ctsite/NamiBridge32 -p symbols-0.11.0-zbbpro.elf.gz && gunzip symbols-0.11.0-zbbpro.elf.gz
xtensa-esp32-elf-addr2line -pfiaC -e symbols-0.11.0-zbbpro.elf 400d8b2e 400d91c4 40085a10
```

For the SLZB-MR5U it is `xtensa-esp32s3-elf-addr2line`. Addresses from `40000000` to `4006ffff` are the chip's ROM, which the file doesn't name.

## The relay

`relay/usage/worker.mjs`, a Cloudflare Worker on the project's own host. Its address never changes; what is behind it may.

| Request | Answer |
|---|---|
| `POST /usage/v1` with a good report | `204` once Analytics has taken it |
| `GET /usage/v1` | `{"schemas": [1]}`, to see that it runs |
| `POST /usage/install` | the web installer's: `{"schema": 1, "did", "board", "firmware", "reason"}`, `did` being `start`, `done` or `fail`, `reason` the code of the page's own message (`x.*` in `i18n/install/`) or `null` |
| `POST /usage/test` | takes both, but the events are marked for Analytics' DebugView and enter no report |
| Anything wrong | `400` with `error` and the first bad `field`; `411`, `413`, `415` for the length, the size and the type |
| Analytics doesn't answer, or the secrets are missing | `502`, `503`: the bridge tries again |

- It checks every field, adds the country Cloudflare says the request came from, and passes the numbers on. **IP address and headers are not passed on**, nothing is logged and nothing is stored.
- The secrets `GA_MEASUREMENT_ID` and `GA_API_SECRET` are set in Cloudflare and are nowhere in this repository.
- Someone who sends made-up reports that look right can still spoil the numbers. The relay keeps the secret and the shape safe, not the truth.
- Cloudflare must never challenge `/usage/`, as with `/firmware/`: a bridge can't run a script.
- **Order of a change:** the relay takes a new schema first, then a firmware sends it. It keeps taking the old ones, since bridges stay on old versions for years.

**The web installer** loads nothing of Google's, unlike the website's other pages: it reads a board's whole flash, passwords and keys included, and its own policy lets it speak to its own site only. What it tells goes by the answer that its visitor gave on those pages (`site/assets/analytics.js`), and has no number: all installations are one user to Analytics.

### In Google Analytics

The number is the `client_id`, so a bridge is a "user". Advertising use is denied in every request.

| Event | For | Parameters |
|---|---|---|
| `bridge_report` | each `first` and `daily` report | `fw_version`, `release` (stable or beta), `fw_origin` (official or own), `channel`, `board`, `psram`, `zigbee`, `radio_fw`, `report_type`, `layout`, `network`, `bluetooth`, `mqtt`, `device_range`, `devices`, `zigbee_devices`, `bluetooth_devices`, `wifi_devices`, `triggers`, `links`, `zigbee_groups`, `circuits` |
| `bridge_health` | the same reports | `uptime_h`, `uptime_range`, `restarts` (all causes), `crashes` (`crash` and `watchdog`), `hangs` (`watchdog` alone), `rollbacks`, `low_voltage`, `power_ons`, `zigbee_restarts`, `crashed` (yes or no), `crash_after` (a range), `crash_at` (`none` without a crash, `unknown` without a place), `device_range`, and the first eight of `bridge_report` |
| `device_group` | each entry of `models` | `via`, `kind`, `maker`, `model`, `group_devices`, and the first five of `bridge_report` |
| `bridge_update` | each `update` report | `prev_version`, and the same five |
| `install_start`, `install_done`, `install_fail` | the web installer | `board`, `fw_version`, `release`, `fail_reason` |

Analytics takes 25 events in one request and 25 parameters in one event. A report with more than 23 entries therefore goes out in two requests, the second after the bridge has its answer.

### Reading the numbers

- Only owners who agreed are counted, so the numbers are a lower bound, and nobody knows of how many.
- **To add up devices take a single day**: every daily report has all of them. By `model` and `maker`, `group_devices` says what is worth supporting better.
- How stable a version is: `crashes` by `fw_version`, divided by the number of `bridge_health` events. Leave `low_voltage` and `power_ons` out of that, which are about the power supply.
- Where it crashes: `bridge_health` by `crash_at` with `fw_version` and `board`, since the same address is another place in another build. It is the last crash of each report only.
- Turning sharing off and on, or erasing the bridge, makes a new number: the same bridge counts twice in a longer time. Compare days, not months.
- `fw_origin` tells official versions from builds of people's own.
- A bridge that never stays up long enough to report isn't in the numbers.

## A relay of one's own

`relay/usage/wrangler.toml` deploys it: set the route there, then the two secrets with `npx wrangler secret put`. Then `CONFIG_NB_USAGE_URL` of the builds names it. The website's Analytics are `GA_ID` in `tools/build_site.py`; without it the site asks nothing.

## Testing

| | |
|---|---|
| `make -C test/host test_usage` | the report, the kinds of devices, the restarts, the days, the tries |
| `node --test test/relay/worker_test.mjs` | the relay, with Analytics replaced |
| `test/emulator/test_home.py usage` | the bridge with the relay as it is: nothing before the answer, what was shown is what is sent, nothing after |
| `node test/web/test_page.mjs usageEn usageZh usageLater kinds` | the question, the card, the switch |
| `node test/web/test_site.mjs`, `test_installer.mjs counted` | the website's question, and what the installer tells |

`test/fixtures/usage/` has one report of each shape: the firmware's test makes exactly these, and the relay's test reads them. The emulator never reports to the project: its reports go to the server of the update source that a test sets. **A trial build for a board does**, once somebody chooses Share there, and it counts as official when it is signed: build it with `NB_OPTIONS='CONFIG_NB_USAGE_URL="https://namibridge32.ctsite.cc/usage/test"'`.
