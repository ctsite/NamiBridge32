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
    bool running;
    uint8_t sent, answered;
    uint16_t avg, min, max; // milliseconds
} zb_router_test_t;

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
    uint16_t hop;           // its address, 0xFFFF: not known yet
    int8_t rssi;            // dBm of the last message from it, 0: none yet
    int8_t power;           // dBm it sends with
    uint8_t children;       // battery devices that go through it
    uint8_t n_near;         // those and the neighbors, as in zb_router_near()
    uint8_t looked;         // counts how often that list was read
    uint32_t silent_s;      // since the coordinator said or confirmed anything; UINT32_MAX: never yet
    zb_router_test_t test;  // of the way to that hop, the last one
} zb_router_status_t;

extern const zb_radio_t zb_radio_router;

// A bridge in that network may want its messages carried on over Wi-Fi
// (docs/wifi-backup.md). This is what the router tells whoever does it, and what
// it wants to know from it for its cluster 0xFCA0. One tag bit is theirs.
#define ZB_CARRY_TAG 0x80
#define ZB_CARRY_HOST 33
typedef struct {
    // The hostname without its domain, the address (0: none) and the version of
    // the protocol (0: switched off).
    void (*about)(char host[ZB_CARRY_HOST], uint32_t *ip, uint8_t *version);
    bool (*ready)(void);                              // it has a key
    uint8_t (*key)(const uint8_t *key, uint8_t len);  // the coordinator's; the answer is a ZCL status
    // A device spoke to this router. False: nobody keeps it.
    bool (*heard)(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t lqi, const uint8_t *data, uint8_t len);
    void (*sent)(uint8_t tag, bool ok);
    void (*network)(const uint8_t ext[8]);            // it is in this one; NULL: in none any more
    const char *(*build)(void);                       // the bridge's version
} zb_carrier_t;

typedef struct {
    uint8_t ieee[8];
    uint16_t node;
    bool online;
    uint32_t silent_s;      // since the coordinator confirmed anything; UINT32_MAX: never yet
} zb_router_self_t;

void zb_router_carrier(const zb_carrier_t *c); // before the start
void zb_router_self(zb_router_self_t *out);
// Neighbors and children. anew: when it is older than two seconds, it is read first.
int zb_router_near(const zb_neighbor_t **list, bool anew);
// To one of those, with no search for a route. False: the radio didn't take it.
bool zb_router_send(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t tag, const uint8_t *data, uint8_t len);

const zb_router_status_t *zb_router_status(void);
// Looks for a network that takes new devices, for up to 30 seconds, and joins
// it when there is just one. False: not now.
bool zb_router_search(void);
bool zb_router_join(uint16_t pan); // one of those to choose from
bool zb_router_leave(void);
// Asks the first hop ZB_ROUTER_ASKS times who it is, which switches nothing. The
// result is in the status. False: not on a network, no hop known, or one runs.
#define ZB_ROUTER_ASKS 4
bool zb_router_test(void);
// Begins to draw the map of the network (zb_walk.h). False: not on one, or it does
// already.
bool zb_router_map(void);
