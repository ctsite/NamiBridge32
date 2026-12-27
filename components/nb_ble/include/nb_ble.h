// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_ble: listens for Bluetooth sensors and lamps' remotes, and sends to
// lamps. All of it is advertisements; nothing is ever connected to.
//
// The controller's memory is set aside at start-up. A bridge that won't
// listen gives it back with nb_ble_release(), for good: listening again
// takes a restart.
//
// Only in builds with USE_BLUETOOTH; sending with USE_BLUETOOTH_LAMPS.

#pragma once

#include "ble_adv.h"
#include "esp_err.h"
#include "lamp_codec.h"

// Called on Bluetooth's own task, for every sensor heard.
typedef void (*nb_ble_heard_t)(const ble_adv_t *adv);
// The same for what an app or a remote tells a lamp; every copy of it.
typedef void (*nb_ble_lamp_t)(const lamp_sender_t *from, const lamp_light_t *light, int8_t rssi);

esp_err_t nb_ble_start(nb_ble_heard_t heard, nb_ble_lamp_t lamp);
bool nb_ble_ready(void);    // it runs, and can send
int nb_ble_around(void);    // about how many devices were heard in a minute, sensors or not

// The devices that say nothing a sensor or a lamp's remote would, with
// USE_BLUETOOTH_AROUND. A sensor's answer with its name is among them. They are gathered only while somebody asks: for
// NB_BLE_LOOK_MS after each nb_ble_look(), which copies out who was heard in
// the last minute. Meanwhile the bridge asks those it hears for the rest of
// what they say, their names above all; nb_ble_tick() starts and ends that.
#define NB_BLE_AROUND 48
#define NB_BLE_LOOK_MS 15000
typedef struct {
    ble_who_t who;
    uint8_t mac[6];
    int8_t rssi;                // evened out
    bool fixed;                 // its address stays, others change every few minutes
    uint32_t ms;                // when it was heard
} nb_ble_near_t;
int nb_ble_look(nb_ble_near_t *out, int max);
void nb_ble_tick(void);

// Repeats an advertisement until nb_ble_quiet(). It doesn't listen meanwhile.
bool nb_ble_send(const uint8_t *adv, size_t len);
void nb_ble_quiet(void);
void nb_ble_release(void);  // also ends listening
