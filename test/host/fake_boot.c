// SPDX-License-Identifier: GPL-3.0-or-later

#include "fake_boot.h"

#include <string.h>

fake_boot_t boot;

static void say(const char *s)
{
    size_t n = strlen(s);
    if (boot.n_out + n <= sizeof(boot.out)) {
        memcpy(boot.out + boot.n_out, s, n);
        boot.n_out += n;
    }
}

static void menu(void)
{
    say("\r\nGecko Bootloader v1.9.1.04\r\n1. upload gbl\r\n2. run\r\n3. ebl info\r\nBL > ");
}

void boot_enter(void)
{
    memset(&boot, 0, sizeof(boot));
    boot.on = true;
    menu();
}

static uint16_t crc(const uint8_t *p, int n)
{
    uint16_t c = 0;
    while (n--) {
        c = (uint16_t)(c ^ *p++ << 8);
        for (int i = 0; i < 8; i++) {
            c = (uint16_t)((c << 1) ^ (c >> 15 ? 0x1021 : 0));
        }
    }
    return c;
}

static void block(void)
{
    const uint8_t *f = boot.f;
    if (boot.garble > 0) {
        boot.garble--;
        boot.f[40] ^= 0x10;
    }
    if ((f[0] ^ f[1]) != 0xFF || crc(f + 2, 128) != (f[130] << 8 | f[131])) {
        boot.bad++;
        say("\x15");
        return;
    }
    if (f[0] == boot.seq) {
        boot.seq++;
        boot.blocks++;
        boot.broken = true;
        for (int i = 0; i < 128; i++) {
            boot.sum = boot.sum * 31 + f[2 + i];
        }
    } else if (f[0] != (uint8_t)(boot.seq - 1)) { // not even the last one again
        say("\x18Serial upload aborted\r\n");
        boot.running = false;
        menu();
        return;
    }
    if (boot.lose_ack > 0) {
        boot.lose_ack--;
        return;
    }
    say("\x06");
}

void boot_feed(const uint8_t *p, size_t n)
{
    for (; n && !boot.install; p++, n--) {
        if (!boot.running) {
            if (*p == '1') {
                boot.running = true;
                boot.seq = 1;
                boot.n = -1;
                boot.blocks = 0;
                boot.sum = 0;
                say("\r\nbegin upload\r\nCCC");
            } else if (*p == '\r') {
                menu();
            }
        } else if (boot.n >= 0) {
            boot.f[boot.n++] = *p;
            if (boot.n == 132) {
                boot.n = -1;
                block();
            }
        } else if (*p == 0x01) {
            boot.n = 0;
        } else if (*p == 0x04) {
            boot.running = false;
            boot.broken = boot.refuse;
            if (boot.refuse) {
                say("\x18\r\nSerial upload aborted\r\nXModem block error 0x18\r\n");
                menu();
            } else {
                say("\x06\r\nSerial upload complete\r\n");
                boot.install = BOOT_INSTALL;
            }
        } else if (*p == 0x18) {
            boot.running = false;
            say("\r\nSerial upload aborted\r\n");
            menu();
        }
    }
}

void boot_tick(uint32_t ms)
{
    if (boot.install && boot.install <= ms) {
        boot.ended = true;
        if (!boot.mute) {
            say("\x1A\xC1\x02\x02\x9B\x7B\x7E"); // RSTACK, as the board sent it
        }
    }
    boot.install -= boot.install < ms ? boot.install : ms;
}

size_t boot_take(uint8_t *p, size_t max)
{
    size_t n = boot.n_out < max ? boot.n_out : max;
    memcpy(p, boot.out, n);
    memmove(boot.out, boot.out + n, boot.n_out - n);
    boot.n_out -= n;
    return n;
}
