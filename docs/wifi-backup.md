# Over Wi-Fi when Zigbee doesn't get through

In a Zigbee mesh a message has several ways to go. This adds one more: a [ZigRouter](https://github.com/ctsite/ZigRouter) beside a device, which the bridge reaches over the home's Wi-Fi. A lamp behind a closed metal door is out of Zigbee's reach then, but not out of the ZigRouter's. Commands and questions go that way, and what the device says comes back that way, too.

Both have to be in the bridge's own Zigbee network, and somebody chooses the ZigRouter for each device; the bridge guesses nothing. Joining, and the first key, need the way over Zigbee once.

- Nothing changes for a device without one: each message, state and answer is as before.
- `USE_WIFI_BACKUP` (`CONFIG_NB_WIFI_BACKUP`): all three boards. `relay` in `features`. The bridge itself may be on Wi-Fi or on a cable; with a cable only the ZigRouter's end goes over the air.
- The ZigRouter needs 0.8.0 or later. What goes between the two is its protocol, version 1, [docs/wifi-link.md](https://github.com/ctsite/ZigRouter/blob/main/docs/wifi-link.md) in its repository. In the code here the ZigRouter is called *relay*, since a *backup* is the network's.

## Which way a message goes

`by_relay()` in `zb_net.c` decides it for each message, in one place.

| | |
|---|---|
| Zigbee delivered the last message, or the device was heard over Zigbee since | Zigbee |
| Zigbee didn't deliver this one | the ZigRouter, if the message may be done twice |
| Zigbee didn't deliver the last one | the ZigRouter at once, without a try over Zigbee before it |
| the ZigRouter didn't reach the device either | the same for 10 minutes, then Zigbee gets one try first: the ZigRouter may have been carried away |
| the ZigRouter can't be asked: no link, switched off, not in the network | Zigbee, as without one |

- **Not by signal strength.** The bridge only knows how well it hears the last hop to itself, which stays the same when a door closes further out.
- **What comes over Wi-Fi doesn't say that Zigbee works.** `seen` changes with it, `lqi` doesn't.
- **By the ZigRouter goes** what is for one device that doesn't sleep: commands, settings, questions, and the bindings below. Not firmware, keys, the codes of door locks and of keypads (`zn_carried()`, whatever a ZigRouter would take), and not what is for a group: a member of a group that only the ZigRouter reaches misses the group's command.
- **When nobody reaches the device, that's all.** No trying on by a timer; it is marked as every device that doesn't answer. One that the ZigRouter reaches is not marked: `failed` stays false, and `relay.now` says how it is reached.
- **A command is wanted for 10 seconds** (`USER_EXPIRES_MS`), whichever way it goes. One that couldn't go out until then never does. One that waits behind a question may go out within that time although the device was marked meanwhile.

### Nothing is done twice

- **What went out over Wi-Fi and has no result isn't sent again**, by neither way: it may have arrived. The command ends there, and the next one is somebody's next press. Only what surely never went out (`offline`, `busy` until its time was over, `refused`, no link before its first packet) goes on over Zigbee.
- **What the device answered over Zigbee has arrived**, whatever the radio says of it afterwards (`got_it()`, by the message's number). Some lamps answer at once, and a second later the radio says that nothing was delivered.
- **What Zigbee didn't confirm may have arrived as well.** On, off and a brightness follow by the ZigRouter, since they may be done twice, but the lamp is read first (`looks_first()`): often it isn't needed any more. A step isn't repeated by anybody.
- **A toggle** is sent as "on" or "off" when the device has told its state since its last command. Otherwise it goes out as it is, once, and the device is asked how it is.
- One message is under way to a device at a time, so none overtakes another.

### Told once

The device reports to both, so most of what it says comes twice. `zb_twins.c` goes by the device's own number of the message, its words and when it was said. While Zigbee works, the ZigRouter's copy waits a second for the one over Zigbee. A key pressed four times is four presses, whichever way each came.

The ZigRouter tells a thing again until it is confirmed, and once more in a new session, since it can't know whether it arrived. `nb_relay.c` sorts that out: by the ZigRouter's counter within a session, of which it remembers the last 128, and across sessions by what was said and when, for two minutes. What was told already is confirmed and nothing more.

- **A state** is taken however old it is, up to the minute the ZigRouter keeps it, unless something newer was heard of the same.
- **A key's press from before the bridge started** is confirmed and not carried out: it may have been already.
- **A key's press, or any other command of a device, that is more than 10 seconds old** (`ZB_RELAY_LATE_MS`) is told to nobody, since nobody expects a light to go on for it any more. So is a report that is one: a button's click, a cube that was turned (`is_press()`).
- **What a device says while the ZigRouter can't listen** is lost, unless the device says it again.

## Reports: a second binding

A router doesn't see what it passes on. So the device gets a second binding, for each cluster it reports, to the ZigRouter (`zb_ties.c`). **That is written into the device** as soon as a ZigRouter is chosen for it, without another question unless the choice says `"reports": false`, and outlives everything: this firmware, the ZigRouter, going back to an older version. What was bound is kept with the device as `tied` in `devices.jsonl`, for each ZigRouter from before the first is asked for until the last is undone. It is undone when no ZigRouter, or another, is chosen.

- **The old ones are undone before the new one is bound**, since a device's table is small. One whose turn fails rests, for 10 minutes at first and twice as long each time, a day at the most, and holds up nobody meanwhile. It is tried at once when the ZigRouter is back.
- **Undoing goes by the ZigRouter it is about** when Zigbee doesn't reach the device, so an old one keeps its key for that, for a day at the most. A restart of the bridge begins that day anew. After it, or when the ZigRouter has left the network, the bindings are undone once Zigbee reaches the device.
- **What an old one still tells is thrown away.** Only the chosen one speaks for the device.
- Only what may go over Wi-Fi is bound. When bindings are made while Zigbee doesn't reach the device, its state is read once afterwards.

A device whose table is full refuses, and is asked again once another ZigRouter's bindings are gone from it. Until then the bridge reads it after each command, but doesn't hear of a hand at its switch while Zigbee is closed.

## The link (`nb_relay.c`, `relay.c`)

UDP, port 64672 of the ZigRouter. `relay.c` writes, signs and reads the packets, in plain C. `nb_relay.c` has the keys, the addresses and the one socket, in the bridge's task, which never waits for it. Every packet is signed with HMAC-SHA256 and not encrypted.

- **A hello, a welcome, then a ping every 60 seconds** keeps the link open, for each ZigRouter in use.
- **A packet without an answer goes out again** after 0.3 s, 0.6 s and so on, with the same number, by which the ZigRouter knows it.
- **After 3 seconds without any word the ZigRouter is asked whether it is still there**, with a ping in the same session, for 3 seconds more. It may only have been busy, and then it still knows what came of the last message. Nothing new goes out to it meanwhile.
- **Without an answer to that the link is lost**: a hello at once, then up to three questions for `<hostname>.local`. The next try is after 10 seconds, then after 30, and after twice as long each time, 10 minutes at the most.
- **A message waits 15 seconds at the most for its first packet**, then it is given back as one that never went out.
- **A command keeps its device longer than that**: until its time and 9 seconds more are over, nothing else goes to that device on either way, since until then the ZigRouter may still send it. A question or a test ends with the link, since it changes nothing.
- **The ZigRouter has started anew** when it answers `unknown`. A message of which one packet went out, a moment ago, was never looked at then and goes out over the new link. Of any other nobody knows, and it counts as lost.
- **How long a message may still go out** is counted by the ZigRouter from when it gets it. The network's own delay comes on top.

- **The log has a line for each message that went by the ZigRouter**: the device, the cluster, whether Zigbee had just failed to deliver it or was known to be closed, what came of it, and after how long.

All the times are in `relay.h`.

## The other end: a repeater that carries (`nb_carry.c`, `carry.c`)

A NamiBridge32 that strengthens another network ([as a repeater](http-api.md#as-a-repeater): ZB-GW03 and SLZB-MR5U) does for that network's bridge what a ZigRouter does. With a cable to it, the way to a distant part of the house is the cable and one hop of Zigbee.

- `USE_WIFI_CARRIER`: where there is both `USE_WIFI_BACKUP` and a repeater. Nothing of it takes memory in a bridge with a network of its own.
- `carry.c` is the protocol's other side in plain C: sessions, what was sent already and what came of it, and what devices said until the bridge has confirmed it. `zb_router.c` is the radio's part, `nb_carry.c` the socket, the key and the switch.
- **To the bridge it looks like a ZigRouter**: cluster 0xFCA0 with its name, its address and the version, and the command with the key, taken from the coordinator alone. With a key it tells name and address every five minutes and as soon as the address changes.
- **It sends only to a neighbor or a child of its own that is there**, never by a route, and never to one that sleeps. When a device isn't among them the list is read anew first.
- **A device is answered for what it reports only when it was kept** for the bridge, so that it says it again otherwise.
- The key is in `carrier.json`, with the network it belongs to. It is forgotten when the repeater leaves, is removed, joins another network, or the bridge goes back to its own.
- The switch is on the repeater's page, and on from the start: without a key it does nothing.

## The key

The bridge makes 16 random bytes for each ZigRouter in use and hands them over by Zigbee, on cluster 0xFCA0. They are kept in `relays.json`, with the ZigRouter's name and address, and are in no answer, no message, no log and no backup of the network. When no device needs the ZigRouter any more, or it is removed, the key is forgotten on both sides.

A ZigRouter that says that it has no key, or another, says so unsigned, and anybody could. So that takes nothing away and never ends the wait for its real answer: the bridge hands over the same key again, every 10 minutes at the most, and goes on saying hello. That it is switched off is believed over Zigbee alone; said over Wi-Fi it is only what the page shows.

## What is stored

`"relay": {"by": "<ZigRouter>"}`, with `"reports": false` where the device is to be left alone, and `"tied"`, one entry for each ZigRouter with bindings, with the device in `devices.jsonl`. A version without this drops both when it writes the file, and the bindings stay in the device then: choose none before going back.

## API

See [http-api.md](http-api.md): `relay` in `PATCH devices/<ieee>`, `GET relays`, and `POST` and `GET devices/<ieee>/relay` for a test that switches nothing.

## Tests

- `test_relay`: the protocol's examples, and packets with anything in them.
- `test_relays`: `nb_relay.c` against a ZigRouter written after the protocol, on a network that loses, doubles, delays and spoils packets, with restarts and forged answers.
- `test_zb_net ways`: the choice, counted message by message, and thousands of random steps with a door that opens and closes.
- `test_ways`: the two together, down to the lamp. No step is done twice or by both ways, none long after it was given.
- `test_cases`: single cases, each once found by a review: a ZigRouter that stands still for seconds, one that is changed while Zigbee doesn't reach the lamp, a report whose packet gets lost, somebody without the key on the same network. `test_cases <name>` runs one of them.
- `test_carry`: the protocol's examples from the other side, byte by byte, what is refused, and that nothing goes out twice. `test_relays_carry`, `test_ways_carry` and `test_cases_carry` are the three above with `carry.c` in the ZigRouter's place, and `test_zb_router` has the radio's part.
- `test_home.py relay`: all of it in the emulator.
- `CONFIG_NB_WIFI_BACKUP_FIRST` is for trials on a board alone, never for a release: `"first": true` in a device's `relay` sends its messages that way though Zigbee works, until the next start.
