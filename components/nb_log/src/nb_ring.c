// SPDX-License-Identifier: GPL-3.0-or-later
//
// Each line is a record:
//
//   u16 len | u8 level | u8 tag_len | u32 seq | u32 uptime_s | u32 epoch |
//   tag bytes | message bytes | u16 len
//
// Records may wrap around the end of the buffer. The trailing length lets
// readers walk backwards from the newest line.

#include "nb_ring.h"

#include <string.h>

#define HDR_LEN 16
#define FTR_LEN 2

static size_t put(nb_ring_t *r, size_t off, const void *src, size_t n)
{
    const uint8_t *p = src;
    size_t first = r->size - off < n ? r->size - off : n;
    memcpy(r->buf + off, p, first);
    memcpy(r->buf, p + first, n - first);
    return (off + n) % r->size;
}

static void get(const nb_ring_t *r, size_t off, void *dst, size_t n)
{
    uint8_t *p = dst;
    off %= r->size;
    size_t first = r->size - off < n ? r->size - off : n;
    memcpy(p, r->buf + off, first);
    memcpy(p + first, r->buf, n - first);
}

static uint16_t len_at(const nb_ring_t *r, size_t off)
{
    uint16_t v;
    get(r, off, &v, sizeof(v));
    return v;
}

size_t nb_utf8_cut(const char *s, size_t len, size_t max)
{
    if (len <= max) {
        return len;
    }
    size_t n = max;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) {
        n--;
    }
    return n;
}

void nb_ring_add(nb_ring_t *r, char level, uint32_t uptime_s, uint32_t epoch, const char *tag, size_t tag_len,
                 const char *msg, size_t msg_len)
{
    size_t all = HDR_LEN + tag_len + msg_len + FTR_LEN;
    if (!r->buf || tag_len > 0xFF || all > 0xFFFF || all > r->size) {
        return;
    }
    while (r->used + all > r->size) {
        uint16_t old = len_at(r, r->tail);
        r->tail = (r->tail + old) % r->size;
        r->used -= old;
        r->count--;
    }
    uint8_t hdr[HDR_LEN];
    uint16_t len = (uint16_t)all;
    uint32_t seq = r->seq + 1;
    memcpy(hdr, &len, 2);
    hdr[2] = (uint8_t)level;
    hdr[3] = (uint8_t)tag_len;
    memcpy(hdr + 4, &seq, 4);
    memcpy(hdr + 8, &uptime_s, 4);
    memcpy(hdr + 12, &epoch, 4);
    size_t off = put(r, r->head, hdr, HDR_LEN);
    off = put(r, off, tag, tag_len);
    off = put(r, off, msg, msg_len);
    r->head = put(r, off, &len, 2);
    r->used += all;
    r->count++;
    r->seq = seq;
}

bool nb_ring_next(const nb_ring_t *r, uint32_t after, nb_log_line_t *line, char *text, size_t text_len)
{
    // Beyond the newest is a number from before a restart: from the beginning.
    after = after > r->seq ? 0 : after;
    if (!r->buf || !r->count || after >= r->seq || text_len < 2) {
        return false;
    }
    const uint32_t oldest = r->seq - r->count + 1;
    uint32_t from_tail = after < oldest ? 0 : after + 1 - oldest;
    size_t off;
    if (from_tail <= r->count / 2) {
        off = r->tail;
        while (from_tail--) {
            off = (off + len_at(r, off)) % r->size;
        }
    } else {
        off = r->head;
        for (uint32_t i = from_tail; i < r->count; i++) {
            off = (off + r->size - len_at(r, off + r->size - FTR_LEN)) % r->size;
        }
    }
    uint8_t hdr[HDR_LEN];
    uint16_t len;
    uint32_t epoch;
    get(r, off, hdr, HDR_LEN);
    memcpy(&len, hdr, 2);
    size_t tag_len = hdr[3], msg_len = len - HDR_LEN - FTR_LEN - tag_len, at = off + HDR_LEN + tag_len;
    line->level = (char)hdr[2];
    memcpy(&line->seq, hdr + 4, 4);
    memcpy(&line->uptime_s, hdr + 8, 4);
    memcpy(&epoch, hdr + 12, 4);
    line->epoch = epoch;
    // text = tag \0 msg \0
    tag_len = tag_len > text_len - 2 ? text_len - 2 : tag_len;
    msg_len = msg_len > text_len - 2 - tag_len ? text_len - 2 - tag_len : msg_len;
    get(r, off + HDR_LEN, text, tag_len);
    text[tag_len] = '\0';
    get(r, at, text + tag_len + 1, msg_len);
    text[tag_len + 1 + msg_len] = '\0';
    for (size_t i = 0; i < tag_len + 1 + msg_len; i++) {
        if (i != tag_len && ((unsigned char)text[i] < ' ' || text[i] == 0x7F)) {
            text[i] = ' ';
        }
    }
    line->tag = text;
    line->msg = text + tag_len + 1;
    return true;
}

void nb_ring_move(nb_ring_t *r, uint8_t *buf, size_t size)
{
    if (!buf || !r->buf || r->used > size) {
        r->used = r->count = 0;
    } else {
        get(r, r->tail, buf, r->used);
    }
    r->buf = buf;
    r->size = buf ? size : 0;
    r->tail = 0;
    r->head = size && buf ? r->used % size : 0;
}
