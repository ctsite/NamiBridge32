# The boards

One source tree, three builds. What a board has no hardware for isn't in its image (`components/nb_board/include/nb_features.h`); the pins are in `nb_board.h`.

| | ZB-GW03 V1.2, `zbgw03` | Sonoff Zigbee Bridge Pro, `zbbpro` | SMLIGHT SLZB-MR5U, `mr5u` |
|---|---|---|---|
| Chip | ESP32, 4 MB flash | ESP32, 4 MB flash, 2 MB PSRAM (CLK 5, CS 18) | ESP32-S3, 16 MB flash, 2 MB PSRAM |
| Zigbee radio | EFR32MG21 (SM-011), EZSP, 115200 | CC2652P, ZNP (Z-Stack), 115200 | EFR32MG24, EZSP, 460800 with RTS and CTS, or 115200 without; the first of two |
| Radio UART | TX GPIO2, RX GPIO4 | TX GPIO19, RX GPIO23 | TX GPIO17, RX GPIO18, RTS GPIO14, CTS GPIO15 |
| Radio reset, bootloader | GPIO13, GPIO12 | GPIO15, GPIO22 | GPIO21, GPIO16 |
| Ethernet | LAN8720: MDC 23, MDIO 18, power 16, clock out on 17, PHY address 1 | none | W5500: MISO 41, MOSI 39, SCLK 42, CS 2, INT 38, reset 40 |
| LEDs | red GPIO15, green GPIO14 | GPIO2, GPIO21 | GPIO46, GPIO45 ([what they say](#lights)) |
| Button | GPIO34, no internal pull-up | GPIO27 | GPIO0 |
| Bluetooth | not used: the memory is for Zigbee | yes | yes |
| USB for data | none | none | USB-C |
| Pins from | [esphome-zb-gw03](https://github.com/syssi/esphome-zb-gw03) | Tasmota's template for it | [slzb-esphome](https://github.com/smlight-tech/slzb-esphome/blob/HEAD/hw_defs/mrxu/r1_73.yaml) |

Resets, bootloader pins and LEDs are active low, but for the two LEDs of the SLZB-MR5U, which are on when high, whatever its maker's file says.

### Lights

On the SLZB-MR5U (`nb_led`); the other two boards leave theirs off.

| | |
|---|---|
| Orange, GPIO45 | on as long as the firmware runs |
| Blue, GPIO46 | Wi-Fi: on while it is joined, with a wink whenever the bridge sends something, blinking slowly while it is being joined or looked for, blinking fast while the setup hotspot waits for somebody, off when no Wi-Fi is set up, as with a cable alone |

## Firmware for the Zigbee radio

The bridge's page updates the radio (Zigbee network › radio firmware). How, and what is checked, is in [firmware-update.md](firmware-update.md).

- **ZB-GW03**: `ncp_uart_sw-9.1.2.0_115200.ota` from [xsp1989/zigbeeFirmware](https://github.com/xsp1989/zigbeeFirmware), folder `ZigbeeBridge_SM-011-signed/EZSP`. The module's bootloader takes only images that its maker signed, so nothing of one's own runs on it.
- **Zigbee Bridge Pro**: `CC1352P2_CC2652P_launchpad_coordinator_<date>.hex` from [Koenkk/Z-Stack-firmware](https://github.com/Koenkk/Z-Stack-firmware). Tested with 20250321.
- **SLZB-MR5U**: `smlight_slzbmr5u_zigbee_ncp_<version>.gbl` from [Nerivec/silabs-firmware-builder](https://github.com/Nerivec/silabs-firmware-builder/releases), for 460800 baud with flow control or for 115200 without: the bridge finds out which. Tested with 2026.6.2 (EmberZNet 9.1.2), the one for 460800. The files there for other boards with the same chip don't start on this one. **The board comes with EmberZNet 7.4.2, which is too old**: the page asks for an update before Zigbee can begin.

## Tasmota's layouts

The first two boards keep Tasmota's bootloader. Its partition table is changed to two slots at the end of an installation ([firmware-update.md](firmware-update.md#from-one-slot-to-two)). Four layouts exist, and all of them work: two slots of 1856 KB; one of 2880 KB beside a rescue system (*safeboot*); and that one with a larger file system, which leaves 1856 or 2048 KB. The image has to stay within 1,896,448 bytes, which is what Tasmota offers an upload, and within 1,441,792 to update itself where there is one slot. `tools/build.sh` checks both.

## The SLZB-MR5U

What was seen on one (ESP32-S3 revision 0.2, 2 MB of PSRAM, neither secure boot nor flash encryption):

- The first installation by USB, after a copy of all 16 MB. Writing that copy back was never tried.
- With everything on but the cable, [Thread](thread.md#what-it-takes) included, 135 KB of internal memory are free, 81 KB at the lowest.
- **Both radios have Gecko Bootloader 2.4.2**, which takes files without a signature, at 115200 baud whatever the firmware's own speed. **It sends nothing while the bridge holds RTS high**: the line has to be low, or the radio passes for one without a bootloader.
- Its maker's firmware for the radios is in no copy of the flash, and isn't to be had from its maker as a file for this way.
- A radio may come with a network from its maker's test in it, on a key that is in every manual. This one did; it was replaced by hand (Zigbee network › Start a New Network). Since then a bridge that never had a network or a device makes one of its own in that case (`from_the_maker()` in `nb_bridge.c`), which ran in the emulator only. A network in which more was sent than a test does is kept. While the radio hasn't told how much was sent, nothing is decided and nothing stored; it is asked again within a minute.

**Not tried:** the W5500 with a cable in it, and a Zigbee device.

The second radio is for Thread ([thread.md](thread.md)) and stays in reset while that is off. Its firmware is `smlight_slzbmr5u_openthread_rcp_<version>.gbl` from the same place as the first one's, for 460800 baud with flow control; it doesn't take the first one's, and the page refuses a file for the other radio.
