// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_thread/rcp.c, the few words of Spinel, against a made-up radio: one that
// answers at once, at its second speed, among noise, half, or not at all.

#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "rcp.h"

static struct {
    uint32_t now;
    uint8_t line[8192];
    size_t n, at;
    int speed, speaks_at;   // the one it is asked at, and the one it has
    int resets, asked;
    int deaf;               // so many questions are lost
    int flip;               // one byte of every so many answers is wrong
    bool noise, chatty, no_api;
    uint8_t major, minor, api, needs; // needs 0: it doesn't know that question
    const char *caps;
    const char *version;
} r;

static void say(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n && r.n < sizeof(r.line); i++) {
        r.line[r.n++] = p[i];
    }
}

static void say_frame(const uint8_t *msg, size_t n)
{
    uint8_t f[700];
    const size_t k = rcp_frame(msg, n, f, sizeof(f));
    CHECK(k);
    if (r.flip && !(r.asked % r.flip)) {
        f[k / 2] ^= 0x04;
    }
    say(f, k);
}

static void is(uint8_t tid, uint32_t prop, const void *v, size_t n)
{
    uint8_t m[300] = {(uint8_t)(0x80 | tid), 6};
    size_t at = 2;
    if (prop > 0x7F) {
        m[at++] = (uint8_t)(prop | 0x80);
        m[at++] = (uint8_t)(prop >> 7);
    } else {
        m[at++] = (uint8_t)prop;
    }
    memcpy(m + at, v, n);
    say_frame(m, at + n);
}

static void w(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    CHECK(n >= 7 && p[0] == 0x7E && p[n - 1] == 0x7E && p[2] == 2); // a question
    r.asked++;
    if (r.speed != r.speaks_at || r.deaf-- > 0) {
        return;
    }
    r.deaf = 0;
    if (r.noise) {
        say((const uint8_t *)"\x00\xFFtrash\x7D\x7E\x7E\x01\x02", 12);
    }
    if (r.chatty) { // of its start, and an answer to somebody else
        is(0, 0, "\x72", 1);
        is(9, 1, "\x09\x09", 2);
    }
    const uint8_t tid = p[1] & 0x0F;
    if (p[3] == 1) {
        is(tid, 1, (const uint8_t[]){r.major, r.minor}, 2);
    } else if (p[3] == 2) {
        is(tid, 2, r.version, strlen(r.version) + 1);
    } else if (p[3] == 5) {
        is(tid, 5, r.caps, strlen(r.caps));
    } else {
        CHECK((p[3] == 0xB0 || p[3] == 0xB1) && p[4] == 0x01);
        const uint8_t v = p[3] == 0xB0 ? r.api : r.needs;
        if (r.no_api || !v) {
            is(tid, 0, "\x0D", 1); // it doesn't know that
        } else if (v > 0x7F) {
            is(tid, p[3], (const uint8_t[]){v, 1}, 2);
        } else {
            is(tid, p[3], &v, 1);
        }
    }
}

static size_t rd(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    (void)ctx;
    CHECK(max == 1);
    if (r.at < r.n) {
        *p = r.line[r.at++];
        return 1;
    }
    r.now += ms ? ms : 1;
    return 0;
}

static void reset(void *ctx, bool boot)
{
    (void)ctx;
    CHECK(!boot);
    r.resets++;
    r.n = r.at = 0;
}

static void next(void *ctx)
{
    (void)ctx;
    r.speed++;
}

static uint32_t now(void *ctx)
{
    (void)ctx;
    return r.now;
}

static void quiet(void *ctx, char level, const char *tag, const char *msg)
{
    (void)ctx, (void)level, (void)tag, (void)msg;
}

static zb_port_t port = {.write = w, .read = rd, .reset = reset, .next_line = next, .now_ms = now, .log = quiet};

// Numbers of seven bits at a time: 34 is a radio, 513 that it hands over what it
// hears as it is, 33 a whole device.
#define RADIO "\x05\x22\x40\x41\x80\x04\x81\x04"
#define DEVICE "\x05\x21\x80\x04\x81\x04"

static void fresh(void)
{
    memset(&r, 0, sizeof(r));
    r.now = 0xFFFFFF00u; // the clock goes round meanwhile
    r.version = "SL-OPENTHREAD/3.1.2.0; EFR32";
    r.major = 4, r.minor = 3, r.api = 11, r.needs = 4;
    r.caps = RADIO;
}

static void sums(void)
{
    uint8_t f[40];
    // The sum of RFC 1662 (CRC-16/X-25) of the usual nine digits is 0x906E.
    CHECK(rcp_frame((const uint8_t *)"123456789", 9, f, sizeof(f)) == 13);
    CHECK(f[0] == 0x7E && f[10] == 0x6E && f[11] == 0x90 && f[12] == 0x7E);
    const uint8_t odd[] = {0x7E, 0x7D, 0x11, 0x13, 0xF8, 0x12};
    const size_t n = rcp_frame(odd, sizeof(odd), f, sizeof(f));
    CHECK(n >= 15 && !memcmp(f + 1, "\x7D\x5E\x7D\x5D\x7D\x31\x7D\x33\x7D\xD8\x12", 11));
    for (size_t max = 0; max < n; max++) {
        CHECK(!rcp_frame(odd, sizeof(odd), f, max));
    }
    CHECK(rcp_frame(odd, sizeof(odd), f, n) == n);
}

static void answers(void)
{
    rcp_info_t i;
    fresh();
    CHECK(rcp_ask(&port, &i) && i.major == 4 && i.minor == 3 && i.api == 11 && !strcmp(i.version, r.version));
    CHECK(r.resets == 1 && r.asked == 5 && i.needs == 4 && rcp_fit(&i) == RCP_FITS);

    fresh();
    r.speaks_at = 1;
    CHECK(rcp_ask(&port, &i) && i.api == 11 && r.resets == 2);

    fresh();
    r.noise = r.chatty = true;
    r.deaf = 2;
    CHECK(rcp_ask(&port, &i) && i.major == 4 && i.api == 11 && !strcmp(i.version, r.version));

    fresh();
    r.no_api = true;
    CHECK(rcp_ask(&port, &i) && !i.api && i.major == 4);

    fresh();
    r.flip = 1; // every answer is damaged: as good as none
    CHECK(!rcp_ask(&port, &i) && !i.version[0]);

    // Longer than there is room for, and with what doesn't belong in a page.
    char longer[200];
    memset(longer, 'v', sizeof(longer));
    longer[3] = 1;
    longer[140] = '\0';
    fresh();
    r.version = longer;
    CHECK(rcp_ask(&port, &i) && strlen(i.version) == sizeof(i.version) - 1 && i.version[3] == '?' && i.version[4] == 'v');
}

// Each of these would end the whole program if OpenThread found it out.
static void fits(void)
{
    static const struct { uint8_t major, minor, api, needs; rcp_fit_t want; } T[] = {
        {4, 3, 11, 4, RCP_FITS}, {4, 3, 4, 0, RCP_FITS}, {4, 3, 12, 11, RCP_FITS}, {4, 3, 200, 0, RCP_FITS},
        {4, 3, 3, 0, RCP_TOO_OLD}, {4, 2, 11, 4, RCP_TOO_OLD}, {3, 9, 11, 4, RCP_TOO_OLD},
        {4, 3, 12, 12, RCP_TOO_NEW}, {4, 3, 200, 200, RCP_TOO_NEW}, {4, 4, 11, 4, RCP_TOO_NEW}, {5, 0, 3, 0, RCP_TOO_NEW},
    };
    for (size_t k = 0; k < sizeof(T) / sizeof(T[0]); k++) {
        rcp_info_t i;
        fresh();
        r.major = T[k].major, r.minor = T[k].minor, r.api = T[k].api, r.needs = T[k].needs;
        CHECK(rcp_ask(&port, &i) && i.api == T[k].api && i.needs == T[k].needs);
        CHECK(rcp_fit(&i) == T[k].want);
    }
    rcp_info_t i;
    static const struct { const char *caps; rcp_fit_t want; } C[] = {
        {RADIO, RCP_FITS}, {DEVICE, RCP_OTHER}, {"\x22", RCP_OTHER}, {"\x81\x04", RCP_OTHER}, {"\x22\x81\x04\x81", RCP_FITS},
        {"", RCP_FITS}, // not told: OpenThread will ask
    };
    for (size_t k = 0; k < sizeof(C) / sizeof(C[0]); k++) {
        fresh();
        r.caps = C[k].caps;
        CHECK(rcp_ask(&port, &i) && rcp_fit(&i) == C[k].want);
    }
    fresh();
    r.no_api = true; // one from before there was such a number
    CHECK(rcp_ask(&port, &i) && rcp_fit(&i) == RCP_TOO_OLD);
}

static void nobody(void)
{
    rcp_info_t i;
    fresh();
    r.speaks_at = 7;
    const uint32_t from = r.now;
    CHECK(!rcp_ask(&port, &i) && !i.api && !i.version[0] && r.resets == 2);
    CHECK(r.now - from < 4000);

    fresh(); // a board with one speed
    r.speaks_at = 7;
    port.next_line = NULL;
    CHECK(!rcp_ask(&port, &i) && r.resets == 1);
    port.next_line = next;
}

// Whatever comes, it ends, and nothing is written where it doesn't belong.
static uint8_t junk[sizeof(r.line)];

static void junk_reset(void *ctx, bool boot)
{
    reset(ctx, boot);
    memcpy(r.line, junk, sizeof(junk));
    r.n = sizeof(junk);
}

static void anything(void)
{
    port.reset = junk_reset;
    for (int k = 0; k < 2000; k++) {
        fresh();
        for (size_t i = 0; i < sizeof(junk); i++) {
            junk[i] = (uint8_t)rand();
            if (k % 2 && !(rand() % 9)) {
                junk[i] = rand() % 2 ? 0x7E : 0x7D;
            }
        }
        r.speaks_at = k % 3;
        rcp_info_t i;
        rcp_ask(&port, &i);
        CHECK(memchr(i.version, 0, sizeof(i.version)));
        CHECK(r.now - 0xFFFFFF00u < 8000);
    }
    port.reset = reset;
}

int main(void)
{
    sums();
    answers();
    fits();
    nobody();
    anything();
    return report("test_rcp");
}
