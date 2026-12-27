// SPDX-License-Identifier: GPL-3.0-or-later
//
// New firmware for a CC2652P through the serial bootloader in its ROM: an
// Intel HEX file, as Z-Stack's builds are published
// (github.com/Koenkk/Z-Stack-firmware, "launchpad" for this board).
//
// The bootloader can't be overwritten, but the firmware's own settings (CCFG)
// name the pin that leads into it. Published builds name another pin than
// this board has, and with one of those the chip couldn't be updated again
// without opening the case. So that pin is put right on the way.
//
// An upload that was cut off leaves the chip empty, and an empty chip always
// starts its bootloader: it is simply done again.

#pragma once

#include "zb_port.h"

#define ZB_BSL_BLOCK 128

typedef struct {
    const zb_port_t *port;
    // The line being read.
    uint8_t rec[4 + 255 + 1];
    uint16_t nibbles;       // of the line, 0: between lines
    bool line, last;        // inside a line; the last one was read
    uint32_t base;
    // What waits to be written.
    uint8_t block[ZB_BSL_BLOCK];
    uint32_t block_at;      // a multiple of the block's size
    bool block_any;
    uint32_t end;           // where the next byte may be at the earliest
    uint32_t crc, crc_to;   // of everything before crc_to
    uint32_t written;
    bool settings;          // the CCFG was there
    const char *why;        // sticks
} zb_bsl_t;

// All of these return NULL, or why not (stable codes, docs/http-api.md).

// Looks at the first bytes of a file and at its size: "not_radio_firmware".
const char *zb_hex_check(const uint8_t *head, size_t n, size_t total);

// Resets the radio into its bootloader and empties it.
const char *zb_bsl_begin(zb_bsl_t *b, const zb_port_t *port);
const char *zb_bsl_write(zb_bsl_t *b, const uint8_t *data, size_t n);
// Compares what the chip holds with what it was given, and starts it.
const char *zb_bsl_end(zb_bsl_t *b);
void zb_bsl_cancel(zb_bsl_t *b);
