// SPDX-License-Identifier: GPL-3.0-or-later

#include "rcp.h"

#include <string.h>

static const char *TAG = "thread";

// HDLC-lite (RFC 1662): the message and its sum between two flags.
#define FLAG 0x7E
#define ESC  0x7D

// Spinel: header, command, property, value. This is interface 0, and the
// number of a question is in the header's lower half.
#define HEADER   0x80
#define CMD_GET  2
#define CMD_IS   6
enum { LAST_STATUS = 0, PROTOCOL = 1, VERSION = 2, CAPS = 5, API_VERSION = 0xB0, MIN_HOST_API_VERSION };

enum { CAP_RADIO = 34, CAP_RAW = 513 };

// What ESP-IDF 6.1.1's OpenThread asks of its radio, and is itself (its
// lib/spinel/spinel.h; RadioSpinel::CheckRcpApiVersion(),
// SpinelDriver::CheckSpinelVersion()). To look at again with another ESP-IDF.
#define HOST_MAJOR   4
#define HOST_MINOR   3
#define HOST_API     11
#define HOST_API_MIN 4

#define TRIES   4
#define WAIT_MS 300

static uint16_t sum(uint16_t c, uint8_t b)
{
    c ^= b;
    for (int i = 0; i < 8; i++) {
        c = (uint16_t)(c & 1 ? c >> 1 ^ 0x8408 : c >> 1);
    }
    return c;
}

static bool put(uint8_t *out, size_t *at, size_t max, uint8_t b)
{
    // XON, XOFF and 0xF8 are escaped as well, for lines that act on them.
    const bool esc = b == FLAG || b == ESC || b == 0x11 || b == 0x13 || b == 0xF8;
    if (*at + 1 + esc > max) {
        return false;
    }
    if (esc) {
        out[(*at)++] = ESC;
    }
    out[(*at)++] = esc ? b ^ 0x20 : b;
    return true;
}

size_t rcp_frame(const uint8_t *msg, size_t n, uint8_t *out, size_t max)
{
    uint16_t c = 0xFFFF;
    size_t at = 0;
    if (max < 2) {
        return 0;
    }
    out[at++] = FLAG;
    bool ok = true;
    for (size_t i = 0; i < n; i++) {
        c = sum(c, msg[i]);
        ok = ok && put(out, &at, max, msg[i]);
    }
    c = (uint16_t)~c;
    ok = ok && put(out, &at, max, (uint8_t)c) && put(out, &at, max, (uint8_t)(c >> 8)) && at < max;
    if (!ok) {
        return 0;
    }
    out[at++] = FLAG;
    return at;
}

// The next message whose sum is right, without it. 0: none within ms.
static size_t hear(const zb_port_t *p, uint8_t *msg, size_t max, uint32_t ms)
{
    const uint32_t from = p->now_ms(p->ctx);
    size_t n = 0;
    bool esc = false, good = true;
    uint16_t c = 0xFFFF;
    for (;;) {
        const uint32_t gone = p->now_ms(p->ctx) - from;
        uint8_t b;
        if (gone >= ms) {
            return 0;
        }
        if (!p->read(p->ctx, &b, 1, ms - gone < 50 ? ms - gone : 50)) {
            continue;
        }
        if (b == FLAG) {
            if (good && !esc && n > 2 && c == 0xF0B8) { // the sum over itself as well
                return n - 2;
            }
            n = 0;
            esc = false;
            good = true;
            c = 0xFFFF;
            continue;
        }
        if (b == ESC && !esc) {
            esc = true;
            continue;
        }
        if (esc) {
            b ^= 0x20;
            esc = false;
        }
        c = sum(c, b);
        good = good && n < max;
        if (good) {
            msg[n++] = b;
        }
    }
}

// Seven bits at a time, the lowest first.
static size_t packed(const uint8_t *p, size_t n, uint32_t *v)
{
    *v = 0;
    for (size_t i = 0; i < n && i < 3; i++) {
        *v |= (uint32_t)(p[i] & 0x7F) << (7 * i);
        if (!(p[i] & 0x80)) {
            return i + 1;
        }
    }
    return 0;
}

static size_t ask(const zb_port_t *p, uint32_t prop, uint8_t tid, uint8_t *value, size_t max)
{
    const bool two = prop > 0x7F;
    const uint8_t q[] = {(uint8_t)(HEADER | tid), CMD_GET, (uint8_t)(two ? prop | 0x80 : prop), (uint8_t)(prop >> 7)};
    uint8_t f[20], m[160];
    size_t n = two ? 4 : 3;
    p->write(p->ctx, f, rcp_frame(q, n, f, sizeof(f)));
    const uint32_t from = p->now_ms(p->ctx);
    for (;;) {
        const uint32_t gone = p->now_ms(p->ctx) - from;
        if (gone >= WAIT_MS || !(n = hear(p, m, sizeof(m), WAIT_MS - gone))) {
            return 0;
        }
        uint32_t cmd, got;
        const size_t a = n > 1 ? packed(m + 1, n - 1, &cmd) : 0;
        const size_t b = a && n > 1 + a ? packed(m + 1 + a, n - 1 - a, &got) : 0;
        if (m[0] != q[0] || !b || cmd != CMD_IS) {
            continue; // of its start, or for somebody else
        }
        if (got != prop) {
            return 0; // it says why not
        }
        n -= 1 + a + b;
        n = n < max ? n : max;
        memcpy(value, m + 1 + a + b, n);
        return n;
    }
}

bool rcp_ask(const zb_port_t *p, rcp_info_t *out)
{
    memset(out, 0, sizeof(*out));
    uint8_t v[160];
    for (int speed = 0; speed < (p->next_line ? 2 : 1); speed++) {
        if (speed) {
            p->next_line(p->ctx);
        }
        p->reset(p->ctx, false);
        for (int i = 0; i < TRIES; i++) {
            if (ask(p, PROTOCOL, 1, v, sizeof(v)) < 2) {
                continue;
            }
            out->major = v[0];
            out->minor = v[1];
            size_t n = ask(p, VERSION, 2, v, sizeof(out->version) - 1);
            for (size_t k = 0; k < n && v[k]; k++) {
                out->version[k] = v[k] >= ' ' && v[k] < 0x7F ? (char)v[k] : '?';
            }
            uint32_t api = 0;
            n = ask(p, API_VERSION, 3, v, sizeof(v));
            out->api = n && packed(v, n, &api) && api < 256 ? (uint8_t)api : 0;
            // Only newer ones know this one.
            uint32_t needs = 0;
            n = ask(p, MIN_HOST_API_VERSION, 4, v, sizeof(v));
            out->needs = !n || !packed(v, n, &needs) ? 0 : needs < 256 ? (uint8_t)needs : 255;
            n = ask(p, CAPS, 5, v, sizeof(v));
            bool radio = false, raw = false;
            uint32_t cap;
            for (size_t k = 0, more; k < n && (more = packed(v + k, n - k, &cap)); k += more) {
                radio |= cap == CAP_RADIO;
                raw |= cap == CAP_RAW;
            }
            out->other = n && !(radio && raw);
            zb_logf(p, 'I', TAG, "The second radio has %s (Spinel %u.%u, API %u)", out->version, out->major, out->minor, out->api);
            return true;
        }
    }
    return false;
}

rcp_fit_t rcp_fit(const rcp_info_t *r)
{
    const int spinel = (r->major << 8 | r->minor) - (HOST_MAJOR << 8 | HOST_MINOR);
    return r->other ? RCP_OTHER : spinel > 0 || r->needs > HOST_API ? RCP_TOO_NEW : spinel < 0 || r->api < HOST_API_MIN ? RCP_TOO_OLD : RCP_FITS;
}
