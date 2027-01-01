// SPDX-License-Identifier: GPL-3.0-or-later
//
// New firmware for an EFR32 through its Gecko Bootloader: a .gbl file by
// XMODEM-CRC over the radio's UART, at the speed the radio uses anyway.
//
// The bootloader says only at the very end whether it takes an image, and
// the old one is gone by then. It stays intact itself, so an upload that
// was refused or cut off is simply done again.

#pragma once

#include "zb_port.h"

#define ZB_XMODEM_BLOCK 128
#define ZB_GBL_HEAD 28      // what zb_gbl_check needs to see

typedef struct {
    const zb_port_t *port;
    uint8_t block[ZB_XMODEM_BLOCK];
    uint8_t n;          // bytes in block
    uint8_t seq;        // of the next block
    bool open;          // the bootloader is receiving
    uint8_t said_n;
    char said[72];      // the line it is printing, for the log
} zb_xmodem_t;

// All of these return NULL, or why not (stable codes, docs/http-api.md).

// What a radio's bootloader takes, and what the radio is for.
typedef enum {
    ZB_GBL_SIGNED, // only its maker's images, which are encrypted: nobody sees what is in one
    ZB_GBL_ZIGBEE, // anybody's, and this one is to run Zigbee
    ZB_GBL_THREAD, // or Thread
} zb_gbl_for_t;

// Looks at the first bytes of a file and at its size: "not_radio_firmware",
// or "unsigned" for an image the bootloader would only refuse at the end.
const char *zb_gbl_check(const uint8_t *head, size_t n, size_t total, zb_gbl_for_t what);

// Resets the radio into its bootloader and starts an upload.
const char *zb_xmodem_begin(zb_xmodem_t *x, const zb_port_t *port);
const char *zb_xmodem_write(zb_xmodem_t *x, const uint8_t *data, size_t n);
// Waits until the new firmware runs, 10 seconds and more.
const char *zb_xmodem_end(zb_xmodem_t *x);
// Gives up. The bootloader waits for the next attempt.
void zb_xmodem_cancel(zb_xmodem_t *x);
