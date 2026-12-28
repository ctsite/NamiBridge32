# The boards

One source tree, three builds. What a board has no hardware for isn't in its image (`components/nb_board/include/nb_features.h`); the pins are in `nb_board.h`.

| | ZB-GW03 V1.2, `zbgw03` | Sonoff Zigbee Bridge Pro, `zbbpro` | SMLIGHT SLZB-MR5U, `mr5u` |
|---|---|---|---|
| Chip | ESP32, 4 MB flash | ESP32, 4 MB flash, 2 MB PSRAM (CLK 5, CS 18) | ESP32-S3, 16 MB flash, 2 MB PSRAM |
| Zigbee radio | EFR32MG21 (SM-011), EZSP, 115200 | CC2652P, ZNP (Z-Stack), 115200 | EFR32MG24, EZSP; the first of two |
| Radio UART | TX GPIO2, RX GPIO4 | TX GPIO19, RX GPIO23 | TX GPIO17, RX GPIO18 |
| Radio reset, bootloader | GPIO13, GPIO12 | GPIO15, GPIO22 | GPIO21, GPIO16 |
| Ethernet | LAN8720: MDC 23, MDIO 18, power 16, clock out on 17, PHY address 1 | none | W5500: MISO 41, MOSI 39, SCLK 42, CS 2, INT 38, reset 40 |
| LEDs | red GPIO15, green GPIO14 | GPIO2, GPIO21 | GPIO46, GPIO45 |
| Button | GPIO34, no internal pull-up | GPIO27 | GPIO0 |
| Bluetooth | not used: the memory is for Zigbee | yes | yes |
| USB for data | none | none | USB-C |
| Pins from | [esphome-zb-gw03](https://github.com/syssi/esphome-zb-gw03) | Tasmota's template for it | [slzb-esphome](https://github.com/smlight-tech/slzb-esphome/blob/HEAD/hw_defs/mrxu/r1_73.yaml) |

Resets, bootloader pins and LEDs are active low.

## Firmware for the Zigbee radio

The bridge's page updates the radio (Zigbee network › radio firmware). How, and what is checked, is in [firmware-update.md](firmware-update.md).

- **ZB-GW03**: `ncp_uart_sw-9.1.2.0_115200.ota` from [xsp1989/zigbeeFirmware](https://github.com/xsp1989/zigbeeFirmware), folder `ZigbeeBridge_SM-011-signed/EZSP`. The module's bootloader takes only images that its maker signed, so nothing of one's own runs on it.
- **Zigbee Bridge Pro**: `CC1352P2_CC2652P_launchpad_coordinator_<date>.hex` from [Koenkk/Z-Stack-firmware](https://github.com/Koenkk/Z-Stack-firmware). Tested with 20250321.
- **SLZB-MR5U**: an NCP for the EFR32MG24 at 115200, for example from [darkxst/silabs-firmware-builder](https://github.com/darkxst/silabs-firmware-builder). Not tried.

## Tasmota's layouts

The first two boards keep Tasmota's bootloader. Its partition table is changed to two slots at the end of an installation ([firmware-update.md](firmware-update.md#from-one-slot-to-two)). Four layouts exist, and all of them work: two slots of 1856 KB; one of 2880 KB beside a rescue system (*safeboot*); and that one with a larger file system, which leaves 1856 or 2048 KB. The image has to stay within 1,896,448 bytes, which is what Tasmota offers an upload, and within 1,441,792 to update itself where there is one slot. `tools/build.sh` checks both.

## The SLZB-MR5U hasn't been tried

Its build starts in QEMU's ESP32-S3, and everything above the hardware was tested there. Nobody has run it on the board. To look at first, in this order:

1. The board's revision, the size of its PSRAM, and its eFuses (secure boot, flash encryption). Read only.
2. A copy of all 16 MB with the web installer, written back once, before NamiBridge32 goes in.
3. The first radio: which NCP fits, whether its bootloader takes unsigned files, whether it answers without RTS and CTS (GPIO14 and 15 are wired, and left alone).
4. The W5500. QEMU has none, so the driver starts there and never talked to anything.
5. Free internal memory with cable, Wi-Fi, Bluetooth and Zigbee on.

The second radio stays in reset: it has nothing to do, and might send beside the first.
