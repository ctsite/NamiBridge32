// SPDX-License-Identifier: GPL-3.0-or-later
//
// What of a device somebody would call a key, a socket, a channel or a lamp, what
// was last heard of it, and how it is told something. The same for Home Assistant
// (zb_ha.c) as for HomeKit and Matter (zb_home.c).

#pragma once

#include "zb_net.h"

typedef enum { ZB_KEY_NONE, ZB_KEY_LAMP, ZB_KEY_SWITCH, ZB_KEY_OUTLET, ZB_KEY_COVER, ZB_KEY_BUTTON } zb_key_t;

// kind: zb_dev_kind() of its device. As keysOf() in web/src/devices.js.
zb_key_t zb_key_of(const char *kind, const zb_ep_t *e);
// Aqara's with two keys tell of both pressed at once as of a third one, as both()
// in web/src/devices.js.
bool zb_key_both(const zb_dev_t *d, uint8_t ep);
// Whether a lamp has colours, as hueable() there: one for white only may claim the
// same cluster.
bool zb_key_colours(const zb_ep_t *e);

// A number or a bool; NULL while it hasn't said one.
const cJSON *zb_ep_value(const zb_ep_t *e, const char *attr);
double zb_ep_number(const zb_ep_t *e, const char *attr); // -1 while unknown

// What somebody wants of a lamp or a switch, all at once. -1: nothing was said of it.
typedef struct {
    int8_t on;
    int16_t dim;                // 1 to 254
    int16_t ct;                 // mireds
    int16_t hue, sat;           // 0 to 254, both or none
    int32_t x, y;               // 0 to 0xFEFF, both or none
} zb_light_t;
#define ZB_LIGHT_NOTHING ((zb_light_t){.on = -1, .dim = -1, .ct = -1, .hue = -1, .sat = -1, .x = -1, .y = -1})

// One Zigbee command for each; NULL, or why not, as zb_net_command(). A lamp that
// is off takes no colour, so one that is to be on gets that first, by its
// brightness if there is one.
const char *zb_light_tell(const zb_target_t *t, const zb_light_t *want);
