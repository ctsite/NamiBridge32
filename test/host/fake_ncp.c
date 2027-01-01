// SPDX-License-Identifier: GPL-3.0-or-later

#include "fake_ncp.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

fake_ncp_t ncp;
bool ncp_verbose;
const uint8_t ncp_eui[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0x00, 0x4B, 0x12, 0x00};

#define FRAMES 256

typedef struct {
    uint32_t due;
    uint16_t n;
    uint8_t d[260];
} frame_t;

static struct {
    uint8_t out[65536]; // bytes on their way to the host
    uint32_t out_head, out_used;
    uint8_t rx[600];
    size_t rx_len;
    bool rx_esc;
    bool up;            // the ASH session
    uint32_t boot_at;   // announces itself then; 0: not booting
    uint8_t rx_num, tx_num;
    bool waiting;       // a DATA frame is not acknowledged
    uint32_t sent_at;
    frame_t cur;
    frame_t replies[8];
    int n_replies;
    frame_t later[FRAMES]; // callbacks not yet due
    int n_later;
    struct {
        bool used;
        uint32_t until;
    } air[16];             // unicasts under way, for ncp.narrow
    uint8_t cb_seq;
    uint32_t rnd;
} m;

static uint32_t roll(void)
{
    m.rnd = m.rnd * 1664525u + 1013904223u;
    return m.rnd >> 8;
}

static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int i = 0; i < 8; i++) {
            c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1);
        }
    }
    return c;
}

static void out_byte(uint8_t b)
{
    assert(m.out_used < sizeof(m.out));
    m.out[(m.out_head + m.out_used++) % sizeof(m.out)] = b;
}

static void ash_send(uint8_t control, const uint8_t *p, size_t n)
{
    uint8_t f[300];
    f[0] = control;
    if (n) {
        memcpy(f + 1, p, n);
    }
    n++;
    uint16_t crc = crc16(f, n);
    f[n++] = (uint8_t)(crc >> 8);
    f[n++] = (uint8_t)crc;
    if (control != 0xC1 && (int)(roll() % 100) < ncp.lose_percent) {
        return;
    }
    if (control != 0xC1 && (int)(roll() % 100) < ncp.garble_percent) {
        f[roll() % n] ^= 0x04;
    }
    for (size_t i = 0; i < n; i++) {
        if (f[i] == 0x7E || f[i] == 0x7D || f[i] == 0x11 || f[i] == 0x13 || f[i] == 0x18 || f[i] == 0x1A) {
            out_byte(0x7D);
            out_byte(f[i] ^ 0x20);
        } else {
            out_byte(f[i]);
        }
    }
    out_byte(0x7E);
}

static void randomize(uint8_t *p, size_t n)
{
    uint8_t r = 0x42;
    while (n--) {
        *p++ ^= r;
        r = (uint8_t)(r & 1 ? r >> 1 ^ 0xB8 : r >> 1);
    }
}

static void send_current(bool again)
{
    ash_send((uint8_t)(m.tx_num << 4 | (again ? 8 : 0) | m.rx_num), m.cur.d, m.cur.n);
    m.sent_at = ncp.clock;
}

// The next frame for the host, replies before callbacks.
static void pump(void)
{
    if (!m.up) {
        return;
    }
    if (m.waiting) {
        if (ncp.clock - m.sent_at > 700) {
            send_current(true);
        }
        return;
    }
    if (m.n_replies) {
        m.cur = m.replies[0];
        memmove(m.replies, m.replies + 1, sizeof(frame_t) * (size_t)--m.n_replies);
    } else {
        int best = -1;
        for (int i = 0; i < m.n_later; i++) {
            if ((int32_t)(ncp.clock - m.later[i].due) >= 0 && (best < 0 || m.later[i].due < m.later[best].due)) {
                best = i;
            }
        }
        if (best < 0) {
            return;
        }
        m.cur = m.later[best];
        memmove(&m.later[best], &m.later[best + 1], sizeof(frame_t) * (size_t)(--m.n_later - best));
    }
    randomize(m.cur.d, m.cur.n);
    m.waiting = true;
    send_current(false);
}

static void callback(uint32_t ms, uint16_t id, const uint8_t *p, size_t n)
{
    assert(m.n_later < FRAMES && n + 5 <= sizeof(m.cur.d));
    frame_t *f = &m.later[m.n_later++];
    f->due = ncp.clock + ms;
    f->n = (uint16_t)(n + 5);
    f->d[0] = m.cb_seq;
    f->d[1] = 0x90;
    f->d[2] = 0x01;
    f->d[3] = (uint8_t)id;
    f->d[4] = (uint8_t)(id >> 8);
    memcpy(f->d + 5, p, n);
}

static void stack_status(uint32_t ms, uint32_t st)
{
    uint8_t b[4];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w32(&w, st);
    callback(ms, 0x0019, b, w.len);
}

// Whether the mesh has room for one more.
static bool carried(void)
{
    int n = 0, at = -1;
    for (int i = 0; i < 16; i++) {
        if (m.air[i].used && (int32_t)(ncp.clock - m.air[i].until) < 0) {
            n++;
        } else {
            at = i;
        }
    }
    if (n >= ncp.narrow || at < 0) {
        ncp.crowded++;
        return false;
    }
    m.air[at].used = true;
    m.air[at].until = ncp.clock + ncp.air_ms;
    return true;
}

static void sent_event(const zb_aps_out_t *o, uint8_t type, bool lost)
{
    if (!o->tag) {
        return;
    }
    uint8_t b[32];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const bool away = ncp.away && ncp.away(o->dst);
    bool ok = o->to != ZB_TO_NODE || (ncp.zdo_passes && !o->dst_ep) || (ncp.deliver && !(ncp.off && o->dst == ncp.off) && !away);
    ok &= !lost;
    zb_w32(&w, ok ? 0 : 0x0C02);
    zb_w8(&w, type);
    zb_w16(&w, o->dst);
    zb_wfill(&w, 0, 11);
    zb_w16(&w, o->tag);
    zb_w8(&w, 0);
    callback(lost ? 3000 : ok ? 30 + (o->to == ZB_TO_NODE ? ncp.air_ms : 0) : away && o->dst != ncp.off ? (ncp.away_ms ? ncp.away_ms : 5000) : 1500, 0x003F, b, w.len);
}

static void get_aps(zb_rd_t *r, zb_aps_out_t *o)
{
    o->profile = zb_u16(r);
    o->cluster = zb_u16(r);
    o->src_ep = zb_u8(r);
    o->dst_ep = zb_u8(r);
    ncp.options = zb_u16(r);
    uint16_t group = zb_u16(r);
    zb_u8(r);
    if (o->to == ZB_TO_GROUP) {
        o->dst = group;
    }
}

static uint8_t neighbor_count(void)
{
    uint8_t n = 0;
    while (n < 8 && (ncp.neighbors[n] || ncp.neighbor_lqi[n])) { // the coordinator is 0
        n++;
    }
    return n;
}

static void do_send(uint16_t id, zb_rd_t *r, zb_wr_t *w)
{
    zb_aps_out_t o = {0};
    uint8_t type = 0;
    if (id == 0x0034) {
        o.to = ZB_TO_NODE;
        zb_u8(r);
        o.dst = zb_u16(r);
        get_aps(r, &o);
    } else if (id == 0x0038) {
        o.to = ZB_TO_GROUP;
        type = 3;
        get_aps(r, &o);
        zb_u8(r);
        zb_u16(r);
        zb_u16(r);
        zb_u8(r);
    } else {
        o.to = ZB_TO_ALL;
        type = 5;
        zb_u16(r);
        o.dst = zb_u16(r);
        zb_u8(r);
        get_aps(r, &o);
        zb_u8(r);
    }
    o.tag = zb_u16(r);
    o.len = zb_u8(r);
    o.data = zb_take(r, o.len);
    if (r->bad || zb_left(r)) {
        ncp.bad_commands++;
        zb_w32(w, 0x21);
        zb_w8(w, 0);
        return;
    }
    zb_w32(w, ncp.refuse_sends ? 0x19 : 0);
    zb_w8(w, 1);
    if (ncp.refuse_sends) {
        return;
    }
    ncp.sends++;
    const bool lost = o.to == ZB_TO_NODE && ncp.narrow && !carried();
    sent_event(&o, type, lost);
    if (ncp.on_send && !lost) {
        ncp.on_send(&o);
    }
}

static void command(const uint8_t *p, size_t n)
{
    zb_rd_t r = zb_rd(p, n);
    uint8_t seq = zb_u8(&r);
    ncp.commands++;
    assert(m.n_replies < 8);
    frame_t *f = &m.replies[m.n_replies++];
    zb_wr_t w = zb_wr(f->d, sizeof(f->d));
    zb_w8(&w, seq);
    zb_w8(&w, 0x80);
    if (n == 4 && p[2] == 0) { // the version command in the old format
        zb_w8(&w, 0);
        zb_w8(&w, ncp.version);
        zb_w8(&w, 2);
        zb_w16(&w, 0x9120);
        f->n = w.len;
        return;
    }
    zb_u8(&r);
    zb_u8(&r);
    uint16_t id = zb_u16(&r);
    zb_w8(&w, 1);
    zb_w16(&w, id);
    size_t want = 0xFFFF; // the length its parameters should have
    size_t have = zb_left(&r);
    switch (id) {
    case 0x0000:
        want = 1;
        zb_w8(&w, ncp.version);
        zb_w8(&w, 2);
        zb_w16(&w, 0x9120);
        break;
    case 0x0002:
        ncp.endpoints++;
        want = 8u + 2u * p[5 + 6] + 2u * p[5 + 7];
        zb_w32(&w, 0);
        break;
    case 0x0017:
        want = 2;
        zb_w32(&w, ncp.joined ? 0 : 0x17);
        if (ncp.joined) {
            stack_status(50, 0x15);
        }
        break;
    case 0x0010:
        want = 10;
        ncp.concentrator++;
        zb_w32(&w, 0);
        break;
    case 0x0018:
        want = 0;
        zb_w8(&w, ncp.joined ? 2 : 0);
        break;
    case 0x0099:
        want = 1;
        zb_w32(&w, 0);
        break;
    case 0x00B1:
        want = 0;
        zb_w32(&w, 0);
        break;
    case 0x001A: {
        want = 6;
        ncp.scans++;
        zb_w32(&w, ncp.joined ? 0x02 : 0);
        if (zb_u8(&r) == 1) { // who is there, some of them heard twice
            for (int i = 0; i < 8; i++) {
                const ncp_air_t *a = &ncp.air[i % 4];
                uint8_t b[16];
                zb_wr_t f = zb_wr(b, sizeof(b));
                zb_w8(&f, a->net.channel);
                zb_w16(&f, a->net.pan);
                zb_wn(&f, a->net.ext_pan, 8);
                zb_w8(&f, a->open);
                zb_w8(&f, 2);
                zb_w8(&f, a->net.update_id);
                zb_w8(&f, (uint8_t)(a->lqi - i));
                zb_w8(&f, (uint8_t)-60);
                if (a->net.channel) {
                    callback((uint32_t)(a->net.channel - 10) * 200 + (uint32_t)i, 0x001B, b, f.len);
                }
            }
            uint8_t busy[5] = {15, 0x02}, all[5] = {0}; // one channel couldn't be asked
            callback(1000, 0x001C, busy, 5);
            callback(3600, 0x001C, all, 5);
            break;
        }
        for (uint8_t ch = 11; ch <= 26; ch++) {
            uint8_t b[2] = {ch, (uint8_t)(ch == 20 ? -92 : -60 - ch)};
            callback((uint32_t)(ch - 10) * 100, 0x0048, b, 2);
        }
        uint8_t done[5] = {0};
        callback(1700, 0x001C, done, 5);
        break;
    }
    case 0x001F: {
        want = 21;
        uint8_t type = zb_u8(&r), ext[8];
        zb_bytes(&r, ext, 8);
        uint16_t pan = zb_u16(&r);
        ncp.joins++;
        // As the well-known key and a router's security need it.
        bool ok = type == 2 && ncp.security_bits == 0x1904 && ncp.key_for_joining && !ncp.joined;
        zb_w32(&w, ok ? 0 : 0x02);
        int i = 0;
        while (i < 4 && (memcmp(ncp.air[i].net.ext_pan, ext, 8) || ncp.air[i].net.pan != pan)) {
            i++;
        }
        if (ok && i < 4 && ncp.air[i].open) {
            ncp.net = ncp.air[i].net;
            ncp.joined = true;
            ncp.node_type = 2;
        }
        stack_status(300, ncp.joined ? 0x15 : 0x0C1A);
        break;
    }
    case 0x001E:
        want = 20;
        ncp.forms++;
        zb_bytes(&r, ncp.net.ext_pan, 8);
        ncp.net.pan = zb_u16(&r);
        ncp.net.tx_power = (int8_t)zb_u8(&r);
        ncp.net.channel = zb_u8(&r);
        zb_u8(&r);
        zb_u16(&r);
        ncp.net.update_id = zb_u8(&r);
        ncp.net.frame_counter = ncp.security_bits & 0x1000 ? ncp.restored_counter : 0;
        ncp.joined = true;
        ncp.node_type = 1;
        zb_w32(&w, ncp.security_bits ? 0 : 0x02);
        stack_status(200, 0x15);
        break;
    case 0x0020:
        want = 1;
        ncp.leaves++;
        if (ncp.leave_fails) {
            ncp.leave_fails--;
            zb_w32(&w, 1);
            break;
        }
        zb_w32(&w, ncp.joined ? 0 : 0x17);
        ncp.joined = false;
        stack_status(100, 0x16);
        break;
    case 0x0022:
        want = 1;
        if (ncp.permit_fails) {
            ncp.permit_fails--;
            zb_w32(&w, 1);
            break;
        }
        ncp.permit = zb_u8(&r);
        zb_w32(&w, 0);
        break;
    case 0x0026: {
        want = 0;
        zb_wn(&w, ncp_eui, 8);
        break;
    }
    case 0x0027:
        want = 0;
        zb_w16(&w, ncp.node_type == 1 ? 0x0000 : ncp.node);
        break;
    case 0x0028:
        want = 0;
        zb_w32(&w, ncp.joined && !ncp.no_word ? 0 : 0x17);
        zb_w8(&w, ncp.node_type);
        zb_wn(&w, ncp.net.ext_pan, 8);
        zb_w16(&w, ncp.net.pan);
        zb_w8(&w, (uint8_t)ncp.net.tx_power);
        zb_w8(&w, ncp.net.channel);
        zb_w8(&w, 0);
        zb_w16(&w, 0);
        zb_w8(&w, ncp.net.update_id);
        zb_w32(&w, 0x07FFF800);
        break;
    case 0x0029:
        want = 0;
        zb_w8(&w, ncp.child != 0);
        zb_wfill(&w, 0, 8);
        zb_w16(&w, 0xFFFF);
        break;
    case 0x0034:
    case 0x0036:
    case 0x0038:
        do_send(id, &r, &w);
        break;
    case 0x004A:
        want = 1;
        if (zb_u8(&r) == 2 && ncp.child) { // its only child sits in the third place
            zb_w32(&w, 0);
            zb_wfill(&w, 0xC1, 8);
            zb_w8(&w, 4);
            zb_w16(&w, ncp.child);
            zb_wfill(&w, 0, 6);
        } else {
            zb_w32(&w, 0x17);
        }
        break;
    case 0x0053:
        want = 3;
        zb_w32(&w, 0);
        break;
    case 0x0055: {
        want = 2;
        uint8_t which = zb_u8(&r), what = zb_u8(&r);
        if (which == 0) {
            ncp.join_policy = what;
        }
        ncp.policies += which == 0 || which == 5 || which == 6;
        zb_w32(&w, 0);
        break;
    }
    case 0x0064: {
        want = 5;
        uint8_t slot = zb_u8(&r);
        ncp.groups[slot % 16] = zb_u16(&r);
        zb_w32(&w, 0);
        break;
    }
    case 0x0068:
        want = 43;
        ncp.security_bits = zb_u16(&r);
        zb_bytes(&r, ncp.net.tc_key, 16);
        if (ncp.security_bits & 0x0200) { // it has a network key
            zb_bytes(&r, ncp.net.key, 16);
            ncp.net.key_seq = zb_u8(&r);
        }
        zb_w32(&w, ncp.joined ? 0x02 : 0);
        break;
    case 0x0079: {
        want = 1;
        uint8_t i = zb_u8(&r);
        bool there = i < neighbor_count();
        zb_w32(&w, there ? 0 : 0x21);
        zb_w16(&w, there ? ncp.neighbors[i] : 0xFFFF);
        zb_w8(&w, there ? ncp.neighbor_lqi[i] : 0);
        zb_w8(&w, 1);
        zb_w8(&w, 1);
        zb_w8(&w, 3);
        zb_w16(&w, ncp.neighbors[i % 8]); // each has an address of its own
        zb_wfill(&w, 0xB2, 6);
        break;
    }
    case 0x007A:
        want = 0;
        zb_w8(&w, neighbor_count());
        break;
    case 0x007B: {
        want = 1;
        uint8_t i = zb_u8(&r);
        bool there = i == 0 && ncp.route_to, home = i == 1 && ncp.way_home;
        zb_w32(&w, there || home ? 0 : 0x21);
        zb_w16(&w, there ? ncp.route_to : home ? 0x0000 : 0xFFFF);
        zb_w16(&w, home ? ncp.way_home : ncp.neighbors[0]);
        zb_wfill(&w, 0, 4);
        break;
    }
    case 0x00AB: {
        uint8_t what = zb_u8(&r), len = zb_u8(&r);
        want = 2u + len;
        if (what == 0x23) {
            ncp.restored_counter = zb_u32(&r);
        }
        zb_w32(&w, 0);
        break;
    }
    case 0x0111:
        want = 24;
        ncp.key_for_joining = true;
        zb_w32(&w, 0);
        break;
    case 0x0114: {
        want = 18;
        uint8_t type = zb_u8(&r);
        ncp.exports++;
        zb_w32(&w, ncp.joined && !(ncp.half && type != 1) ? 0 : 0x17);
        zb_wn(&w, type == 1 ? ncp.net.key : ncp.net.tc_key, 16);
        zb_wfill(&w, 0, 18);
        break;
    }
    case 0x0116:
        want = 0;
        zb_w32(&w, ncp.joined && !ncp.half ? 0 : 0x17);
        zb_w8(&w, 1);
        zb_w8(&w, 0);
        zb_w8(&w, ncp.net.key_seq);
        zb_w8(&w, 0);
        zb_w32(&w, ncp.net.frame_counter);
        break;
    default:
        zb_w32(&w, 0);
        break;
    }
    assert(!w.bad);
    if (want != 0xFFFF && want != have) {
        ncp.bad_commands++;
        printf("command 0x%04X has %zu bytes, not %zu\n", id, have, want);
    }
    f->n = w.len;
}

static void boot(uint32_t ms)
{
    m.up = false;
    m.waiting = false;
    m.n_replies = m.n_later = 0;
    m.boot_at = ncp.clock + ms;
}

static void take(uint8_t *f, size_t n)
{
    if (n < 3 || crc16(f, n - 2) != (f[n - 2] << 8 | f[n - 1])) {
        if (m.up) {
            ash_send((uint8_t)(0xA0 | m.rx_num), NULL, 0);
        }
        return;
    }
    n -= 2;
    if (f[0] == 0xC0) {
        ncp.sw_resets++;
        boot(80);
        return;
    }
    if (!m.up || (int)(roll() % 100) < ncp.lose_percent) {
        return;
    }
    if (m.waiting && (f[0] & 7) == ((m.tx_num + 1) & 7) && (f[0] & 0xC0) != 0xC0) {
        m.waiting = false;
        m.tx_num = (m.tx_num + 1) & 7;
    } else if ((f[0] & 0xE0) == 0xA0 && m.waiting) {
        send_current(true);
    }
    if (!(f[0] & 0x80)) {
        if ((f[0] >> 4 & 7) == m.rx_num) {
            m.rx_num = (m.rx_num + 1) & 7;
            randomize(f + 1, n - 1);
            ash_send((uint8_t)(0x80 | m.rx_num), NULL, 0);
            command(f + 1, n - 1);
        } else if (f[0] & 8) {
            ash_send((uint8_t)(0x80 | m.rx_num), NULL, 0);
        } else {
            ash_send((uint8_t)(0xA0 | m.rx_num), NULL, 0);
        }
    }
}

static void port_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    if (ncp.silent) {
        return;
    }
    if (ncp.host_line != ncp.line) {
        ncp.unheard += (int)n;
        return;
    }
    while (n--) {
        uint8_t b = *p++;
        if (b == 0x11 || b == 0x13) {
            continue;
        }
        if (b == 0x1A) {
            m.rx_len = 0;
            m.rx_esc = false;
        } else if (b == 0x7E) {
            if (m.rx_len) {
                take(m.rx, m.rx_len);
            }
            m.rx_len = 0;
            m.rx_esc = false;
        } else if (b == 0x7D) {
            m.rx_esc = true;
        } else {
            assert(m.rx_len < sizeof(m.rx));
            m.rx[m.rx_len++] = m.rx_esc ? b ^ 0x20 : b;
            m.rx_esc = false;
        }
    }
}

static void tick(void)
{
    if (m.boot_at && !ncp.silent && (int32_t)(ncp.clock - m.boot_at) >= 0) {
        m.boot_at = 0;
        m.up = true;
        m.rx_num = m.tx_num = 0;
        ncp.endpoints = 0;
        ncp.join_policy = 0;
        ncp.permit = 0;
        static const uint8_t why[] = {0x02, 0x0B};
        ash_send(0xC1, why, sizeof(why));
    }
    pump();
}

static size_t port_read(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    (void)ctx;
    uint32_t until = ncp.clock + ms;
    tick();
    while (!m.out_used && ncp.clock != until) {
        ncp.clock++;
        tick();
    }
    size_t n = 0;
    while (n < max && m.out_used) {
        // At another speed whatever comes is something else.
        p[n++] = ncp.host_line == ncp.line ? m.out[m.out_head] : (uint8_t)roll();
        m.out_head = (m.out_head + 1) % sizeof(m.out);
        m.out_used--;
    }
    return n;
}

static void port_reset(void *ctx, bool bootloader)
{
    (void)ctx;
    (void)bootloader;
    ncp.hw_resets++;
    m.out_used = 0;
    m.rx_len = 0;
    boot(250);
}

static void port_next_line(void *ctx)
{
    (void)ctx;
    ncp.host_line = (ncp.host_line + 1) % ncp.lines;
}

static uint32_t port_now(void *ctx)
{
    (void)ctx;
    return ncp.clock;
}

static void port_random(void *ctx, uint8_t *p, size_t n)
{
    (void)ctx;
    while (n--) {
        *p++ = (uint8_t)roll();
    }
}

static void port_log(void *ctx, char level, const char *tag, const char *msg)
{
    (void)ctx;
    if (ncp_verbose) {
        printf("%8u %c %s: %s\n", (unsigned)ncp.clock, level, tag, msg);
    }
}

const zb_port_t *ncp_port(void)
{
    static const zb_port_t port = {.write = port_write, .read = port_read, .reset = port_reset, .now_ms = port_now,
                                   .random = port_random, .log = port_log};
    static zb_port_t more;
    more = port;
    more.next_line = port_next_line;
    return ncp.lines ? &more : &port;
}

void ncp_new(void)
{
    memset(&ncp, 0, sizeof(ncp));
    memset(&m, 0, sizeof(m));
    ncp.version = 19;
    ncp.deliver = 1;
    ncp.node = 0x3A7C;
    ncp.neighbors[0] = 0xB222;
    ncp.neighbor_lqi[0] = 200;
    ncp.child = 0xC111;
    ncp.route_to = 0xD333;
    ncp.clock = 0xFFFF0000u; // the clock wraps during the tests
    m.rnd = 4711;
}

void ncp_crash(void)
{
    boot(300);
}

void ncp_incoming(uint32_t ms, uint16_t src, uint16_t profile, uint16_t cluster, uint8_t src_ep, uint8_t dst_ep,
                  uint16_t group, uint8_t lqi, const uint8_t *data, uint8_t len)
{
    uint8_t b[240];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w8(&w, group ? 2 : 0);
    zb_w16(&w, profile);
    zb_w16(&w, cluster);
    zb_w8(&w, src_ep);
    zb_w8(&w, dst_ep);
    zb_w16(&w, 0);
    zb_w16(&w, group);
    zb_w8(&w, 0);
    zb_w16(&w, src);
    zb_wfill(&w, 0, 8);
    zb_w8(&w, 0xFF);
    zb_w8(&w, 0xFF);
    zb_w8(&w, lqi);
    zb_w8(&w, (uint8_t)-60);
    zb_w32(&w, 0);
    zb_w8(&w, len);
    zb_wn(&w, data, len);
    assert(!w.bad);
    callback(ms, 0x0045, b, w.len);
}

void ncp_removed(uint32_t ms)
{
    ncp.joined = false;
    stack_status(ms, 0x16);
}

void ncp_joined(uint32_t ms, uint16_t node, const uint8_t ieee[8], uint8_t update, uint16_t parent)
{
    uint8_t b[20];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w16(&w, node);
    zb_wn(&w, ieee, 8);
    zb_w8(&w, update);
    zb_w8(&w, update == 1 && !ncp.permit ? 2 : 0);
    zb_w16(&w, parent);
    callback(ms, 0x0024, b, w.len);
}
