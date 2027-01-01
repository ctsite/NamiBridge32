// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the Zigbee code needs from the platform. Everything in this component
// except zb_port_esp.c is plain C, so the host tests run it against a
// simulated radio (test/host/fake_ncp.c).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *ctx;
    // The radio's UART. read waits up to ms for the first byte and returns
    // how many it got.
    void (*write)(void *ctx, const uint8_t *p, size_t n);
    size_t (*read)(void *ctx, uint8_t *p, size_t max, uint32_t ms);
    // Resets the radio with its pin, into its firmware or its bootloader.
    void (*reset)(void *ctx, bool bootloader);
    // For a radio whose firmware comes in builds of different speeds: the next
    // reset into its firmware is for the next of them. NULL: there is only one.
    void (*next_line)(void *ctx);
    uint32_t (*now_ms)(void *ctx); // wraps after 49 days: compare differences
    void (*random)(void *ctx, uint8_t *p, size_t n); // good enough for keys
    void (*log)(void *ctx, char level, const char *tag, const char *msg); // level: E, W, I, D
} zb_port_t;

// printf-style logging through the port.
void zb_logf(const zb_port_t *port, char level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
