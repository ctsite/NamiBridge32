// SPDX-License-Identifier: GPL-3.0-or-later
//
// A device with a router beside it reports to both of us, so what it says comes
// twice, over Zigbee and over Wi-Fi, in any order and a while apart. Told twice,
// "on, off, on, off" would be somebody pressing a key. Plain C with the lock held.

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t ieee[8], ep;
    uint16_t cluster;
    const uint8_t *zcl;
    uint8_t len;
    uint32_t at_ms;             // when the device said it
} tw_said_t;

#define TW_HOLD_MS 1000         // a copy from the router waits so long for the one over Zigbee, while that works

// Whether this is news. `keep`: it is used now, so what is as old or the same
// isn't news after it.
bool tw_news(const tw_said_t *m, bool relayed, bool keep);
void tw_tick(uint32_t now);      // every now and then
void tw_reset(void);
