// SPDX-License-Identifier: GPL-3.0-or-later
//
// The texts in Tasmota's settings (its SettingsTextIndex): one after the
// other from byte 0x17 on, each ended by a 0.

#pragma once

#include <stddef.h>
#include <stdint.h>

#define TAS_SETTINGS_SIZE 4096

enum {
    TAS_SSID1 = 4,
    TAS_SSID2 = 5,
    TAS_PASSWORD1 = 6,
    TAS_PASSWORD2 = 7,
    TAS_MQTT_HOST = 12,
    TAS_MQTT_USER = 14,
    TAS_MQTT_PASSWORD = 15,
    TAS_MQTT_TOPIC = 17,
};

// "" when it isn't there or the settings aren't Tasmota's.
const char *tas_text(const uint8_t *settings, size_t len, int index);
int tas_mqtt_port(const uint8_t *settings, size_t len); // 0 when unknown
