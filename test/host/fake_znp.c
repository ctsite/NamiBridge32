// SPDX-License-Identifier: GPL-3.0-or-later

#include "fake_znp.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_znp_t znp;

#define ITEMS 64
#define LATER 128

typedef struct {
    bool used;
    uint32_t key;               // item, or 0x80000000 | table << 16 | entry
    uint16_t len;
    uint8_t d[260];
} item_t;

typedef struct {
    uint32_t due;
    uint16_t id;
    uint8_t n, d[250];
    int what;                   // 0: say it, 1: booted, 2: runs
} later_t;

static struct {
    item_t nv[ITEMS];
    uint8_t out[32768];
    uint32_t head, used;
    uint8_t rx[300];
    size_t rx_n;
    later_t later[LATER];
    int n_later;
    bool booting, zdo_all;
    uint32_t mask;
    uint32_t rnd;
} m;

static uint8_t rnd(void)
{
    m.rnd = m.rnd * 1664525u + 1013904223u;
    return (uint8_t)(m.rnd >> 16);
}

// ---- NV memory ------------------------------------------------------------------------

#define EX(table, entry) (0x80000000u | (uint32_t)(table) << 16 | (entry))

static item_t *item(uint32_t key)
{
    for (int i = 0; i < ITEMS; i++) {
        if (m.nv[i].used && m.nv[i].key == key) {
            return &m.nv[i];
        }
    }
    return NULL;
}

static item_t *make(uint32_t key, const void *p, size_t n)
{
    item_t *it = item(key);
    for (int i = 0; i < ITEMS && !it; i++) {
        it = m.nv[i].used ? NULL : &m.nv[i];
    }
    assert(it && n <= sizeof(it->d));
    it->used = true;
    it->key = key;
    it->len = (uint16_t)n;
    if (p) {
        memcpy(it->d, p, n);
    } else {
        memset(it->d, 0xFF, n);
    }
    return it;
}

static void forget(uint32_t key)
{
    item_t *it = item(key);
    if (it) {
        it->used = false;
    }
}

bool znp_nv_has(uint16_t id)
{
    return item(id) != NULL;
}

bool znp_link(int i, zb_link_key_t *out)
{
    const item_t *it = item(EX(4, i)), *seed = item(0x0101), *a = item(EX(1, i));
    memset(out, 0, sizeof(*out));
    if (!it || !seed || !a || it->len != 20 || a->len != 12 || !zb_ieee_set(it->d + 8)) {
        return false;
    }
    memcpy(out->ieee, it->d + 8, 8);
    for (int k = 0; k < 16; k++) {
        out->key[k] = seed->d[(k + it->d[18]) % 16] ^ it->d[8 + k % 8];
    }
    out->tx = (uint32_t)it->d[0] | (uint32_t)it->d[1] << 8 | (uint32_t)it->d[2] << 16 | (uint32_t)it->d[3] << 24;
    out->rx = (uint32_t)it->d[4] | (uint32_t)it->d[5] << 8 | (uint32_t)it->d[6] << 16 | (uint32_t)it->d[7] << 24;
    out->node = (uint16_t)(a->d[2] | a->d[3] << 8);
    return a->d[0] == 2 && !memcmp(a->d + 4, out->ieee, 8);
}

// ---- What it says -----------------------------------------------------------------------

static void out_byte(uint8_t b)
{
    assert(m.used < sizeof(m.out));
    m.out[(m.head + m.used++) % sizeof(m.out)] = b;
}

static void frame(uint16_t id, const uint8_t *d, uint8_t n)
{
    uint8_t sum = (uint8_t)(n ^ id >> 8 ^ id);
    out_byte(0xFE);
    out_byte(n);
    out_byte((uint8_t)(id >> 8));
    out_byte((uint8_t)id);
    for (uint8_t i = 0; i < n; i++) {
        out_byte(d[i]);
        sum ^= d[i];
    }
    out_byte(sum);
}

static void later(uint32_t ms, int what, uint16_t id, const uint8_t *d, uint8_t n)
{
    assert(m.n_later < LATER);
    later_t *l = &m.later[m.n_later++];
    l->due = znp.clock + ms;
    l->what = what;
    l->id = id;
    l->n = n;
    if (n) {
        memcpy(l->d, d, n);
    }
}

void znp_say(uint32_t ms, uint16_t id, const uint8_t *data, uint8_t n)
{
    later(ms, 0, id, data, n);
}

void znp_noise(const uint8_t *p, size_t n)
{
    while (n--) {
        out_byte(*p++);
    }
}

static void status(uint16_t id, uint8_t st)
{
    frame(id | 0x4000, &st, 1);
}

// ---- Starting ----------------------------------------------------------------------------

static void reboot(void)
{
    m.n_later = 0;
    m.booting = true;
    m.zdo_all = false;
    m.mask = 0;
    znp.running = false;
    znp.endpoints = 0;
    znp.n_groups = 0;
    later(400, 1, 0, NULL, 0);
}

static void booted(void)
{
    m.booting = false;
    const item_t *opt = item(0x0003);
    if (opt && opt->d[0]) {
        // Network and settings go; the address and the items of whoever uses it don't.
        for (int i = 0; i < ITEMS; i++) {
            const uint32_t k = m.nv[i].key;
            m.nv[i].used &= k == 0x0001 || k == 0x0003 || k == 0x0060;
        }
    }
    if (!item(0x0001)) {
        make(0x0001, znp.hw_ieee, 8);
    }
    static const uint8_t zero[24];
    for (int i = 0; i < ZNP_LINKS; i++) {
        if (!item(EX(4, i))) {
            make(EX(4, i), zero, 20);
            make(EX(1, i), NULL, 12);
        }
    }
    for (int i = 0; i < 4; i++) {
        if (!item(EX(7, i))) {
            make(EX(7, i), zero, 12);
        }
    }
    if (!item(0x0101)) {
        uint8_t seed[16];
        for (int i = 0; i < 16; i++) {
            seed[i] = rnd();
        }
        make(0x0101, seed, 16);
    }
    const uint8_t d[] = {0, 2, znp.product, 2, 7, 1};
    out_byte(0); // the pin wakes up with a glitch
    frame(0x4180, d, sizeof(d));
}

static void run_network(void)
{
    const item_t *nib = item(0x0021), *key = item(0x003A);
    if (!nib) {
        // Forms one, away from what it hears.
        const item_t *pan = item(0x0083), *ext = item(0x002D), *k = item(0x0062);
        uint8_t n[116] = {0}, a[17] = {0}, sec[12] = {1};
        uint16_t p = pan ? (uint16_t)(pan->d[0] | pan->d[1] << 8) : 0xFFFF;
        p = p == znp.pan_on_air ? (uint16_t)(p + 1) : p;
        int ch = 11;
        while (ch < 27 && !(m.mask & 1u << ch)) {
            ch++;
        }
        if (ch == 27 || !k || !ext) {
            return;
        }
        znp.forms++;
        n[12] = 5;
        n[24] = (uint8_t)ch;
        n[36] = (uint8_t)p;
        n[37] = (uint8_t)(p >> 8);
        n[38] = 8;
        memcpy(n + 57, ext->d, 8);
        make(0x0021, n, sizeof(n));
        memcpy(a + 1, k->d, 16);
        make(0x003A, a, sizeof(a));
        make(0x003B, a, sizeof(a));
        memcpy(sec + 4, ext->d, 8);
        make(EX(7, 0), sec, 12);
        nib = item(0x0021);
        key = item(0x003A);
    }
    assert(nib->len == 116 && key && key->len == 17);
    zb_network_t *net = &znp.net;
    memset(net, 0, sizeof(*net));
    net->channel = nib->d[24];
    net->pan = (uint16_t)(nib->d[36] | nib->d[37] << 8);
    memcpy(net->ext_pan, nib->d + 57, 8);
    net->update_id = nib->d[114];
    net->key_seq = key->d[0];
    memcpy(net->key, key->d + 1, 16);
    memcpy(net->tc_key, item(0x0101)->d, 16);
    memcpy(net->ieee, item(0x0001)->d, 8);
    for (int i = 3; i >= 0; i--) {
        item_t *s = item(EX(7, i));
        static const uint8_t ANY[8] = {255, 255, 255, 255, 255, 255, 255, 255};
        if (s && (!memcmp(s->d + 4, net->ext_pan, 8) || (!memcmp(s->d + 4, ANY, 8) && !net->frame_counter))) {
            net->frame_counter = ((uint32_t)s->d[0] | (uint32_t)s->d[1] << 8 | (uint32_t)s->d[2] << 16 |
                                  (uint32_t)s->d[3] << 24) + 1000;
        }
    }
    znp.running = true;
    const uint8_t nine = 9;
    frame(0x45C0, &nine, 1);
}

// ---- What it is told ---------------------------------------------------------------------

static bool write_fails(void)
{
    znp.writes++;
    if (znp.crash_at_write && !--znp.crash_at_write) {
        reboot();
        return true;
    }
    return false;
}

static void zdo_answer(uint16_t cluster, const uint8_t *d, uint8_t n)
{
    uint8_t f[250] = {0, 0, 0, (uint8_t)cluster, (uint8_t)(cluster >> 8), 0, 0x55, 0, 0};
    memcpy(f + 9, d, n);
    if (m.zdo_all) {
        znp_say(5, 0x45FF, f, (uint8_t)(n + 9));
    }
}

static void lqi_answer(uint8_t from)
{
    // Three neighbours, two for each answer.
    uint8_t d[60] = {0, 3, from, (uint8_t)(from ? 1 : 2)};
    uint8_t *p = d + 4;
    for (int i = from; i < (from ? 3 : 2); i++, p += 22) {
        memset(p, 0, 22);
        p[8] = (uint8_t)(0x10 + i);
        p[16] = (uint8_t)(0x11 * (i + 1));
        p[17] = 0xA0;
        p[18] = i == 1 ? 0x12 : 0x25; // an end device, a child; a router
        p[21] = (uint8_t)(i == 1 ? 0 : 200 - i);
    }
    zdo_answer(0x8031, d, (uint8_t)(p - d));
}

static void command(uint16_t id, const uint8_t *d, uint8_t n)
{
    znp.commands++;
    zb_rd_t r = zb_rd(d, n);
    if (id == 0x4100) {
        znp.sw_resets++;
        reboot();
        return;
    }
    if (znp.silent || m.booting) {
        return;
    }
    uint8_t out[260];
    zb_wr_t w = zb_wr(out, 250);
    const uint16_t a = id >= 0x2130 && id <= 0x2134 ? (zb_u8(&r), zb_u16(&r)) : n >= 2 ? zb_u16(&r) : 0;
    const uint32_t key = id >= 0x2130 && id <= 0x2134 ? EX(a, zb_u16(&r)) : a;
    item_t *it = item(key);
    switch (id) {
    case 0x2101:
        zb_w16(&w, 0x0179);
        frame(0x6101, out, 2);
        return;
    case 0x2102: {
        const uint8_t v[] = {2, znp.product, 2, 7, 1};
        zb_wn(&w, v, 5);
        zb_w32(&w, znp.product ? 20250321 : 0);
        frame(0x6102, out, (uint8_t)w.len);
        return;
    }
    case 0x2104:
        frame(0x6104, item(0x0001)->d, 8);
        return;
    case 0x2113:
        zb_w16(&w, it ? it->len : 0);
        frame(0x6113, out, 2);
        return;
    case 0x2132:
        zb_w32(&w, it ? it->len : 0);
        frame(0x6132, out, 4);
        return;
    case 0x211C: {
        const uint16_t at = zb_u16(&r);
        if (!it || at >= it->len) {
            status(id, 2);
            return;
        }
        const uint8_t k = it->len - at > 200 ? 200 : (uint8_t)(it->len - at);
        zb_w8(&w, 0);
        zb_w8(&w, k);
        zb_wn(&w, it->d + at, k);
        frame(0x611C, out, (uint8_t)w.len);
        return;
    }
    case 0x2133: {
        const uint16_t at = zb_u16(&r);
        const uint8_t k = zb_u8(&r);
        if (!it || at + k > it->len) {
            status(id, 4);
            return;
        }
        zb_w8(&w, 0);
        zb_w8(&w, k);
        zb_wn(&w, it->d + at, k);
        frame(0x6133, out, (uint8_t)w.len);
        return;
    }
    case 0x2107: {
        const uint16_t len = zb_u16(&r);
        const uint8_t k = zb_u8(&r);
        const uint8_t *p = zb_take(&r, k);
        if (write_fails()) {
            return;
        }
        if (it || !p || zb_left(&r) || znp.deaf_nv) {
            status(id, znp.deaf_nv ? 0x0A : 0);
            return;
        }
        memcpy(make(key, NULL, len)->d, p, k);
        status(id, 9);
        return;
    }
    case 0x211D: {
        const uint16_t at = zb_u16(&r), k = zb_u16(&r);
        const uint8_t *p = zb_take(&r, k);
        if (write_fails()) {
            return;
        }
        if (!it || !p || zb_left(&r) || at + k > it->len || znp.deaf_nv) {
            status(id, 0x0A);
            return;
        }
        memcpy(it->d + at, p, k);
        status(id, 0);
        return;
    }
    case 0x2130: {
        const uint32_t len = zb_u32(&r);
        make(key, NULL, len);
        status(id, 0);
        return;
    }
    case 0x2134: {
        const uint16_t at = zb_u16(&r);
        const uint8_t k = zb_u8(&r);
        const uint8_t *p = zb_take(&r, k);
        if (write_fails()) {
            return;
        }
        if (!it || !p || zb_left(&r) || at + k > it->len) {
            status(id, 0x0A);
            return;
        }
        memcpy(it->d + at, p, k);
        status(id, 0);
        return;
    }
    case 0x2112:
        if (!it || zb_u16(&r) != it->len) {
            status(id, 0x0C);
            return;
        }
        forget(key);
        status(id, 0);
        return;
    case 0x2114:
        znp.power = (int8_t)d[0];
        status(id, 0);
        return;
    case 0x2F08: {
        r.pos = 1;
        const uint32_t mask = zb_u32(&r);
        m.mask = d[0] ? mask : m.mask;
        status(id, 0);
        return;
    }
    case 0x2F05:
        status(id, d[0] == 4 ? 0 : 1);
        later(1500, 2, 0, NULL, 0);
        return;
    case 0x2540:
        status(id, 0);
        later(900, 2, 0, NULL, 0);
        return;
    case 0x253E:
        m.zdo_all = a == 0xFFFF;
        status(id, 0);
        return;
    case 0x2400: {
        r.pos = 7;
        const uint8_t in = zb_u8(&r);
        zb_take(&r, 2u * in);
        const uint8_t o = zb_u8(&r);
        zb_take(&r, 2u * o);
        znp.bad_commands += r.bad || zb_left(&r);
        znp.endpoints++;
        status(id, 0);
        return;
    }
    case 0x254B:
        assert(znp.n_groups < 16);
        znp.groups[znp.n_groups++] = (uint16_t)(d[1] | d[2] << 8);
        znp.bad_commands += n != 4;
        status(id, 0);
        return;
    case 0x2536:
        znp.permit = d[3];
        znp.permit_to = (uint16_t)(d[1] | d[2] << 8);
        znp.bad_commands += n != 5;
        status(id, 0);
        return;
    case 0x2531:
        status(id, 0);
        lqi_answer(d[2]);
        return;
    case 0x2532: {
        static const uint8_t R[] = {0, 2, 0, 2, 0x33, 0xD3, 0x00, 0x22, 0xB2, 0x44, 0xD4, 0x03, 0x22, 0xB2};
        status(id, 0);
        zdo_answer(0x8032, R, sizeof(R));
        return;
    }
    case 0x2537: {
        uint8_t e[1 + 4 + 4 + 1 + 16] = {0, 0, 0xF8, 0xFF, 0x07, 0, 0, 0, 0, 16};
        for (int i = 0; i < 16; i++) {
            e[10 + i] = (uint8_t)(i * 10);
        }
        status(id, 0);
        zdo_answer(0x8038, e, sizeof(e));
        return;
    }
    case 0x2402: {
        zb_rd_t q = zb_rd(d, n);
        znp.last_mode = zb_u8(&q);
        znp.last.dst = zb_u16(&q);
        zb_take(&q, 6);
        znp.last.dst_ep = zb_u8(&q);
        zb_u16(&q);
        znp.last.src_ep = zb_u8(&q);
        znp.last.cluster = zb_u16(&q);
        const uint8_t trans = zb_u8(&q), options = zb_u8(&q);
        zb_u8(&q);
        const uint16_t len = zb_u16(&q);
        const uint8_t *p = zb_take(&q, len);
        if (!p || zb_left(&q) || !znp.running) {
            znp.bad_commands++;
            status(id, 2);
            return;
        }
        memcpy(znp.last_data, p, len);
        znp.last.len = (uint8_t)len;
        znp.sends++;
        status(id, 0);
        if (options & 0x10) {
            const uint8_t c[] = {(uint8_t)(znp.deliver ? 0 : 0xE9), znp.last.src_ep, trans};
            znp_say(30, 0x4480, c, 3);
        }
        return;
    }
    default: {
        const uint8_t e[] = {2, (uint8_t)(id >> 8), (uint8_t)id};
        frame(0x6000, e, 3);
        znp.bad_commands++;
    }
    }
}

// ---- The port ----------------------------------------------------------------------------

static void p_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    while (n--) {
        assert(m.rx_n < sizeof(m.rx));
        m.rx[m.rx_n++] = *p++;
        if (m.rx[0] != 0xFE) {
            m.rx_n = 0;
        } else if (m.rx_n >= 5 && m.rx_n == m.rx[1] + 5u) {
            uint8_t sum = 0;
            for (size_t i = 1; i < m.rx_n; i++) {
                sum ^= m.rx[i];
            }
            m.rx_n = 0;
            assert(!sum);
            command((uint16_t)(m.rx[2] << 8 | m.rx[3]), m.rx + 4, m.rx[1]);
        }
    }
}

static void due(void)
{
    for (int i = 0; i < m.n_later;) {
        if ((int32_t)(znp.clock - m.later[i].due) < 0) {
            i++;
            continue;
        }
        const later_t l = m.later[i];
        memmove(&m.later[i], &m.later[i + 1], sizeof(later_t) * (size_t)(--m.n_later - i));
        if (l.what == 1) {
            booted();
        } else if (l.what == 2) {
            run_network();
        } else {
            frame(l.id, l.d, l.n);
        }
        i = 0;
    }
}

static size_t p_read(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    (void)ctx;
    for (uint32_t i = 0;; i++) {
        if (!znp.silent) {
            due();
        }
        if (m.used || i >= ms) {
            break;
        }
        znp.clock++;
    }
    size_t n = 0;
    // A few bytes at a time, as they come from a UART.
    for (; n < max && n < 13 && m.used; n++, m.used--) {
        p[n] = m.out[m.head];
        m.head = (m.head + 1) % sizeof(m.out);
    }
    return n;
}

static void p_reset(void *ctx, bool boot)
{
    (void)ctx;
    (void)boot;
    znp.hw_resets++;
    m.used = 0;
    m.rx_n = 0;
    reboot();
}

static uint32_t p_now(void *ctx)
{
    (void)ctx;
    return znp.clock;
}

static void p_random(void *ctx, uint8_t *p, size_t n)
{
    (void)ctx;
    while (n--) {
        *p++ = rnd();
    }
}

static void p_log(void *ctx, char level, const char *tag, const char *msg)
{
    (void)ctx;
    if (getenv("VERBOSE")) {
        printf("%8u %c %s: %s\n", znp.clock, level, tag, msg);
    }
}

const zb_port_t *znp_port(void)
{
    static const zb_port_t P = {.write = p_write, .read = p_read, .reset = p_reset, .now_ms = p_now,
                                .random = p_random, .log = p_log};
    return &P;
}

void znp_new(void)
{
    const uint32_t clock = znp.clock;
    memset(&znp, 0, sizeof(znp));
    memset(&m, 0, sizeof(m));
    znp.clock = clock;
    znp.product = 1;
    znp.deliver = 1;
    m.rnd = 7;
    static const uint8_t ieee[8] = {0x5D, 1, 2, 3, 0, 0x4B, 0x12, 0};
    memcpy(znp.hw_ieee, ieee, 8);
}

void znp_crash(void)
{
    reboot();
}
