# MQTT

NamiBridge32 speaks the MQTT of the Tasmota Zigbee bridge it replaces, so that whatever listens today keeps working after the switch: same topics, same JSON, same names, same order. This is the contract; change it only together with what listens.

It was taken from the settings, the console log and the Berry scripts of a bridge with Tasmota 16.1.0.1, and from Tasmota's source at `2c2db7e`. The names and addresses below are made up.

## Topics

`<topic>` is the bridge's device topic. Set it to the old bridge's when taking over from it. The full topic is `%prefix%/%topic%/`.

| Topic | When | Retained |
|---|---|---|
| `tele/<topic>/LWT` | `Online` on connecting, `Offline` as the last will | yes |
| `tele/<topic>/INFO1`, `INFO2`, `INFO3` | once after a start | no |
| `tele/<topic>/STATE` | every telemetry period (300 s there) | no |
| `tele/<topic>/<device>/SENSOR` | a device sent something | no, unless the device says so |
| `tele/<topic>/<device>/<attribute>` | one of the six attributes below arrived | **yes**, unless the device says otherwise |
| `cmnd/<topic>/<Command>` | commands to the bridge | |
| `stat/<topic>/RESULT` | the answer to a command | no |

There is no `tele/<topic>/SENSOR` for the bridge itself, and no periodic repeat of what devices said.

`<device>` is the name of the endpoint the message came from if that endpoint has one, else the device's name, else its short address as four hex digits (`1A2B`). In a topic `+`, `#` and spaces become `_`; `/` stays, and makes another level. The JSON has the name as it is.

These are SetOption83, 89 and 112 on, and 4, 100, 101, 118, 119, 120, 125 and 144 off. We have no switches for them: this is the one layout.

## Device messages

```
tele/<topic>/Attic_sensor/SENSOR
{"ZbReceived":{"Attic sensor":{"Device":"0x1A2B","Name":"Attic sensor","Temperature":21.35,"Humidity":61.1,"BatteryPercentage":50,"Endpoint":1,"LinkQuality":90}}}
```

- `Device`, then `Name` (left out when there is none, and the key is then the address), the values in the order they came, `BatteryPercentage` when it is known and not already there, `Endpoint`, `Group` when the message went to a group, `LinkQuality`.
- Attribute reports and read answers wait 350 ms for more from the same device and share one message. What waits goes out at once when a value would change, or when the endpoint or group differs. Commands, writes, reads and everything of the Basic cluster go out at once.
- A command (a press, a scene, a dimming step) comes with its raw form first: `"0006!FD":"01","LidlPower":1`. `!` is a command to a server, `?` one from it.
- A device reading an attribute of ours: `{"Cluster":10,"Read":[7],"ReadNames":{"LocalTime":true}}`.
- An attribute without a name is `"CCCC/AAAA"`. Names, dividers and command names are Tasmota's whole table (`tools/gen_zigbee_names.py`), then the uploaded drivers.
- One attribute differs from Tasmota (since 0.8.0): `0006/8000` of a maker that starts with `_T` keeps its number. Tasmota calls it `Power` of every device, but on Tuya's it is the lock of the keys, and would have passed for the switch.
- Numbers have two decimals at most, without trailing zeros. Booleans are `0` and `1`. Integers over 32 bits are hex text (`"0x000000002739"`), octets hex without a prefix.

### One attribute per topic

The table of `zb_sensor.be`, a Berry script for Tasmota, is built in. These are also published alone, retained and as soon as they arrive, before the message above:

| Attribute | Topic ends in |
|---|---|
| `Illuminance`, `Contact`, `BatteryPercentage`, `Humidity`, `Temperature` | the same name |
| `ZoneStatusChange` | `Contact`, with the whole status word |

`tele/<topic>/Attic sensor/Temperature` = `21.35`. Two habits of the script count:

- It always uses the **device's** name: it looks endpoint names up by number where Tasmota has text, and never finds one.
- The name goes into the topic uncleaned, and Tasmota's `publish2` ends the topic at the first space. A name with a space never worked there; ours replaces the space by `_`, as in `SENSOR`.

- **A device that is renamed or removed leaves nothing behind**, as it does with Tasmota. An empty retained message takes away what the server kept under the old name, the values sent alone and `SENSOR`, and the last known values go out under the new name at once. `SENSOR` itself comes with the device's next message. It doesn't matter who renames: the page, `ZbName`, the names fetched from a Tasmota bridge, or a device without a name whose address changes. A topic another device still uses is left alone.
- Without a connection to the server that waits, up to 200 topics, and is done once it is there. It is kept in memory: if the bridge restarts before that, the old values stay.
- Where one message has a door's status word and its `Contact`, `Contact` is told last and is what the server keeps, in the order Berry's map had them. Until 0.5.1 it was the other way round.

### For each device

Each device says for itself (feature `topics`, on the ZB-GW03 since 0.13.0) what is also sent alone, under what name, and what the server keeps. It is set on the device's page under *MQTT*, or with `PATCH /api/devices/<ieee>`:

```json
{"mqtt": {"retain": true,
          "alone": {"ZoneStatusChange": {"name": "State", "retain": false}, "Power": {}, "Humidity": false}}}
```

- `retain` is for the whole message, `SENSOR`; without it that isn't kept.
- `alone` names attributes. An object sends the value alone, as `name` or under the attribute's own name, and kept unless `retain` is `false`. `false` leaves one of the six out. What isn't mentioned stays as in the table above, so a device without `mqtt` is told exactly as the old bridge did.
- A name is one level of a topic: 32 bytes at most, without `+`, `#`, `/` or a space, and not `SENSOR`. Up to 24 attributes.
- When a kept value loses its name, an empty retained message takes the old one away from the server, and the last known value goes out under the new name at once.
- The device's own page has a button that gives the same to every other device of its model.

## Commands

Answers go to `stat/<topic>/RESULT`.

| Command | Payload | Answer |
|---|---|---|
| `ZbSend` | `{"Device":"<name or 0x1A2B>","Endpoint":1,"Send":{"Power":2}}`, `"Group":100` instead of a device, `Read`, `Write`, or `"Send":"0006!02/"`; keys in any case | `{"ZbSend":"Done"}` |
| `ZbSwitch` | `{"<name>":0}`, 1, or 2 to toggle; nothing is sent when it is that way already | bare text: `ZbSend {"device":"<name>", "send":{"Power":"0"}}`, or `device:<name> targetValue:0 currentValue:0 already synced` |
| `ZbGroup` | `{"<group>":0}` | bare text: `ZbSend {"group":<group>, "send":{"Power":"0"}}` |
| `ZbName` | `<device>,<name>` or `<device>,<name>,<endpoint>` | `{"0x1A2B":{"Name":"…","Names":{"2":"…"}}}` |
| `ZbPermitJoin` | `1` for a minute, `0` to close | `{"ZbPermitJoin":"Done"}` |
| `ZbStatus1`, `ZbStatus2`, `ZbStatus3 <device>` | | the devices, as Tasmota lists them |
| `Event` | `<name>=<value>` | `{"Event":"Done"}`; sets off the triggers that wait for it (`docs/triggers.md`) |
| `YeeLight` | `{"device":"<name or address>","power":1}`, 0, or 2 to toggle; on is with full brightness, as the script had it. The name is that of a lamp among the devices, or one of `yeelights` in the triggers' document. Since 0.8.0, on the ZB-GW03 since 0.12.0 | `{"YeeLight":{"name":"Desk","ip":"192.0.2.7","method":"setPower","power":1}}` |
| `State`, `Status 11` | | the telemetry |

The name of an endpoint addresses that endpoint, in `Device` too.

**Many commands at once** are fine: up to 160 messages wait for their turn, enough for every key of a large home. They go out some 25 a second, so a hundred lamps take five to ten seconds, more when some have no power; what couldn't go out within 10 is dropped. Of several on and off for the same key only the last goes out. **So it is with what a slider sets** (since 0.9.6): `Dimmer`, `CT`, `Color`, `HueSat`, `Hue`, `Sat`, `ShutterLift` and `ShutterTilt`. The first goes out at once, and then the newest every 0.3 seconds, a group's every second. What goes by steps, toggles or stops is never left out, on and off don't wait, and it ends as if each had been carried out in its turn. Tuya's own data points (`TS0601`) are sent one by one. A device that doesn't answer takes one place at a time and doesn't hold up the rest. Above 160 the answer is `{"ZbSend":"Too many commands at once"}`. To switch many lamps in the same moment, command a Zigbee group: that is one message.

What a broker is too slow to take waits in 16 KB. Beyond that, or when memory runs short, messages are dropped, answers to commands included, rather than the bridge stopped. The commands themselves are still carried out.

## Reading along

With MQTT on, the page has a second tab under *Logs* with the messages that came and went (`nb_mqtt_log.c`; not on the ZB-GW03, where it would take memory that its triggers need more). It holds the latest 64 KB, some 250 messages of a home, in memory only: a restart or switching MQTT off clears them. A message that was dropped because the broker is too slow isn't among them, since it never went. What the bridge logs there is what it hands to the MQTT client; without a connection nothing is sent, so nothing appears.

## Home Assistant

Since 0.11.0 on the ZB-GW03 and the SLZB-MR5U, since 0.12.0 on the Bridge Pro as well (feature `ha` in `GET info`, `CONFIG_NB_HA_DISCOVERY`). Home Assistant 2024.11 or newer finds the bridge and its devices by itself once both use the same MQTT server. **On a Bridge Pro it is off until somebody switches it on, on the others on from the start** (`CONFIG_NB_HA_DISCOVERY_ON`); the switch is among the MQTT settings, `ha_discovery` in `PUT mqtt`. What this document says elsewhere is the same with it and without.

| Topic | Retained | |
|---|---|---|
| `homeassistant/device/nami_<bridge id>/config` | yes | the bridge itself, with a diagnostic value for its connection |
| `homeassistant/device/nami_<bridge id>_<IEEE>/config` | yes | a device with all it has, in one message. Some are longer than 2 KB |
| `…/availability` | yes | `online` or `offline`. The bridge's own says whether Zigbee runs; a device's, whether it answers |
| `…/<endpoint>` | yes | how that endpoint is, and with the first one the battery |
| `…/<endpoint>/event` | no | a key was pressed: `{"event_type":"double"}` |
| `cmnd/<topic>/<IEEE>_<endpoint>` | | what Home Assistant sends back |

- **Nothing goes by names or short addresses**, so a device that is renamed or gets another short address stays what it was in Home Assistant, with the room and the automations somebody gave it.
- **What a device is there**: a key of a wall switch or a relay is a switch, a socket an outlet, a lamp a light with what it can do (brightness, white, colour), a curtain a cover, a key of a remote an event, and what is measured a sensor: temperature, humidity, pressure, light, power, voltage, current, energy, doors, motion, water, smoke, locks, batteries and what Bluetooth's sensors tell. A key's name is the one given on the page. A key without one is called *Key 1*, in English whatever the language.
- **A thermostat only shows** its temperatures and its valve, and a lock whether it is locked. Neither can be set from Home Assistant.
- **Payloads of the command topic**: `ON`, `OFF`; `OPEN`, `CLOSE`, `STOP` or a position from 0, closed, to 100; for a lamp also `{"state":"ON","brightness":100,"color_temp":300,"color":{"h":120,"s":80}}`, each part by itself or together. The answer on `stat/<topic>/RESULT` is `{"<IEEE>_<endpoint>":"Done"}`, or the reason in place of `Done`.
- **A lamp on a key of a wall switch** ([circuits.md](circuits.md)) is off when the key is off, not away, and is given its power first.
- **When a device is removed, or discovery is switched off**, what was kept of it is taken back with empty messages. That waits while the server is away, but in memory only: what is removed then and followed by a restart of the bridge stays on the server until somebody deletes it there. The same goes for what is taken back in the moment the network breaks down. While Zigbee is switched off its devices aren't told, nor taken back. Erasing all settings takes everything back in the two seconds before it, as far as the server is there.
- **After a power cut** the bridge has the values of up to an hour ago, and the server newer ones. So it tells none of its own until the device has spoken again, and Home Assistant goes on with what the server kept; where that has nothing either, it shows *unknown* until then. The devices aren't asked, since every answer may set off a trigger. A restart that was meant stores the values first.
- **When memory is short** a device with many keys is announced later, and the log says so once. The others don't wait for it.
- After each new connection everything is told once more, a few messages at a time, behind the bridge's own.

It was tested against Home Assistant's documented rules for these messages (`test/emulator/ha_entities.py`), in the emulator and on the host. It has not met a real Home Assistant yet.

## Differences from Tasmota

- `Read` waits behind commands and goes to a few devices at a time, so many at once take a while. Each is tried up to three times, and one that is still waiting isn't sent a second time.
- A lamp whose wall switch is off, by a circuit somebody set, isn't sent a `Read`: `"Power":0` is told for it at once, and nothing for other attributes (`circuits.md`). Tasmota sends it, and nobody answers.
- A value the device marks as invalid is `null`. Tasmota turns scaled ones into `0`, a wrong reading.
- Bluetooth sensors, which the old bridge doesn't have, are told the same way with another key, so that nothing takes them for Zigbee devices: `tele/<topic>/Wine_shelf/SENSOR` `{"BLEReceived":{"Wine shelf":{"Device":"A4C138005A01","Name":"Wine shelf","Temperature":25,"Humidity":50.55,"Endpoint":1,"RSSI":-60}}}`, and the values alone too. Readings that drift are told every 30 seconds at most, a door, motion, a press, a lock or a weight at once. The names beyond Zigbee's are `Splash` (0, 1) of a leak sensor that tells drops from standing water (only in a build with `USE_BLUETOOTH_KEYS`), `Weight` (kg), `Impedance` (Ω), `Formaldehyde` (mg/m³), `PM10`, `PM25` (µg/m³), `Consumable` (%), `Light` (0, 1), `Brushing` and `Score` of a toothbrush, and `Active` of a kettle or a repellent; `LockState` is Zigbee's, 1 locked and 2 unlocked. Who opened a lock is not told. The outer key was `BleReceived` until 0.9.5.
- Bluetooth lamps are among them: `{"BLEReceived":{"Dining lamp":{"Device":…,"Name":"Dining lamp","Power":1,"Dimmer":254,"CT":217,"Endpoint":1}}}`, told after each command, whatever a followed app or remote does, and when somebody reads any of its attributes (since 0.9.5): the last that is known, since such a lamp never answers. `ZbSend`, `ZbSwitch`, `ZbName` and `ZbStatus` take their names, and those of sensors, as they take a Zigbee device's; `ZbStatus1` without a name lists Zigbee devices only.
- Yeelight lamps that were added as devices (since 0.8.0, on the ZB-GW03 since 0.12.0) are told like Zigbee lamps, as `{"ZbReceived":{"Desk lamp":{"Device":"00001A2B3C4D","Name":"Desk lamp","Power":1,"Dimmer":203,"CT":200,"Endpoint":1}}}`, always with all three, after each command and when somebody turned the lamp itself, which the bridge finds out within half a minute. A `Read` of any of its attributes asks the lamp at once; without power it says nothing. Until 0.9.5 the key was `YeelightReceived` and nothing could be read.
- A remote that sends all its keys from one endpoint (a `TS1002` whose maker the bridge knows) is told with the key as its `Endpoint`, and under the key's name if it has one: `"0006!FD":"000003","LidlPower":0,"Endpoint":3`. Tasmota says `"Endpoint":1` of all of them ([drivers.md](drivers.md)).
- Keys of two remotes may have one name, so that whatever listens to it hears both: the topic is the same, and `Device` and `Endpoint` say which one was pressed. Every other name is there once, since commands go by it.
- `TS0601` devices of makers the bridge knows (since 0.8.0, on the ZB-GW03 since 0.12.0) have names for their data points where Tasmota has `EF00/0101`, and an endpoint for each key ([drivers.md](drivers.md)). A `.zb` file brings the old names back. None of the old bridge's devices is changed by it but the blind, which keeps its names and gets `CurrentPositionLiftPercentage` beside them.
- Lamps that were set to hang on a key of a wall switch (since 0.9.0, on the ZB-GW03 since 0.13.0, Bluetooth lamps since 0.9.2, [circuits.md](circuits.md)) are told with `"Power":0` when that key goes off, and a command that switches one on goes to the key first. Brightness and white of all of them also go by the key's name, in both directions: `ZbSend` with `Dimmer` or `CT` to the key, and `{"ZbReceived":{"Porch light":{…,"Dimmer":140,"Endpoint":2,…}}}` from it. Without such a setting nothing differs.
- `ZbGroupSwitch` and `ZbBindTwoWaySwitch`, the console commands of two Berry scripts for Tasmota, don't exist. Triggers and links on the page took their place (`docs/triggers.md`).
- The devices are announced to Home Assistant ([above](#home-assistant)) where that is switched on, on topics of its own. Tasmota announces nothing for Zigbee devices.
- `SeaPressure` and the `RGB` computed from lamp colours are left out.
- `ZbStatus2` and `3` have no `Config`, `RGB` or `RGBb`; `ZbSend` has no `Config`, `ReadConfig`, `Report` or `Response`.
- `"Occupancy":0` is made up after 90 s only for Lumi's motion sensors and Xiaomi's MUE4094RT, which never send it. Tasmota does it for all of them unless told otherwise with `ZbOccupancy`.
- `ZbSwitch` always carries out what it is told. The old script refused (`cooling`) for 2 seconds after anything the device had said, which also swallowed commands that were meant; a command for the state it is in is still only answered, not sent.
- `STATE` has no `Berry`, `SleepMode`, `Sleep` or `LoadAvg`.
- `LinkQuality` is of the EFR32's scale on the ZB-GW03 and will not equal the CC2652P's.
