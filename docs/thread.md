# Thread

The SLZB-MR5U has two radios. The first runs Zigbee as on every board, the second can be the home's way into a **Thread** network: the bridge is a *Thread border router*. That and no more: Thread's devices, most of them Matter devices, are added and controlled by something else, Home Assistant for example, and the bridge carries their packets between the radio and the home's network. So none of them is in the bridge's list of devices, and triggers, MQTT and groups don't know them.

It is the feature `thread`, `CONFIG_NB_THREAD`, which needs a second radio (`USE_THREAD`). The code around it is `components/nb_thread`; OpenThread and the border router are ESP-IDF's.

## Using it

1. Once: the second radio needs firmware that speaks Thread, a *radio co-processor* (RCP). It is a file of [Nerivec/silabs-firmware-builder](https://github.com/Nerivec/silabs-firmware-builder/releases), `smlight_slzbmr5u_openthread_rcp_….gbl`. The page asks for it when it is missing.
2. *Bridge › Thread*, on. The bridge makes a network of its own, named `Nami-` and the bridge's four digits.
3. *Copy Network Credentials…* gives the network's **active dataset** as hex digits. In Home Assistant they go into the Thread integration's settings, *Add dataset from TLV* in its menu.

**Another network's credentials can be put in as well**: then the bridge joins that one as one more border router, and both are one network. A home that has a HomePod or a Nest Hub already has a Thread network. The bridge doesn't join it by itself, since it has no credentials for it; two networks beside each other work, too.

**Whoever has the credentials is in the network.** They are only in the answer of `GET thread/network`, which is asked for when somebody taps, and never in a log line.

## The network

- A network of its own gets random keys, and the channel of 25, 15 and 20 that is at least five away from Zigbee's. The two radios are a few centimetres apart. Who else is on that channel isn't looked at.
- It is kept in `nvs`, where OpenThread puts it, and a factory reset takes it away.
- The border router uses the cable when there is one, and Wi-Fi otherwise, and changes when that does. One that doesn't start is tried again after half a minute, then ever more rarely, up to every 16 minutes, since Thread is down for a moment at each try.
- IPv6 is in this board's build for it. **The bridge's own page stays on IPv4** (`components/nb_web/httpd_ipv4.h`): many routers let IPv6 through from outside, and the page may have no password.

## When the radio fails

OpenThread ends the program when it loses its radio and can't bring it back. On a bridge that runs a home's Zigbee that must not go on for long:

- Before Thread starts, the bridge asks the radio what it is (`rcp.c`). No answer is `no_firmware`, and so is one that runs OpenThread itself instead of being its radio. A version that OpenThread doesn't work with is `old_firmware` or `new_firmware` (`rcp_fit()`: Spinel 4.3 exactly, the radio's API at least 4, and one that is content with API 11 of the host's). Then nothing is started, since OpenThread would end the program.
- A radio that was only reset is brought back while everything runs.
- If the bridge crashes while Thread runs, that is counted, over the restart. **After three in a row Thread stays off** (`failed`) until somebody switches it on again. That is less than the six after which a new version of the bridge gives way to the one before it. Ten minutes without a crash, or a start that wasn't one, and the count begins anew.
- Thread starts 40 seconds after the bridge, so that a crash within Bluetooth's first 30 seconds is still counted as Bluetooth's.

An update of the radio that breaks off leaves it in its bootloader. The page then asks for the file again.

## What it takes

Measured on one board with Wi-Fi, Zigbee, Bluetooth and MQTT running: 135 KB of internal memory free with Thread, 81 KB at the lowest with six pages opened at once. Until the fixed part of OpenThread, Wi-Fi, lwIP and Bluetooth, and that of the bridge's own devices and triggers, went to the PSRAM it was 62 and 19 KB. **So this board's build doesn't start without its PSRAM**, which ESP-IDF tests before anything lies in it. The same test later, in `app_main`, writes over that memory, and the bridge stands still at its start. The image is 2.2 MB below its slot.

## What was tried

On one SLZB-MR5U, over Wi-Fi: starting and stopping, a network of its own, credentials out and in again, made-up ones refused, an update that broke off and the one after it, a radio held in reset until Thread gave up, with Zigbee online throughout; and a computer in the home's network that reached the bridge's own address in the Thread network (`address` in `GET thread`), by the route the border router announces. Three hours with Zigbee, Thread, Bluetooth and MQTT on, a look a minute: always an answer, no restart, neither radio ever away, and as much memory free at the end as at the beginning. The bridge's page took some 2 seconds at first and often 5 to 20 in the second half. It went with the access point the board was on and not with its version or how long it had run, so most likely that was the Wi-Fi there.

Each time Thread goes off and on some 70 bytes of internal memory are gone; why isn't known.

**Not tried:** that a factory reset takes the network away, a Thread device, Home Assistant, another network's credentials, a second border router in the same network, and the cable.
