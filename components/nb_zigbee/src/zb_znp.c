// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_ZIGBEE_ZNP

#include "zb_znp.h"

#define TAG "znp"
#define SOF 0xFE
#define HEAD 4                  // SOF, length, command
#define QUEUE 3072
#define REPLY_MS 2500
#define SLOW_REPLY_MS 8000      // what writes: it may have to clear a page of its flash first
#define NV_CHUNK 240

static struct {
    const zb_port_t *port;
    uint8_t rx[HEAD + ZNP_DATA_MAX + 1];
    uint16_t rx_n;
    // Frames that wait: length, command (2), data; one behind the other.
    uint8_t q[QUEUE];
    uint16_t q_n;
    bool q_full;
    // The reply that is waited for, 0: none.
    uint16_t want;
    znp_frame_t *reply;
    bool got, refused;
    bool restarted;             // it announced a reset
    int unanswered;
} s;

static uint32_t now(void)
{
    return s.port->now_ms(s.port->ctx);
}

void znp_open(const zb_port_t *port)
{
    memset(&s, 0, sizeof(s));
    s.port = port;
}

// ---- Frames --------------------------------------------------------------------

static void fill(znp_frame_t *f, uint16_t id, const uint8_t *data, uint8_t n)
{
    f->id = id;
    memcpy(f->d, data, n);
    f->r = zb_rd(f->d, n);
}

static void on_frame(uint16_t id, const uint8_t *data, uint8_t n)
{
    if (s.want && id == (s.want | 0x4000)) {
        fill(s.reply, id, data, n);
        s.got = true;
        return;
    }
    if (id == 0x6000 && s.want && n >= 3 && (data[1] << 8 | data[2]) == s.want) {
        s.refused = true; // it doesn't know the command
        return;
    }
    if ((id & 0xE000) != 0x4000) {
        return; // a reply that came too late
    }
    s.restarted |= id == SYS_RESET_IND;
    if (s.q_n + 3u + n > QUEUE) {
        if (!s.q_full) {
            zb_logf(s.port, 'W', TAG, "Too much at once from the radio; some of it is lost");
        }
        s.q_full = true;
        return;
    }
    uint8_t *q = s.q + s.q_n;
    q[0] = n;
    q[1] = (uint8_t)(id >> 8);
    q[2] = (uint8_t)id;
    memcpy(q + 3, data, n);
    s.q_n = (uint16_t)(s.q_n + 3 + n);
}

static void take(uint16_t n)
{
    s.rx_n = (uint16_t)(s.rx_n - n);
    memmove(s.rx, s.rx + n, s.rx_n);
}

static void parse(void)
{
    for (;;) {
        uint16_t skip = 0;
        while (skip < s.rx_n && s.rx[skip] != SOF) {
            skip++;
        }
        take(skip);
        if (s.rx_n < 2) {
            return;
        }
        const uint8_t n = s.rx[1];
        if (n > ZNP_DATA_MAX) {
            take(1);
            continue;
        }
        if (s.rx_n < HEAD + n + 1) {
            return;
        }
        uint8_t sum = 0;
        for (uint16_t i = 1; i < HEAD + n + 1; i++) {
            sum ^= s.rx[i];
        }
        if (sum) {
            take(1); // the next one may have begun inside
            continue;
        }
        on_frame((uint16_t)(s.rx[2] << 8 | s.rx[3]), s.rx + HEAD, n);
        take((uint16_t)(HEAD + n + 1));
    }
}

void znp_poll(uint32_t wait_ms)
{
    const size_t n = s.port->read(s.port->ctx, s.rx + s.rx_n, sizeof(s.rx) - s.rx_n, wait_ms);
    s.rx_n = (uint16_t)(s.rx_n + n);
    parse();
}

static void put(uint16_t id, const zb_wr_t *w)
{
    uint8_t f[HEAD + ZNP_DATA_MAX + 1];
    const uint8_t n = w ? (uint8_t)w->len : 0;
    f[0] = SOF;
    f[1] = n;
    f[2] = (uint8_t)(id >> 8);
    f[3] = (uint8_t)id;
    if (n) {
        memcpy(f + HEAD, w->p, n);
    }
    uint8_t sum = 0;
    for (int i = 1; i < HEAD + n; i++) {
        sum ^= f[i];
    }
    f[HEAD + n] = sum;
    s.port->write(s.port->ctx, f, (size_t)(HEAD + n + 1));
}

void znp_tell(uint16_t id, const zb_wr_t *w)
{
    put(id, w);
}

static bool is_slow(uint16_t id)
{
    return id == APP_BDB_START ||
           ((id >> 8) == 0x21 && id != SYS_PING && id != SYS_VERSION && id != SYS_EXTADDR);
}

bool znp_req(uint16_t id, const zb_wr_t *w, znp_frame_t *reply)
{
    static znp_frame_t nobody;
    if (!s.port || (w && (w->bad || w->len > ZNP_DATA_MAX))) {
        return false;
    }
    s.reply = reply ? reply : &nobody;
    s.want = id;
    s.got = s.refused = s.restarted = false;
    // A message to a device must not go out twice.
    const int tries = id == AF_SEND ? 1 : 2;
    for (int i = 0; i < tries && !s.got && !s.refused && !s.restarted; i++) {
        put(id, w);
        const uint32_t from = now();
        while (!s.got && !s.refused && !s.restarted && now() - from < (is_slow(id) ? SLOW_REPLY_MS : REPLY_MS)) {
            znp_poll(10);
        }
    }
    s.want = 0;
    if (s.got || s.refused) {
        s.unanswered = 0;
    } else if (!s.restarted) {
        s.unanswered++;
        zb_logf(s.port, 'W', TAG, "No reply to command 0x%04X", id);
    }
    return s.got;
}

uint8_t znp_status(uint16_t id, const zb_wr_t *w)
{
    znp_frame_t r;
    return znp_req(id, w, &r) ? zb_u8(&r.r) : 0xFF;
}

int znp_unanswered(void)
{
    return s.unanswered;
}

static void remove_at(uint16_t at)
{
    const uint16_t n = (uint16_t)(3 + s.q[at]);
    s.q_n = (uint16_t)(s.q_n - n);
    memmove(s.q + at, s.q + at + n, (size_t)(s.q_n - at));
    s.q_full = false;
}

bool znp_next(znp_frame_t *out)
{
    if (!s.q_n) {
        return false;
    }
    fill(out, (uint16_t)(s.q[1] << 8 | s.q[2]), s.q + 3, s.q[0]);
    remove_at(0);
    return true;
}

bool znp_wait(bool (*is)(znp_frame_t *f), znp_frame_t *out, uint32_t ms)
{
    const uint32_t from = now();
    uint16_t at = 0;
    for (;;) {
        for (; at < s.q_n; at = (uint16_t)(at + 3 + s.q[at])) {
            fill(out, (uint16_t)(s.q[at + 1] << 8 | s.q[at + 2]), s.q + at + 3, s.q[at]);
            if (is(out)) {
                out->r.pos = 0;
                out->r.bad = false;
                remove_at(at);
                return true;
            }
        }
        if (now() - from >= ms) {
            return false;
        }
        znp_poll(10);
    }
}

// ---- NV memory -----------------------------------------------------------------

#define ARGS(name, cap)     \
    uint8_t name##_b[cap]; \
    zb_wr_t name = zb_wr(name##_b, sizeof(name##_b))

static uint16_t nv_length(uint16_t id)
{
    ARGS(w, 2);
    zb_w16(&w, id);
    znp_frame_t r;
    return znp_req(SYS_NV_LENGTH, &w, &r) ? zb_u16(&r.r) : 0;
}

uint16_t znp_nv_read(uint16_t id, uint8_t *out, uint16_t max)
{
    const uint16_t len = nv_length(id);
    uint16_t at = 0;
    znp_frame_t r;
    while (at < len && at < max) {
        ARGS(w, 4);
        zb_w16(&w, id);
        zb_w16(&w, at);
        if (!znp_req(SYS_NV_READ_EXT, &w, &r) || zb_u8(&r.r)) {
            return 0;
        }
        const uint8_t n = zb_u8(&r.r);
        const uint8_t *p = zb_take(&r.r, n);
        if (!p || !n) {
            return 0;
        }
        const uint16_t k = n < max - at ? n : (uint16_t)(max - at);
        memcpy(out + at, p, k);
        at = (uint16_t)(at + k);
    }
    memset(r.d, 0, sizeof(r.d)); // it may have been a key
    return at;
}

bool znp_nv_write(uint16_t id, const uint8_t *p, uint16_t n)
{
    const uint16_t len = nv_length(id);
    if (len && len != n && !znp_nv_delete(id)) {
        return false;
    }
    if (len != n) {
        ARGS(w, 5 + NV_CHUNK);
        const uint8_t k = n < NV_CHUNK ? (uint8_t)n : NV_CHUNK;
        zb_w16(&w, id);
        zb_w16(&w, n);
        zb_w8(&w, k);
        zb_wn(&w, p, k);
        const uint8_t st = znp_status(SYS_NV_INIT, &w);
        if (st != 0 && st != 9) { // 9: made
            zb_logf(s.port, 'W', TAG, "NV item 0x%04X can't be made: status 0x%02X", id, st);
            return false;
        }
    }
    for (uint16_t at = 0; at < n;) {
        ARGS(w, 6 + NV_CHUNK);
        const uint16_t k = n - at < NV_CHUNK ? (uint16_t)(n - at) : NV_CHUNK;
        zb_w16(&w, id);
        zb_w16(&w, at);
        zb_w16(&w, k);
        zb_wn(&w, p + at, k);
        const uint8_t st = znp_status(SYS_NV_WRITE_EXT, &w);
        if (st) {
            zb_logf(s.port, 'W', TAG, "NV item 0x%04X can't be written: status 0x%02X", id, st);
            return false;
        }
        at = (uint16_t)(at + k);
    }
    return true;
}

bool znp_nv_write8(uint16_t id, uint8_t v)
{
    return znp_nv_write(id, &v, 1);
}

bool znp_nv_delete(uint16_t id)
{
    const uint16_t len = nv_length(id);
    if (!len) {
        return true;
    }
    ARGS(w, 4);
    zb_w16(&w, id);
    zb_w16(&w, len);
    const uint8_t st = znp_status(SYS_NV_DELETE, &w);
    return st == 0 || st == 9;
}

static uint32_t ex_length(uint16_t table, uint16_t entry)
{
    ARGS(w, 5);
    zb_w8(&w, 1); // Z-Stack's own items
    zb_w16(&w, table);
    zb_w16(&w, entry);
    znp_frame_t r;
    return znp_req(SYS_EX_LENGTH, &w, &r) ? zb_u32(&r.r) : 0;
}

uint8_t znp_ex_read(uint16_t table, uint16_t entry, uint8_t *out, uint8_t max)
{
    const uint32_t len = ex_length(table, entry);
    if (!len || len > max) {
        return 0;
    }
    ARGS(w, 8);
    zb_w8(&w, 1);
    zb_w16(&w, table);
    zb_w16(&w, entry);
    zb_w16(&w, 0);
    zb_w8(&w, (uint8_t)len);
    znp_frame_t r;
    if (!znp_req(SYS_EX_READ, &w, &r) || zb_u8(&r.r) || zb_u8(&r.r) != len) {
        return 0;
    }
    zb_bytes(&r.r, out, len);
    return r.r.bad ? 0 : (uint8_t)len;
}

bool znp_ex_write(uint16_t table, uint16_t entry, const uint8_t *p, uint8_t n)
{
    if (!ex_length(table, entry)) {
        ARGS(c, 9);
        zb_w8(&c, 1);
        zb_w16(&c, table);
        zb_w16(&c, entry);
        zb_w32(&c, n);
        const uint8_t st = znp_status(SYS_EX_CREATE, &c);
        if (st != 0 && st != 9) {
            return false;
        }
    }
    ARGS(w, 8 + ZNP_DATA_MAX);
    zb_w8(&w, 1);
    zb_w16(&w, table);
    zb_w16(&w, entry);
    zb_w16(&w, 0);
    zb_w8(&w, n);
    zb_wn(&w, p, n);
    const uint8_t st = znp_status(SYS_EX_WRITE, &w);
    if (st) {
        zb_logf(s.port, 'W', TAG, "Entry %u of table %u can't be written: status 0x%02X", entry, table, st);
    }
    return st == 0;
}

#endif // USE_ZIGBEE_ZNP
