// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading and building little-endian frames. Reading past the end gives
// zeros and sets bad; so does writing past the capacity, and a frame that is
// bad is never sent or trusted.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    const uint8_t *p;
    uint16_t len, pos;
    bool bad;
} zb_rd_t;

static inline zb_rd_t zb_rd(const uint8_t *p, size_t n)
{
    return (zb_rd_t){.p = p, .len = (uint16_t)n};
}
static inline uint16_t zb_left(const zb_rd_t *r)
{
    return (uint16_t)(r->len - r->pos);
}
static inline uint8_t zb_u8(zb_rd_t *r)
{
    if (r->pos >= r->len) {
        r->bad = true;
        return 0;
    }
    return r->p[r->pos++];
}
static inline uint16_t zb_u16(zb_rd_t *r)
{
    uint16_t v = zb_u8(r);
    return (uint16_t)(v | (uint16_t)zb_u8(r) << 8);
}
static inline uint32_t zb_u32(zb_rd_t *r)
{
    uint32_t v = zb_u16(r);
    return v | (uint32_t)zb_u16(r) << 16;
}
static inline void zb_bytes(zb_rd_t *r, uint8_t *out, size_t n)
{
    while (n--) {
        *out++ = zb_u8(r);
    }
}
// n bytes in place, or NULL (and bad) when fewer are left.
static inline const uint8_t *zb_take(zb_rd_t *r, size_t n)
{
    if (n > zb_left(r)) {
        r->bad = true;
        return NULL;
    }
    const uint8_t *p = r->p + r->pos;
    r->pos = (uint16_t)(r->pos + n);
    return p;
}

typedef struct {
    uint8_t *p;
    uint16_t cap, len;
    bool bad;
} zb_wr_t;

static inline zb_wr_t zb_wr(uint8_t *p, size_t cap)
{
    return (zb_wr_t){.p = p, .cap = (uint16_t)cap};
}
static inline void zb_w8(zb_wr_t *w, uint8_t v)
{
    if (w->len >= w->cap) {
        w->bad = true;
        return;
    }
    w->p[w->len++] = v;
}
static inline void zb_w16(zb_wr_t *w, uint16_t v)
{
    zb_w8(w, (uint8_t)v);
    zb_w8(w, (uint8_t)(v >> 8));
}
static inline void zb_w32(zb_wr_t *w, uint32_t v)
{
    zb_w16(w, (uint16_t)v);
    zb_w16(w, (uint16_t)(v >> 16));
}
static inline void zb_wn(zb_wr_t *w, const uint8_t *p, size_t n)
{
    while (n--) {
        zb_w8(w, *p++);
    }
}
static inline void zb_wfill(zb_wr_t *w, uint8_t v, size_t n)
{
    while (n--) {
        zb_w8(w, v);
    }
}
