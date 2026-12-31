// SPDX-License-Identifier: GPL-3.0-or-later

#include "carry.h"

#include <stdlib.h>
#include <string.h>

#define JOBS 8                  // messages whose result is remembered
#define AT_ONCE 4               // of them on their way
#define KEPT 6                  // messages of devices that wait to be confirmed,
#define KEPT_MS 60000           // for so long
#define LOST_MS 180000          // without a packet the link is over
#define GIVE_UP_MS 8000         // the radio's stack says so itself after some 5 s
#define COUNTERS 32             // so many of the last are told apart
// Routers tell their neighbors every 15 s that they are there, and the age counts
// in those. One that never told how it hears us is only good while it is fresh.
#define AGE_FRESH 5
#define AGE_MAX 9

typedef struct {
    bool on;
    uint8_t mine[RELAY_NONCE], bridge[RELAY_NONCE];
    uint32_t in, out;           // the counters,
    uint32_t heard;             // and one for what devices say: whatever else goes out leaves no gap in it
    uint32_t seen;              // which of the last came, the lowest bit for `in`
    uint32_t ip;
    uint16_t port;
    int64_t at;
} session_t;

typedef struct {
    uint32_t counter;           // 0: none
    int64_t at;
    uint8_t result, lqi, tag;
    uint16_t node, cluster;
    uint8_t ep, seq;            // of the message, for the device's answer to it
    bool answered;              // while the radio still waited for its delivery
} job_t;

typedef struct {
    int64_t at, next;
    uint32_t counter;           // 0: not sent in this session yet
    uint16_t node, profile, cluster;
    uint8_t ieee[8], ep, lqi, tries, len;
    uint8_t data[RELAY_HEARD];
} kept_t;

static struct {
    carry_host_t host;
    uint8_t key[RELAY_KEY];
    bool has_key, on;
    session_t open, offered;    // one that was offered counts from the bridge's next packet on
    job_t job[JOBS];
    kept_t kept[KEPT];          // the oldest first
    int n_kept;
    uint8_t tag;
    int64_t looked;             // when no packet was left to be read
    carry_status_t st;
    int64_t used_ms;
    uint8_t packet[RELAY_PACKET];
} *s;

static const uint8_t NOBODY[RELAY_NONCE];

static int64_t now(void)
{
    return s->host.now_ms();
}

bool carry_ready(void)
{
    return s && s->has_key && s->on;
}

static bool linked(void)
{
    return carry_ready() && s->open.on && now() - s->open.at < LOST_MS;
}

static void use(void)
{
    s->st.used = true;
    s->used_ms = now();
}

// ---- Packets ------------------------------------------------------------------------

static relay_to_t to_bridge(const uint8_t *session, uint32_t counter)
{
    return (relay_to_t){.key = s->key, .session = session, .counter = counter, .hmac = s->host.hmac};
}

static void write_to(uint32_t ip, uint16_t port, size_t n)
{
    if (n) {
        s->host.write(ip, port, s->packet, n);
    }
}

static zb_wr_t begin(uint8_t type)
{
    return relay_begin(s->packet, type, s->open.bridge, ++s->open.out);
}

static void finish(zb_wr_t *w)
{
    const relay_to_t to = to_bridge(NULL, 0);
    write_to(s->open.ip, s->open.port, relay_sign(w, &to));
}

static void put_state(zb_wr_t *w)
{
    relay_state_t st = {.silent_s = 0xFFFF};
    s->host.state(&st);
    zb_wn(w, st.ieee, 8);
    zb_w16(w, st.node);
    zb_w8(w, st.online);
    zb_w8(w, (uint8_t)st.dbm);
    zb_w16(w, st.silent_s);
}

// ---- To the devices -----------------------------------------------------------------

static void tell(uint32_t counter, uint8_t result, uint8_t lqi)
{
    zb_wr_t w = begin(RELAY_RESULT);
    zb_w32(&w, counter);
    zb_w8(&w, result);
    zb_w8(&w, lqi);
    finish(&w);
}

static void ended(job_t *j, uint8_t result)
{
    j->result = result;
    if (result == RELAY_DELIVERED) {
        s->st.sent++;
        use();
    } else if (result == RELAY_UNDELIVERED || result == RELAY_NOT_NEAR) {
        s->st.failed++;
        use();
    }
    tell(j->counter, result, j->lqi);
}

// Firmware, commissioning and keys, touchlink; and door locks and keypads, whose
// codes could be read on Wi-Fi.
static bool carried(uint16_t cluster)
{
    return cluster != 0x0019 && cluster != 0x0015 && cluster != 0x0021 && cluster != 0x0800 && cluster != 0x1000 &&
           cluster != 0x0101 && cluster != 0x0501;
}

// Of Zigbee's own requests only those for a binding from that device to this router.
static bool binding(const uint8_t *dev, uint16_t cluster, const uint8_t *m, size_t n)
{
    if (cluster == 0x0033) {
        return n == 2;
    }
    if ((cluster != 0x0021 && cluster != 0x0022) || n != 22) {
        return false;
    }
    relay_state_t st = {0};
    s->host.state(&st);
    return !memcmp(m + 1, dev, 8) && m[12] == 3 && !memcmp(m + 13, st.ieee, 8) && m[21] == 1;
}

static uint8_t relation(const zb_neighbor_t *n)
{
    return n->type == 2 ? 1 : n->age <= (n->out_cost ? AGE_MAX : AGE_FRESH) ? 2 : 3;
}

// A device to send to: a neighbor that is there, or a child that listens. One that
// sleeps would fetch its message too late.
static const zb_neighbor_t *beside(const uint8_t *dev)
{
    for (int again = 0; again < 2; again++) {
        const zb_neighbor_t *near = NULL;
        const int n = s->host.near(&near, again);
        for (int i = 0; i < n; i++) {
            if (!memcmp(near[i].ieee, dev, 8) && relation(&near[i]) != 3 && !near[i].sleepy) {
                return &near[i];
            }
        }
    }
    return NULL;
}

static void on_send(uint32_t counter, bool fresh, const uint8_t *b, size_t n)
{
    zb_rd_t r = zb_rd(b, n);
    const uint16_t ms = zb_u16(&r);
    uint8_t dev[8];
    zb_bytes(&r, dev, 8);
    const uint16_t profile = zb_u16(&r), cluster = zb_u16(&r);
    const uint8_t ep = zb_u8(&r);
    const size_t len = zb_left(&r);
    const uint8_t *data = zb_take(&r, len);
    if (r.bad || !len) {
        return;
    }
    job_t *j = NULL;
    int out = 0;
    for (int i = 0; i < JOBS; i++) {
        job_t *k = &s->job[i];
        if (k->counter == counter) {
            tell(counter, k->result, k->lqi);
            return;
        }
        if (k->counter && k->result == RELAY_WORKING) {
            out++;
        } else if (!j || k->counter < j->counter) {
            j = k;
        }
    }
    if (!fresh) {
        tell(counter, RELAY_FORGOTTEN, 0);
        return;
    }
    *j = (job_t){.counter = counter, .at = now()};
    relay_state_t st = {0};
    s->host.state(&st);
    const bool allowed = profile == 0x0104 ? carried(cluster) : !profile && !ep && binding(dev, cluster, data, len);
    if (out >= AT_ONCE) {
        ended(j, RELAY_BUSY);
    } else if (len > ZB_RELAY_MAX || !allowed) {
        ended(j, RELAY_REFUSED);
    } else if (!st.online) {
        ended(j, RELAY_OFFLINE);
    } else if (ms <= now() - s->looked) { // since when it may have been waiting here
        ended(j, RELAY_EXPIRED);
    } else {
        const zb_neighbor_t *near = beside(dev);
        if (!near) {
            ended(j, RELAY_NOT_NEAR);
            return;
        }
        j->lqi = near->lqi;
        j->tag = CARRY_TAG | ++s->tag;
        const size_t seq = data[0] & 0x04 ? 3 : 1; // after a maker's code
        if (profile && len > seq) {
            j->node = near->node;
            j->cluster = cluster;
            j->ep = ep;
            j->seq = data[seq];
        }
        // When it can't be told whether the radio took it, it may have gone out.
        if (!s->host.send(near->node, profile, cluster, ep, j->tag, data, (uint8_t)len)) {
            ended(j, RELAY_UNDELIVERED);
        }
    }
}

void carry_sent(uint8_t tag, bool delivered)
{
    for (int i = 0; s && i < JOBS; i++) {
        job_t *j = &s->job[i];
        if (j->counter && j->result == RELAY_WORKING && j->tag == tag) {
            ended(j, delivered || j->answered ? RELAY_DELIVERED : RELAY_UNDELIVERED);
        }
    }
}

// It answered a message that is still under way, so it has it. Some lamps do so
// at once, and a second later the radio says that nothing was delivered. The
// bridge is told when the radio is done with it: its next message must not go
// out beside one that is still repeated.
static void got_it(uint16_t node, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    zb_rd_t r = zb_rd(data, len);
    zcl_hdr_t h;
    if (!zcl_header(&r, &h) || h.cluster_specific ||
        (h.cmd != ZCL_READ_RSP && h.cmd != ZCL_WRITE_RSP && h.cmd != ZCL_CONFIG_REPORT_RSP && h.cmd != ZCL_DEFAULT_RSP)) {
        return; // the others have a number of the device's own
    }
    for (int i = 0; i < JOBS; i++) {
        job_t *j = &s->job[i];
        j->answered |= j->counter && j->result == RELAY_WORKING && j->ep && j->node == node && j->cluster == cluster && j->ep == ep &&
                       j->seq == h.seq;
    }
}

// ---- From the devices ---------------------------------------------------------------

static void drop(int i)
{
    s->n_kept--;
    memmove(&s->kept[i], &s->kept[i + 1], (size_t)(s->n_kept - i) * sizeof(s->kept[0]));
}

static void hand_over(kept_t *k)
{
    if (!k->counter) {
        k->counter = ++s->open.heard;
    }
    zb_wr_t w = relay_begin(s->packet, RELAY_HEARD_ONE, s->open.bridge, k->counter);
    zb_w32(&w, (uint32_t)(now() - k->at));
    zb_w16(&w, k->node);
    zb_wn(&w, k->ieee, 8);
    zb_w16(&w, k->profile);
    zb_w16(&w, k->cluster);
    zb_w8(&w, k->ep);
    zb_w8(&w, k->lqi);
    zb_wn(&w, k->data, k->len);
    finish(&w);
    k->next = now() + (250 << (k->tries < 5 ? k->tries : 5)); // 0.25 s, then up to 8 s
    k->tries++;
}

bool carry_heard(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t lqi, const uint8_t *data, uint8_t len)
{
    if (!carry_ready() || !len || (profile && !carried(cluster))) {
        return false;
    }
    if (profile) {
        got_it(node, cluster, ep, data, len);
    }
    if (len > RELAY_HEARD) {
        return false;
    }
    if (s->n_kept == KEPT) {
        drop(0);
    }
    kept_t *k = &s->kept[s->n_kept++];
    *k = (kept_t){.at = now(), .next = now(), .node = node, .profile = profile, .cluster = cluster, .ep = ep, .lqi = lqi, .len = len};
    memcpy(k->data, data, len);
    relay_state_t st = {0};
    s->host.state(&st);
    if (node == st.node) {
        memcpy(k->ieee, st.ieee, 8);
    }
    for (int again = 0; again < 2 && !memcmp(k->ieee, NOBODY, 8); again++) {
        const zb_neighbor_t *near = NULL;
        const int n = s->host.near(&near, again);
        for (int i = 0; i < n; i++) {
            if (near[i].node == node) {
                memcpy(k->ieee, near[i].ieee, 8);
            }
        }
    }
    if (linked()) {
        hand_over(k);
    }
    return true;
}

static void on_got_it(uint32_t counter)
{
    for (int i = 0; i < s->n_kept; i++) {
        if (s->kept[i].counter && s->kept[i].counter == counter) {
            s->st.heard++;
            use();
            drop(i);
            return;
        }
    }
}

// ---- The bridge ---------------------------------------------------------------------

static void on_list(uint32_t counter, uint8_t from)
{
    const zb_neighbor_t *near = NULL;
    int n = s->host.near(&near, false);
    n = n < 0 ? 0 : n;
    zb_wr_t w = begin(RELAY_NEIGHBORS);
    zb_w32(&w, counter);
    zb_w8(&w, (uint8_t)n);
    zb_w8(&w, from);
    for (int i = from; i < n && i < from + RELAY_NEAR; i++) {
        zb_w16(&w, near[i].node);
        zb_wn(&w, near[i].ieee, 8);
        zb_w8(&w, near[i].lqi);
        zb_w8(&w, relation(&near[i]));
    }
    finish(&w);
}

static void on_hello(const uint8_t *nonce, uint32_t ip, uint16_t port)
{
    // Not one that somebody recorded, either.
    if (!memcmp(nonce, NOBODY, RELAY_NONCE) || (s->open.on && !memcmp(nonce, s->open.bridge, RELAY_NONCE))) {
        return;
    }
    // Asked again, because the answer got lost: the same one.
    if (!s->offered.on || memcmp(s->offered.bridge, nonce, RELAY_NONCE)) {
        memset(&s->offered, 0, sizeof(s->offered));
        s->offered.on = true;
        memcpy(s->offered.bridge, nonce, RELAY_NONCE);
        s->host.random(s->offered.mine, RELAY_NONCE);
    }
    zb_wr_t w = relay_begin(s->packet, RELAY_WELCOME, nonce, 0);
    zb_wn(&w, s->offered.mine, RELAY_NONCE);
    put_state(&w);
    const relay_to_t to = to_bridge(NULL, 0);
    write_to(ip, port, relay_sign(&w, &to));
}

static bool signed_right(const uint8_t *p, size_t len)
{
    uint8_t mac[RELAY_MAC], wrong = 0;
    if (!carry_ready() || !s->host.hmac(s->key, p, len - RELAY_SIGN, mac)) {
        return false;
    }
    for (int i = 0; i < RELAY_SIGN; i++) {
        wrong |= mac[i] ^ p[len - RELAY_SIGN + i];
    }
    return !wrong;
}

void carry_packet(const uint8_t *p, size_t len, uint32_t ip, uint16_t port)
{
    if (!s || len < RELAY_HEAD + RELAY_SIGN || len > RELAY_PACKET || p[0] != 'Z' || p[1] != 'R' || p[2] != RELAY_VERSION) {
        return;
    }
    const uint8_t type = p[3], *to = p + 4, *b = p + RELAY_HEAD;
    const size_t n = len - RELAY_HEAD - RELAY_SIGN;
    if (!signed_right(p, len)) {
        // Shorter than the hello, and unsigned: only for the bridge's page.
        if (type == RELAY_HELLO && n == RELAY_NONCE) {
            relay_state_t st = {0};
            s->host.state(&st);
            zb_wr_t w = relay_begin(s->packet, RELAY_NO_LINK, b, 0);
            zb_w8(&w, !s->on ? 1 : !s->has_key ? 2 : 3);
            zb_wn(&w, st.ieee, 8);
            write_to(ip, port, w.bad ? 0 : w.len);
        }
        return;
    }
    zb_rd_t r = zb_rd(p + 12, 4);
    const uint32_t counter = zb_u32(&r);
    if (type == RELAY_HELLO) {
        if (n == RELAY_NONCE) {
            on_hello(b, ip, port);
        }
        return;
    }
    if (type > RELAY_LIST || !counter) {
        return;
    }
    if (s->offered.on && !memcmp(s->offered.mine, to, RELAY_NONCE)) {
        s->open = s->offered;
        memset(&s->offered, 0, sizeof(s->offered));
        memset(s->job, 0, sizeof(s->job));
        for (int i = 0; i < s->n_kept; i++) {
            s->kept[i].counter = 0;
            s->kept[i].tries = 0;
            s->kept[i].next = now();
        }
    }
    if (!s->open.on || memcmp(s->open.mine, to, RELAY_NONCE)) {
        zb_wr_t w = relay_begin(s->packet, RELAY_UNKNOWN, to, 0);
        zb_w32(&w, counter);
        const relay_to_t back = to_bridge(NULL, 0);
        write_to(ip, port, relay_sign(&w, &back));
        return;
    }
    // One that was lost and comes again after a newer one is new all the same.
    session_t *o = &s->open;
    const bool newest = counter > o->in;
    const uint32_t behind = o->in - counter;
    const bool fresh = newest || (behind < COUNTERS && !(o->seen >> behind & 1));
    if (newest) {
        o->seen = counter - o->in < COUNTERS ? o->seen << (counter - o->in) | 1 : 1;
        o->in = counter;
        o->ip = ip;
        o->port = port;
        o->at = now();
    } else if (fresh) {
        o->seen |= 1u << behind;
    }
    if (type == RELAY_SEND) {
        on_send(counter, fresh, b, n);
    } else if (type == RELAY_GOT_IT && n == 4) {
        zb_rd_t c = zb_rd(b, 4);
        on_got_it(zb_u32(&c));
    } else if (type == RELAY_PING && !n) {
        zb_wr_t w = begin(RELAY_PONG);
        zb_w32(&w, counter);
        put_state(&w);
        finish(&w);
    } else if (type == RELAY_LIST && n == 1) {
        on_list(counter, b[0]);
    }
}

static void forget_link(void)
{
    memset(&s->open, 0, sizeof(s->open));
    memset(&s->offered, 0, sizeof(s->offered));
    memset(s->job, 0, sizeof(s->job));
    s->n_kept = 0;
}

bool carry_begin(const carry_host_t *host)
{
    s = s ? s : calloc(1, sizeof(*s));
    if (s) {
        s->host = *host;
    }
    return s != NULL;
}

void carry_key(const uint8_t key[RELAY_KEY])
{
    if (!s || (key ? s->has_key && !memcmp(s->key, key, RELAY_KEY) : !s->has_key)) {
        return;
    }
    memset(s->key, 0, sizeof(s->key));
    if (key) {
        memcpy(s->key, key, RELAY_KEY);
    }
    s->has_key = key != NULL;
    forget_link();
}

void carry_switch(bool on)
{
    if (s && s->on != on) {
        s->on = on;
        forget_link();
    }
}

void carry_tick(bool empty)
{
    if (!s) {
        return;
    }
    s->looked = empty ? now() : s->looked;
    for (int i = 0; i < JOBS; i++) {
        job_t *j = &s->job[i];
        if (j->counter && j->result == RELAY_WORKING && now() - j->at > GIVE_UP_MS) {
            ended(j, j->answered ? RELAY_DELIVERED : RELAY_UNDELIVERED);
        }
    }
    while (s->n_kept && now() - s->kept[0].at >= KEPT_MS) {
        drop(0);
    }
    for (int i = 0; linked() && i < s->n_kept; i++) {
        if (!s->kept[i].counter || now() >= s->kept[i].next) {
            hand_over(&s->kept[i]);
        }
    }
}

void carry_status(carry_status_t *out)
{
    memset(out, 0, sizeof(*out));
    if (s) {
        *out = s->st;
        out->key = s->has_key;
        out->linked = linked();
        out->bridge = s->open.on ? s->open.ip : 0;
        out->used_s = s->st.used ? (uint32_t)((now() - s->used_ms) / 1000) : 0;
    }
}
