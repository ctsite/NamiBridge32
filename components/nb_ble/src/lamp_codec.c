// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ported from NicoIIT/ha-ble-adv, codecs/fanlamp.py and codecs/utils.py
// (MIT; the notice is in THIRD_PARTY_NOTICES.md).
//
// V1 and VI1 carry the same 14 bytes: command, id and index (2), arg0, arg1,
// arg2, counter, param, seed ^ id bits 16-23, seed, seed (2, BE), CRC (2, BE).
// V1 adds a second CRC, VI1 0xAA; both are then bit-reversed and whitened.
// V2 and V3 carry 22: variant (3), counter, device type (2), id (4), index,
// command, 0, param, arg0, arg1, arg2, signature (2), 0, seed (2), whitened
// with a table, then a CRC (2). V3 signs with AES, V2 has zeros there.

#include "nb_features.h"
#ifdef USE_BLUETOOTH_LAMPS

#include "lamp_codec.h"

#include <math.h>
#include <string.h>

enum { CMD_ON = 0x10, CMD_OFF = 0x11, CMD_LEVELS = 0x21, CMD_RGB = 0x22, CMD_NIGHT = 0x23, CMD_PAIR = 0x28, CMD_ALL_OFF = 0x6F };

#define PAIR_ARG 0x81           // the app's own; other brands have others
#define DEVICE 0x0100
#define SEED_V2 0x573F          // the app never changes it
#define TX_MAX 125
#define PLAIN_V1 14
#define PLAIN_V2 22

typedef struct {
    uint8_t cmd, param, arg[3];
} cmd_t;

// What stands before the coded part, and the length of that part. V1's is
// FanLampEncoderV1's prefix, already reversed and whitened.
static const struct {
    uint8_t head[11], n_head, n_body;
} FORM[LAMP_KINDS] = {
    [LAMP_V3] = {{0xF0, 0x08}, 2, 24},
    [LAMP_V2] = {{0xF0, 0x08}, 2, 24},
    [LAMP_V1] = {{0x77, 0xF8, 0xB6, 0x5F, 0x2B, 0x5E, 0x00, 0xFC, 0x31, 0x51}, 10, 16},
    [LAMP_VI1] = {{0xF9, 0x08, 0x49, 0x13, 0xF0, 0x69, 0x25, 0x4E, 0x31, 0x51, 0xBA}, 11, 15},
};

static const uint8_t SBOX[256] = {
    0x63, 0x7C, 0x77, 0x7B, 0xF2, 0x6B, 0x6F, 0xC5, 0x30, 0x01, 0x67, 0x2B, 0xFE, 0xD7, 0xAB, 0x76,
    0xCA, 0x82, 0xC9, 0x7D, 0xFA, 0x59, 0x47, 0xF0, 0xAD, 0xD4, 0xA2, 0xAF, 0x9C, 0xA4, 0x72, 0xC0,
    0xB7, 0xFD, 0x93, 0x26, 0x36, 0x3F, 0xF7, 0xCC, 0x34, 0xA5, 0xE5, 0xF1, 0x71, 0xD8, 0x31, 0x15,
    0x04, 0xC7, 0x23, 0xC3, 0x18, 0x96, 0x05, 0x9A, 0x07, 0x12, 0x80, 0xE2, 0xEB, 0x27, 0xB2, 0x75,
    0x09, 0x83, 0x2C, 0x1A, 0x1B, 0x6E, 0x5A, 0xA0, 0x52, 0x3B, 0xD6, 0xB3, 0x29, 0xE3, 0x2F, 0x84,
    0x53, 0xD1, 0x00, 0xED, 0x20, 0xFC, 0xB1, 0x5B, 0x6A, 0xCB, 0xBE, 0x39, 0x4A, 0x4C, 0x58, 0xCF,
    0xD0, 0xEF, 0xAA, 0xFB, 0x43, 0x4D, 0x33, 0x85, 0x45, 0xF9, 0x02, 0x7F, 0x50, 0x3C, 0x9F, 0xA8,
    0x51, 0xA3, 0x40, 0x8F, 0x92, 0x9D, 0x38, 0xF5, 0xBC, 0xB6, 0xDA, 0x21, 0x10, 0xFF, 0xF3, 0xD2,
    0xCD, 0x0C, 0x13, 0xEC, 0x5F, 0x97, 0x44, 0x17, 0xC4, 0xA7, 0x7E, 0x3D, 0x64, 0x5D, 0x19, 0x73,
    0x60, 0x81, 0x4F, 0xDC, 0x22, 0x2A, 0x90, 0x88, 0x46, 0xEE, 0xB8, 0x14, 0xDE, 0x5E, 0x0B, 0xDB,
    0xE0, 0x32, 0x3A, 0x0A, 0x49, 0x06, 0x24, 0x5C, 0xC2, 0xD3, 0xAC, 0x62, 0x91, 0x95, 0xE4, 0x79,
    0xE7, 0xC8, 0x37, 0x6D, 0x8D, 0xD5, 0x4E, 0xA9, 0x6C, 0x56, 0xF4, 0xEA, 0x65, 0x7A, 0xAE, 0x08,
    0xBA, 0x78, 0x25, 0x2E, 0x1C, 0xA6, 0xB4, 0xC6, 0xE8, 0xDD, 0x74, 0x1F, 0x4B, 0xBD, 0x8B, 0x8A,
    0x70, 0x3E, 0xB5, 0x66, 0x48, 0x03, 0xF6, 0x0E, 0x61, 0x35, 0x57, 0xB9, 0x86, 0xC1, 0x1D, 0x9E,
    0xE1, 0xF8, 0x98, 0x11, 0x69, 0xD9, 0x8E, 0x94, 0x9B, 0x1E, 0x87, 0xE9, 0xCE, 0x55, 0x28, 0xDF,
    0x8C, 0xA1, 0x89, 0x0D, 0xBF, 0xE6, 0x42, 0x68, 0x41, 0x99, 0x2D, 0x0F, 0xB0, 0x54, 0xBB, 0x16,
};

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static void put16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint16_t get16be(const uint8_t *p)
{
    return (uint16_t)(p[0] << 8 | p[1]);
}

static uint16_t crc16(const uint8_t *p, size_t n, uint32_t crc)
{
    crc &= 0xFFFF;
    while (n--) {
        crc ^= (uint32_t)*p++ << 8;
        for (int i = 0; i < 8; i++) {
            crc = crc & 0x8000 ? (crc << 1 ^ 0x1021) & 0xFFFF : crc << 1;
        }
    }
    return (uint16_t)crc;
}

// Its own inverse, as is the next one.
static void whiten(uint8_t *p, size_t n, unsigned r)
{
    for (; n--; p++) {
        for (int bit = 0; bit < 8; bit++) {
            r <<= 1;
            if (r & 0x80) {
                r = (r ^ 0x11) & 0x7F;
                *p ^= (uint8_t)(1u << bit);
            }
        }
    }
}

static void reverse(uint8_t *p, size_t n)
{
    for (; n--; p++) {
        uint8_t r = 0;
        for (int bit = 0; bit < 8; bit++) {
            r = (uint8_t)(r << 1 | (*p >> bit & 1));
        }
        *p = r;
    }
}

// ---- V1 and VI1 -------------------------------------------------------------------

#define CRC2 0xA5BE             // of the readable prefix 98 43 AF 0B 46

static uint8_t v1_arg2(const cmd_t *c)
{
    return c->cmd == CMD_PAIR ? PAIR_ARG : c->cmd == CMD_RGB ? c->arg[2] : 0;
}

static void v1_write(uint8_t *b, const lamp_sender_t *f, const cmd_t *c)
{
    // A new seed for each command; the copies of one stay alike.
    uint32_t h = (f->id * 31u + f->tx) * 31u + (uint32_t)(c->cmd << 16 | c->arg[0] << 8 | c->arg[1]);
    h = (h ^ h >> 16) * 0x45D9F3Bu;
    const uint8_t seed = (uint8_t)(1 + (h ^ h >> 16) % 0xFF);
    const bool pair = c->cmd == CMD_PAIR;
    b[0] = c->cmd;
    put16(b + 1, (f->id & 0xF0FF) | (uint32_t)(f->index & 0x0F) << 8);
    b[3] = pair ? (uint8_t)f->id : c->arg[0];
    b[4] = pair ? (uint8_t)(f->id >> 8 & 0xF0) : c->arg[1];
    b[5] = v1_arg2(c);
    b[6] = f->tx;
    b[7] = c->param;
    b[8] = seed ^ (uint8_t)(f->id >> 16);
    b[9] = seed;
    put16be(b + 10, seed);
    put16be(b + 12, crc16(b, 12, seed ^ 0xFFFF));
    size_t n = PLAIN_V1;
    if (f->kind == LAMP_V1) {
        put16be(b + n, crc16(b, n, CRC2));
        n += 2;
    } else {
        b[n++] = 0xAA;
    }
    reverse(b, n);
    whiten(b, n, f->kind == LAMP_V1 ? 0x0C : 0x2B);
}

static bool v1_read(uint8_t *b, lamp_sender_t *f, cmd_t *c)
{
    const size_t n = FORM[f->kind].n_body;
    whiten(b, n, f->kind == LAMP_V1 ? 0x0C : 0x2B);
    reverse(b, n);
    if (f->kind == LAMP_V1 ? crc16(b, PLAIN_V1, CRC2) != get16be(b + PLAIN_V1) : b[PLAIN_V1] != 0xAA) {
        return false;
    }
    const uint16_t seed = get16be(b + 10), gi = get16(b + 1);
    *c = (cmd_t){.cmd = b[0], .param = b[7], .arg = {b[3], b[4], b[5]}};
    if (crc16(b, 12, seed ^ 0xFFFFu) != get16be(b + 12) || v1_arg2(c) != b[5] || b[9] != (uint8_t)seed) {
        return false;
    }
    f->index = gi >> 8 & 0x0F;
    f->id = (gi & 0xF0FF) | (uint32_t)((uint8_t)seed ^ b[8]) << 16;
    f->tx = b[6];
    return c->cmd != CMD_PAIR || (b[3] == (uint8_t)f->id && b[4] == (uint8_t)(f->id >> 8 & 0xF0));
}

// ---- V2 and V3 ------------------------------------------------------------------------

static uint8_t twice(uint8_t x)
{
    return (uint8_t)(x << 1 ^ (x & 0x80 ? 0x1B : 0));
}

// One block of AES-128, its key schedule made as it goes.
static void aes128(uint8_t k[16], uint8_t s[16])
{
    uint8_t t[16], rcon = 1;
    for (int round = 0;; round++) {
        for (int i = 0; i < 16; i++) {
            s[i] ^= k[i];
        }
        if (round == 10) {
            return;
        }
        for (int c = 0; c < 4; c++) {
            for (int r = 0; r < 4; r++) {
                t[4 * c + r] = SBOX[s[4 * ((c + r) % 4) + r]];
            }
        }
        for (int c = 0; c < 4 && round < 9; c++) {
            uint8_t *a = t + 4 * c;
            const uint8_t x = a[0] ^ a[1] ^ a[2] ^ a[3], first = a[0];
            for (int r = 0; r < 4; r++) {
                a[r] ^= x ^ twice(a[r] ^ (r < 3 ? a[r + 1] : first));
            }
        }
        memcpy(s, t, 16);
        for (int i = 0; i < 4; i++) {
            k[i] ^= SBOX[k[12 + (i + 1) % 4]] ^ (i ? 0 : rcon);
        }
        for (int i = 4; i < 16; i++) {
            k[i] ^= k[i - 4];
        }
        rcon = twice(rcon);
    }
}

// Over bytes 1 to 16.
static uint16_t v3_sign(const uint8_t *b, uint16_t seed)
{
    uint8_t key[16] = {(uint8_t)seed, (uint8_t)(seed >> 8), b[3]}, s[16];
    memcpy(key + 3, SBOX + 0xF3, 13);
    memcpy(s, b + 1, 16);
    aes128(key, s);
    const uint16_t sign = get16(s);
    return sign ? sign : 0xFFFF;
}

static void v2_whiten(uint8_t *b, uint16_t seed)
{
    for (int i = 0; i < PLAIN_V2 - 4; i++) {
        b[2 + i] ^= SBOX[(b[1] & 3) << 6 | 0x20 | ((seed + i + 9) & 0x1F)] ^ (uint8_t)seed;
    }
}

static void v2_write(uint8_t *b, const lamp_sender_t *f, const cmd_t *c)
{
    // The variant differs by app and phone; these are Zhi Guang PRO's on an
    // iPhone, and ha-ble-adv's for V2.
    const bool sign = f->kind == LAMP_V3;
    memset(b, 0, PLAIN_V2);
    b[0] = sign ? 0x20 : 0x10;
    b[1] = sign ? 0x82 : 0x80;
    b[3] = f->tx;
    put16(b + 4, DEVICE);
    put16(b + 6, f->id);
    put16(b + 8, f->id >> 16);
    b[10] = f->index;
    b[11] = c->cmd;
    b[13] = c->param;
    memcpy(b + 14, c->arg, 3);
    put16(b + 17, sign ? v3_sign(b, SEED_V2) : 0);
    put16(b + 20, SEED_V2);
    v2_whiten(b, SEED_V2);
    put16(b + PLAIN_V2, crc16(b, PLAIN_V2, SEED_V2 ^ 0xFFFF));
}

static bool v2_read(uint8_t *b, lamp_sender_t *f, cmd_t *c)
{
    const uint16_t seed = get16(b + 20);
    if (crc16(b, PLAIN_V2, seed ^ 0xFFFFu) != get16(b + PLAIN_V2)) {
        return false;
    }
    v2_whiten(b, seed);
    const uint16_t sign = get16(b + 17);
    if (get16(b + 4) != DEVICE || (sign && sign != v3_sign(b, seed))) {
        return false;
    }
    f->kind = sign ? LAMP_V3 : LAMP_V2;
    f->tx = b[3];
    f->id = get16(b + 6) | (uint32_t)get16(b + 8) << 16;
    f->index = b[10];
    *c = (cmd_t){.cmd = b[11], .param = b[13], .arg = {b[14], b[15], b[16]}};
    return true;
}

// ---- Both --------------------------------------------------------------------------------

size_t lamp_encode(uint8_t out[LAMP_ADV_MAX], const lamp_sender_t *from, const lamp_light_t *light)
{
    static const uint8_t CMD[] = {0, CMD_PAIR, CMD_ON, CMD_OFF, CMD_LEVELS, CMD_NIGHT};
    const bool v1 = from->kind == LAMP_V1 || from->kind == LAMP_VI1;
    if (from->kind >= LAMP_KINDS || light->op == LAMP_NONE || light->op > LAMP_NIGHT) {
        return 0;
    }
    cmd_t c = {.cmd = CMD[light->op]};
    if (light->op == LAMP_LEVELS) {
        c.arg[v1 ? 0 : 1] = light->cold;
        c.arg[v1 ? 1 : 2] = light->warm;
    }
    const uint8_t n_head = FORM[from->kind].n_head, n = n_head + FORM[from->kind].n_body;
    const uint8_t lead[5] = {2, 0x01, 0x19, (uint8_t)(n + 1), 0x03};
    memcpy(out, lead, 5);
    memcpy(out + 5, FORM[from->kind].head, n_head);
    (v1 ? v1_write : v2_write)(out + 5 + n_head, from, &c);
    return 5u + n;
}

static void meaning(const lamp_sender_t *f, const cmd_t *c, lamp_light_t *l)
{
    const bool v1 = f->kind == LAMP_V1 || f->kind == LAMP_VI1;
    const uint8_t mode = v1 ? c->param : c->arg[0];
    *l = (lamp_light_t){0};
    switch (c->cmd) {
    case CMD_ON:
        l->op = LAMP_ON;
        break;
    case CMD_OFF:
    case CMD_ALL_OFF:
        l->op = LAMP_OFF;
        break;
    case CMD_NIGHT:
        l->op = LAMP_NIGHT;
        break;
    case CMD_PAIR:
        l->op = LAMP_PAIR;
        break;
    case CMD_LEVELS: // the other modes are steps
        if (mode <= 2 || mode == 0x40) {
            *l = (lamp_light_t){.op = LAMP_LEVELS, .cold = c->arg[v1 ? 0 : 1], .warm = c->arg[v1 ? 1 : 2]};
        }
        break;
    default:
        break;
    }
}

bool lamp_decode(const uint8_t *adv, size_t len, lamp_sender_t *from, lamp_light_t *light)
{
    for (size_t at = 0; at + 1 < len; at += 1u + adv[at]) {
        const size_t n = adv[at] ? adv[at] - 1u : 0;
        if (at + 1 + adv[at] > len) {
            return false;
        }
        for (uint8_t k = LAMP_V2; k < LAMP_KINDS; k++) { // V3 has V2's form
            const uint8_t n_head = FORM[k].n_head, n_body = FORM[k].n_body;
            if (n != (size_t)n_head + n_body || memcmp(adv + at + 2, FORM[k].head, n_head)) {
                continue;
            }
            uint8_t b[24];
            cmd_t c;
            memcpy(b, adv + at + 2 + n_head, n_body);
            *from = (lamp_sender_t){.kind = k};
            if ((k == LAMP_V2 ? v2_read : v1_read)(b, from, &c)) {
                meaning(from, &c, light);
                return true;
            }
        }
    }
    return false;
}

bool lamp_same(const lamp_sender_t *a, const lamp_sender_t *b)
{
    const uint32_t mask = a->kind >= LAMP_V1 ? 0x00FFF0FF : 0xFFFFFFFF;
    return a->kind == b->kind && a->index == b->index && !((a->id ^ b->id) & mask);
}

// Both channels are full in the middle of the range; towards either end one
// of them fades (ha-ble-adv's CTLightEntity).
#define COLDEST 6500.0f
#define WARMEST 2700.0f

void lamp_levels(lamp_light_t *out, uint8_t dimmer, uint16_t ct)
{
    const float full = 255.0f * (float)dimmer / 254.0f, k = 1e6f / (float)(ct ? ct : 1);
    const float f = fminf(1, fmaxf(0, (k - WARMEST) / (COLDEST - WARMEST)));
    *out = (lamp_light_t){.op = LAMP_LEVELS, .cold = (uint8_t)lroundf(fminf(1, 2 * f) * full),
                          .warm = (uint8_t)lroundf(fminf(1, 2 - 2 * f) * full)};
}

void lamp_from_levels(const lamp_light_t *in, uint8_t *dimmer, uint16_t *ct)
{
    const float cold = in->cold, warm = in->warm, hi = fmaxf(cold, warm);
    const float f = !hi ? 0.5f : cold < warm ? cold / warm / 2 : 1 - warm / cold / 2;
    *dimmer = (uint8_t)lroundf(hi * 254.0f / 255.0f);
    *ct = (uint16_t)lroundf(1e6f / (WARMEST + f * (COLDEST - WARMEST)));
}

#endif // USE_BLUETOOTH_LAMPS
