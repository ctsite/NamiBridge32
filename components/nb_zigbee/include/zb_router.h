// SPDX-License-Identifier: GPL-3.0-or-later
//
// The radio as a repeater: a router in somebody else's Zigbee network. It
// relays for the devices around it and has none itself, so it takes the
// radio's place and tells the network code above (zb_net.c) that the radio is
// off. What is above never sees the other network, and its key stays inside
// the radio.
//
// Joining overwrites the bridge's own network in the radio. Whoever starts
// this driver has that network in the settings first.
//
// Everything here is called on the radio's task.

#pragma once

#include "zb_radio.h"

#define ZB_OPEN_MAX 4

typedef struct {
    uint8_t ext[8];
    uint16_t pan;
    uint8_t channel, lqi, update_id;
} zb_open_t;

typedef struct {
    const char *version;    // the radio's firmware, or ""
    // As in zb_radio_state_name(), and "searching", "choosing", "joining".
    const char *state;
    // Why it is on no network: "" (nothing went wrong), "none" (no network
    // heard), "closed" (only ones that take nobody), "failed", "removed".
    const char *error;
    uint8_t left;           // seconds the search goes on
    zb_open_t open[ZB_OPEN_MAX]; // while choosing
    uint8_t n_open;
    // On a network.
    uint8_t channel;
    uint16_t pan;
    uint8_t lqi;            // of the first hop to the coordinator, 0: not known yet
    bool direct;            // that hop is the coordinator
    uint8_t children;       // battery devices that go through it
} zb_router_status_t;

extern const zb_radio_t zb_radio_router;

const zb_router_status_t *zb_router_status(void);
// Looks for a network that takes new devices, for up to 30 seconds, and joins
// it when there is just one. False: not now.
bool zb_router_search(void);
bool zb_router_join(uint16_t pan); // one of those to choose from
bool zb_router_leave(void);
