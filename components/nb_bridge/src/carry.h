// SPDX-License-Identifier: GPL-3.0-or-later
//
// The other end of the way over Wi-Fi (docs/wifi-backup.md): a bridge that works as
// a repeater in another bridge's network carries that one's messages to the devices
// around it, and hands over what they say. The protocol is ZigRouter's
// (docs/wifi-link.md in its repository), of which this is the router's side.
//
// Plain C: the host has the radio, the socket and the clock, and one task calls all
// of this. The memory is taken by carry_begin(), so a bridge with a network of its
// own has none of it.

#pragma once

#include "relay.h"
#include "zb_radio.h"

typedef struct {
    int64_t (*now_ms)(void);    // never goes round
    void (*random)(uint8_t *out, size_t n);
    void (*write)(uint32_t ip, uint16_t port, const uint8_t *p, size_t n);
    // A unicast to a node beside it, without a search for a route. carry_sent() tells what became of it.
    bool (*send)(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t tag, const uint8_t *data, uint8_t len);
    // Who is around; anew: when the list isn't from just now, it is read again first.
    int (*near)(const zb_neighbor_t **list, bool anew);
    void (*state)(relay_state_t *out);
    relay_hmac_t hmac;
} carry_host_t;

typedef struct {
    bool key, linked, used;
    uint32_t bridge;            // its address while there is a session, or 0
    uint32_t sent, failed, heard; // messages since the start
    uint32_t used_s;            // how long ago the last one was
} carry_status_t;

#define CARRY_TAG 0x80          // and up: the tags of what goes out here

bool carry_begin(const carry_host_t *host); // false: no memory
// Of the other bridge; NULL: none any more. A new one ends the link.
void carry_key(const uint8_t key[RELAY_KEY]);
void carry_switch(bool on);     // off: whoever asks is told so, and nothing is carried
bool carry_ready(void);         // it has a key and is on

void carry_packet(const uint8_t *p, size_t len, uint32_t ip, uint16_t port);
// What a device sent to this router, or answered to a binding.
// False: it isn't kept, and the device isn't told that it arrived.
bool carry_heard(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t lqi, const uint8_t *data, uint8_t len);
void carry_sent(uint8_t tag, bool delivered);
// Often. empty: all packets that had arrived were given to carry_packet().
void carry_tick(bool empty);
void carry_status(carry_status_t *out);
