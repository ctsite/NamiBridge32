// SPDX-License-Identifier: GPL-3.0-or-later
//
// Radio firmware into a simulated CC2652P: the bootloader in its ROM, and
// its flash.

#include <stdlib.h>

#include "check.h"
#include "zb_bsl.h"

#define FLASH 0x58000
#define CCFG 0x57FD8

static struct {
    uint8_t mem[FLASH];
    bool on, synced, dead;
    uint32_t chip, clock, at, left;
    uint8_t st;
    uint8_t rx[300];
    size_t rx_n;
    uint8_t out[600];
    size_t n_out;
    int resets, erases, rewrites, writes;
    int lose_ack, garble, fail_write;   // one in so many, 0: never
    int acks, frames;
    int wrong_crc;
} c;

static void say(const uint8_t *p, size_t n)
{
    memcpy(c.out + c.n_out, p, n);
    c.n_out += n;
}

static void ack(bool ok)
{
    const uint8_t a[2] = {0, ok ? 0xCC : 0x33};
    if (!(c.lose_ack && ++c.acks % c.lose_ack == 0)) {
        say(a, 2);
    }
}

static void answer(const uint8_t *p, uint8_t n)
{
    uint8_t f[10] = {(uint8_t)(n + 2)};
    for (uint8_t i = 0; i < n; i++) {
        f[1] = (uint8_t)(f[1] + p[i]);
        f[2 + i] = p[i];
    }
    ack(true);
    say(f, n + 2u);
}

static uint32_t be(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t v = ~0u;
    while (n--) {
        v ^= *p++;
        for (int k = 0; k < 8; k++) {
            v = v & 1 ? v >> 1 ^ 0xEDB88320u : v >> 1;
        }
    }
    return ~v;
}

static void frame(const uint8_t *f, uint8_t n)
{
    uint8_t sum = 0;
    for (int i = 2; i < n; i++) {
        sum = (uint8_t)(sum + f[i]);
    }
    if (sum != f[1] || (c.garble && ++c.frames % c.garble == 0)) {
        ack(false);
        return;
    }
    const uint8_t *d = f + 3;
    switch (f[2]) {
    case 0x21:
        c.at = be(d);
        c.left = be(d + 4);
        c.st = c.at % 4 || c.left % 4 || c.at + c.left > FLASH ? 0x43 : 0x40;
        ack(true);
        break;
    case 0x23:
        answer(&c.st, 1);
        break;
    case 0x24:
        c.st = 0x40;
        c.writes++;
        if (n - 3u > c.left || (c.fail_write && c.writes % c.fail_write == 0)) {
            c.st = 0x44;
        } else {
            for (int i = 0; i < n - 3; i++) {
                c.rewrites += c.mem[c.at + i] != 0xFF && c.mem[c.at + i] != d[i];
                c.mem[c.at + i] &= d[i];
            }
            c.at += n - 3u;
            c.left -= n - 3u;
        }
        ack(true);
        break;
    case 0x27: {
        const uint32_t v = crc32(c.mem + be(d), be(d + 4)) ^ (uint32_t)c.wrong_crc;
        const uint8_t a[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
        answer(a, 4);
        break;
    }
    case 0x28: {
        const uint8_t a[4] = {(uint8_t)(c.chip >> 24), (uint8_t)(c.chip >> 16), (uint8_t)(c.chip >> 8), (uint8_t)c.chip};
        answer(a, 4);
        break;
    }
    case 0x2C:
        memset(c.mem, 0xFF, sizeof(c.mem));
        c.erases++;
        c.st = 0x40;
        ack(true);
        break;
    default:
        c.st = 0x41;
        ack(true);
    }
}

static void p_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (!c.on || c.dead) {
        return;
    }
    while (n--) {
        c.rx[c.rx_n++] = *p++;
        if (!c.synced) {
            if (c.rx_n == 2) {
                c.synced = c.rx[0] == 0x55 && c.rx[1] == 0x55;
                c.rx_n = 0;
                ack(true);
            }
        } else if (c.rx[0] == 0 || c.rx[0] == 0xCC) {
            c.rx_n = 0; // an acknowledgement
        } else if (c.rx_n == c.rx[0]) {
            c.rx_n = 0;
            frame(c.rx, c.rx[0]);
        }
    }
}

static size_t p_read(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    (void)ctx;
    if (!c.n_out) {
        c.clock += ms;
        return 0;
    }
    const size_t n = max < c.n_out ? max : c.n_out;
    memcpy(p, c.out, n);
    c.n_out -= n;
    memmove(c.out, c.out + n, c.n_out);
    return n;
}

static void p_reset(void *ctx, bool boot)
{
    (void)ctx;
    c.resets++;
    // The pin leads there only when the settings say so, or without any.
    static const uint8_t PIN[] = {0xC5, 0x08, 0xFE, 0xC5}, NONE[] = {255, 255, 255, 255};
    c.on = !memcmp(c.mem + CCFG, NONE, 4) || (boot && !memcmp(c.mem + CCFG, PIN, 4));
    c.synced = false;
    c.rx_n = c.n_out = 0;
}

static uint32_t p_now(void *ctx)
{
    (void)ctx;
    return c.clock;
}

static void p_log(void *ctx, char level, const char *tag, const char *msg)
{
    (void)ctx;
    if (getenv("VERBOSE")) {
        printf("%c %s: %s\n", level, tag, msg);
    }
}

static const zb_port_t PORT = {.write = p_write, .read = p_read, .reset = p_reset, .now_ms = p_now, .log = p_log};

// ---- A file -----------------------------------------------------------------------------

static uint8_t want[FLASH];
static char *hex;
static size_t hex_n;

static void line(uint8_t type, uint16_t at, const uint8_t *d, uint8_t n)
{
    uint8_t sum = (uint8_t)(n + (at >> 8) + at + type);
    hex_n += (size_t)snprintf(hex + hex_n, 16, ":%02X%04X%02X", n, at, type);
    for (uint8_t i = 0; i < n; i++) {
        hex_n += (size_t)snprintf(hex + hex_n, 16, "%02X", d[i]);
        sum = (uint8_t)(sum + d[i]);
    }
    hex_n += (size_t)snprintf(hex + hex_n, 16, "%02X\r\n", (uint8_t)-sum);
}

static void data(uint32_t from, uint32_t to, uint8_t step, bool linear)
{
    uint32_t base = ~0u;
    for (uint32_t at = from; at < to;) {
        if (at >> 16 != base) {
            base = at >> 16;
            const uint8_t b[2] = {linear ? 0 : (uint8_t)(base << 4), linear ? (uint8_t)base : 0};
            line(linear ? 4 : 2, 0, b, 2);
        }
        uint32_t n = to - at < step ? to - at : step;
        n = (at & 0xFFFF) + n > 0x10000 ? 0x10000 - (at & 0xFFFF) : n;
        line(0, (uint16_t)at, want + at, (uint8_t)n);
        at += n;
    }
}

// Like the published files: code with a line of an odd length, a gap, and
// the settings with a bootloader pin this board doesn't have.
static void file(void)
{
    hex = hex ? hex : malloc(2 * 1024 * 1024);
    hex_n = 0;
    memset(want, 0xFF, sizeof(want));
    for (uint32_t i = 0; i < 0x2BAE5; i++) {
        want[i] = (uint8_t)(i * 31 + (i >> 8));
    }
    for (uint32_t i = 0x30000; i < 0x30101; i++) {
        want[i] = (uint8_t)i;
    }
    for (uint32_t i = 0x57FA8; i < FLASH; i++) {
        want[i] = (uint8_t)(i + 3);
    }
    static const uint8_t GENERIC[] = {0xC5, 0x0F, 0xFE, 0xC5};
    memcpy(want + CCFG, GENERIC, 4);
    data(0, 0x10000, 32, true);
    data(0x10000, 0x2BAE5, 16, false);
    data(0x30000, 0x30101, 32, true);
    data(0x57FA8, FLASH, 32, true);
    line(1, 0, NULL, 0);
    static const uint8_t OURS[] = {0xC5, 0x08, 0xFE, 0xC5};
    memcpy(want + CCFG, OURS, 4);
}

static zb_bsl_t b;

static const char *upload(size_t n, size_t piece)
{
    const char *why = zb_hex_check((const uint8_t *)hex, n, n < 310000 ? 310000 : n);
    why = why ? why : zb_bsl_begin(&b, &PORT);
    for (size_t at = 0; at < n && !why; at += piece) {
        why = zb_bsl_write(&b, (const uint8_t *)hex + at, n - at < piece ? n - at : piece);
    }
    const char *end = zb_bsl_end(&b);
    return why ? why : end;
}

static void chip(void)
{
    const uint32_t clock = c.clock;
    memset(&c, 0, sizeof(c));
    c.clock = clock;
    c.chip = 0x3202F000;
    memset(c.mem, 0x5A, sizeof(c.mem));
    static const uint8_t OURS[] = {0xC5, 0x08, 0xFE, 0xC5};
    memcpy(c.mem + CCFG, OURS, 4);
}

int main(void)
{
    file();
    CHECK(!zb_hex_check((const uint8_t *)hex, 16, hex_n));
    CHECK_STR(zb_hex_check((const uint8_t *)hex, 16, 4000), "not_radio_firmware");
    static const uint8_t GBL[16] = {0xEB, 0x17, 0xA6, 0x03, 8};
    CHECK_STR(zb_hex_check(GBL, 16, 400000), "not_radio_firmware");
    CHECK_STR(zb_hex_check((const uint8_t *)":02000001", 9, 400000), "not_radio_firmware");

    // It arrives whole, whatever the pieces, and the pin is put right.
    static const size_t PIECES[] = {1024, 1, 7, 100000};
    for (int i = 0; i < 4; i++) {
        chip();
        CHECK(upload(hex_n, PIECES[i]) == NULL);
        CHECK(!memcmp(c.mem, want, FLASH) && c.erases == 1 && !c.rewrites && !c.on);
    }

    // A line that loses a little.
    chip();
    c.lose_ack = 41;
    c.garble = 57;
    c.fail_write = 101;
    CHECK(upload(hex_n, 1024) == NULL);
    CHECK(!memcmp(c.mem, want, FLASH) && !c.rewrites);

    // Cut off, without its settings, or damaged: the chip is left empty, so
    // that its bootloader answers, and the next try works.
    for (int i = 0; i < 4; i++) {
        chip();
        size_t n = hex_n;
        const char keep = hex[200000];
        if (i == 0) {
            n = 200000;
        } else if (i == 1) {
            n = hex_n - 400;
        } else if (i == 2) {
            hex[200000] = keep == '1' ? '2' : '1';
        } else {
            c.wrong_crc = 1;
        }
        CHECK_STR(upload(n, 1024), i == 3 ? "radio_refused" : "not_radio_firmware");
        hex[200000] = keep;
        c.wrong_crc = 0;
        CHECK(c.mem[0] == 0xFF && c.mem[CCFG] == 0xFF);
        CHECK(upload(hex_n, 1024) == NULL && !memcmp(c.mem, want, FLASH));
    }
    chip();
    CHECK(!zb_bsl_begin(&b, &PORT));
    zb_bsl_write(&b, (const uint8_t *)hex, 5000);
    zb_bsl_cancel(&b);
    CHECK(c.mem[0] == 0xFF);

    // Addresses that go back, or beyond the flash.
    chip();
    hex_n = 0;
    data(0x1000, 0x1100, 32, true);
    data(0x0800, 0x0900, 32, true);
    CHECK_STR(upload(hex_n, 100), "not_radio_firmware");
    chip();
    hex_n = 0;
    static const uint8_t HIGH[2] = {0, 6};
    line(4, 0, HIGH, 2);
    line(0, 0, HIGH, 2);
    CHECK_STR(upload(hex_n, 100), "not_radio_firmware");

    // Another chip isn't touched; one that says nothing neither.
    file();
    chip();
    c.chip = 0x12345678;
    CHECK_STR(zb_bsl_begin(&b, &PORT), "no_bootloader");
    CHECK(!c.erases && c.mem[0] == 0x5A);
    chip();
    c.dead = true;
    CHECK_STR(zb_bsl_begin(&b, &PORT), "no_bootloader");
    CHECK(c.mem[0] == 0x5A);
    free(hex);
    return report("test_zb_bsl");
}
