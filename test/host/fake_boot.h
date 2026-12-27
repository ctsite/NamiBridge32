// SPDX-License-Identifier: GPL-3.0-or-later
//
// A simulated Gecko Bootloader with its menu and XMODEM receiver, as read
// from an EFR32MG21 of the same kind: "Gecko Bootloader v1.9.1.04".

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BOOT_INSTALL 10500 // ms, measured on the board

typedef struct {
    bool on;            // the bootloader has the UART, not the firmware
    bool running;       // receiving
    uint8_t seq, f[132];
    int n;              // bytes of the block so far, -1 between blocks
    uint32_t install;   // ms until the image it took is in place; it is deaf meanwhile
    bool ended;         // the new firmware runs; a reset before that leaves the old one
    bool mute;          // and doesn't announce itself
    bool broken;        // the old firmware is gone and no new one is complete
    int blocks, bad;    // taken, and refused for their CRC
    uint32_t sum;       // of every byte taken
    int lose_ack;       // blocks whose ACK is lost on the way
    int garble;         // blocks that arrive damaged
    bool refuse;        // the signature is wrong
    char out[2048];
    size_t n_out;
} fake_boot_t;

extern fake_boot_t boot;

void boot_enter(void);
void boot_feed(const uint8_t *p, size_t n);
size_t boot_take(uint8_t *p, size_t max);
void boot_tick(uint32_t ms); // so much time has passed
