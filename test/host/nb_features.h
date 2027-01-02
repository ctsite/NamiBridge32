// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of nb_board's: the host tests cover every module.

#pragma once

#define USE_ETHERNET
#define USE_BLUETOOTH
#define USE_BLUETOOTH_LAMPS
#define USE_BLUETOOTH_AROUND
#ifndef WITHOUT_KEYS
#define USE_BLUETOOTH_KEYS
#endif
#define USE_ZIGBEE_EZSP
#define USE_ZIGBEE_REPEATER
#define USE_ZIGBEE_ZNP
#define USE_ZIGBEE_MOVE
#define USE_DEVICE_TOPICS
#define USE_TASMOTA_RULES
#define USE_GROUPS_FOUND
#define USE_BUILTIN_DRIVERS
#define USE_TUYA_SETTINGS
#define USE_TUYA_DEVICES
#define USE_DEVICE_UPDATES
#define USE_READ_LATER
#define USE_CIRCUITS
#define USE_RESTART_LOG
#define USE_HA_DISCOVERY
#define USE_HOME
#define USE_WIFI_BACKUP
#define USE_WIFI_BACKUP_FIRST
