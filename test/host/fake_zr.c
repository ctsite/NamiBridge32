// SPDX-License-Identifier: GPL-3.0-or-later

#include "fake_zr.h"

#include <stdlib.h>
#include <string.h>

#include "nb_web_pbkdf2.h"
#include "zb_buf.h"

enum { HELLO = 1, PING, SEND, GOT_IT, LIST, WELCOME = 0x81, PONG, RESULT, HEARD, NEIGHBORS, NO_LINK = 0x8E, UNKNOWN };
enum { WORKING, DELIVERED, UNDELIVERED, NOT_NEAR, OFFLINE, EXPIRED, REFUSED, BUSY, FORGOTTEN };

fake_zr_t zr;
uint32_t zr_clock;

typedef struct {
    bool on;
    uint8_t mine[8], bridge[8];
    uint32_t in, out, heard, seen, ip, at; // heard: counted apart from all else it says
    uint16_t port;
} session_t;

static struct state {
    session_t open, offered;
    struct {
        uint32_t counter, at;
        uint8_t result, tag;
    } job[8];
    struct {
        bool used;
        uint32_t at, next, counter;
        uint16_t node, profile, cluster;
        uint8_t ieee[8], ep, len, tries, data[100];
    } heard[6];
    uint32_t looked;            // when no packet was left to be read: one may have been waiting since
    uint8_t tag;
} s;

void zr_swap(int i)
{
    static struct {
        fake_zr_t zr;
        struct state s;
    } kept[4];
    static int now;
    kept[now].zr = zr;
    kept[now].s = s;
    now = i;
    zr = kept[now].zr;
    s = kept[now].s;
}

void zr_restart(void)
{
    memset(&s, 0, sizeof(s));
    s.looked = zr_clock;
    zr.restarts++;
}

static void mac_of(const uint8_t *p, size_t n, uint8_t out[32])
{
    nb_hmac_t *h = nb_hmac_sha256_new(zr.key, sizeof(zr.key));
    nb_hmac_sha256_run(h, p, n, out);
    nb_hmac_sha256_free(h);
}

static zb_wr_t begin(uint8_t *b, uint8_t type, const uint8_t *session, uint32_t counter)
{
    zb_wr_t w = zb_wr(b, 256);
    zb_wn(&w, (const uint8_t *)"ZR\1", 3);
    zb_w8(&w, type);
    zb_wn(&w, session, 8);
    zb_w32(&w, counter);
    return w;
}

static void finish(zb_wr_t *w, uint32_t ip, uint16_t port, bool sign)
{
    uint8_t mac[32];
    if (sign) {
        mac_of(w->p, w->len, mac);
        zb_wn(w, mac, 16);
    }
    zr_write(ip, port, w->p, w->len);
}

static void state(zb_wr_t *w)
{
    zb_wn(w, zr.ieee, 8);
    zb_w16(w, 0xCAFE);
    zb_w8(w, zr.online);
    zb_w8(w, (uint8_t)-61);
    zb_w16(w, zr.silent_s);
}

static void result(uint32_t counter, uint8_t is)
{
    uint8_t b[256];
    zb_wr_t w = begin(b, RESULT, s.open.bridge, ++s.open.out);
    zb_w32(&w, counter);
    zb_w8(&w, is);
    zb_w8(&w, 200);
    finish(&w, s.open.ip, s.open.port, true);
}

static void hand_over(int i)
{
    uint8_t b[256];
    if (!s.heard[i].counter) {
        s.heard[i].counter = ++s.open.heard;
    }
    zb_wr_t w = begin(b, HEARD, s.open.bridge, s.heard[i].counter);
    zb_w32(&w, zr_clock - s.heard[i].at);
    zb_w16(&w, s.heard[i].node);
    zb_wn(&w, s.heard[i].ieee, 8);
    zb_w16(&w, s.heard[i].profile);
    zb_w16(&w, s.heard[i].cluster);
    zb_w8(&w, s.heard[i].ep);
    zb_w8(&w, 180);
    zb_wn(&w, s.heard[i].data, s.heard[i].len);
    finish(&w, s.open.ip, s.open.port, true);
    s.heard[i].next = zr_clock + (250u << (s.heard[i].tries < 5 ? s.heard[i].tries : 5));
    s.heard[i].tries++;
}

static bool linked(void)
{
    return s.open.on && zr_clock - s.open.at < 180000;
}

void zr_heard(const uint8_t ieee[8], uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    if (!zr.has_key || zr.off) {
        return;
    }
    if (s.heard[5].used) {
        memmove(&s.heard[0], &s.heard[1], 5 * sizeof(s.heard[0]));
        s.heard[5].used = false;
    }
    int i = 0;
    while (s.heard[i].used) {
        i++;
    }
    memset(&s.heard[i], 0, sizeof(s.heard[i]));
    s.heard[i].used = true;
    s.heard[i].at = s.heard[i].next = zr_clock;
    s.heard[i].node = node;
    s.heard[i].profile = profile;
    s.heard[i].cluster = cluster;
    s.heard[i].ep = ep;
    s.heard[i].len = len;
    memcpy(s.heard[i].ieee, ieee, 8);
    memcpy(s.heard[i].data, data, len);
}

static void drop(int i)
{
    memmove(&s.heard[i], &s.heard[i + 1], (size_t)(5 - i) * sizeof(s.heard[0]));
    s.heard[5].used = false;
}

static void on_send(uint32_t counter, bool fresh, zb_rd_t r)
{
    const uint16_t ms = zb_u16(&r);
    uint8_t dev[8];
    zb_bytes(&r, dev, 8);
    const uint16_t profile = zb_u16(&r), cluster = zb_u16(&r);
    const uint8_t ep = zb_u8(&r), len = (uint8_t)zb_left(&r);
    zr.sends++;
    int out = 0, k = -1;
    for (int i = 0; i < 8; i++) {
        if (s.job[i].counter == counter) {
            result(counter, s.job[i].result);
            return;
        }
        const bool working = s.job[i].counter && s.job[i].result == WORKING;
        out += working;
        k = !working && (k < 0 || s.job[i].counter < s.job[k].counter) ? i : k;
    }
    if (!fresh) {
        result(counter, FORGOTTEN);
        return;
    }
    s.job[k].counter = counter;
    s.job[k].at = zr_clock;
    s.job[k].tag = ++s.tag;
    s.job[k].result = WORKING;
    uint8_t is = out >= 4 ? BUSY : cluster == 0x0101 ? REFUSED : !zr.online ? OFFLINE : ms <= zr_clock - s.looked ? EXPIRED : WORKING;
    zr.expired += is == EXPIRED;
    is = is == WORKING && !zr_near(dev) ? NOT_NEAR : is;
    if (is != WORKING) {
        s.job[k].result = is;
        result(counter, is);
        return;
    }
    zr_air(dev, profile, cluster, ep, zb_take(&r, len), len, s.tag);
}

void zr_sent(uint8_t tag, bool delivered)
{
    for (int i = 0; i < 8; i++) {
        if (s.job[i].counter && s.job[i].result == WORKING && s.job[i].tag == tag) {
            s.job[i].result = delivered ? DELIVERED : UNDELIVERED;
            result(s.job[i].counter, s.job[i].result);
        }
    }
}

void zr_packet(const uint8_t *p, size_t n, uint32_t ip, uint16_t port)
{
    uint8_t mac[32], b[256];
    if (n < 32 || n > 256 || memcmp(p, "ZR\1", 3)) {
        return;
    }
    const uint8_t type = p[3];
    const bool ready = zr.has_key && !zr.off;
    mac_of(p, n - 16, mac);
    if (!ready || memcmp(mac, p + n - 16, 16)) {
        if (type == HELLO && n == 40) {
            zb_wr_t w = begin(b, NO_LINK, p + 16, 0);
            zb_w8(&w, zr.off ? 1 : !zr.has_key ? 2 : 3);
            zb_wn(&w, zr.ieee, 8);
            finish(&w, ip, port, false);
        }
        return;
    }
    zb_rd_t r = zb_rd(p + 4, n - 20);
    uint8_t to[8];
    zb_bytes(&r, to, 8);
    const uint32_t counter = zb_u32(&r);
    if (type == HELLO) {
        zr.hellos++;
        if (!s.offered.on || memcmp(s.offered.bridge, p + 16, 8)) {
            memset(&s.offered, 0, sizeof(s.offered));
            s.offered.on = true;
            memcpy(s.offered.bridge, p + 16, 8);
            for (int i = 0; i < 8; i++) {
                s.offered.mine[i] = (uint8_t)rand();
            }
        }
        zb_wr_t w = begin(b, WELCOME, p + 16, 0);
        zb_wn(&w, s.offered.mine, 8);
        state(&w);
        finish(&w, ip, port, true);
        return;
    }
    if (s.offered.on && !memcmp(s.offered.mine, to, 8)) {
        s.open = s.offered;
        s.offered.on = false;
        memset(s.job, 0, sizeof(s.job));
        for (int i = 0; i < 6; i++) {
            s.heard[i].counter = s.heard[i].tries = 0;
            s.heard[i].next = zr_clock;
        }
        zr.sessions++;
    }
    if (!s.open.on || memcmp(s.open.mine, to, 8)) {
        zb_wr_t w = begin(b, UNKNOWN, to, 0);
        zb_w32(&w, counter);
        finish(&w, ip, port, true);
        return;
    }
    bool fresh = counter > s.open.in;
    if (fresh) {
        s.open.seen = counter - s.open.in < 32 ? s.open.seen << (counter - s.open.in) | 1 : 1;
        s.open.in = counter;
        s.open.ip = ip;
        s.open.port = port;
        s.open.at = zr_clock;
    } else if (s.open.in - counter < 32 && !(s.open.seen >> (s.open.in - counter) & 1)) {
        s.open.seen |= 1u << (s.open.in - counter);
        fresh = true;
    }
    if (type == SEND) {
        on_send(counter, fresh, r);
    } else if (type == PING) {
        zr.pings++;
        zb_wr_t w = begin(b, PONG, s.open.bridge, ++s.open.out);
        zb_w32(&w, counter);
        state(&w);
        finish(&w, ip, port, true);
    } else if (type == GOT_IT) {
        const uint32_t which = zb_u32(&r);
        for (int i = 0; i < 6; i++) {
            if (s.heard[i].used && s.heard[i].counter && s.heard[i].counter == which) {
                drop(i);
                break;
            }
        }
    }
}

void zr_loop(void)
{
    s.looked = zr_clock;
    for (int i = 0; i < 8; i++) {
        if (s.job[i].counter && s.job[i].result == WORKING && zr_clock - s.job[i].at > 8000) {
            s.job[i].result = UNDELIVERED;
            result(s.job[i].counter, UNDELIVERED);
        }
    }
    while (s.heard[0].used && zr_clock - s.heard[0].at >= 60000) {
        drop(0);
    }
    for (int i = 0; i < 6 && linked(); i++) {
        if (s.heard[i].used && (int32_t)(zr_clock - s.heard[i].next) >= 0) {
            hand_over(i);
        }
    }
}
