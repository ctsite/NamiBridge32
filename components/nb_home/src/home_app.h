// SPDX-License-Identifier: GPL-3.0-or-later
//
// What nb_home.c needs of HomeKit and of Matter. All of it is called by the home
// task alone and without home_who()'s lock, but for what is marked.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nb_bridge.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    zb_home_part_t is;
    uint8_t of;                 // which part of the device it was made from
    uint16_t ep;                // Matter's number for it
    bool due;                   // the app hasn't been told of `state`
    bool held;                  // somebody there has just asked for `want`: home_wants()
    uint32_t held_ms;
    zb_light_t want;
    int open;                   // as for home_wants(), HOME_NO_COVER otherwise
    bool asked;                 // `ask` is to go out: home_asks()
    uint32_t asked_ms;
    zb_light_t ask;
    zb_home_state_t state;
} home_part_t;
#define HOME_NO_COVER (-2)

// One device that is shown.
typedef struct {
    char ieee[17];
    uint16_t aid;               // HomeKit's number for it
    bool alive, zigbee;         // as the bridge says it
    bool there;                 // and the Zigbee network can be used as well
    int8_t battery;
    uint32_t shape, words;      // what it was made of, and what it was called
    void *own;                  // the app's
    uint8_t n;
    home_part_t part[];
} home_item_t;

typedef struct {
    const char *id;
    zb_home_app_t app;
    uint16_t max;               // devices, or with `each` parts
    bool each;                  // each part has a number of its own and counts
    // start: before there is any device; open: when all are there. NULL, or why not.
    const char *(*start)(void);
    const char *(*open)(void);
    // Makes it, in place of old, which may be NULL. When it fails, old stays as it was.
    bool (*add)(home_item_t *it, const nb_bridge_home_t *d, home_item_t *old);
    void (*drop)(home_item_t *it);
    // It is called something else. NULL: add() makes it anew.
    void (*words)(home_item_t *it, const nb_bridge_home_t *d);
    void (*state)(home_item_t *it, int part);
    void (*reach)(home_item_t *it);                     // there or battery
    void (*press)(home_item_t *it, int part, int press);
    void (*settle)(void);                               // what is shown has changed; or NULL
    void (*tick)(void);                                 // about once a second; or NULL
    // These by anybody, once it has started.
    void (*pairing)(cJSON *o);
    int (*paired)(void);
    const char *(*unpair)(int id, int *removed, bool *restart);
} home_app_t;

extern const home_app_t home_homekit, home_matter;

// Texts of the settings' document "home", by anybody. put: all of them or none.
bool home_setting(const char *key, char *out, size_t len);
bool home_setting_put(const char *const keys[], const char *const values[], int n);

// ---- From within the SDKs, by any of their tasks ----

// A part by HomeKit's number of its device, endpoint and kind, or by Matter's own
// number with 0 and 0. False: it isn't shown any more.
typedef struct {
    char ieee[17];
    zb_home_part_t is;
    bool there;
    zb_home_state_t state;
} home_who_t;
bool home_who(uint16_t number, uint8_t ep, uint8_t what, home_who_t *out);
// Somebody there asked for this, or for a cover to be `open`. What the device says
// is held back until it is that, or some seconds have passed, so that the app
// doesn't jump back and forth; then it is told how things are in any case.
void home_wants(uint16_t number, uint8_t ep, uint8_t what, const zb_light_t *want, int open);
// Whether somebody there has asked for something else since state() was called. Look
// with whatever keeps an app's command and state() apart, or what the device was
// before goes over what it is to be.
bool home_held(const home_part_t *p);
// The same, but one thing after the other: what comes within a moment goes out as
// one command, by the home task.
void home_asks(uint16_t number, const zb_light_t *want);

// ----

#define HOME_MIX 2166136261u
static inline uint32_t home_mix(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n--) {
        h = (h ^ *b++) * 16777619u;
    }
    return h;
}
void *home_alloc(size_t n);     // zeroed, from the PSRAM where there is one
// Whole characters of at most n - 1 bytes.
void home_cut(char *out, size_t n, const char *text);
// What a device and a part of it are called: "Hall", and of more than one key
// "Porch", or without a name of its own "Hall 2".
void home_name(const nb_bridge_home_t *d, char *out, size_t n);
void home_part_name(const nb_bridge_home_t *d, int part, char *out, size_t n);

#ifdef __cplusplus
}
#endif
