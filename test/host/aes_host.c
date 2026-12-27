// SPDX-License-Identifier: GPL-3.0-or-later
//
// ble_adv.h's AES-128 (FIPS 197) in plain C, for the host tests. The firmware
// has the ESP32 do it (components/nb_ble/src/nb_ble.c).

#include <string.h>

#include "ble_adv.h"

static uint8_t box[256];

static uint8_t twice(uint8_t x)
{
    return (uint8_t)(x << 1 ^ (x & 0x80 ? 0x1B : 0));
}

static void make_box(void)
{
    uint8_t p = 1, q = 1; // q is always 1 / p
    do {
        p = (uint8_t)(p ^ twice(p));
        q ^= (uint8_t)(q << 1);
        q ^= (uint8_t)(q << 2);
        q ^= (uint8_t)(q << 4);
        q ^= q & 0x80 ? 0x09 : 0;
        uint8_t x = q;
        for (int i = 1; i < 5; i++) {
            x ^= (uint8_t)(q << i | q >> (8 - i));
        }
        box[p] = x ^ 0x63;
    } while (p != 1);
    box[0] = 0x63;
}

void ble_aes(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    if (!box[0]) {
        make_box();
    }
    uint8_t k[16], s[16], round = 1;
    memcpy(k, key, 16);
    for (int i = 0; i < 16; i++) {
        s[i] = in[i] ^ k[i];
    }
    for (int r = 1; r <= 10; r++) {
        uint8_t t[16];
        for (int i = 0; i < 16; i++) {
            t[i] = box[s[(i + 4 * (i % 4)) % 16]];
        }
        for (int c = 0; c < 16; c += 4) {
            const uint8_t all = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3];
            for (int i = 0; i < 4; i++) {
                s[c + i] = r == 10 ? t[c + i] : (uint8_t)(t[c + i] ^ all ^ twice(t[c + i] ^ t[c + (i + 1) % 4]));
            }
        }
        for (int i = 0; i < 4; i++) {
            k[i] ^= box[k[12 + (i + 1) % 4]];
        }
        k[0] ^= round;
        round = twice(round);
        for (int i = 4; i < 16; i++) {
            k[i] ^= k[i - 4];
        }
        for (int i = 0; i < 16; i++) {
            s[i] ^= k[i];
        }
    }
    memcpy(out, s, 16);
}
