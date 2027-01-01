// SPDX-License-Identifier: GPL-3.0-or-later
//
// An EFR32 running EmberZNet's NCP firmware, as seen from its UART: ASH with
// acknowledgements and repeats, the EZSP commands nb_zigbee uses, a network
// that survives resets, and a clock that only moves while the host waits.

#pragma once

#include "zb_buf.h"
#include "zb_radio.h"

typedef struct {
    zb_network_t net;
    bool open;
    uint8_t lqi;
} ncp_air_t;

typedef struct {
    // What a test sets up.
    uint8_t version;        // EZSP protocol, 19
    bool silent;            // nothing answers
    int lines;              // speeds its firmware may have, 0: one; and which it has,
    int line, host_line;    // and which one the host tries
    int unheard;            // bytes the host sent at another one
    int lose_percent;       // frames lost, both ways
    int garble_percent;     // frames with a flipped bit
    bool refuse_sends;      // out of message buffers
    bool no_word;           // it doesn't say which network it is in
    int deliver;            // what becomes of unicasts: 1 delivered, 0 not
    uint16_t off;           // a node without power, which gets none, or 0
    bool zdo_passes;        // says of every ZDO question that it arrived, as ZNP's backend does
    bool (*away)(uint16_t node); // more of them; these take their time to be given up on,
    uint32_t away_ms;       // so long; 0: 5000
    // A mesh that carries so many unicasts at a time, each for air_ms with its
    // acknowledgement. What is sent beyond that is lost, and known to be after
    // 3 seconds. 0: all it is given.
    int narrow;
    uint32_t air_ms;
    // Other networks on the air, up to the first without a channel. Joining
    // one takes its key, as the real thing gets it from the coordinator.
    ncp_air_t air[4];
    // The network in its tokens.
    bool joined;
    uint8_t node_type;      // 1 coordinator, 2 router
    zb_network_t net;
    // The routers it hears, up to the first without a quality; the way to
    // the one after.
    uint16_t neighbors[8];
    uint8_t neighbor_lqi[8];
    uint16_t child, route_to;
    uint16_t node;          // its own short address
    uint16_t way_home;      // a router's first hop to its coordinator, 0: no route
    bool half;              // tells the network's key and nothing else of the kind
    // What it saw.
    uint32_t clock;
    int hw_resets, sw_resets, commands, sends;
    int crowded;            // unicasts lost because of narrow
    uint8_t permit;         // seconds
    int permit_fails;       // how many times it refuses first
    uint8_t join_policy;
    bool key_for_joining;
    uint16_t security_bits;
    uint32_t restored_counter;
    int forms, joins, leaves, leave_fails, scans;
    int exports;            // of the network's key
    int policies;           // of the trust center
    int concentrator;
    int endpoints;
    uint16_t groups[16];
    uint16_t options;       // of the last message sent
    int bad_commands;       // longer or shorter than the command should be
    // Called for every message sent; may call ncp_incoming().
    void (*on_send)(const zb_aps_out_t *m);
} fake_ncp_t;

extern fake_ncp_t ncp;
extern const uint8_t ncp_eui[8]; // its own address
extern bool ncp_verbose;

void ncp_new(void); // a new module: no network, firmware 9.1.2
const zb_port_t *ncp_port(void);
void ncp_crash(void); // it restarts by itself
// A message from the air after ms milliseconds.
void ncp_incoming(uint32_t ms, uint16_t src, uint16_t profile, uint16_t cluster, uint8_t src_ep, uint8_t dst_ep,
                  uint16_t group, uint8_t lqi, const uint8_t *data, uint8_t len);
void ncp_removed(uint32_t ms); // the coordinator throws it out
void ncp_joined(uint32_t ms, uint16_t node, const uint8_t ieee[8], uint8_t update, uint16_t parent);
