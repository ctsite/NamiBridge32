// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_ZIGBEE_ZNP

#include "zb_bsl.h"

#include <string.h>

#define TAG "bsl"
#define ACK 0xCC
#define NAK 0x33
#define OK 0x40

#define FLASH 0x58000u
#define CCFG 0x57FD8u           // its bootloader word, little-endian
#define CHIP_ID 0x3202F000u     // CC2652P; what the board's maker uses

#define TRIES 3

enum { C_PING = 0x20, C_DOWNLOAD = 0x21, C_STATUS = 0x23, C_DATA = 0x24, C_CRC32 = 0x27, C_CHIP = 0x28, C_ERASE = 0x2C };

// Enabled, entered while DIO 8 is low, also from ROM code: the pin the
// Zigbee Bridge Pro has there (Tasmota's flasher asks for the same word).
static const uint8_t PIN[4] = {0xC5, 0x08, 0xFE, 0xC5};

// ---- The bootloader's protocol -----------------------------------------------------

static bool byte_in(zb_bsl_t *b, uint8_t *c, uint32_t ms)
{
    const uint32_t from = b->port->now_ms(b->port->ctx);
    do {
        if (b->port->read(b->port->ctx, c, 1, 10)) {
            return true;
        }
    } while (b->port->now_ms(b->port->ctx) - from < ms);
    return false;
}

static bool acknowledged(zb_bsl_t *b, uint32_t ms)
{
    uint8_t c;
    while (byte_in(b, &c, ms)) {
        if (c == ACK || c == NAK) {
            return c == ACK;
        }
    }
    return false;
}

static void command(zb_bsl_t *b, uint8_t cmd, const uint8_t *d, uint8_t n)
{
    uint8_t f[3 + ZB_BSL_BLOCK];
    f[0] = (uint8_t)(n + 3);
    f[1] = f[2] = cmd;
    for (uint8_t i = 0; i < n; i++) {
        f[3 + i] = d[i];
        f[1] = (uint8_t)(f[1] + d[i]);
    }
    b->port->write(b->port->ctx, f, (size_t)n + 3);
}

// Sends a command whose answer has n bytes; false: none, or a damaged one.
static bool ask(zb_bsl_t *b, uint8_t cmd, const uint8_t *d, uint8_t len, uint8_t *out, uint8_t n, uint32_t ms)
{
    command(b, cmd, d, len);
    if (!acknowledged(b, ms)) {
        return false;
    }
    uint8_t size = 0, sum = 0, got = 0;
    while (!size) { // zeros come first
        if (!byte_in(b, &size, ms)) {
            return false;
        }
    }
    if (size != n + 2 || !byte_in(b, &sum, ms)) {
        return false;
    }
    for (uint8_t i = 0; i < n; i++) {
        if (!byte_in(b, &out[i], ms)) {
            return false;
        }
        got = (uint8_t)(got + out[i]);
    }
    static const uint8_t YES[] = {0, ACK};
    b->port->write(b->port->ctx, YES, sizeof(YES));
    return got == sum;
}

static uint8_t status(zb_bsl_t *b)
{
    uint8_t st = 0;
    for (int i = 0; i < TRIES; i++) {
        if (ask(b, C_STATUS, NULL, 0, &st, 1, 500)) {
            return st;
        }
    }
    return 0;
}

static void be32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        p[i] = (uint8_t)(v >> (24 - 8 * i));
    }
}

// ---- Writing ------------------------------------------------------------------------

static void crc(zb_bsl_t *b, uint32_t at, const uint8_t *d, uint32_t n)
{
    // What was skipped stays erased.
    for (uint32_t i = b->crc_to; i < at + n; i++) {
        b->crc ^= i < at ? 0xFF : d[i - at];
        for (int k = 0; k < 8; k++) {
            b->crc = b->crc & 1 ? b->crc >> 1 ^ 0xEDB88320u : b->crc >> 1;
        }
    }
    b->crc_to = at + n;
}

static void flush(zb_bsl_t *b)
{
    if (!b->block_any || b->why) {
        return;
    }
    b->block_any = false;
    if (b->block_at <= CCFG && b->block_at + ZB_BSL_BLOCK >= CCFG + sizeof(PIN)) {
        memcpy(b->block + (CCFG - b->block_at), PIN, sizeof(PIN));
        b->settings = true;
    }
    crc(b, b->block_at, b->block, ZB_BSL_BLOCK);
    uint8_t where[8];
    be32(where, b->block_at);
    be32(where + 4, ZB_BSL_BLOCK);
    for (int i = 0; i < TRIES; i++) {
        command(b, C_DOWNLOAD, where, sizeof(where));
        if (!acknowledged(b, 500) || status(b) != OK) {
            continue;
        }
        command(b, C_DATA, b->block, ZB_BSL_BLOCK);
        // Lost on the way or refused: the same bytes once more do no harm.
        if (acknowledged(b, 1000) && status(b) == OK) {
            b->written += ZB_BSL_BLOCK;
            return;
        }
    }
    zb_logf(b->port, 'E', TAG, "The radio doesn't take what goes to 0x%05X", (unsigned)b->block_at);
    b->why = "radio_refused";
}

static void put(zb_bsl_t *b, uint32_t at, const uint8_t *d, uint8_t n)
{
    // Upwards only, as the files are: what was written can't be written again.
    if (at < b->end || at + n > FLASH) {
        b->why = "not_radio_firmware";
        return;
    }
    b->end = at + n;
    for (uint8_t i = 0; i < n; i++, at++) {
        const uint32_t block = at - at % ZB_BSL_BLOCK;
        if (b->block_any && b->block_at != block) {
            flush(b);
        }
        if (!b->block_any) {
            memset(b->block, 0xFF, sizeof(b->block));
            b->block_at = block;
            b->block_any = true;
        }
        b->block[at - block] = d[i];
    }
}

static void line_done(zb_bsl_t *b)
{
    const uint16_t n = b->nibbles / 2;
    uint8_t sum = 0;
    for (uint16_t i = 0; i < n; i++) {
        sum = (uint8_t)(sum + b->rec[i]);
    }
    const uint8_t len = b->rec[0], type = b->rec[3];
    if (b->nibbles % 2 || n < 5 || n != len + 5u || sum) {
        b->why = "not_radio_firmware";
        return;
    }
    const uint32_t at = (uint32_t)b->rec[1] << 8 | b->rec[2], v = (uint32_t)b->rec[4] << 8 | b->rec[5];
    if (type == 0) {
        put(b, b->base + at, b->rec + 4, len);
    } else if (type == 1) {
        b->last = true;
    } else if (type == 2 && len == 2) {
        b->base = v << 4;
    } else if (type == 4 && len == 2) {
        b->base = v << 16;
    } else if (type != 3 && type != 5) { // those two say where to start
        b->why = "not_radio_firmware";
    }
}

static int digit(uint8_t c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// ---- The interface --------------------------------------------------------------------

const char *zb_hex_check(const uint8_t *head, size_t n, size_t total)
{
    // A line with a type that comes first, and a size only firmware has.
    bool ok = n >= 9 && head[0] == ':' && total > 300 * 1024 && total < 1200 * 1024;
    for (size_t i = 1; ok && i < 9; i++) {
        ok = digit(head[i]) >= 0;
    }
    return ok && head[7] == '0' && strchr("024", head[8]) ? NULL : "not_radio_firmware";
}

const char *zb_bsl_begin(zb_bsl_t *b, const zb_port_t *port)
{
    memset(b, 0, sizeof(*b));
    b->port = port;
    b->crc = 0xFFFFFFFFu;
    bool there = false;
    for (int i = 0; i < TRIES && !there; i++) {
        static const uint8_t SYNC[] = {0x55, 0x55};
        port->reset(port->ctx, true);
        port->write(port->ctx, SYNC, sizeof(SYNC));
        there = acknowledged(b, 500);
    }
    uint8_t id[4];
    for (int i = 0; i < TRIES && there; i++) {
        if (ask(b, C_CHIP, NULL, 0, id, 4, 500)) {
            break;
        }
        there = i + 1 < TRIES;
    }
    if (!there) {
        return b->why = "no_bootloader";
    }
    const uint32_t chip = (uint32_t)id[0] << 24 | (uint32_t)id[1] << 16 | (uint32_t)id[2] << 8 | id[3];
    zb_logf(port, 'I', TAG, "Bootloader of chip 0x%08X", (unsigned)chip);
    if (chip != CHIP_ID) {
        return b->why = "no_bootloader";
    }
    command(b, C_ERASE, NULL, 0);
    if (!acknowledged(b, 10000) || status(b) != OK) {
        zb_logf(port, 'E', TAG, "The radio's memory can't be erased");
        return b->why = "radio_refused";
    }
    return NULL;
}

const char *zb_bsl_write(zb_bsl_t *b, const uint8_t *data, size_t n)
{
    for (; n && !b->why; data++, n--) {
        const uint8_t c = *data;
        const int v = digit(c);
        if (c == ':' && !b->line && !b->last) {
            b->line = true;
            b->nibbles = 0;
        } else if (b->line && v >= 0 && b->nibbles < 2 * sizeof(b->rec)) {
            uint8_t *p = &b->rec[b->nibbles / 2];
            *p = b->nibbles++ % 2 ? (uint8_t)(*p | v) : (uint8_t)(v << 4);
        } else if (c == '\r' || c == '\n') {
            if (b->line) {
                b->line = false;
                line_done(b);
            }
        } else if (!b->last) {
            b->why = "not_radio_firmware";
        }
    }
    return b->why;
}

const char *zb_bsl_end(zb_bsl_t *b)
{
    if (b->line && !b->why) { // no line end after the last line
        b->line = false;
        line_done(b);
    }
    flush(b);
    if (!b->why && (!b->last || !b->settings)) {
        b->why = "not_radio_firmware";
    }
    if (!b->why) {
        uint8_t d[12] = {0}, got[4] = {0}, want[4];
        be32(d + 4, b->crc_to);
        be32(want, ~b->crc);
        for (int i = 0; i < TRIES && !ask(b, C_CRC32, d, sizeof(d), got, 4, 3000); i++) {
        }
        if (memcmp(got, want, 4)) {
            zb_logf(b->port, 'E', TAG, "The radio holds something else than it was given");
            b->why = "radio_refused";
        }
    }
    if (b->why) {
        // Half of a firmware must not start: without its settings the chip
        // stays in its bootloader.
        command(b, C_ERASE, NULL, 0);
        acknowledged(b, 10000);
        return b->why;
    }
    zb_logf(b->port, 'I', TAG, "%u bytes written and compared", (unsigned)b->written);
    b->port->reset(b->port->ctx, false);
    return NULL;
}

void zb_bsl_cancel(zb_bsl_t *b)
{
    if (!b->why) {
        b->why = "upload_failed";
    }
    zb_bsl_end(b);
}

#endif // USE_ZIGBEE_ZNP
