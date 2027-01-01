// SPDX-License-Identifier: GPL-3.0-or-later
//
// A few words of Spinel, to find out whether the second radio has firmware for
// Thread and which: OpenThread itself ends the whole program when it starts
// and nobody answers. Plain C, tested against a made-up radio
// (test/host/test_rcp.c).

#pragma once

#include "zb_port.h"

typedef struct {
    char version[80]; // "SL-OPENTHREAD/3.1.2.0_GitHub-...; EFR32; Dec  1 2026 ..."
    uint8_t major, minor; // of Spinel
    uint8_t api;      // of the radio's side of OpenThread, 0 when not told
    uint8_t needs;    // the oldest host's side it works with, 0 when not told
    bool other;       // by what it says it can do it is no mere radio: it runs OpenThread itself
} rcp_info_t;

// Whether OpenThread, as ESP-IDF has it, works with that. What it doesn't work
// with ends the whole program as well.
typedef enum { RCP_FITS, RCP_OTHER, RCP_TOO_OLD, RCP_TOO_NEW } rcp_fit_t;
rcp_fit_t rcp_fit(const rcp_info_t *radio);

// Resets the radio into its firmware and asks, at each of its speeds. Some
// seconds when nobody is there.
bool rcp_ask(const zb_port_t *port, rcp_info_t *out);

// The frame around a message, with its sum: returns its length, 0 when it
// doesn't fit.
size_t rcp_frame(const uint8_t *msg, size_t n, uint8_t *out, size_t max);
