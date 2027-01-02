# Web UI

One HTML file in the firmware serves setup and everything after it. It belongs to the KazeBridge32 family, whose rules hold here too ([its own page](https://github.com/ctsite/KazeBridge32/blob/main/docs/web-ui.md)), but for its size: at most 160 KB gzipped here (256 KB on the SLZB-MR5U, which has 16 MB of flash), no requests to anywhere but the bridge, system fonts, an iOS-settings look with one clear next step per screen, 44 px touch targets, light and dark, `prefers-reduced-motion`, and no colour that says something its text doesn't. The build shortens the names in the script and packs the page with zopfli (`tools/build_web.py`), and the bridge sends that file from its flash as it is. The browser keeps the page: it is sent with an `ETag` of the build and answered with 304 as long as that one runs. The API behind it is in [http-api.md](http-api.md).

This file records what was decided, and why.

## The icon

`web/icon.svg`, for the tab, a bookmark and the home screen of a computer: the wave of the print about to break, white on Prussian blue, on a plate of the same shape as KazeBridge32's. Its spray is three drops joined by lines, a mesh. Two colours and no detail finer than a sixteenth of its width, so that it still reads in a tab. `tools/build_web.py` puts it into the page itself as a data URI, since the page asks for nothing else.

On a phone's home screen it is `web/touch-icon.png`, 180 px, since phones take no SVG there. Phones round the corners themselves, so the plate fills the square; `tools/touch_icon.mjs` draws it from `icon.svg`, with 64 colours, and it adds some 2 KB to the page. The name under it is the one somebody gave the bridge, or the product's: there is room for one of the two, and in a home with several bridges the name tells them apart. What leads there is below, in [Adding the page to a home screen](#adding-the-page-to-a-home-screen).

## Adding the page to a home screen

On a phone or tablet a phone with a plus stands left of the language on *Devices*. It opens **Add to Home Screen**, a sheet with the steps for that phone and browser, in the words and with the marks they use themselves (`web/src/homescreen.js`). A page can't add itself: over plain `http` no browser offers it a way to ask.

It is on *Devices* alone, since the icon keeps the address the page is open at. It isn't there on a computer, during setup, over the hotspot, in the page started from the home screen, in browsers inside other apps (LINE, Facebook, Instagram), which can't add anything, or in the website's demo (`demo` in its `GET info`, which no bridge sends).

| Where | Steps | The icon then opens |
|---|---|---|
| Safari on an iPhone, iOS 26 and later | The menu by the address (lines since 27, three dots before), Share, Add to Home Screen, Add | The page as an app, full screen |
| Safari on an iPad or an older iPhone, other browsers on either | Share in the toolbar, Add to Home Screen, Add | The same |
| Chrome on Android | The menu, Add to Home screen or Install and create shortcut, Create shortcut if asked, Add | The page in the browser |
| Other browsers on Android | The browser's menu, then the entry that adds the page or creates a shortcut | It depends on the browser |

The sheet promises no more than that: Android opens a page as an app only when it comes over `https`, for which a bridge at home has no certificate.

**The address.** Opened at the bridge's IP address, the sheet says that the icon keeps it and would have to be added again if the router gave the bridge another one, and offers the `.local` name instead. Only when that is tapped does the page look whether the phone finds the name, for up to 9 seconds: a Mac takes 5 for one that has no IPv6. If so, it goes there (`#devices/homescreen`), where the password is asked for once more and the steps open again; if not, the sheet says so and the steps hold for the address that is open.

Gone through on a simulated iPhone with iOS 27.3, to the page opened from the home screen. Real phones, older versions and Android weren't tried with this page.

## Who it is for

Someone at home with a phone in one hand, standing in front of a wall switch. Two questions bring them here: *which key does what*, and *why does that one not answer*. Every choice below serves one of the two.

## What makes it Nami

- **Water.** Nami is 波, a wave. The mark is a wave on Prussian blue, the pigment of the well-known woodblock print, running into foam. It appears behind marks only, never behind text. The network map is the one place where it fills the screen.
- **The wall plate.** A switch is drawn as the plate on the wall, with as many rockers as it has keys, each with the small light a real one has. In a list the plate is the state; on the device's page the rockers are the buttons and carry the endpoints' names. Nobody has to know what an endpoint is.
- **Press it and it appears.** Wherever a device is asked for, the page listens: a key pressed, a door opened or a switch flipped shows up at the top of the list, already filled in. Finding "the second key by the stairs" in a list of 55 is the hard part of every trigger, and walking up to it is the easy way.

| Token | Light | Dark | Used for |
|---|---|---|---|
| `--sea` | `#17406D` | `#8DBCE3` | the bridge, good links, the mesh on the map |
| `--foam` | `#E3EDF5` | `#0C1C2B` | the map's water |
| `--lit` | `#FFC247` | `#FFC247` | a lamp or a key that is on, and nothing else |
| `--accent` | `#0060DF` | `#5AA9FF` | what can be tapped, the chosen route |
| `--warn`, `--bad` | family | family | a fair and a weak link, a device in trouble |

Good links stay the colour of water. Only the ones worth looking at get a colour of their own, and a weak one is dashed as well.

## Where things are

Four tabs, in the order they are needed: **Devices**, **Groups**, **Triggers**, **Bridge**. Groups got a tab of their own since the list of devices became too long with them in it, and the map became one of the things on the Bridge page.

Back goes the way one came (`trail()` in `views.js`): a device, a group and the map open each other, and a page that was passed already ends the round instead of starting another.

**The page's Back and the browser's are one**. Up to and including 0.9.8, `‹` added an entry to the browser's history, so the browser's Back returned to the page just left, and after saving to the form just saved.

- `‹` goes back in that history, and so does saving. What was opened from a device's page leads back there, a trigger and a link included.
- A list is where one left it. The tab one is on leads to its top.
- The browser's Back closes a sheet first, unless something was typed there, and asks for a draft like every other way out. The browser itself asks before the site is left with one.
- A page nobody passed takes the place of the one that is left: a circuit opened by its address leads to its switch.
- The map's tab is the one it was opened from.

```
Devices                       Device                        Triggers
┌───────────────────────┐    ┌───────────────────────┐    ┌───────────────────────┐
│ Devices      [ + Add ]│    │ ‹                     │    │ Triggers     [ + Add ]│
│ ⌕ Find                │    │ Hall switch           │    │ Switches that work    │
│ Needs a look          │    │ ┌────────┬──────────┐ │    │ together              │
│  ▯ Front door      ›  │    │ │ ▂▂     │ ▂▂       │ │    │  Stairs        › (on) │
│    ▂▄_  2 h   ▭ 12%   │    │ │Hall    │Porch     │ │    │  Stairs down,         │
│ All the others        │    │ │light   │light     │ │    │  Hall key 2           │
│  ▣ Hall switch     ›  │    │ │On      │Off       │ │    │ When something happens│
│   ┌───────┬─────────┐ │    │ └────────┴──────────┘ │    │  Night light   › (on) │
│   │ Hall  │ Porch   │ │    │ Groups it is in       │    │  When the front door  │
│   └───────┴─────────┘ │    │ What it does          │    │  opens, and it is     │
│  ▣ Desk plug   › (on) │    │ Condition, MQTT, More │    │  night, turn on …     │
└───────────────────────┘    └───────────────────────┘    └───────────────────────┘

Groups, by group              Groups, by device
┌───────────────────────┐    ┌───────────────────────┐
│ Groups       [ + Add ]│    │ Groups       [ + Add ]│
│ [By Group] By Device  │    │  By Group [By Device] │
│  ▣ Evening     › (on) │    │ In several groups     │
│    3 members, 1 on    │    │  ▣ Hall light      ›  │
│  ┌────────┐┌────────┐ │    │    Hall switch        │
│  │Hall    ││Corner  │ │    │    [Downstairs]       │
│  │light   ││lamp    │ │    │    [Evening]          │
│  │Also in ││        │ │    │ In one group          │
│  │Downst. ││        │ │    │  ▣ Corner lamp     ›  │
│  └────────┘└────────┘ │    │    [Evening]          │
└───────────────────────┘    └───────────────────────┘
```

- **Devices.** Those that don't answer, have a low battery or haven't been heard of come first. The rest by name. One key: a switch in the row. More keys, or a controller with several lamps on it: its plate is in the row as well, small, with each key under its own name. A key is lit while it is on and switches when it is tapped, so nobody opens a page to turn one off; the row itself still opens it. A lamp's light bar, in its mark or on its key, is as long as the lamp is bright and has the colour it shows, and the words beside it give percent and kelvin.
- **A row says all that Tasmota's list says**. Under the name, what the device does and measures: every reading of every endpoint, by the endpoint's name where two measure the same, a thermostat's target and valve in words, a lamp's brightness and its white in kelvin. Below it three facts in columns that line up from row to row, so the list is read downwards like a table: signal bars, when it was heard, the battery. They are grey. Only what needs a look is red: a weak signal, a battery at 15% or less, a device silent for too long; *Not responding* takes the time's place. So the reason stands where the fact is, and isn't told twice. What doesn't answer isn't shown as on, whatever it last said: its switch is dark, the line under its name is empty, and on its own page it says *State unknown* (`onOff()`). Pressing it sends *on* all the same, since it may have its power back. What Tasmota keeps in hover titles is there for a mouse as well, and for a finger on the device's own page: signal in percent, how old the battery reading is, LQI, address and model.
- **A device's own page sets the same things in full.** A switch is its plate, large. A remote's keys are drawn two by two (three only when it has three), since those with four or six have them so; they aren't buttons here, and light up while they are pressed. A lamp has its power button, brightness, white and colours, one card for each lamp on it (`.pwr`, 52 px, in the light of a lamp while it is on). White is warm on the left and cool on the right, as kelvin counts; only the picture is turned, the lamp still gets mired. Whatever has several also has one button for all: *Turn all off* while any is on, *Turn all on* otherwise. White only: no colours, even where the lamp says its mode is a colour and has 0 for it.
- **What is asked for is shown at once, and then what came of it**, in one quiet line on the card: *Sending…*, *Confirmed by the device* for three seconds, or that it wasn't confirmed and this is how it was. A Bluetooth lamp can't answer, so there it says *Sent*. In the list, where there is no room for the line, only the failure is told.
- **`›` stands on every row that opens a page**, before the switch when it has one. The switch switches, all the rest opens.
- **A signal means the same on both boards.** The CC2652 counts from the weakest it can hear, some 0.35 dB a step, so 65 is good there and over half of a working home would be red; the EFR32 stays near 255 until it gets bad. What the bridge's own CC2652 measured is therefore shown threefold (`heardAs()`), and the raw LQI stays under *More* and in titles. What other routers tell about their neighbours stays as it is: nobody knows their chip.
- **Groups have a tab of their own, and nothing of them is in the list of devices**. A device can be in several groups, so the page tells it from both sides:
  - *By Group*, one card each: the name, how many are in it and how many are on, `›` and one switch for all. Below it every member as a key of its own, lit while it is on, which switches only this one when it is tapped. A member that is in other groups as well says which (*Also in Evening*), one that doesn't answer says that. Groups whose members nobody knows stand last.
  - *By Device*, every member once, however many groups it is in, with the device it belongs to and all of its groups as tags. Those in several groups come first. The row opens the device.
  - The two are offered only when a member is known. Without any group the page says what groups are for and offers the first one.
  - **The number is the bridge's business.** It is shown last on the group's page. Only a new group has a field for it, already filled with a free one, for the remote that insists on a number; afterwards it can't be changed.
  - **`#group/<id>` is the one place to rename a group, change who is in it and remove it**, and it says which triggers use it. Removing asks first, and says how many triggers would then reach nobody.
  - **Groups that were there before are listed as well**: those the devices know (`groups_found` in [http-api.md](http-api.md)) and those only a trigger speaks of. They are *Group 20* until they get a name, and the triggers then say that name. While Zigbee is off they can be named already; their members come once it is on, and the page says so.
  - A device's page says which groups it is in, by which key and with whom, and leads there and back.
- **Add adds what the page lists**: a device on Devices, a group on Groups. While Zigbee is off a new group can be named and saved, and the page says that its members join once Zigbee is on. Add is never hidden for that, or nobody could tell how a group is made.
- **Adding a device** is one screen that stays open: a countdown, what to do, and each device as it arrives, with a field for its name as soon as it is known.
- **Names** are edited in one sheet for the device and all its keys. Pressing a key marks its field.
- **Lamps that a wall switch cuts off** hang below it in the list, on a wire in the colour of its key (`circuits.js`). One without power says *No power* in grey, and isn't at fault. Which lamp hangs where is set on the switch, on the key's own page or on the lamp, never guessed. [circuits.md](circuits.md) has it all, its last part the page.
- **Triggers** read as a sentence, in the list and in the editor: *When … and only if … then …*. Two-way switches (雙切) are their own kind, called switches that work together: a set of keys and nothing else to decide.
- **The device's page says what it does**: every trigger and link it is in, and a way to add one with the device filled in.
- **MQTT of one device** (`topics.js`) is behind one row on its page that says how many of its values are sent alone. The page shows topics as they are, in the typeface of an address, since they have to match on the other side: first the whole message, once for each key with a name of its own, and whether it is kept, then the values also sent alone, each with the end of its topic, then the others. A tap opens one value: sent alone or not, its name, kept or not, and the topic that makes. Two values under one name are told, not forbidden: a door has it that way from the start. Only what differs from the usual is stored, so putting everything back leaves nothing behind. Below them is what to send to it, where there is something to switch, dim or move: the topic, then one line for each key and what it takes, with an example and what the numbers mean. The line has the key's own name; where that is there twice, which the page refuses but another bridge's settings may bring, the device's name with the key's number, or the address, since the bridge takes the first of a name (`tpTo()`). *Do the same for n more of this model* appears only while there are some that differ: a home has a dozen of the same sensor.
- **Any, or all in one message**: with two triggers of the same device the editor asks which, and the heading and the sentence say it. *On every report* belongs to a value and is asked where it is chosen.
- **A device that was taken over and hasn't answered yet is usable all the same**. Battery devices answer only when they wake, which may take weeks, and scene switches said *Finding out what it can do…* all that time, although their triggers worked. The page knows by the model what it is (`MODELS` in `devices.js`) and shows its keys; a press lights the key it came from.
- **Three whites to pick from**, warm, natural and daylight, on every lamp whose white can be set and in a trigger's choice of white. The slider stays for all between. Picking one turns the lamp on.
- **Logs have a second tab while MQTT is on** (`mqttlog.js`, Bridge Pro): what came and what went, told apart by an arrow that the filter explains, with topic, content and whether the broker keeps it. Each tab has its own filter and its own pause. A long message shows its beginning. Whatever is in one is text and never markup.
- **Earlier starts** (`restarts.js`), under *Information*: why the bridge started, the latest first, with those that went wrong in red.
- **The bridge's name keeps its capitals**: it is an address too, but no lookup of one minds them, so nothing is made small behind somebody's back. The page moves to the new address only when more than the capitals has changed. The browser's tab says the product and that name, *NamiBridge32 - Hall*, and the ID in its place while nobody has given one. A bridge named like the product, in whatever capitals, is only *NamiBridge32* there. The sign-in asks for the password by that name.
- **Gas and vibration** are readings like smoke and leaks since 0.8.0 (`CO`, `Movement`): in words, and offered to triggers before the sensor has ever told one.
- **Built-in drivers** aren't listed: nobody has to do anything about them. Only a file that somebody adds speaks of them. One that says the same says so at once and in its row, which adds that it can be removed; one that says something else about the same device says that it counts.
- **Home Assistant's discovery is the last switch of the MQTT form** (`ha.js`; off from the start on a Bridge Pro) and waits for Save like the fields above it.
- **Bridge** holds what is set once: name and network, MQTT, time, Zigbee and Bluetooth, drivers, firmware, logs, information.
- **Name & Network is a page of its own, and Information only tells**: the bridge's name, its Wi-Fi and the password were at the top of a page more than two screens long. *Restart* is on the Bridge page now, *Erase All Settings* last on Information. The language has no row there, since its button is on every page.
- **Firmware leads to the radio's firmware**, and a device that doesn't answer to its place on the map, right below the warning.

## A radio that is too old

A ZB-GW03 as it is sold has a radio firmware this bridge can't talk to, so for most people this is the first evening's first screen. Nothing with Zigbee works before the update, so there is one card for it, the same on the device list, on Add and on the Zigbee network's page: what is wrong, **Choose the File**, and under it where to get that file, which is the first thing anyone asks. After choosing, the page changes to the Zigbee network, where the progress and the result are.

- The Zigbee network's page leaves out what has no value yet (channel, PAN, backup, a new network) and keeps what the radio says of itself, and the names from a Tasmota bridge, which need no radio.
- **Add** stays only while Bluetooth listens: a thermometer can be added without the radio.
- The overview says *Needs an update*, in the colour of a notice. *Radio not answering* would send people looking for a fault.
- **The whole card takes the file as well**, dragged from the desktop, next section.

## A file dragged onto the page

The bridge's firmware and the radio's can be dragged onto the block that asks for them, instead of being chosen: the box around **Upload a File** on the Firmware page, the card of a radio that is too old, and the card with **Update Radio Firmware** on the Zigbee network's page. What follows is the same as after choosing: the bridge's goes up at once, the radio's is asked about first.

- `card(…, drop)` or `data-drop` marks such a place; `TAKES` in `bridge.js` has what each one takes. Another place needs a line there and nothing else.
- While a file is over the page every place shows its outline, and the one below the pointer is filled. The words change from *or drag the file here* to *Drop the file here*.
- **A file that misses is kept from the browser**, which would open it in place of the page. Nothing is taken behind a sheet.
- A drop doesn't go by an input's `accept`, so the ending is looked at: another kind, or two files at once, is refused where it was dropped, before anything is sent.
- Without a mouse nothing says that one can drag, and the button is all there is. On an iPad, where one can, the places still show once a file is held over them.

## Moving in from Tasmota

Whoever replaces a Tasmota bridge walks through the house with the phone and pairs one device after the other. What they need then is not an import but a list of what is left. So the names read from the old bridge are that list, *Still at the old bridge*: it stands on the pairing screen, and a device that is paired takes its name back and leaves it. The names are fetched from the empty device list, where such a person starts, or from the Zigbee network's page. The page says that the old bridge is only read, since it is still running the house.

Where the board can take the old bridge's whole network, nobody has to walk through the house. That is then the one way in, from the empty device list and from the Zigbee network's page, and bringing only the names is the other choice on its first screen. Moving house has a real order, so each screen has the one thing to do now:

1. **Address and password.** *Read the Old Bridge.* What is wrong there is said with what to do about it (*Turn it off in its console with SetOption66 0*).
2. **Reading.** The disc in the water, which counts seconds elsewhere, counts the devices that have arrived. It takes a minute or two and goes on without the page.
3. **12 Devices Can Move In.** The water is still. Now the old bridge is unplugged, then *Take Over*. The bridge looks whether the old one is really off, since two with one address take each other's messages, and says so if it isn't. Devices this bridge has of its own are lost by it, so then it asks first, in red.
4. **12 Devices Moved In.** Not only a tick: what is awake answers now, what sleeps comes later, and the old bridge must stay unplugged. This screen is shown once.

It says before and after that MQTT settings and rules stay behind.

**From a backup** (`tools/tasmota_backup.py`, [import.md](import.md)) it is the same way with another first step, since the old bridge may be this very board. *Have a Backup of It?* is on the first screen, below the address. The file then says what it holds before anything happens: triggers, drivers, MQTT, devices, and under *Left for You* what a script did that couldn't be translated, with the line it stood in. *Bring It Over* sets up the first three at once. From there on the screens are the ones above, but a page that knows it was this board doesn't talk of unplugging anything.

**What it asks before Take Over depends on what is at stake.** Where the old bridge is another one and Zigbee is on here, the question is always *Is the Old Bridge Unplugged?*, and what is lost stands below it. The bridge doesn't look for itself: the old one may be plugged in again any time later. In another network the devices here are lost, so the question is in red. In the same one, which is the usual case after Tasmota on this board, nothing has to be paired again, and it only says that the list and the names give way.

## What a board can't do

A page never explains what its board hasn't got: no greyed-out rows, no *not available on this model*. `features` in `GET info` lists what there is, `can('…')` asks for it, and a part that only some boards can use (`PARTS` in `tools/build_web.py`) isn't even in the others' page.

## Copying

- **A MAC address has a button beside it that copies it alone** (the bridge's, a device's, those Bluetooth hears). It says *Copied* and keeps the focus. Where the browser refuses, a sheet shows the address, chosen, to be copied by hand.
- **Every line of MQTT has the same button** and copies it whole, however the row shortens it: the topics of a device, those on the bridge's *MQTT* page, and what to send to a device. Beside a row that opens something it stands after the `›`, as a switch does, and only copies.
- **Copy Information** on the bridge's page is for a bug report, so it leaves out what says whose home it is: the network's name, addresses and the bridge's own name.

## Adding devices

Someone holds a key of a wall switch until it blinks, and looks at the phone. What they want to know is *was that heard?*, then *what is it?*, and then *what now?*. The page answers them in that order.

- **Heard.** The water with the countdown hears an answer: a ring runs in to it, a drop leaves it and falls to an empty, dashed place in *Found*, and where it lands a ring spreads. That place is there from the beginning, so nobody takes the list below for something else. The drop is small on its way, since it passes the heading.
- **What it is.** Until the device was read to the end it stays a drop, *New device*: its model alone, or its first keys, would make something else of it, and the row would change its mind. Then the water clears and the mark is drawn part by part, a wall plate with one key after the other, so that their number is seen.
- **One that was here before comes back as itself.** Some sensors forget their network when the battery is changed and have to be paired again. Such a device is no drop, which is for what nobody knows yet: its own mark comes up with its name, *Was here before*, and a ring goes on around it until the bridge has read it anew and has told it once more what to report. Then the line says in green that it is connected again with its names and triggers, which go by its address and were never gone. What the device itself had stored may be lost, a wall switch's light for example, so the page doesn't promise its settings. It isn't asked for a name, isn't counted among those that were added, and nothing is suggested for it. The page goes by `paired_again`, not by `ready`: many battery devices were never read to the end, and others are read between two looks. The Bridge Pro's radio doesn't tell pairing again from coming back by itself while pairing is on, and either is *connected again*.
- **What now.** One button at the bottom, always in the same place, says the next step: *Stop* while nobody has come, *Name "…"* for the first that is ready and has no name, *Done* beside it. It keeps to one device until its name was asked for, even when another gets ready first.
- **The name first, then the keys.** Two steps for a device with several keys, one for any other. The first is stored when it is left, so closing the second loses nothing. On the second a key pressed on the wall lights up its rocker and its field, which spares guessing which one is the second; the rockers switch as well. A lamp or a plug has a switch beside its name, to see which of two it is. A device that has a name already is changed in one sheet.
- **A name that is in use says so at its own field**, with who has it: another key of this device, or which key of which one. Each that is refused is marked, the first is ready to be changed, and the mark goes once it is another name. What was typed elsewhere stays. Keys of two remotes may have the same name, since they may well switch the same lamps (`docs/http-api.md`).
- **At the end** the page says how many were added and what they still lack to be of use, three things at most, each for one device: a remote that does nothing yet, a lamp that a wall switch may cut off, a switch that another could join. When there is nothing of that kind *Done* goes straight to the list. Coming back from a trigger or a link finds the same list, with pairing off.

What moves by itself has rules, since the page is drawn anew every second and somebody may be about to tap:

- Each of the two moments is played once for each device, by what is remembered of it (`S.add.st`), never by a class. What was there when the page opened stands still.
- Rows are in the order in which the devices came and never change places. One that leaves the network keeps its row, which says so.
- Several that come at once take turns, a fifth of a second apart.
- Behind an open sheet nothing falls. Afterwards the row only shows with a ring where it is.
- What was pushed down takes no tap for 0.7 seconds, nor does the button at the bottom for 0.4 seconds after it became another.
- With `prefers-reduced-motion`, or in a browser without `Element.animate`, the rows are simply there. A screen reader is told who came, what it is and who left.
- A Bluetooth sensor or a Yeelight lamp is only heard, not paired, so it has no drop: its mark comes up, once.
- **A device that needs a new battery says that pairing again is safe**: most come back by themselves afterwards, and for the others its page says that names and triggers stay.

## Bluetooth sensors

They are not paired, only heard, and so are the neighbours'. An address or a signal strength tells nobody which one is which. The number on the sensor's own display does: *24.1 °C, 55%* is the one in your hand. So:

- There is no scan button. **Add** listens for both radios, because someone in front of a sensor doesn't know or care which it has. What Bluetooth hears is listed under *Heard nearby*, the closest first, each by its readings, large, as on its display, with **Keep** beside it. Nothing is kept by itself.
- Once kept it is a device like the others: in the same list and search, with the same names, readings and triggers. Its page says *Bluetooth* where others name their route, and offers no controls, since it only talks.
- It isn't on the map, which shows how the mesh routes.
- One that sends its readings encrypted is listed with that reason instead of its readings, so nobody looks for a fault, and with the way to its key (below).
- **While none is heard, *Add* says what Bluetooth listens for and how many devices it hears**, beside the pairing of Zigbee, too. Silence there looked like a fault.
- **What is heard and can't be added has a page of its own** (*Can't find your sensor?*, on boards with the room for it). Of some thirty devices most are the phones and earphones of the house and the neighbours, without a name, so a plain list would help nobody. It is made for one gesture, carrying the device to the bridge: three groups by distance, *Right beside the bridge* first and there even while it is empty, since it says what to do, and a bar in each row that grows on the way. Beside the bridge each device has its row; farther away only those with a name or a model do, and the others are counted by their maker. **Apple's are one row at the end**, with their number, whatever their distance, and listed one by one behind it: in a home they were 25 of 29, and none can be told from another. Rows keep their order within a group, and a device at the edge of one stays in it. The second line has what somebody would need who wants to support it: maker, code, address.
- **It is found where somebody wonders about Bluetooth**: below the list of devices, as long as none of them is a Bluetooth one, and behind the Bluetooth row of the Bridge tab, as Zigbee's network is behind the row above it. When a sensor that can be added is heard, the row on the first page says so and leads to *Add*. Back leads to where one came from.
- Where Bluetooth can't run beside Wi-Fi for lack of memory, the page says so and what helps: the network cable.
- A bathroom scale shows its weight only once it stands still, and is listed as a scale before that, so that it can be kept while somebody is on it.

## Keys from a Xiaomi account

Only in a build with `USE_BLUETOOTH_KEYS`, which the SLZB-MR5U has and the Bridge Pro by default has not. Without it none of this is in the page, and such sensors are only listed by name.

Sensors that encrypt their readings have their key in the Xiaomi account they were added with (a sign-in by QR code; account and password are never stored). *Get Key* beside such a sensor, *Sensors from Mi Home* on **Add** and the page of a device whose key doesn't fit any more all lead to one page (`web/src/keys.js`).

- **The bridge never asks for a password.** Its page isn't encrypted, so the sign-in happens on Xiaomi's own. The page says so before the first step, and what is kept afterwards.
- **What it shows depends on what one holds.** On a computer the code to scan is the page. On a phone nobody can scan the screen in their hand, so there the link is the button, and the code comes after it, for another phone. Any camera will do: the code is an ordinary link. Where the picture can't be loaded the link takes its place.
- **The code belongs to the page that asked.** Another one only sees that somebody is signing in, and can stop it. Leaving the page gives the code back.
- Afterwards the sensors are in two groups. *Ready to Add* are those that were heard, with their name from Mi Home, their readings and **Keep**. *Not Heard Yet* are the others, with what to do: a button or a door says nothing until it is used. They move up when they are.
- **A key can be typed in as well**, for the day Xiaomi changes its side, or for one from another program. It is tried on the sensor's last message, so a wrong one is told right there.
- A kept sensor that was added to Mi Home again has another key. The list and its page say so; readings that are old don't pass for new ones.

## Time and place

*Time and place* on the Bridge tab answers two questions: does the bridge know what time it is here, and when does the sun rise. Its row on the tab has the bridge's own time, so a wrong zone is seen without opening it.

- **The picture is the check.** The day's sun over the water, drawn from the sunrise and sunset the bridge itself has worked out, with the sun where it is now: a disc above the water, a ring below. The colours are the map's. Someone who looks out of the window knows whether it is right. Where a zone and a place can't belong together, a line says so and names the hour at which the sun would be highest.
- **Automatic** follows the browser that opens the page, and is on at first, so most people never choose a zone. Off, there is one list of zones, the browser's own first.
- Daylight saving isn't a switch. The page says when it next begins or ends, or that there is none, since that is what somebody wants to know who asks for it.
- **The place is two numbers**, because a page without HTTPS may not ask the browser where it is. Both come at once: a pair as maps copy it, pasted into either field, fills both. The same fields are in the sheet of a trigger that needs the sun, as long as there is no place; once there is one, that sheet says today's times instead.
- One *Save* for all of it. A place can be changed, not removed, because triggers may depend on it.

## Zigbee, Bluetooth, or both

The ZB-GW03 has no Bluetooth since 0.4.0. Nothing on its page speaks of Bluetooth (`zigbeeOnly` in `test_page.mjs`).

**Zigbee has its switch without Bluetooth, too**: a home moves to another bridge by it. This bridge is switched off when another takes over, or is made ready with its Zigbee off beside a Tasmota bridge that still runs. The question before switching off says to save a backup first when another bridge is to take over, on every board, since that can't be done any more while Zigbee is off.

Where there is Bluetooth, the Bridge tab has the two side by side. What follows about one of them at a time is for a board without the memory for Wi-Fi, Zigbee and Bluetooth together, which the ZB-GW03 was, and a Bridge Pro is if its PSRAM isn't found:

```
( )) Zigbee                  [ on]     opens the Zigbee network's page
     Channel 20
 B   Bluetooth               [off]
     Off
Over Wi-Fi only one of the two can run. With a network cable, both do.
```

- **A switch shows what runs**, not what was wished for. Bluetooth that waits for the cable is shown as off.
- **Over Wi-Fi, turning one on turns the other off**, in one step and one restart. The sheet names the exchange (*Use Bluetooth instead?*) and what it costs, before anything happens.
- Turning Zigbee off is not removing anything, so nothing about it is red. Its devices keep their pairing, names and places in triggers and groups. What they don't do meanwhile is answer.
- While it is off, whatever needs it says the same thing in the same card, with the one step that helps: **Turn On Zigbee**. That is the map, the Zigbee network and a Zigbee device's own page. A group's page stays open for its name.
- **The device list still lists Zigbee's devices while it is off, under one veil**: a card of its own below the Bluetooth sensors and below *Turn On Zigbee*, grey and hatched. A row there has the mark, the name and the names of its keys, or what kind it is. It has no switches and no readings, since what it last said tells nothing about now, and it is no button. On their own page the groups stand under the same veil, but open, since they can be named meanwhile; their members are only shown. The same goes for a repeater.
- After taking over from a bridge that still runs, *Turn On Zigbee* asks *Is the old bridge unplugged?*, names it, and turns on when somebody says so. The person is asked and nobody else.
- The triggers stay as they are and can be edited. One line above them says that those with Zigbee devices rest.
- **Add** listens for Bluetooth sensors only, and says which kinds it knows while it hears none.

## Thread

Only where there is a second radio for it ([thread.md](thread.md)). It is the third row among the radios on the Bridge tab, under Zigbee, with its channel and a switch.

Its page is short, since the bridge only carries: whose devices they are and who adds them is said once, under **Copy Network Credentials…**, which is the one thing most people come for.

- **The credentials are read when somebody taps**, stand in a sheet with what they allow, and are gone from the page when it closes.
- What makes devices lose their network says how many, and asks: another network, a new one, and switching off. Without devices, switching off doesn't ask.
- No firmware, or too old: the page is that one step, as with the first radio, and takes a file that is dragged onto it.
- After three crashes it says that Thread was turned off and that Zigbee isn't affected, with *Try Again*.
- A network that isn't up yet is said to be starting, for the first quarter of a minute.

`threadEn` and `threadZh` in `test_page.mjs` go through all of it.

## Smart Home

Only where there is HomeKit or Matter ([smart-home.md](smart-home.md)). A row on the Bridge tab, between MQTT and the time, with which of the two is on.

- **One setting with three choices**: off, HomeKit or Matter. Each way between them takes a restart, and the sheet before it says what stays and what has to be done in the app.
- **Whom the app shows is chosen first, then it is switched on.** All are ticked at the beginning but those silent for 30 days, so most people go straight on with *Next*.
- **It is the list of devices with a tick in place of the switch**: the same sections, marks and order. A wall switch has a tick for each key, on its plate, and the lamps that hang on a key hang there as well. Above them the same search, and *All*, *Shown* and *Not shown*.
- **A heading's tick is for all below it.** With some of them ticked it has a dash, and a tap ticks the rest. Where nothing more fits, it lets go of them instead.
- **A row stays where it is when it is ticked**, also under *Not shown*: that goes by what was ticked when the filter was chosen.
- What can't be there stands at the end and says why, in grey but to be read.
- **The line above the button always says how many of how many**, and what saving changes, devices and keys apart. At the limit a tick is refused with a word. Only a choice made for the other platform can be over it, and the button then says how many have to go.
- **The bridge does the counting.** `items` in `GET home/devices` has what each device and key takes, and the page only adds up, so it knows nothing of either platform's categories.
- **Asked about once**: when an app is paired and something is to leave it. Its room, scenes and automations go with it, and it comes back as a new accessory. Without an app there is nothing to lose, so nothing is asked.
- **What was ticked outlives a bridge that goes away**, and goes on top of what another phone has stored meanwhile (`hmStore()`).
- The code has a page of its own. It is asked for while that page is open and somebody looks at it, since with Matter asking lets apps in.

A device's own page has the same as a switch, or one for each key, which works at once. After devices were added there is one tick for all the new ones, and *Done* stays on that page for it, even when they lack nothing else.

`smartEn`, `smartZh`, `smartDevice` and `smartLost` in `test_page.mjs` go through all of it, and `--scenario board=mr5u,smart=homekit` shows it in the mock.

## Bluetooth lamps

Lamps of the LampSmart Pro family (智光PRO) only listen. They take a new sender in the first seconds after power comes on, and all they ever say is a blink. So the person is the lamp's voice, and each screen asks for one thing they can see or do:

1. **Pair.** On *Add*, below the sensors, one row: *LampSmart Pro lamp*. The page says to press *Pair* and then to switch the lamp off and on at the wall. The bridge calls for 40 seconds, with the same ripple and countdown as for Zigbee, so nobody has to run. *It blinked* goes on.
2. **Did it blink?** The family has four encodings. Their names mean nothing to anyone, so they aren't shown: the bridge turns the lamp off and on with one of them and asks *Did the lamp go off and on?* *Yes* ends it, *No* tries the next, *Again* repeats. After the last *No* it says what to check and leads back to 1.
3. **The name**, in the sheet every new device gets.

From then on it is a lamp like the others: power, brightness, warmth, triggers, links. Where a device has its signal, a lamp has one honest sentence: it can't answer, so what is shown is what was last sent or heard. **Follow an app or remote**, under *More*, keeps that right: use the lamp once with the app while the sheet listens.

## Yeelight lamps

Xiaomi's desk lamp and its kin are on Wi-Fi, not on the air (`yeelight.js`). They are added where every device is, under *Add*, below what comes by Bluetooth.

- **The page looks as soon as it opens**, for four seconds, and a found lamp has one button, *Add*. A lamp that is here already says so and leads nowhere new.
- **Nothing found is the likely case the first time**, because LAN Control is off in Yeelight's app or a router keeps the call from the lamp. The first is said at the top before anything went wrong; for the second there is a field for the address, and *Search Again* becomes *Ask This Address* once something is in it.
- **Then it is a lamp**, with the controls of any lamp. Where a Zigbee device has its signal it has its address and when it was last heard. One that doesn't answer says what to check, and *New Address? Search Again* opens the search with the way back to the lamp.
- What was asked for is tried for 15 seconds before the page says that the lamp didn't answer.

## What can be set on a device

One row on the device's page, *Settings* (`tuya.js`): the light behind the keys, the indicator, what happens after a power cut, what a key is for, a lock, a motor's direction, and the turbo mode of SONOFF's Micro Zigbee adapter.

- **Only the device knows what it has.** So the page asks when it opens, and shows what the device answered; what it doesn't know isn't there, not even greyed out. A device without any of them says that in a sentence.
- **The bridge keeps what a model has**, so the next time, and for the next device like it, every control stands there at once. What each is set to is still read from the device: until it comes the control is dimmed, with *Reading how it is set…* below. One the device doesn't tell stays without a mark and can be set all the same. *Read Again What It Can Set* asks for everything anew. Models are told apart by maker, model and version, since two that call themselves the same may differ; a device that lacks something its model has is asked for everything.
- **A change is confirmed by the device**: *Sending…*, then what it says it is now. One that stays as it was goes back, with *The device didn't accept it*.
- Settings of one key are under the key's own name.
- They are in the device, and the page says so: they last without the bridge.

## Reading a device that sleeps

A battery device hears a question only in the moment in which it wakes. `wake.js` has the bridge wait for that moment: *Read When It Wakes*, in a build with `USE_READ_LATER`.

- **It is among the rest of what a device can do**, and only for one that sleeps. While something is wanted of a device it stands in sight on the device's page, with how far it is, since the bridge goes on without the page.
- **What can be chosen is what the device's clusters have**, each with what it said last. The battery and the model stand there once, whichever key tells them. One that never told its clusters can be asked as well, since it is the kind somebody wants to look into: it gets what its model stands for, its battery and its model. Anything else can be typed, by its name or its numbers.
- **The card at the top says where it stands, by what the device did**: it hasn't woken; it woke and missed the question; it had the question and doesn't answer. These three look alike everywhere else, and each needs something else done: press its button, bring it closer, or give up.
- **What was asked and what came back face each other**, the bridge at the left, the device at the right. A dashed one never arrived, or never came. Questions that were lost one after the other are one line with their number.
- **A value that isn't there says why** in its own row: the device doesn't have it, or it said nothing.
- *Keep Asking* is for finding a fault with the device in one's hand, so it ends by itself after 5 minutes and shows how long it goes on. It costs the device's battery, which is why it is never on from the start.

## The firmware of a device

Only in a build with `USE_DEVICE_UPDATES`, as the releases for all three boards are. `updates.js`.

- **It goes along with *Ask It Again What It Can Do***, the last card on a device's page: first what the device can do, then what it runs, then the list below. Nothing is checked by itself, and the line under the row says beforehand what else the tap does and whom it asks.
- **A new version is asked about at once**, with the question described below. *Cancel* leaves *Update to…* in the same card. Without one the line says *No new firmware* and why: the device has the newest, the list has none for its kind, or none that can follow what it runs. A device that can't be updated, one that doesn't answer and GitHub out of reach have their own words.
- Whoever leaves the page before the answer is there isn't asked anything. A battery device has to be woken for it, and the line says so.
- **While one is under way the card begins with a row that says how far it is** and leads to the page below, also for whoever comes back later.
- **The page for files**, *Device firmware*, is under *More*: what the device runs, the same check, and a file of one's own.

- **Check for Updates reads Zigbee2MQTT's public list from GitHub** (`Koenkk/zigbee-OTA`), the one exception to the rule that the page asks nobody but the bridge. Only on a tap, and the page says so beforehand. The browser fetches the list, some 650 KB, keeps it for 10 minutes and compares it here: maker, image type, model, maker's name, hardware and version. Nothing about the devices goes out.
- The request comes from a sandboxed frame, whose origin is `null` (`upFetch()`): a page's own request always says where the page is, which is the bridge's address.
- The answer is one of four: a newer version with its button, the newest already, none for this kind of device, or not to be compared since the device doesn't say what it is. Without GitHub the file picker below does the same as before.
- The list's checksum isn't compared: browsers offer that on `https://` pages only. What comes is held against the list's size and the file's own head, and the bridge checks the file once more.
- The page asks what the device runs, then for that or for a file. File, device, hardware and version are checked before the question, which says from what to what, about how long, and that there is no way back.
- While it is sent there are a bar and the minutes left, and it may be left alone or stopped. While the device installs there is nothing to press.
- Every end has its own sentence, and each says how the device is now.
- **Without PSRAM the file waits in flash**, in what the running firmware leaves free of its own slot (`nb_ota_spare()`), so the bridge's version before stays where it is. On a ZB-GW03 that is some 570 KB, enough for 92 % of the files on the list at the end of 2026. The bridge says how much it is (`room`), so a version it has no room for is never offered: the page names both sizes and that the device goes on working. A smaller one before it is offered instead. A file somebody picks is turned away in the same way, before it is sent.

## The bridge's own firmware

- **A new version shows on every page**: a green dot at the icon of the *Bridge* tab, which is the way there, and the version in words at the row that opens the Firmware page. The tab says it aloud as well. No banner, nothing to dismiss; it goes when there is nothing newer any more. The bridge finds it by itself ([firmware-update.md](firmware-update.md#looking-once-a-day)) and says so in the header of whatever the page asks for anyway.
- The Firmware page then has what is new and *Install* without a tap. It asks once for that; if the source can't be read just then it says nothing, since nobody asked, and *Check for Updates* is there as always.
- **The ways to support the project** are at the end of the Firmware page: two outlined buttons, the same two as on the website, each with its picture before the text. The pictures are drawn in the page, which loads nothing from elsewhere; PayPal's is the one mark of another company on it. They open in a new tab and don't tell where from. By the setup hotspot, where there is no internet, they aren't shown.
- **Official Versions Only** is a switch on the Firmware page, on by default, below what updates are done with and above the way back to Tasmota. It needs no question of its own: nothing happens until a file comes, and the line under it says what holds now.
- **The end of an installation**: whoever opens the page before the bridge has restarted for the last time sees the same waiting screen as after an update, which says why and that the power has to stay on, and goes on by itself. There is nothing to choose.
- **Remove Tasmota's Rescue System** is the last row of *Back to Tasmota*, in red, where a board still has one slot and can have two, which is seldom, since an installation does the same by itself. It asks once and says what is gone afterwards; that the power has to stay on stands by itself in the question, since that is the only thing on the page that can leave a bridge that doesn't start. The page waits as for an update, then says that there are two slots, or that nothing was changed.
- *Back to Tasmota* is left out on a board that never ran it: somebody who came from the maker's firmware would only wonder.
- A file refused for its signature says where the switch is, since that is the moment somebody looks for it. Turning it takes that message away.
- **Update source shows the project's own address from the start**, so *Check for Updates* is the first button and a file the second. The sheet behind the row has the whole address to change, and *Use the Official Source* only when another one is set. An address nobody answers at is said below the buttons, with where to look.
- **Channel** stands right below the update source, as two halves of one control: Stable, or Beta. It belongs to the project's own source, so with an address of one's own it isn't there. Only Beta has a line below that says what it means. Changing it takes away what the last check found, since that was the other list's.
- Off, a damaged file and one for another board are refused as before.

## Usage statistics

`usage.js`. What is sent, when and to whom is in [usage-statistics.md](usage-statistics.md).

- **The question opens once by itself**, on the first visit to one of the four main pages, never over something the person opened, an update or another sheet. It has two layers: what the statistics are for, what kinds of things are in them and what isn't, who gets them and where they are turned off, with both answers below; and behind *Details* what this bridge would send, with its own numbers, the whole report and the way to the privacy page. Whatever somebody finds there is only a detail of a sentence of the first layer, which ends its list with *and the like* because it isn't complete. *Share* and *Don't Share* are the same size, neither is chosen beforehand, and only the first layer has them. It is there at once, without waiting for the bridge. For 0.4 seconds after it opens, or after *Back*, which is where the answers are, it takes no answer.
- **Closed without an answer it stays as a card** under the title of *Devices*, until somebody answers. Nothing is sent until then.
- **The switch** is on *Information*, opens the question for whoever hasn't answered it yet, with the last report's time and *What Is Sent*, which shows the report as it is, letter by letter.
- **It says no word like "anonymous"**, but what is in it and what isn't: the maker and the model of a Zigbee device are named in the first sentence.
- On a build that sends nothing there is none of it, nor in the website's demo.

## Strengthening another network

*Repeater* is not a third radio but a role of Zigbee, so it is chosen on the Zigbee network's page and not among the switches. As a repeater the bridge joins a network that is already there and relays for it. Those devices stay with their own coordinator, and the bridge's own Zigbee devices rest. **Use as Repeater** names that exchange before it happens, as the switches do.

In this role the page has other tabs (`rpMode()` in `views.js`; `role` of `GET info`, so that the first screen is right already): *Repeater*, *Devices*, *Triggers*, *Bridge*. What the role can't do isn't shown at all: groups, drivers, Zigbee's switch. An address of one of those leads to the first tab, and so does the repeater's in the other role (`notNow()`). What makes the tab is in `web/src/repeater.js`, which a board whose radio can't do this leaves out.

- **The way is a picture** (`rpWay()`): the coordinator at the left, this one at the right, the line between them as the map draws a signal, thick, thin or dashed, with what it is worth below in words, bars and per cent. A device in between is a small ring, and the first part of the way is dotted then, since how good it is isn't known here. Nothing is a weak signal that wasn't measured yet. The ripple goes on while it relays, and on joining the line grows once from the coordinator to here. With reduced motion there is neither.
- **One title says how it stands**: *Joined the Network*, *The Signal Is Too Weak*, and without a network what to do. It doesn't claim that devices use it, which it can't know: a device chooses its way itself, and only battery devices behind it are counted.
- **Without a network**: two numbered steps and *Search*, with the countdown in the picture. Each way it can end has a text of its own: no network, none that is open, not joined, taken off by its coordinator. The last also offers the bridge's own network, since whoever took it off may have wanted that.
- **Whom it goes through** has the coordinator's name when the way over Wi-Fi or the names told its address, asked once from `GET reach` there, and leads to its page. A device in between has its name from the same list. Otherwise it is *Coordinator* or *Another device*.
- **For three minutes after it is on the network a weak signal isn't called too weak** (`rpFresh()`): the radio goes by the first device that answered, however faint, until it knows a better way. The picture shows what is measured, and the text says to wait.
- **Devices it hears**, the weakest first, have the names their coordinator gave them (`rnCard()`), with the address in the line below. Zigbee doesn't carry names, so the bridge reads them from the coordinator's page. A NamiBridge32 is found by itself, and its names are read as soon as somebody opens *Repeater* or this list, and again when they are an hour old or a device is heard that isn't among them. Nobody has to tap for it, and nothing is asked while nobody looks. When three tries didn't find it, the rest is up to *Read Names from the Coordinator*, since each of them asks every device in the home that has a web page who it is. Below the list it says whose names they are and how old, with *Read Names Again*. A Tasmota coordinator, or one that wasn't found, takes its address. One with a web password takes that each time: it is used once and not kept, so nothing is read there by itself. What was read before stays while another try fails. Without names there are short addresses, as before.
- **The map** is a row of the tab and shows the other network, the whole of it: who is there, by whom each gets to the coordinator, and which of them come through this one. That is the answer to whether the repeater helps, which the tab itself can't give. It is the same map as [below](#the-map), with these differences:
  - `GET map` tells who is there (`nodes`), since the bridge has no list of that network's devices, and `model()` builds from that alone (`rmDevs()`). None of the bridge's own devices is in it: they rest, and their short addresses are of another network. The devices have no page here, so a tap leads no further than the panel. One that didn't answer says so there.
  - The coordinator is in the middle, under its name. This one has a ring around it and is called *This one*. These two have their names in every view, before anything else is placed.
  - The line at the bottom counts the devices that come through this one, and the panel of this one names them. Only what a device said of its way counts for that, never a guess.
  - A device without a name has its short address. Names that are missing or old are read while the map is open, as on the tab.
  - A CC2652 as coordinator counts signals two to three times lower than the others do, and nobody says which radio it has. What both ends say of the same links tells (`rmScale()`).
  - The way this one sends itself, and its signal, are those it has now, as on its tab, not those it had when the map was drawn (`rmOwn()`): in its first minutes it often finds a better one.
  - It is forgotten when the repeater leaves that network, and never mixed with the one of the bridge's own.
- **Connection Details** has the numbers for whoever looks for a fault, a test that asks the next device four times and switches nothing, and a copy for a report without what says whose network it is.
- **Carry messages over Wi-Fi** (`rlCarry()` in `relay.js`) is a card of its own, in the words ZigRouter has for it. It is on from the start, since it does nothing until the coordinator chooses this repeater. Below its name it says how far that is: not chosen, waiting for the coordinator, connected, last used when. The note says where to choose it, until it was used.
- *Leave This Network* and *Back to Its Own Network* are apart: the first searches anew, the second brings the bridge's own devices back.
- **The other tabs show what works now.** *Devices* has the Yeelight lamps and Bluetooth devices, and the resting Zigbee devices in one row that opens a list of them. *Triggers* greys those that need one of them and says why once, below. A new trigger offers only what works. *Bridge* has the radio with its firmware in place of the network.
- Switched off in this role, an older version could do that, it says *Paused*, with *Resume*.

## The map

It opens from the first row of the Bridge page, and from *Signal* on a device's page with that device chosen. A device picked in its list is shown in the picture, and Back leads to the list again.

It answers one question, *how does its signal reach the bridge?*, and shows what a mesh is, so it is drawn as one, in 3D. The first map had all relays on one plane and the links between them behind a button, and read as a tree.

- **Every link that was told is a line in space, from the start.** The routes are thicker and have the colour of their signal, weak ones dashed; all the others are thin and in the colour of the sea. The button at the lower right leaves only the routes.
- **Where a device stands follows from its links** (`place3()`): what hears each other well is close together, everything pushes everything else away, and the distance from the bridge grows with the steps to it. What sleeps hangs outside the device that relays for it. It is worked out in one go from a fixed start, so the same network looks the same each time. The picture is turned around its middle, and stretched upwards on a phone.
- **The water lies below**, with everybody's shadow on it. The shadows and the haze in the distance are what makes the height and depth readable in a picture that stands still. A device without a known link floats on the water, dashed.
- **While the bridge asks, the map builds itself**: the page reads `GET map?live=1` every second, and each link that was just told grows from the one who told it to the other. Waves run over the water meanwhile. What the map before knew stays, faint, until it is told again, so an update isn't an empty screen. The turning, the waves and the growing stop when the asking does.
- **Each device carries the strength of its step towards the bridge**, as bars and percent of the highest LQI, in the colour of the line it belongs to. Every device has exactly one such step, so the number can stand beside the device, where there is room, and not on a line that is a few pixels long on a phone. A key in the corner says what the colours mean. Strengths are placed first, the weak ones before all, then names where they still fit; zooming in makes room for more.
- Tapping a device lights its route, in front of everything else, with a pulse running along it to the bridge, and names every step in words at the bottom of the screen, with its strength and the weakest link, and how the device itself is: signal, last heard, battery. The strengths to its other neighbours appear as well.

It turns slowly while it opens and while the bridge asks, until someone touches it. Dragging turns it, pinching or the wheel zooms, arrow keys and `+`/`-` do the same. With reduced motion nothing turns, grows, glides or pulses; new links are simply there. The same facts are a **list** one tap away, weakest first: the canvas is never the only way to them.

Drawing is plain canvas with its own projection; a 3D library would be larger than the whole page.

## The Wi-Fi path

How a device is reached where Zigbee doesn't get through is in [wifi-backup.md](wifi-backup.md); the page's part is `relay.js`, and it always calls it *Wi-Fi path*, also when the bridge itself is on a cable.

- **It is chosen where one would look for it: on the device's own page**, below its signal, under *When Zigbee doesn't get through*. The row is there only when the network has a ZigRouter, and not for what sleeps. The list has the ZigRouter that hears the device best first, with how well, as far as the last map tells.
- **Choosing one tries it at once**, in the same sheet, step by step, and says that nothing is switched. What goes wrong says what to do about it, not what it is called.
- **A device that is reached that way isn't at fault.** The box on its page is grey, and the Wi-Fi mark takes the place of the bars in every list: what Zigbee's signal was says nothing then.
- **On the map a path is an arc above the mesh**, in a colour of its own (`--m-wifi`, there and in the legend only), and never one of its links: dots run on it while it is in use, without them it is ready, grey and dotted it isn't connected. One that is switched off isn't drawn. Its words stand at the top of it, so that the colour isn't all there is to it, and a sentence below explains it.
- **The arc says what the message really goes over** (`rlVia()`): *Cable* only when the bridge and the other end are both on one, otherwise *Wi-Fi*, since then its signal counts. While the other end doesn't tell and the bridge is on a cable, it says how the path is instead of guessing. The path itself is called *Wi-Fi path* all the same.
- **Both ends tell of it**, the ZigRouter's place on the map and the bridge's, which can be picked for that: a line for each end with how it is connected, the one that was picked first. The bridge has its name there, and *Coordinator* below it. A device that is reached over Wi-Fi shows the way it takes now, not the one the last map had.

## The installer

A page of its own (`installer/`, [installer.md](installer.md)) in the same look and out of the same pieces, for someone who has a bridge in a box and no NamiBridge32 on it.

- **It opens with the backs of the two bridges**, because the sockets are what tells them apart without a word of jargon: a network socket beside the power, or power only. Then one question: what runs on it now. The answer decides whether the case stays closed, and the screen says so before anyone fetches a screwdriver.
- **The picture is the wiring, and it is used twice.** Pads by their names, not their places, since the places differ. GPIO0's wire is the only one in the accent colour. After writing, the same picture comes back with that wire hanging loose: the step everybody forgets is the one thing that moved.
- **Saving comes before erasing.** The copy is the blue button; Erase and Install turns into the main one, in red, only when a copy is there, and asks once more without one.
- **The bridge says itself that it runs.** The page listens to its log and doesn't let the user guess: its version, then the name of its hotspot, or its address on a cable.
- An error says what helps against it. Checking the wires is offered only where wires can be the reason.
- No line end inside something to type (`--out`, a file name), no button on two lines at 320 pixels; the tests look for both.

## When answers come late, or not at all

- **What is asked for stays what it was.** Remove a group, go to another page before the bridge has answered: that group goes, and the page stays where the person went, with what they are writing there.
- **A request that took too long is taken back**, so that nothing is switched after the page has said that it didn't work.
- **Switches of triggers show at once and are stored one after the other**, so that two pressed quickly don't undo each other.
- **Two phones can change the triggers at once.** Each change is made to what the bridge has then, so none takes away what the other added; the list shows it within half a minute.
- **What is typed and not saved asks before it is lost** on every page with something to save: triggers, links, groups, MQTT, time and place, and the bridge's name.
- **What the bridge is already doing can't be cancelled by closing the question.** Its buttons rest and it says what it waits for.
- **When the picker hears another device its list moves**, so what is tapped in it within the next 0.4 seconds is not taken. Its buttons stay where they are and always count.
- **A restart that takes more than a minute** says what to check.
- **While the bridge doesn't answer, the page goes on asking**, also where nothing else would, so that the notice goes when it is back.
- **What a page needs when it opens is asked for again** when the first answer got lost, instead of leaving grey bars for good.
- **In the background the page asks once a minute** and is up to date the moment it is in front again. That keeps its session, and spares the bridge the work for a page nobody looks at.
- **Signing in again goes on where it was**, with what was typed.

## Sheets

A sheet takes the focus when it opens, on its heading or its first field, and once more when it changes to another step. The page behind it can't be reached meanwhile (`inert`). Escape, *Cancel* and a tap beside it close it (not a press that began in it, as when text is marked, not once something was typed there, and nothing does while the bridge is doing what was asked), and the focus returns to what opened it, or to the page's heading when that is gone. The page is drawn anew every second, so the focus is moved at those moments only and never while somebody types (`draw()` in `core.js`, `sheets` in `test_page.mjs`). There is no grab handle, since a sheet can't be pulled. Its buttons stay at the bottom when it is longer than the screen.

A row that asks something first ends in an ellipsis. `link()` adds it, from the table `ASKS` in `views.js`, so no text has one of its own.

### Choosing several devices

**A group, a link and each part of a trigger take several devices at once**, as the lamps on a key do: rows with a tick, and a button at the bottom that says how many (`SHEETS.pick` in `triggers.js`, `several` in `test_page.mjs`).

- **Members are in with *Add 3*.** For a trigger *Next (3)* leads to one question about all of them, and each gets an item of its own, in the order they were ticked: three lamps to 40 % are three actions, which can be changed and removed one by one.
- **Only what all of them can do is offered.** A device that has nothing in common with those ticked can't be ticked beside them and says so in its row: a curtain and a lamp are added one after the other.
- **As many as the bridge takes**: 8 for *When*, *Only if* and a link, 12 for *Then*, with what is there already. The rest then says so instead of failing when it is saved. A group has no such limit.
- **Ticks stay** while somebody searches, goes back from the question, or adds something else meanwhile, a time or the key just pressed. A tap beside the sheet doesn't close it then.
- **What was just heard still goes in with one tap** where it says all there is to say, which is what sets a trigger off. For a member or an action it is ticked.
- **Changing an item that is there** is about that one, without ticks.
- The second of a double tap on *Next* is not taken for *Use This*, which comes up in its place.

## Words

Keys, not endpoints. Triggers, not rules. A group by its name, and *Group 20* only as long as it has none. "Works with", not binding. Attribute and command names from Tasmota appear only under *More* on a device's page, where someone looks for exactly them, and always as Tasmota spells them.
