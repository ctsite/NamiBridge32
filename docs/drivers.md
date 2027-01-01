# Device drivers

A driver tells the bridge what a device's own attributes mean: Tuya data points, vendor clusters, a scale that is off. It is Tasmota's Zigbee plug-in file (`.zb`), so files made for Tasmota work unchanged; the ten in its own repository and the format of its newest version (`#Z2Tv1`, checked 2026-12-24) are read. It is data, never code: a wrong file can give a wrong reading, not a crash.

Upload it under Bridge › Device drivers, or with `PUT /api/drivers/<name>.zb`. It works at once, without a restart or pairing again, and is kept in `/fs/nami/drivers/`. A file with the same name is replaced. Up to 24 files of 16 KB, 128 rules and 64 models each.

```
#Z2Tv1
# A thermometer that speaks Tuya's protocol
:TS0601,_TZE200_madeup01
:TS0601,_TZE200_madeup02
EF00/0201,Temperature,div:10
EF00/0202,Humidity
0402/0000=0402/0001
```

| Line | Means |
|---|---|
| `#Z2Tv1` | must be the first line |
| `:<model>,<manufacturer>` | the devices the following rules are for. Either may be empty, for any, or end in `*`. Several in a row share the rules |
| `<cluster>/<attribute>,<name>` | the attribute's name, in hex and case-sensitive text. `%<type>` after the attribute gives its ZCL type, by name (`%int16`) or number (`%29`), for writing |
| `<cluster>/<attribute>=<cluster>/<attribute>` | treat the first as the second. The second as `<cluster>/FFFF` drops it |
| `,mul:<n>` `,div:<n>` `,add:<n>` | whole numbers: the value is multiplied, divided, then added to |
| `,manuf:<code>` | the vendor's code, in hex, for reading and writing |
| `# …` | a comment |

For Tuya's cluster `EF00` the attribute is the data point's type and number, `02` `01` above. `FF` as the type matches any.

## Built in

The firmware brings some itself (`USE_BUILTIN_DRIVERS`, `components/nb_zigbee/src/zb_builtin.c`), so these need no file:

| Device | What it does |
|---|---|
| `TS0601`, `_TZE200_68nvbio9`: Zemismart's blind motor | names for where it was told to go, where it is and what it does; its battery |
| `TS0201`, `_TZ3000_ywagc4rj`: thermometer KCTW1Z | humidity times ten |
| `TS0207`, `_TZ3000_k4ej3ww2`: leak sensor | nothing that isn't so without it: a leak is called `Water` by the zone's kind |
| `SNZB-06P`, `SONOFF`: presence sensor | its light as `Illuminance`, 0 or 255 |
| `ZBMicro`, `SONOFF`: USB adapter | `RFTurboValue`, 9 or 20 (turbo), read and written; also a switch on the device's page |

An uploaded file is asked first, attribute by attribute, as Tasmota goes through its files: whatever it says about an attribute, the built-in one says nothing about that one, and still tells the rest. So a file for every device (`:`) doesn't put the built-in ones out. The page lists them under the files, and says of a file whose every rule is built in that it isn't needed.

For another device add its lines to that file, and what kind of device it is to `DR_KIND` in `web/src/bridge.js`. `builtin()` in `test/host/test_zb_attr.c` reads the whole of it.

## Tuya's own data points

Devices of model `TS0601` tell nothing by Zigbee's attributes: everything is a numbered data point in cluster `EF00`, and what a number means depends on the maker's code. The bridge knows some 1,400 of these codes (`USE_TUYA_DEVICES`, 13 KB; the ZB-GW03 has it since 0.12.0), so such a device needs no file:

| What it is | What it becomes |
|---|---|
| switches with 1 to 8 keys, dimmers with 1 to 3 | each key is an endpoint, though the device has only one: `Power` and `Dimmer`, a name for each, links, triggers |
| shades and blinds | `CurrentPositionLiftPercentage`, 100 is closed; `ShutterOpen`, `ShutterClose`, `ShutterStop`, `ShutterLift` |
| radiator valves and thermostats | `LocalTemperature`, `OccupiedHeatingSetpoint` (read and written), `PIHeatingDemand` |
| remotes | a press as other Tuya buttons send it, `LidlPower` 0, 1 or 2 |
| sensors and meters | `Temperature`, `Humidity`, `SoilMoisture`, `Lux`, `CO2`, `PM25`, `PM10`, `Formaldehyde`, `Occupancy`, `Contact`, `Fire`, `Water`, `CO` (any gas), `Movement` (vibration), `BatteryPercentage`, `EnergyTotal`, `ActivePower`, `RMSVoltage`, `RMSCurrent`, and those of the phases with `PhA`, `PhB`, `PhC` |

- **What isn't in the table keeps its number**, `EF00/0207`, and can be written under it: settings, schedules, and what a definition works out by code of its own. A maker nobody knows keeps all of them, as before.
- **A file goes first.** Where one gives a data point another attribute (`=`), the table is silent about that one. Where a file or a built-in driver only gives a name (`,`), both are told, unless the names are the same: the old name for whoever listens to it, the table's so that the page can show the device.
- **Reading asks for everything**: there is no question for a single data point. A device is asked when it was paired and when it comes back from a power cut, unless it sleeps.
- **Groups** don't reach data points, so these devices aren't offered for one.
- Nothing is asked of the device to find out what it is; a maker whose devices came in several versions under one code may be read wrongly. A file puts it right.

The table is `components/nb_zigbee/src/zb_ts0601.inc`, written by `tools/gen_tuya_devices.py` from a checkout of [zigbee-herdsman-converters](https://github.com/Koenkk/zigbee-herdsman-converters) (MIT, 26.146.0 for now); `--missing` lists what it leaves out. Definitions that are code instead of a table are written down by hand in the script. `zb_ts0601.c` turns points into values, `zb_ts_dev.c` commands into points. **None of it has met a real device.**

## Remotes whose keys speak from one endpoint

Some of Tuya's scene remotes, model `TS1002`, have one endpoint for all their keys. Each key sends the same command of the on/off cluster, `0006!FD`, with three bytes, of which the last says which key it is: `000003`. Read as from any other remote, all of them would be a press of the first key. So the bridge gives such a remote an endpoint for each key (`zb_dev_shape_keys()`), and every press comes from its own: a name, triggers, messages and an event in Home Assistant for each. These endpoints aren't on the device, and nothing is ever sent to them.

| Maker | Keys | |
|---|---|---|
| `_TZ3000_jhqcsfp3` | 8 | a press only: it tells of no double press and of no key that is held. All eight were seen from a real one |

- **Only makers in that list**, `zb_attr_keys()` in `zb_attr.c`. Others with this model have keys for on, off and dimming as well, which speak from that same endpoint, or another number of scenes; of those the message keeps saying which one it was, as before.
- **One that was paired before the bridge knew it** has its keys after the update. It needn't be paired again.
- **A press that comes twice is told once.** When nobody confirmed it the remote sends it again with the same number, 0.7 and 1.4 seconds later with a real one, and maybe after the next press. The bridge remembers the last eight of these presses for ten seconds, from every remote of Tuya's that tells them with `0006!FD`.
- A number that none of its keys has is told as it came, `"0006!FD":"000009"`, and is no press.

## Refused files

A file that can't be used is refused as a whole, and the bridge says where. Tasmota passes over a line without a name or a word it doesn't know; here it is refused, so that a typing mistake isn't found out by a missing reading:

| Code | |
|---|---|
| `header` | the first line isn't `#Z2Tv1` |
| `long_line` | more than 95 characters, without spaces and comment |
| `no_model` | a rule before any `:model` line |
| `attribute`, `type`, `name`, `modifier` | that part of the line |
| `too_many`, `empty`, `too_large`, `memory` | |
| `file_name` | letters, digits, `-` and `_`, then `.zb` |
