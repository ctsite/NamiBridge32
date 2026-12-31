// SPDX-License-Identifier: GPL-3.0-or-later

#include "relay.h"

#include <ctype.h>
#include <string.h>
#include <strings.h>

#include "zb_buf.h"

// ---- Written ------------------------------------------------------------------------

static const uint8_t NOBODY[RELAY_NONCE];

zb_wr_t relay_begin(uint8_t *out, uint8_t type, const uint8_t *session, uint32_t counter)
{
    zb_wr_t w = zb_wr(out, RELAY_PACKET - RELAY_SIGN);
    zb_w8(&w, 'Z');
    zb_w8(&w, 'R');
    zb_w8(&w, RELAY_VERSION);
    zb_w8(&w, type);
    zb_wn(&w, session, RELAY_NONCE);
    zb_w32(&w, counter);
    return w;
}

size_t relay_sign(zb_wr_t *w, const relay_to_t *to)
{
    uint8_t mac[RELAY_MAC];
    if (w->bad || !to->hmac(to->key, w->p, w->len, mac)) {
        return 0;
    }
    memcpy(w->p + w->len, mac, RELAY_SIGN);
    return w->len + RELAY_SIGN;
}

size_t relay_hello(uint8_t out[RELAY_PACKET], const relay_to_t *to, const uint8_t mine[RELAY_NONCE])
{
    zb_wr_t w = relay_begin(out, RELAY_HELLO, NOBODY, 0);
    zb_wn(&w, mine, RELAY_NONCE);
    return relay_sign(&w, to);
}

size_t relay_ping(uint8_t out[RELAY_PACKET], const relay_to_t *to)
{
    zb_wr_t w = relay_begin(out, RELAY_PING, to->session, to->counter);
    return relay_sign(&w, to);
}

size_t relay_got_it(uint8_t out[RELAY_PACKET], const relay_to_t *to, uint32_t counter)
{
    zb_wr_t w = relay_begin(out, RELAY_GOT_IT, to->session, to->counter);
    zb_w32(&w, counter);
    return relay_sign(&w, to);
}

size_t relay_list(uint8_t out[RELAY_PACKET], const relay_to_t *to, uint8_t from)
{
    zb_wr_t w = relay_begin(out, RELAY_LIST, to->session, to->counter);
    zb_w8(&w, from);
    return relay_sign(&w, to);
}

size_t relay_send(uint8_t out[RELAY_PACKET], const relay_to_t *to, const relay_send_t *m)
{
    if (!m->len || m->len > ZB_RELAY_MAX) {
        return 0;
    }
    zb_wr_t w = relay_begin(out, RELAY_SEND, to->session, to->counter);
    zb_w16(&w, m->ms);
    zb_wn(&w, m->dev, 8);
    zb_w16(&w, m->profile);
    zb_w16(&w, m->cluster);
    zb_w8(&w, m->ep);
    zb_wn(&w, m->data, m->len);
    return relay_sign(&w, to);
}

// ---- Read ----------------------------------------------------------------------------

static relay_state_t state(zb_rd_t *r)
{
    relay_state_t s = {0};
    zb_bytes(r, s.ieee, 8);
    s.node = zb_u16(r);
    s.online = zb_u8(r) == 1;
    s.dbm = (int8_t)zb_u8(r);
    s.silent_s = zb_u16(r);
    return s;
}

static bool body(zb_rd_t *r, relay_packet_t *o)
{
    switch (o->type) {
    case RELAY_WELCOME:
        zb_bytes(r, o->welcome.nonce, RELAY_NONCE);
        o->welcome.state = state(r);
        return true;
    case RELAY_PONG:
        o->of = zb_u32(r);
        o->pong = state(r);
        return true;
    case RELAY_RESULT:
        o->of = zb_u32(r);
        o->result.is = zb_u8(r);
        o->result.lqi = zb_u8(r);
        return o->result.is <= RELAY_FORGOTTEN;
    case RELAY_HEARD_ONE:
        o->heard.ago_ms = zb_u32(r);
        o->heard.node = zb_u16(r);
        zb_bytes(r, o->heard.ieee, 8);
        o->heard.profile = zb_u16(r);
        o->heard.cluster = zb_u16(r);
        o->heard.ep = zb_u8(r);
        o->heard.lqi = zb_u8(r);
        o->heard.len = (uint8_t)zb_left(r); // at most 256 - 32
        o->heard.data = zb_take(r, o->heard.len);
        return o->heard.len && o->heard.len <= RELAY_HEARD;
    case RELAY_NEIGHBORS:
        o->of = zb_u32(r);
        o->near.all = zb_u8(r);
        o->near.from = zb_u8(r);
        while (zb_left(r) && o->near.n < RELAY_NEAR) {
            o->near.one[o->near.n].node = zb_u16(r);
            zb_bytes(r, o->near.one[o->near.n].ieee, 8);
            o->near.one[o->near.n].lqi = zb_u8(r);
            o->near.one[o->near.n].is = zb_u8(r);
            o->near.n++;
        }
        return true;
    case RELAY_NO_LINK:
        o->no_link.why = zb_u8(r);
        zb_bytes(r, o->no_link.ieee, 8);
        return true;
    case RELAY_UNKNOWN:
        o->of = zb_u32(r);
        return true;
    default:
        return false;
    }
}

const uint8_t *relay_session(const uint8_t *p, size_t len)
{
    return len >= RELAY_HEAD && p[0] == 'Z' && p[1] == 'R' ? p + 4 : NULL;
}

bool relay_read(const uint8_t *p, size_t len, const uint8_t key[RELAY_KEY], relay_hmac_t hmac, relay_packet_t *out)
{
    if (len < RELAY_HEAD || len > RELAY_PACKET || p[0] != 'Z' || p[1] != 'R' || p[2] != RELAY_VERSION) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->type = p[3];
    if (out->type != RELAY_NO_LINK) {
        uint8_t mac[RELAY_MAC], wrong = 0;
        if (len < RELAY_HEAD + RELAY_SIGN || !hmac(key, p, len - RELAY_SIGN, mac)) {
            return false;
        }
        len -= RELAY_SIGN;
        for (int i = 0; i < RELAY_SIGN; i++) {
            wrong |= mac[i] ^ p[len + i];
        }
        if (wrong) {
            return false;
        }
    }
    zb_rd_t r = zb_rd(p, len);
    zb_take(&r, 4);
    zb_bytes(&r, out->session, RELAY_NONCE);
    out->counter = zb_u32(&r);
    // What a later router says behind its state is skipped.
    const bool more = out->type == RELAY_WELCOME || out->type == RELAY_PONG;
    return body(&r, out) && !r.bad && (more || !zb_left(&r));
}

// ---- Its address ------------------------------------------------------------------------

bool relay_host_valid(const char *host)
{
    const size_t n = strlen(host);
    for (size_t i = 0; i < n; i++) {
        if (!isalnum((unsigned char)host[i]) && !(host[i] == '-' && i && i + 1 < n)) {
            return false;
        }
    }
    return n && n < RELAY_HOST;
}

static void put_name(zb_wr_t *w, const char *label)
{
    zb_w8(w, (uint8_t)strlen(label));
    zb_wn(w, (const uint8_t *)label, (uint8_t)strlen(label));
}

static void put_be(zb_wr_t *w, uint16_t v)
{
    zb_w8(w, (uint8_t)(v >> 8));
    zb_w8(w, (uint8_t)v);
}

size_t relay_question(uint8_t *out, size_t size, const char *host, uint16_t id)
{
    if (!relay_host_valid(host)) {
        return 0;
    }
    zb_wr_t w = zb_wr(out, (uint16_t)size);
    put_be(&w, id);
    put_be(&w, 0);
    put_be(&w, 1); // question
    put_be(&w, 0);
    put_be(&w, 0);
    put_be(&w, 0);
    put_name(&w, host);
    put_name(&w, "local");
    zb_w8(&w, 0);
    put_be(&w, 1); // A
    put_be(&w, 0x8001); // IN, and the answer to us alone
    return w.bad ? 0 : w.len;
}

// Reads a name at *at, which may go on elsewhere; whether it is <host>.local.
// *at is behind it then. *bad: it isn't one.
static bool named(const uint8_t *p, size_t len, size_t *at, const char *host, bool *bad)
{
    const char *want[] = {host, "local", ""};
    size_t i = *at;
    int label = 0, jumps = 0;
    bool is = true, jumped = false;
    for (;;) {
        if (i >= len) {
            *bad = true;
            return false;
        }
        const uint8_t n = p[i];
        if ((n & 0xC0) == 0xC0) {
            if (i + 1 >= len || ++jumps > 8) {
                *bad = true;
                return false;
            }
            if (!jumped) {
                *at = i + 2;
            }
            jumped = true;
            i = (size_t)(n & 0x3F) << 8 | p[i + 1];
            continue;
        }
        if (n > 63 || i + 1 + n > len) {
            *bad = true;
            return false;
        }
        const char *w = label < 3 ? want[label] : NULL;
        is = is && w && strlen(w) == n && !strncasecmp(w, (const char *)p + i + 1, n);
        i += 1u + n;
        if (!n) {
            if (!jumped) {
                *at = i;
            }
            return is && label == 2;
        }
        label++;
    }
}

bool relay_address(const uint8_t *p, size_t len, const char *host, uint32_t *ip)
{
    if (len < 12 || !(p[2] & 0x80)) {
        return false;
    }
    const int questions = p[4] << 8 | p[5], records = (p[6] << 8 | p[7]) + (p[8] << 8 | p[9]) + (p[10] << 8 | p[11]);
    size_t at = 12;
    bool bad = false;
    for (int i = 0; i < questions && !bad; i++) {
        named(p, len, &at, host, &bad);
        at += 4;
    }
    for (int i = 0; i < records && !bad; i++) {
        const bool it = named(p, len, &at, host, &bad);
        if (bad || at + 10 > len) {
            return false;
        }
        const uint8_t *r = p + at;
        const size_t n = (size_t)r[8] << 8 | r[9];
        at += 10;
        if (at + n > len) {
            return false;
        }
        if (it && r[0] == 0 && r[1] == 1 && (r[2] & 0x7F) == 0 && r[3] == 1 && n == 4) {
            *ip = (uint32_t)p[at] << 24 | (uint32_t)p[at + 1] << 16 | (uint32_t)p[at + 2] << 8 | p[at + 3];
            return *ip != 0;
        }
        at += n;
    }
    return false;
}
