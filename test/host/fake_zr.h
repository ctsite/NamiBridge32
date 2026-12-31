// SPDX-License-Identifier: GPL-3.0-or-later
//
// A ZigRouter as its protocol says (docs/wifi-link.md in its repository), written
// from that and not from its code: links, messages that go out once, and what
// devices said, told until somebody confirms it. The test has the network and
// the air.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t ieee[8], key[16];
    bool has_key, off, online;
    uint16_t silent_s;
    // What it saw.
    int restarts, hellos, pings, sends, expired;
    int sessions;               // begun
} fake_zr_t;

extern fake_zr_t zr;
extern uint32_t zr_clock;

void zr_restart(void);          // forgets all but what is above
void zr_swap(int i);            // from here on all of this is about the one of that number, 0 at first. Not carry_zr.c
void zr_packet(const uint8_t *p, size_t n, uint32_t ip, uint16_t port);
void zr_loop(void);
void zr_heard(const uint8_t ieee[8], uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len);
void zr_sent(uint8_t tag, bool delivered); // what became of one that went out

// The test's: a packet for the bridge; whether a device is near; a message for it.
void zr_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n);
bool zr_near(const uint8_t dev[8]);
void zr_air(const uint8_t dev[8], uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len, uint8_t tag);
