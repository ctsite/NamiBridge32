// SPDX-License-Identifier: GPL-3.0-or-later
//
// What this build is made of, as Tasmota's USE_* switches. A module that a
// board has no hardware for is compiled away as a whole, with its tasks and
// buffers; its header then answers for it, so that nobody else needs an #ifdef.
//
//   USE_ETHERNET          a network cable (nb_net_eth.c)
//   USE_BLUETOOTH         sensors over Bluetooth (nb_ble, nb_sensors.c); not on
//                         the ZB-GW03, which has no memory for it
//   USE_BLUETOOTH_LAMPS   and lamps, which are sent to (nb_lamps.c, lamp_codec.c)
//   USE_BLUETOOTH_AROUND  a list of what else is heard, for the page (nb_ble.c)
//   USE_BLUETOOTH_KEYS    what sensors say encrypted (ble_adv.c, nb_keys.c), with
//                         keys typed in or fetched from a Xiaomi account
//                         (nb_mi_cloud.c, mi_cloud.c). Off, unless
//                         boards/sdkconfig.<board> says CONFIG_NB_BLUETOOTH_KEYS=y
//   USE_IMPROV            Wi-Fi set up over the serial console (nb_net_improv.c),
//                         on a board with a USB port: the SLZB-MR5U
//   USE_TASMOTA           the board came with Tasmota's bootloader and partition
//                         table, and can go back to it (nb_ota_slot.c)
//   USE_ZIGBEE_EZSP       the radio speaks EZSP: EFR32 (zb_ezsp.c,
//                         zb_radio_ezsp.c, its bootloader zb_xmodem.c)
//   USE_ZIGBEE_REPEATER   strengthen another network (zb_router.c); EZSP only
//   USE_ZIGBEE_ZNP        the radio speaks ZNP: CC2652 (zb_znp.c,
//                         zb_radio_znp.c, its bootloader zb_bsl.c)
//   USE_ZIGBEE_MOVE       take the place of a Tasmota bridge, with its network
//                         and devices (nb_move.c, zb_tasmota.c)
//   USE_DEVICE_TOPICS     each device has its own names for the values it sends
//                         alone, and says whether the server keeps them
//                         (nb_topics.c)
//   USE_TASMOTA_RULES     triggers that want all of one message, and values that
//                         alternate, as Berry's rules had them (nb_rules.c)
//   USE_GROUPS_FOUND      devices are asked which groups they are in, so that
//                         those of a bridge before are listed (nb_groups.c)
//   USE_BUILTIN_DRIVERS   drivers for some devices are part of the firmware
//                         (zb_builtin.c)
//   USE_TUYA_SETTINGS     lights, locks and the state after a power cut can be set
//                         on Tuya's devices (zb_tuya.c)
//   USE_TUYA_DEVICES      what the data points of Tuya's TS0601 devices mean, for
//                         some 1,400 makers' codes (zb_ts0601.c, zb_ts_dev.c)
//   USE_READ_LATER        what is to be read of a device that sleeps waits until
//                         it wakes (zb_reads.c); not on the ZB-GW03
//   USE_DEVICE_UPDATES    new firmware for Zigbee devices, over the air (zb_ota.c).
//                         CONFIG_NB_DEVICE_UPDATES=n leaves it out
//   USE_YEELIGHT          Yeelight lamps on the home's network as devices
//                         (nb_yeelight.c). They need no Bluetooth
//   USE_CIRCUITS          lamps that a wall switch cuts off from power
//                         (nb_circuits.c)
//   USE_RESTART_LOG       the last starts and why each happened (nb_restarts.c)
//   USE_HA_DISCOVERY      Home Assistant finds the devices by itself, over MQTT
//                         (zb_ha.c, nb_ha.c); off on the Bridge Pro until
//                         somebody switches it on
//   USE_WIFI_BACKUP       a ZigRouter beside a device sends it what Zigbee didn't
//                         deliver, asked over Wi-Fi (nb_relay.c, relay.c)
//   USE_WIFI_CARRIER      the other end of that: as a repeater it carries for
//                         another bridge (nb_carry.c, carry.c); with both
//                         USE_WIFI_BACKUP and USE_ZIGBEE_REPEATER
//   USE_THREAD            a border router for Thread on a second radio
//                         (nb_thread), which only the SLZB-MR5U has
//   USE_HOMEKIT, USE_MATTER
//                         the devices in the app of a smart home (nb_home,
//                         zb_home.c); one of the two runs, or none. USE_HOME is
//                         either of them. The SLZB-MR5U alone has the room
//   USE_MQTT_LOG          the messages MQTT brought and took, for the page
//                         (nb_mqtt_log.c); not on the ZB-GW03, whose memory
//                         the triggers need more
//
// Cable and Bluetooth follow from the libraries that boards/sdkconfig.<board>
// links: one place switches the code and the library together. The page learns
// what there is from GET /api/info.

#pragma once

#include "sdkconfig.h"

#if CONFIG_ETH_USE_ESP32_EMAC || CONFIG_ETH_USE_OPENETH || CONFIG_NB_BOARD_MR5U
#define USE_ETHERNET
#endif

#if CONFIG_IDF_TARGET_ESP32
#define USE_TASMOTA
#endif

// The emulator has no Bluetooth; made-up advertisements come over UDP.
#if CONFIG_BT_NIMBLE_ENABLED || CONFIG_NB_BLUETOOTH_EMULATED
#define USE_BLUETOOTH
#endif

#if CONFIG_BT_NIMBLE_ROLE_BROADCASTER || CONFIG_NB_BLUETOOTH_EMULATED
#define USE_BLUETOOTH_LAMPS
#endif

#if defined(USE_BLUETOOTH) && CONFIG_NB_BLUETOOTH_AROUND
#define USE_BLUETOOTH_AROUND
#endif

#if defined(USE_BLUETOOTH) && CONFIG_NB_BLUETOOTH_KEYS
#define USE_BLUETOOTH_KEYS
#endif

#if CONFIG_NB_IMPROV
#define USE_IMPROV
#endif

#if CONFIG_NB_BOARD_ZBGW03 || CONFIG_NB_BOARD_MR5U || CONFIG_NB_BOARD_EMULATOR
#define USE_ZIGBEE_EZSP
#define USE_ZIGBEE_REPEATER
#elif CONFIG_NB_BOARD_ZBBPRO
#define USE_ZIGBEE_ZNP
#endif

#if CONFIG_NB_ZIGBEE_MOVE
#define USE_ZIGBEE_MOVE
#endif

#if CONFIG_NB_DEVICE_TOPICS
#define USE_DEVICE_TOPICS
#endif

#if CONFIG_NB_TASMOTA_RULES
#define USE_TASMOTA_RULES
#endif

#if CONFIG_NB_GROUPS_FOUND
#define USE_GROUPS_FOUND
#endif

#if CONFIG_NB_BUILTIN_DRIVERS
#define USE_BUILTIN_DRIVERS
#endif

#if CONFIG_NB_TUYA_SETTINGS
#define USE_TUYA_SETTINGS
#endif

#if CONFIG_NB_HA_DISCOVERY
#define USE_HA_DISCOVERY
#endif

#if CONFIG_NB_WIFI_BACKUP
#define USE_WIFI_BACKUP
#endif

#if defined(USE_WIFI_BACKUP) && defined(USE_ZIGBEE_REPEATER)
#define USE_WIFI_CARRIER
#endif

#if CONFIG_NB_WIFI_BACKUP_FIRST
#define USE_WIFI_BACKUP_FIRST // for trials alone
#endif

#if CONFIG_NB_TUYA_DEVICES
#define USE_TUYA_DEVICES
#endif

#if CONFIG_NB_DEVICE_UPDATES
#define USE_DEVICE_UPDATES
#endif

#if CONFIG_NB_READ_LATER
#define USE_READ_LATER
#endif

#if CONFIG_NB_YEELIGHT
#define USE_YEELIGHT
#endif

// Devices that aren't Zigbee's are kept (nb_sensors.c).
#if defined(USE_BLUETOOTH) || defined(USE_YEELIGHT)
#define USE_OTHERS
#endif

#if CONFIG_NB_CIRCUITS
#define USE_CIRCUITS
#endif

#if CONFIG_NB_RESTART_LOG
#define USE_RESTART_LOG
#endif

#if CONFIG_NB_MQTT_LOG
#define USE_MQTT_LOG
#endif

#if CONFIG_NB_THREAD
#define USE_THREAD
#endif

#if CONFIG_NB_HOMEKIT
#define USE_HOMEKIT
#endif
#if CONFIG_NB_MATTER
#define USE_MATTER
#endif
#if defined(USE_HOMEKIT) || defined(USE_MATTER)
#define USE_HOME
#endif

#if CONFIG_NB_BOARD_ZBBPRO && defined(USE_ETHERNET)
#error "The Zigbee Bridge Pro has no Ethernet: switch ETH_USE_ESP32_EMAC off"
#endif
