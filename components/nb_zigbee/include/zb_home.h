// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a device is in the app of a smart home, by way of HomeKit or Matter: the
// one place that says so, for both of them and for the page that lets somebody
// choose. Plain C; nb_home has all that talks to the two.

#pragma once

#include "zb_keys.h"

typedef enum { ZB_HOMEKIT, ZB_MATTER } zb_home_app_t;

// What a part of a device is. The numbers are stored and make up HomeKit's own
// ones, so they stay: new kinds go to the end.
typedef enum {
    HM_NONE,
    HM_LAMP, HM_SWITCH, HM_OUTLET, HM_COVER,    // a key each: can be chosen one by one
    HM_BUTTON,                                  // of a remote
    HM_CONTACT, HM_MOTION, HM_VIBRATION, HM_LEAK, HM_SMOKE, HM_CO,      // on and off
    HM_TEMPERATURE, HM_HUMIDITY, HM_LUX, HM_PRESSURE, HM_CO2, HM_PM25,  // numbers
    HM_WHATS
} zb_home_what_t;

#define HM_WHITE 1              // of a lamp: its white can be set
#define HM_COLOUR 2             // and it has colours
#define ZB_HOME_PARTS 16

typedef struct {
    uint8_t ep, what, flags;
} zb_home_part_t;

// The parts there are for this app, keys first. 0: it has nothing to show.
int zb_home_parts(const zb_dev_t *d, zb_home_app_t app, zb_home_part_t out[ZB_HOME_PARTS]);
// Of parts without any: "none", there is nothing to it, or "kind", the app knows no such thing.
const char *zb_home_why_not(const zb_dev_t *d);
static inline bool zb_home_is_key(uint8_t what) { return what >= HM_LAMP && what <= HM_COVER; }
// With more than one key somebody chooses key by key.
bool zb_home_keyed(const zb_home_part_t *parts, int n);
// Percent; -1: it has one and hasn't said yet; -2: none.
int zb_home_battery(const zb_dev_t *d);

// How a part is now.
typedef struct {
    bool known;                 // it has said so, ever
    bool on;                    // or open, or something is the matter
    uint8_t dim;                // 1 to 254, 0 while unknown
    uint8_t mode;               // ColorMode: 0 hue and saturation, 1 x and y, 2 white
    uint16_t ct;                // mireds, 0 while unknown
    uint8_t hue, sat;           // 0 to 254; also where it told x and y
    uint16_t x, y;              // 0 to 0xFEFF, 0 while unknown
    float value;                // a number; of a cover, how far it is open, 0 to 100
} zb_home_state_t;

// dark: a wall switch has cut it off from power.
void zb_home_state(const zb_dev_t *d, const zb_home_part_t *p, bool dark, zb_home_state_t *out);

// What both apps know of a press: 0 once, 1 twice, 2 long; -1 is none of them.
int zb_home_press(const char *press);

// A cover: how far it is to be open, or ZB_HOME_STOP. NULL, or why not.
#define ZB_HOME_STOP (-1)
const char *zb_home_cover(const zb_target_t *t, int open);

void zb_home_xy_to_hs(uint16_t x, uint16_t y, uint8_t *hue, uint8_t *sat);
void zb_home_hs_to_xy(uint8_t hue, uint8_t sat, uint16_t *x, uint16_t *y);
