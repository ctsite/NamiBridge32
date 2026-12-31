// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_twins.h"
#include "nb_features.h"

#ifdef USE_WIFI_BACKUP

#include <string.h>

#include "cJSON.h"
#include "zb_zcl.h"

#define KEYS 24                 // of devices with a router beside them, that spoke last
#define SAME_MS 2500            // the same words within that are the same message
#define COPY_MS 10000            // the same words with the same number: Zigbee tries for seconds
#define ORDER_MS 5000           // a device's numbers say which came first for so long: they begin anew after 256
#define GONE_MS 120000          // the router keeps nothing for so long

// What was used last of one cluster of one key. On the heap, since most homes
// have no such router.
static struct {
    uint8_t ieee[8], ep;
    uint16_t cluster;
    bool used, relayed;
    bool numbered;              // it has the device's own number
    uint8_t seq;
    uint32_t what, at_ms;
    uint32_t order;
} *s;
static uint32_t order;

void tw_reset(void)
{
    cJSON_free(s);
    s = NULL;
}

// What was said long ago says nothing any more, and after weeks it would seem to
// be still to come.
void tw_tick(uint32_t now)
{
    for (int i = 0; s && i < KEYS; i++) {
        s[i].used &= now - s[i].at_ms < GONE_MS;
    }
}

// All of it but its number.
static uint32_t words(const tw_said_t *m, int seq)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < m->len; i++) {
        h = i == seq ? h : (h ^ m->zcl[i]) * 16777619u;
    }
    return h;
}

bool tw_news(const tw_said_t *m, bool relayed, bool keep)
{
    const int seq = m->len && m->zcl[0] & 0x04 ? 3 : 1; // after a maker's code
    if (m->len < seq + 2) {
        return true;
    }
    // An answer has the number of the question, and comes the way that went.
    const uint8_t cmd = m->zcl[seq + 1];
    const bool own = m->zcl[0] & 0x03 || cmd == ZCL_REPORT;
    if (!own && cmd != ZCL_READ_RSP) {
        return true;
    }
    if (!s) {
        s = keep ? cJSON_malloc(KEYS * sizeof(*s)) : NULL;
        if (!s) {
            return true;
        }
        memset(s, 0, KEYS * sizeof(*s));
    }
    const uint32_t what = words(m, seq);
    int k = -1, oldest = 0;
    for (int i = 0; i < KEYS; i++) {
        if (s[i].used && s[i].ep == m->ep && s[i].cluster == m->cluster && !memcmp(s[i].ieee, m->ieee, 8)) {
            k = i;
        }
        if (s[oldest].used && (!s[i].used || (int32_t)(s[i].order - s[oldest].order) < 0)) {
            oldest = i;
        }
    }
    if (k >= 0) {
        const bool before = m->at_ms - s[k].at_ms >= 0x80000000u, same = s[k].what == what;
        const uint32_t apart = before ? s[k].at_ms - m->at_ms : m->at_ms - s[k].at_ms;
        const int8_t n = own && s[k].numbered ? (int8_t)(m->zcl[seq] - s[k].seq) : 0;
        if (own && s[k].numbered && (relayed != s[k].relayed ? (same && apart < (n ? SAME_MS : COPY_MS)) || (n < 0 && n > -32 && apart < ORDER_MS)
                                                             : relayed && same && !n && apart < SAME_MS)) {
            return false; // two that come the same way are two, but one the router tells again
        }
        // By then it had said something else, or was asked.
        if (relayed && before && (!own || !s[k].numbered || apart >= ORDER_MS)) {
            return false;
        }
    }
    if (keep) {
        k = k < 0 ? oldest : k;
        memcpy(s[k].ieee, m->ieee, 8);
        s[k].ep = m->ep;
        s[k].cluster = m->cluster;
        s[k].used = true;
        s[k].relayed = relayed;
        s[k].numbered = own;
        s[k].seq = m->zcl[seq];
        s[k].what = what;
        s[k].at_ms = m->at_ms;
        s[k].order = ++order;
    }
    return true;
}

#endif
