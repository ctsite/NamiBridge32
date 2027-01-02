// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_board: what differs between the gateways the firmware runs on. Where
// each pin comes from is in docs/hardware.md. -1: the board has none.
// What is compiled for it is in nb_features.h.

#pragma once

#include "sdkconfig.h"

#if CONFIG_NB_BOARD_ZBGW03

// From esphome-zb-gw03 (packages/core.yaml, ethernet.yaml, the LED files).
#define NB_RADIO_TX 2
#define NB_RADIO_RX 4
#define NB_RADIO_RESET 13      // nRST, low resets
#define NB_RADIO_BOOT 12       // PA00, low during a reset enters the bootloader

#define NB_BLE_NEEDS_CABLE 1   // no memory for Bluetooth beside Wi-Fi and Zigbee
#define NB_ETH_MDC 23
#define NB_ETH_MDIO 18
#define NB_ETH_POWER 16
#define NB_ETH_CLK_OUT 17
#define NB_ETH_PHY_ADDR 1

#define NB_LED_LINK 15         // red, on when low
#define NB_LED_STATUS 14       // green, on when low
#define NB_BUTTON 34           // input only, with a pull-up on the board

#elif CONFIG_NB_BOARD_ZBBPRO

// From the Tasmota template of a Sonoff Zigbee Bridge Pro.
#define NB_RADIO_TX 19
#define NB_RADIO_RX 23
#define NB_RADIO_RESET 15      // low resets
#define NB_RADIO_BOOT 22       // low during a reset enters the bootloader

#define NB_LED_LINK 2          // on when low
#define NB_LED_STATUS 21       // on when low
#define NB_BUTTON 27

#elif CONFIG_NB_BOARD_MR5U

// From SMLIGHT's own files for ESPHome (slzb-esphome, hw_defs/mrxu/r1_73.yaml),
// written for the MRxU board in general. docs/hardware.md says what was seen
// on one. Radio 1 is the Zigbee radio.
#define NB_RADIO_TX 17
#define NB_RADIO_RX 18
#define NB_RADIO_RESET 21      // low resets
#define NB_RADIO_BOOT 16       // low during a reset enters the bootloader
#define NB_RADIO_RTS 14        // builds of its firmware for 460800 baud need both
#define NB_RADIO_CTS 15
#define NB_RADIO_ANY_MAKER 1   // its bootloader takes images without a signature

// Radio 2 runs Thread. Until somebody wants that it stays in reset, or it might
// send beside radio 1.
#define NB_RADIO2_TX 10
#define NB_RADIO2_RX 8
#define NB_RADIO2_RESET 13     // as radio 1's
#define NB_RADIO2_BOOT 9
#define NB_RADIO2_RTS 12
#define NB_RADIO2_CTS 11

#define NB_ETH_W5500 1
#define NB_ETH_MISO 41
#define NB_ETH_MOSI 39
#define NB_ETH_SCLK 42
#define NB_ETH_CS 2
#define NB_ETH_INT 38
#define NB_ETH_RESET 40

// Both on when high (nb_led), as seen on the board; the maker's file says low.
#define NB_LED_POWER 45        // orange
#define NB_LED_WIFI 46         // blue
#define NB_BUTTON 0

#elif CONFIG_NB_BOARD_EMULATOR

#define NB_RADIO_TX -1
#define NB_RADIO_RX -1
#define NB_RADIO_RESET -1
#define NB_RADIO_BOOT -1
#define NB_LED_LINK -1
#define NB_LED_STATUS -1
#define NB_BUTTON -1

#endif

#ifndef NB_RADIO_ANY_MAKER
#define NB_RADIO_ANY_MAKER 0
#endif

#ifndef NB_BLE_NEEDS_CABLE
#define NB_BLE_NEEDS_CABLE 0
#endif
