// SPDX-License-Identifier: GPL-3.0-or-later
//
// A CC2652 running TI's Z-Stack 3.x.0 as a network processor, as seen from
// its UART: the ZNP commands nb_zigbee uses, an NV memory that survives
// resets, and a clock that only moves while the host waits.

#pragma once

#include "zb_buf.h"
#include "zb_radio.h"

#define ZNP_LINKS 6             // entries in its key tables

typedef struct {
    // What a test sets up.
    uint8_t product;            // 1; 0 is the maker's own firmware
    bool silent;                // nothing answers
    bool deaf_nv;               // writes to the NV memory fail
    int crash_at_write;         // restarts at that NV write from now on, 0: never
    uint16_t pan_on_air;        // routers of this network are about
    int deliver;                // what becomes of unicasts: 1 delivered, 0 not
    uint8_t hw_ieee[8];
    // The network it runs.
    bool running;
    zb_network_t net;
    // What it saw.
    uint32_t clock;
    int hw_resets, sw_resets, commands, sends, forms, bad_commands, writes;
    uint8_t permit;
    uint16_t permit_to;
    int endpoints, n_groups;
    uint16_t groups[16];
    zb_aps_out_t last;
    uint8_t last_data[160];
    uint8_t last_mode;
    int8_t power;
} fake_znp_t;

extern fake_znp_t znp;

void znp_new(void);             // a new chip with coordinator firmware, no network
const zb_port_t *znp_port(void);
void znp_crash(void);
void znp_say(uint32_t ms, uint16_t id, const uint8_t *data, uint8_t n); // an AREQ
void znp_noise(const uint8_t *p, size_t n);
// Entry i of the table of link keys; false: empty.
bool znp_link(int i, zb_link_key_t *out);
bool znp_nv_has(uint16_t id);
