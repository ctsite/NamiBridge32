// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which radios run together. On a board that is `tight`, Wi-Fi, Zigbee and
// Bluetooth don't fit into the memory at once: Bluetooth needs a network
// cable in place of Wi-Fi, or Zigbee switched off. Plain C, for the host
// tests.

#pragma once

#include <stdbool.h>

typedef struct {
    bool present;               // the board has Bluetooth
    bool tight;
    bool zigbee;                // switched on
    bool cable;                 // connected now
    bool wanted, on, failed, no_memory;
} radios_t;

// cable: at the start, that the bridge runs on it without Wi-Fi.
static inline bool radios_bluetooth_fits(bool tight, bool zigbee, bool cable)
{
    return !tight || !zigbee || cable;
}

// Whether to leave Wi-Fi off when a cable is there.
static inline bool radios_want_cable_alone(const radios_t *r)
{
    return r->tight && r->zigbee && r->present && r->wanted && !r->failed;
}

// Zigbee or Bluetooth, but not both.
static inline bool radios_only_one(const radios_t *r)
{
    return r->present && r->tight && !r->cable;
}

// For the page (docs/http-api.md).
static inline const char *radios_bluetooth_state(const radios_t *r)
{
    return !r->present                                             ? "none"
           : !r->wanted                                            ? "off"
           : r->on                                                 ? "on"
           : r->failed                                             ? "failed"
           : r->no_memory                                          ? "memory"
           : !radios_bluetooth_fits(r->tight, r->zigbee, r->cable) ? "cable"
                                                                   : "restart";
}
