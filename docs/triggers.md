# Triggers and links

The document behind the Triggers page, `/fs/nami/rules.json`, `GET` and `PUT /api/rules`. The engine is `components/nb_rules`; `test/host/test_rules.c` runs it against what the old bridge's Berry scripts did.

```json
{
  "rules": [{
    "id": "r1", "name": "Front door", "on": true,
    "when": [{"t": "value", "dev": "00124B0000000001", "ep": 1, "attr": "Contact", "op": "=", "v": 1}],
    "if":   [{"c": "night"}],
    "do":   [{"a": "set", "dev": "00124B0000000002", "ep": 1, "cmd": "PowerOnTimer", "v": [0, 300, 0]}]
  }],
  "links": [{"id": "l1", "name": "Stairs", "on": true,
             "members": [{"dev": "00124B000000000A", "ep": 1}, {"dev": "00124B000000000B", "ep": 2}]}],
  "place": {"lat": 0.0, "lon": 0.0}
}
```

Any of `when` sets it off, or with `"all": true` all of them in one message, all of `if` must hold, `do` runs in order. `dev` is an IEEE address, so renaming breaks nothing; `ep` 0 or none is any endpoint in a trigger and the first that fits in an action. At most 64 rules with 8 triggers, 8 conditions and 12 actions, and 32 links of 8 members. Members the engine doesn't know are kept.

`GET` adds `"rev"`, which says which triggers these are. Sent back with a changed document it guards against another phone that stored something meanwhile: the answer is `changed`, nothing is stored, and the change is made again to the newest document. Without `rev` the document is taken as it is. It isn't part of what is stored, and a restart gives another one.

A document takes six times its text in memory. Where it couldn't be stored a second time, `PUT` refuses it with `memory` and the old one stays, so that nobody ends up with triggers they can't change: with the Bridge Pro's PSRAM that never happens, without it that depends on what else is there. With 16 devices and MQTT on, 29 triggers of one press and two actions fit in the emulator, 7 KB of text. What the bridge keeps beside the document, such as how often each one ran, takes 152 bytes for a trigger and 172 for a link, only for those there are. `GET` answers 500 `memory` when there is no room for the text.

## When

| `t` | Members | |
|---|---|---|
| `press` | `dev`, `ep`, `press` | a remote or knob: `single`, `double`, `triple`, `hold`, `release`, `shake`, `on`, `off`, `toggle`, `turn_up`, `turn_down`, `press_turn_up`, `press_turn_down`, `hold_up`, `hold_down`, `scene`, or `any` |
| `value` | `dev`, `ep`, `attr`, `op`, `v`, `each` | `op` is `=`, `!=`, `<`, `>` or `changes`. It fires when it becomes true, not each time a sensor repeats it; `"each": true` for every report, with `changes` also when the value is the same as before |
| `time` | `at` `"07:30"`, `days` [1…7], 1 is Monday | |
| `sun` | `at` `sunrise` or `sunset`, `offset` in minutes, `days` | needs `place`, which has its page under *Bridge*, *Time and place* |
| `event` | `name` | from the `event` action or `cmnd/<topic>/Event <name>=<value>` |
| `start` | | the Zigbee network came up after the bridge started |

**All of one message** (`"all": true` on the rule, feature `messages`, on the ZB-GW03 since 0.13.0): two or more `press` or `value` triggers of the same device that one message has to match together, like a list of patterns in Tasmota's `add_rule()`: *somebody is there and it is dark*. It needs values in that message, not values known from before; those belong in `if`. What a device sends within 350 ms is one message (`docs/mqtt.md`). It runs with every message that matches. The error is `same_device` when they aren't all of one device.

Times are of the bridge's time zone, and daylight saving is kept by itself. In the night it begins an hour is left out, and a trigger for a time in that hour (02:30 in most of Europe) doesn't run; in the night it ends that hour comes twice, and so does the trigger. Sunrise and sunset aren't affected.

## If

| `c` | Members |
|---|---|
| `value` | `dev`, `ep`, `attr`, `op`, `v`: the last known value |
| `time` | `from`, `to` (over midnight is fine), `days` |
| `night`, `day` | after sunset and before sunrise, or not. Both are false while the time or the place isn't known |

## Do

| `a` | Members |
|---|---|
| `set` | `dev`, `ep`, `cmd`, `v`: a command by its Tasmota name with up to three numbers. `"$"` is what the trigger brought: the state to copy, the step of a knob |
| `group` | `group`, `cmd`, `v`. `"alt"` is 1 and 0 in turn: toggling a group drifts apart when a lamp misses one. The group needn't be listed in `groups`: one that only a trigger knows is shown on the page all the same |
| `web` | `url` with `{value}` and `{name}`, `any_cert` for a self-signed certificate. Without it the server's root must be in ESP-IDF's list of common ones or in `certs/more_roots.pem`, which adds SSL.com's: a part of what is behind Cloudflare is signed with those |
| `mqtt` | `topic`, `payload` with `{value}` and `{name}`, `retain` |
| `yeelight` | `host`, `v`: `on`, `off`, `toggle` or `$`, `bright` 1 to 100 when it goes on. A lamp by its address; one that was added as a device takes `set` like every lamp, and gets this command as well when the address is its own. On the ZB-GW03 since 0.12.0: before that the action is kept and does nothing |
| `event` | `name`, `v`: a number, or a text with `{value}` and `{name}` |
| `wait` | `s`, seconds. A rule that is set off again while it waits starts over |

With the feature `messages`, `{alt}` in a text is 1 and 0 in turn, each time it is used.

`yeelights`, beside `rules`, is `[{"name","host"}]`: names for the command `YeeLight` (`docs/mqtt.md`).

## Rules that undo each other

Two rules that each turn back what the other one did would go round for good, and so would a rule against a link. The engine counts the steps: a command remembers how many commands led to it, and the device's answer carries that on. At 12 steps without anybody pressing anything the rule or link rests for a minute and says so in its status (`loop`, for a link under `link/<id>`). That is found at any speed of the mesh; until 0.5.1 only 20 runs in 10 seconds counted, which a slow mesh never reached. A rule that runs 20 times in 10 seconds still rests, unless it was a remote's key: somebody pressing fast is no loop.

## Links

When one member changes, the others are told to follow. What a follower says before it has done so, for up to 2 seconds, is how it was before and doesn't count; that is what the 2 second cooldown of the old script was for, but it also swallowed real presses. A follower that doesn't answer is told once more.

A lamp that hangs on a key of a wall switch ([circuits.md](circuits.md)) and loses its power with it takes the others of its link along, so that one press brings the light back; triggers aren't set off by that. A trigger, a link or a group that switches such a lamp on switches its key on first, and with it everything on that key.

An answer that comes later than that, up to 20 seconds after its command, or the first report of a follower that couldn't be reached, isn't taken for a press either: the follower is told again, three times at most.

Only one command is under way to a follower at a time. Pressed on, off, on in a second, a switch has its followers told once, and again only when they have answered and it is by then the other way. Until 0.3.1 they were told each time, and the answers to the earlier commands passed for somebody pressing them: two switches flickered, three could go round for good. `storm()` in `test/host/test_rules.c` presses up to eight of them fast, on both sides, over a slow mesh, with answers after 0.3 to 18 seconds. Until 0.5.1 answers that took some 12 seconds could still go round: 101 of 400 runs did.
