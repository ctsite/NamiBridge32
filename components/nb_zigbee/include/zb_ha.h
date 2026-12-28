// SPDX-License-Identifier: GPL-3.0-or-later
//
// Devices as Home Assistant finds them by itself (docs/mqtt.md, "Home Assistant
// discovery"): what a device is announced as, how it is, and what Home
// Assistant asks of it. When something is sent is the host's (nb_ha.c).

#pragma once

#include "zb_net.h"

#ifdef USE_HA_DISCOVERY

#define ZB_HA_TOPIC 80

typedef struct {
    const char *id;             // the bridge's, "7F3A"
    const char *topic;          // tele/<topic>/LWT
    const char *version;
    const char *url;            // of its page
    const char *name, *model;   // the bridge's own
} zb_ha_bridge_t;

// homeassistant/device/nami_<bridge>[_<ieee>]/<leaf>; d NULL: the bridge itself.
void zb_ha_topic(char out[ZB_HA_TOPIC], const char *bridge, const zb_dev_t *d, const char *leaf);
// Another number when the config would be another one; 0: nothing to announce.
uint32_t zb_ha_shape(const zb_dev_t *d);
// How many things that config announces: what it takes to make it goes by that.
int zb_ha_parts(const zb_dev_t *d);
// Its values are from a file older than what was told last: none of them is told
// until the device says it again (zb_dev_keep()).
void zb_ha_stale(zb_dev_t *d);
// The payload of <…>/config; d NULL: the bridge's.
cJSON *zb_ha_config(const zb_dev_t *d, const zb_ha_bridge_t *b);
// The payload of <…>/<endpoint>, or NULL when there is nothing to tell of that one.
// dark: a wall switch has cut it off from power.
cJSON *zb_ha_state(const zb_dev_t *d, const zb_ep_t *e, bool dark);
// Somebody uses this key of a remote: the payload of <…>/<endpoint>/event, or NULL.
cJSON *zb_ha_event(const zb_dev_t *d, uint8_t ep, const char *press, double amount);

// cmnd/<topic>/<ieee>_<endpoint>. False when that isn't what the command is called.
bool zb_ha_target(const char *command, uint8_t ieee[8], uint8_t *ep);
// ON, OFF, OPEN, CLOSE, STOP, a position in percent or a lamp's JSON. NULL, or
// why not, as zb_net_command().
const char *zb_ha_command(zb_dev_t *d, uint8_t ep, const char *payload);

#endif
