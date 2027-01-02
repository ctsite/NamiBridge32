# Circuits: lamps behind a wall switch

Zigbee lamps often hang on a circuit that a wall switch cuts off. While it is off they can't answer. Without a circuit they are then marked *didn't answer*, keep the "on" they said last, and a command to one of them is lost. With one, the bridge knows which key feeds which lamps, and answers for them.

- Somebody sets it on the page; the bridge guesses nothing. A key may feed several lamps, Zigbee's and Bluetooth's, and ordinary bulbs beside them.
- Only what is set changes: without a circuit every message, state and answer is as before.
- `USE_CIRCUITS` (`CONFIG_NB_CIRCUITS`): every board, the ZB-GW03 since 0.13.0. `circuits` in `features`; the page's part is `web/src/circuits.js`, its strings `ci.`.

## What is stored

| Where | Member | |
|---|---|---|
| a lamp in `devices.jsonl`, a Bluetooth one in `sensors.jsonl` | `"fed": {"dev": "<switch>", "ep": 1}` | the key that feeds it |
| | `"fed": {"plain": true}` | a wall switch the bridge knows nothing of |
| the switch | `"others": [1]` | keys that have ordinary bulbs, too |

With the lamp, so it has one source at most, and there is no document of its own with a `rev`. Nothing is kept in the switch's endpoints: one that the device no longer speaks of goes when it is asked anew. The source stays while its switch is away, and counts again once that is paired; until then the lamp is as one without.

`PATCH /api/devices/<ieee>` with `{"fed": {…}}` or `{"fed": null}` on the lamp, `{"others": [1]}` on the switch. Refused (`fed`): a lamp that is neither a Zigbee device with cluster 6 nor a Bluetooth lamp, a source without such an endpoint, one that is the lamp itself or is fed by something, and a source for a device that feeds others.

`GET /api/devices` adds `"power": "off"` or `"waking"` to a lamp, and `"held": {"Dimmer": 180, "CT": 300}` for what it will be told. A version without circuits drops `fed` and `others` when it writes the file.

## Who does what

- **`nb_circuits.c`** in `nb_bridge` has all of it, in memory and under the bridge's lock: the states, what is held, the timers. It hears each value before the triggers do (`h_values()`), so that what a trigger does to a lamp because its key was pressed meets the lamp as it is now; and it has a tick.
- **`nb_zigbee` knows nothing of power.** What the bridge itself sends to a lamp without it besides commands (a check) fails as before, and `failed` is set; the page shows grey all the same. When its key goes on, `failed` is cleared, since nobody can know yet.
- **Commands** from the page, MQTT and triggers all go through `zb_net_command()`. It asks `host.route()` first, which answers "go on", "done" or an error, and may itself call `zb_net_command()` for the key.
- **What somebody reads**, on the page, over MQTT, by name, number or in hex, goes through `zb_net_read()` and `zb_net_frame()`, which ask `host.unheard()` first (`circuits_unheard()`). Only a lamp that is `DARK` is answered for there. One that is `WAKING` is asked itself: the bridge's own question after 5 s takes the same way, and without it a broken lamp would never be red.
- **`ZbSwitch`** answers "already synced" by the value it knows, before that. It asks `route()` as well, and doesn't for a lamp or a key of a circuit.

## States of a lamp that is fed by a key

Only a change of the key's `Power` *from one known value to another* moves it, whoever caused it.

| State | From | What happens |
|---|---|---|
| `LIVE` | | as every lamp. If it doesn't answer, that is a fault, and red |
| `DARK` | the key went from 1 to 0 | links are told at once. Half a second later, when the key's own message is out, its `Power` becomes 0 and is told on MQTT, unless the key is on again |
| `WAKING` | the key went from 0 to 1 | waits for the lamp's first word, which is any message of its own (`heard_ms`). 0 to 3 s were seen |

- **At its first word** it is sent `Power 1`, then the brightness and white that are held, and is `LIVE`. Whoever switches the wall on wants light, also from a lamp that was off by itself. If it was told to be off since the key went on, it is sent `Power 0`, and what is held is forgotten, since a brightness would light it.
- **No word after 5 s**: it is asked for its `Power`. A short cut may have gone unnoticed by the lamp. If that fails, it is marked as every device that doesn't answer, and red. What is held stays until its first word, however late.
- **Going `DARK` forgets** whether it was to be on or off, or a lamp switched off in the evening would go off the next day as well. Brightness and white stay.
- **After a start, and after the radio was started anew, a key is unknown** until its first `Power`, and asked every 10 s, later every minute. Until then its lamps are `LIVE`, so that no command is taken for done on the word of an old value. That first `Power` sets the state, and sends nothing to the lamps.
- **A lamp that speaks more than 5 s after its key went off has power**: it is `LIVE` until the key changes, gets what is held, and the key is asked once, for its "on" may have been lost.
- A key that doesn't answer changes nothing: its last word counts, and the key itself is red.

### Bluetooth lamps

They only listen (`nb_lamps.c`), so there is no first word to wait for, and nothing says whether a lamp heard what was sent. The states are the same, with these differences:

- **`WAKING` ends by time**, `LISTENS_MS` (2 s) after the key went on. Then the lamp is sent "on", its brightness and its white, those that were held or else those the bridge knows, since nobody can tell what it remembers itself. If it was told to be off, only that. **All of it goes out once more** 6 s after the key went on (`AGAIN_MS`), for a lamp that takes longer to start. Both times are guesses: no lamp of this kind was at hand to measure.
- What still waited to be sent when the key went off is dropped.
- **An app or a remote it follows** is not believed while the lamp is `DARK`, since the lamp can't have heard it. While it is `WAKING` that person counts, and nothing that waited is sent.
- **With Bluetooth switched off** nothing can be sent: it is said to be on when its key goes on, and off when that goes off.
- **With Zigbee switched off** nobody knows the key, and it is as a lamp without a circuit. Its circuit can't be changed meanwhile, and the page shows it in a row of its own.
- It never is at fault, so it is never red, and a switch the bridge doesn't know makes no difference to it: the page doesn't offer one.
- Told to be whiter than it can, it says what it made of it, and so does the key's name.

## Commands

| To a lamp that is `DARK` or `WAKING` | |
|---|---|
| `Power 1`, `Power 2` | the key is switched on, and the lamp is on when it wakes. Everything on the circuit lights up |
| `Power 0` | `DARK`: it is off already, and that is told again, for who waits for an answer. `WAKING`: off when it wakes |
| `Dimmer`, `CT` | held, the last of each. Doesn't switch the circuit on |
| all others | nothing, as without a circuit. A knob that is turned doesn't light the room. **Colours aren't held on purpose**: the Home app's adaptive lighting would soon replace them |
| a read of `Power`, `DARK` only | nothing is sent. `"Power":0` is told at once, as after `Power 0` |
| a read of anything else, `DARK` only | nothing is sent and nothing told: nobody knows. `ZbSend` says `Done`, as for every device that doesn't answer |

| To the key | |
|---|---|
| `Power` | to the key, as ever. `Power 1` while it is on also switches on the lamps that are off by themselves |
| `Dimmer`, `CT` | to each Zigbee lamp of its circuit that takes it, held where there is no power. Only for a key that doesn't take them itself. As `Dimmer` does, it lights a lamp that was off by itself |

| To a group | |
|---|---|
| anything | goes out as ever. For its members that have no power, by the bridge's own list: |
| `Power 1` | their keys are switched on, ordinary bulbs included |
| `Power 2` | the same, unless a member with power is on, which goes off now |
| `Dimmer`, `CT` | held |

To a lamp that is `LIVE`: to that lamp only. Off is off for this one; the key stays on.

## Triggers and links

- Going `DARK` sets off no trigger: nobody switched the lamp. A condition that asks for its `Power` sees 0. When it wakes and says 1, a trigger for "goes on" that last heard 1 isn't set off, as without a circuit.
- **Links follow** (`nb_rules_dark()`): two switches in different places for one lamp go together, so the other one goes off with it, and needs one press, not two, to bring the light back. The lamp's own place in the link is settled at 0 first: nothing is owed, nothing tried again. Otherwise a link that had just switched it on would try again two seconds after somebody switched the wall off, and the light would go on by itself.
- **What goes round** is counted across the circuit: `nb_rules_answers()` says how many commands led to a value, and `nb_rules_told()` notes that count for the key or the lamp that is switched because of it.
- A lamp in one link with the key that feeds it: off by itself would switch the key off as well. It isn't refused; the page says so on the circuit.

## On MQTT

- The key's messages are as they were. Brightness and white of its lamps also go out under the key's name: `{"ZbReceived":{"Reading corner":{"Device":"0x1A2B","Name":"Bedroom switch","Dimmer":180,"CT":300,"Endpoint":1,"LinkQuality":90}}}`. So a circuit can be one lamp in the Home app, by the key's name: on and off from the switch, which always answers, brightness and white from its lamps.
- For 20 s after a command to the key, that goes out as soon as *any* lamp confirms the value, so that a broken one holds nothing up. Otherwise when all lamps that answer agree on a new value (by 3): with one lamp on the key, always; one of several that is dimmed alone says nothing about the circuit. Each value once.
- A lamp whose key goes off is told with `"Power":0` in the usual message and in what it sends alone, without the triggers.
- Nothing is told for a lamp that wakes until it says so itself.
- **Homebridge reads every lamp when it starts** (`startPub` with `"cluster":6,"read":0`). A lamp without power is answered for, so the Home app has its state after a restart as well.
- **An accessory that takes the wall switch for whether the lamp is online** (`getOnline` of homebridge-mqttthing on the key's topic, a common way round before there were circuits) goes on saying *No Response* while the key is off. Take that out for a lamp that is bound: its own `"Power":0` says all there is to say, and switching it on works.

## On the page

**The subject is the wall plate**, the page's own mark, which answers "which key runs which lamp". So a circuit isn't a badge on the lamp, which leaves the lamps scattered over the alphabet: the plate's key goes on as a wire, and the lamps hang from it.

**The list of devices.** Lamps leave their place in the alphabet and hang below their switch. The wire has the key's own colour, `--lit` while it is on, grey while it is off. Rows stay where they are in both states.

- A lamp without power is grey, "No power", and never under *Needs a look*. Ordinary bulbs are lit and grey with their key, and have no switch.
- One whose key is on and that doesn't answer is red. The block stays where it is; the lamp is also listed under *Needs a look*, as every device.
- Its switch works without power as well: it switches the circuit on, and a short word says so. It has 12 s to answer instead of 6.
- Search finds the block by any name in it. The count at the end counts devices as before.

**The switch's page**, below the plate: *Lamps on each key*, a row per key with what hangs there, leading to the circuit.

**The circuit**, `#circuit/<ieee>-<ep>`: the key's power button, brightness and white for all of it, its lamps with a switch each, *Choose Lamps*, *Ordinary bulbs, too*. Everything takes effect at once; there is no save button. *Choose Lamps* is a list to tick with a search field, lamps without a source first; they keep their places while it is open.

**The lamp's page**: *Power from*, a row with the key, or *Always has power*. It opens the choice: always, a switch the bridge doesn't know, or a key. The key somebody presses on the wall meanwhile comes first. Without power there is a quiet line instead of the red box: which key is off, and what else lights up when this lamp is switched on. Brightness and white can be set meanwhile, for when it has power again.

**Elsewhere**: *No power* in the groups and in grey on the map. A lamp behind a plain switch that doesn't answer *may have no power*, in grey.

## Limits

- A lamp lights up with what it remembers and takes on the held brightness 0 to 3 s later.
- What is held is gone after a restart.
- Not for Yeelight lamps.
- A Bluetooth lamp whose key is switched on while the bridge or its Zigbee starts is shown as off until somebody uses it, since it can't say otherwise. If the message that a key went on is lost, it stays without power on the page until the key is used again or the lamp is switched on here.
- The circuit's brightness under the key's name stays as it was when one of several lamps is dimmed alone.

## Tests

- **Host**, `test_circuits.c` with the simulated home (`sim.c`), where a device gets a source that cuts its power: each row of the tables; the key off 1.5 s and 20 s after a link switched the lamp on; the key off while a lamp wakes; two presses within 5 s; no first word; a lamp that speaks although its key is off; a lamp that is read in each way there is, dark, waking and broken; a start with a stale value, and with the answer lost; "off when it wakes" doesn't outlive the evening; an announce from a lamp that was off by itself; the switch asked anew, removed and paired again; triggers that undo each other through a circuit; random presses and commands by the thousand, after which states and simulated wires agree. The code that tells Bluetooth lamps is in it as it is, and two simulated ones decode what it sends, but only while they have power and have started.
- **Emulator**, a part `circuits`: the order of messages at the broker, forty questions at once with the lamps in the dark, a restart, the task's longest turn. A Bluetooth lamp on a key is in the part `lamps`.
- **Page** (`circuitsEn`, `circuitsZh`, `circuitKeys`): list, circuit, lamp, both choices, group and map at 390 px light and 320 px dark; a key with eight lamps at 1100 px by keyboard alone. All of it was looked at in both themes.
- **Size**: 9.9 KB on the Bridge Pro, half of it the page. Bluetooth lamps took 0.5 KB more.
