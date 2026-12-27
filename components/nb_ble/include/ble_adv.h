// SPDX-License-Identifier: GPL-3.0-or-later
//
// What Bluetooth sensors say in their advertisements, under the names
// Tasmota has for the same readings of Zigbee devices. Understood are BTHome
// v2 (bthome.io), the two formats of the ATC and pvvx firmware for Xiaomi
// thermometers, Xiaomi's own MiBeacon and its scales, Qingping, and the later
// plant sensor. Encrypted ones are recognised, and with their key those of
// BTHome and MiBeacon are read, too.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nb_features.h"

#define BLE_VALUES 8
#define BLE_EVENTS 6
#define BLE_SEALED 27           // what an advertisement has room for
#define BLE_KEY 16

typedef struct {
    const char *name;           // "Temperature"; static
    double value;
} ble_value_t;

typedef struct {
    uint8_t button;             // from 1
    const char *press;          // "single", "turn_up", ...; static
    uint8_t steps;              // of a turn
} ble_press_t;

typedef struct {
    uint8_t mac[6];             // as it is written, first byte first
    int8_t rssi;
    char model[20];             // "LYWSD03MMC", "BTHome", ...
    char name[33];              // what it calls itself, or ""
    bool encrypted;
    bool no_end;                // says that somebody is there, never that nobody is
    int16_t packet;             // its counter, -1: it has none
    ble_value_t v[BLE_VALUES];
    ble_press_t e[BLE_EVENTS];
    uint8_t n_v, n_e;
    uint8_t buttons;            // it has at least so many
    uint8_t sealed[BLE_SEALED]; // what it said, when a key would open it
    uint8_t n_sealed;
    bool bthome;                // whose way to seal it is
} ble_adv_t;

// False for anything that isn't a sensor.
bool ble_adv_parse(ble_adv_t *out, const uint8_t mac[6], int8_t rssi, const uint8_t *data, size_t len);

#ifdef USE_BLUETOOTH_KEYS
// Reads what is sealed. False, and nothing changed, when the key is another
// one's. The oldest devices, with keys of 12 bytes, send nothing to check a
// key with: one that makes sense of it counts as right there.
bool ble_adv_open(ble_adv_t *a, const uint8_t key[BLE_KEY]);
// From 32 or 24 hexadecimal digits, as Xiaomi's cloud has them.
bool ble_key_parse(uint8_t key[BLE_KEY], const char *hex);
void ble_aes(const uint8_t key[16], const uint8_t in[16], uint8_t out[16]); // the platform's
#endif

// Who sends it, sensor or not: numbers of the Bluetooth SIG, 0 where it
// doesn't say.
typedef struct {
    uint16_t company;           // its manufacturer
    uint16_t service;           // a service it has data for, or else has
    uint16_t product;           // Xiaomi's number for the model
    char name[24];              // what it calls itself, or ""
} ble_who_t;

void ble_adv_who(ble_who_t *out, const uint8_t *data, size_t len);
const char *ble_adv_xiaomi(uint16_t product); // the model, or NULL
// The reading, or NULL.
const ble_value_t *ble_adv_value(const ble_adv_t *a, const char *name);
