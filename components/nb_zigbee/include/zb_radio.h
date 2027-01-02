// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Zigbee radio, whatever its protocol: EZSP on the ZB-GW03's EFR32
// (zb_radio_ezsp.c), ZNP on the Zigbee Bridge Pro's CC2652P (zb_radio_znp.c).
// Everything above works in APS frames, ZDO and ZCL and never sees either.
//
// All of it runs on one task: poll() reads the UART and reports through the
// events, from inside the call. The other calls block until the radio has
// answered, normally a few milliseconds.

#pragma once

#include <string.h>

#include "zb_port.h"

#define ZB_KEY_LEN 16
#define ZB_APS_MAX 128      // payload of one APS frame we send

typedef enum {
    ZB_RADIO_OFF = 0,
    ZB_RADIO_STARTING,      // reset, handshake, configuration
    ZB_RADIO_NO_NETWORK,    // ready, but on no network
    ZB_RADIO_FORMING,
    ZB_RADIO_RESUMING,
    ZB_RADIO_ONLINE,
    ZB_RADIO_LEAVING,
    ZB_RADIO_NO_ANSWER,     // nothing speaks the protocol; tried again later
    ZB_RADIO_OLD_FIRMWARE,  // it answers, but its firmware is too old for us
    ZB_RADIO_UPDATING,      // the bootloader has the UART
} zb_radio_state_t;

// A network as its coordinator knows it: what a backup holds and what a
// standby bridge needs to take over.
typedef struct {
    uint16_t pan;
    uint8_t ext_pan[8];     // little-endian, as on the air
    uint8_t channel;
    uint8_t key[ZB_KEY_LEN];
    uint8_t key_seq;
    uint32_t frame_counter; // of the network key, outgoing
    uint8_t update_id;
    uint8_t tc_key[ZB_KEY_LEN]; // the seed of the devices' link keys, in the radio's own way
    int8_t tx_power;        // dBm
    // The coordinator's address, when the network comes from another one: its
    // devices send their reports there. All zero: the radio's own.
    uint8_t ieee[8];
    // The devices' own link keys, for form() to bring back; the caller's, until
    // the state after ZB_RADIO_FORMING.
    const struct zb_link_key *keys;
    int n_keys;
} zb_network_t;

// What a device and its trust centre agreed on while pairing. Without it the
// device can't be given the network's key again, should it ever ask.
typedef struct zb_link_key {
    uint8_t ieee[8];
    uint16_t node;
    uint8_t key[ZB_KEY_LEN];
    uint32_t rx, tx;        // frame counters
} zb_link_key_t;

static inline bool zb_ieee_set(const uint8_t ieee[8])
{
    static const uint8_t NONE[8] = {0};
    return memcmp(ieee, NONE, 8) != 0;
}

typedef enum { ZB_TO_NODE, ZB_TO_GROUP, ZB_TO_ALL } zb_to_t;

typedef struct {
    zb_to_t to;
    uint16_t dst;           // short address, group, or broadcast address
    uint16_t profile, cluster;
    uint8_t src_ep, dst_ep;
    uint16_t tag;           // comes back in the sent event
    const uint8_t *data;
    uint8_t len;
    bool beside;            // to a neighbor, with no search for a route
} zb_aps_out_t;

typedef struct {
    uint16_t src;
    uint16_t group;         // 0 unless it came to a group
    bool broadcast;
    uint16_t profile, cluster;
    uint8_t src_ep, dst_ep;
    uint8_t lqi;            // of the last hop; 0: not told, as with ZNP's ZDO messages
    int8_t rssi;
    const uint8_t *data;
    uint16_t len;
} zb_aps_in_t;

typedef enum { ZB_JOIN_NEW, ZB_JOIN_REJOIN, ZB_JOIN_LEFT } zb_join_t;

typedef struct {
    void *ctx;
    void (*state)(void *ctx, zb_radio_state_t s);
    void (*aps)(void *ctx, const zb_aps_in_t *in);
    void (*sent)(void *ctx, uint16_t tag, bool ok);
    void (*join)(void *ctx, zb_join_t how, uint16_t node, const uint8_t ieee[8], uint16_t parent);
} zb_radio_events_t;

typedef struct {
    uint8_t ieee[8];
    uint16_t node;
    uint8_t type;           // 0 coordinator, 1 router, 2 end device
    uint8_t lqi;            // 0 when unknown (a child)
    // Told by EZSP only.
    uint8_t age;            // of a router's last sign of life, in steps of some 16 s
    uint8_t out_cost;       // 0: it didn't say how well it hears us
    bool sleepy;            // a child that fetches its messages
} zb_neighbor_t;

typedef struct {
    const char *name;       // "ezsp", "znp"
    // Starts over with a reset; poll() carries it on.
    void (*start)(const zb_port_t *port, const zb_radio_events_t *ev);
    void (*stop)(void);
    // Reads for up to wait_ms and delivers events.
    void (*poll)(uint32_t wait_ms);
    zb_radio_state_t (*state)(void);
    // The state that follows arrives as an event.
    bool (*form)(const zb_network_t *net, bool restore);
    bool (*leave)(void);
    bool (*network)(zb_network_t *out);     // reads it back, keys included
    bool (*permit)(uint8_t seconds);        // on this node only; 0 closes
    bool (*send)(const zb_aps_out_t *out);  // false: not taken, try later
    bool (*listen)(uint16_t group);         // hear what goes to a group
    // The noise on each channel 11..26 in dBm, blocking for about 2 s.
    bool (*energy)(int8_t dbm[16]);
    // The radio's own neighbors and children, at most max.
    int (*neighbors)(zb_neighbor_t *out, int max);
    // The first hop towards a node, 0xFFFF when unknown.
    uint16_t (*next_hop)(uint16_t node);
    const uint8_t *(*ieee)(void);           // of this coordinator
    const char *(*version)(void);           // "EmberZNet 9.1.2.0", or ""
    // Its devices' link keys, at most max; NULL: the radio keeps them to itself.
    int (*links)(zb_link_key_t *out, int max);
} zb_radio_t;

extern const zb_radio_t zb_radio_ezsp; // USE_ZIGBEE_EZSP
extern const zb_radio_t zb_radio_znp;  // USE_ZIGBEE_ZNP

const char *zb_radio_state_name(zb_radio_state_t s);
