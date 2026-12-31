// SPDX-License-Identifier: GPL-3.0-or-later
//
// The relaying end (carry.c): the protocol's own examples, byte by byte, what it
// refuses, that nothing goes out twice, and packets with anything in them.

#include <stdlib.h>

#include "carry.h"
#include "check.h"
#include "nb_web_pbkdf2.h"

#define IP 0x0A000001
#define PORT 4711

static const uint8_t KEY[RELAY_KEY] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
static const uint8_t OTHER[RELAY_KEY] = {1};
static const uint8_t MINE[8] = {0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8};
static const uint8_t ME[8] = {0x0D, 0xF0, 0xFE, 0xCA, 0x00, 0x4B, 0x12, 0x00};

static int64_t clock_ms = 5000000000; // two months on, where 32 bits have gone round

static struct {
    uint8_t p[RELAY_PACKET];
    size_t n;
    int packets;
    uint32_t ip;
    uint16_t port;
} out;

static struct {
    int n, anew;
    uint16_t node, profile, cluster;
    uint8_t ep, tag, len, data[RELAY_PACKET];
    bool refuses;
} air;

static zb_neighbor_t near[20];
static int n_near;
static relay_state_t me = {.node = 0x3A7C, .online = true, .dbm = -64, .silent_s = 12};
static uint8_t nonce = 0xA1;

static bool hmac(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC])
{
    nb_hmac_t *h = nb_hmac_sha256_new(key, RELAY_KEY);
    const bool ok = nb_hmac_sha256_run(h, text, len, mac);
    nb_hmac_sha256_free(h);
    return ok;
}

static int64_t h_now(void)
{
    return clock_ms;
}

static void h_random(uint8_t *o, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        o[i] = (uint8_t)(nonce + i);
    }
    nonce += 8;
}

static void h_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    CHECK(n <= RELAY_PACKET);
    memcpy(out.p, p, n);
    out.n = n;
    out.ip = ip;
    out.port = port;
    out.packets++;
}

static bool h_send(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t tag, const uint8_t *data, uint8_t len)
{
    air.n++;
    air.node = node;
    air.profile = profile;
    air.cluster = cluster;
    air.ep = ep;
    air.tag = tag;
    air.len = len;
    memcpy(air.data, data, len);
    CHECK(tag & CARRY_TAG);
    return !air.refuses;
}

static int h_near(const zb_neighbor_t **list, bool anew)
{
    air.anew += anew;
    *list = near;
    return n_near;
}

static void h_state(relay_state_t *o)
{
    *o = me;
}

static const carry_host_t HOST = {.now_ms = h_now, .random = h_random, .write = h_write, .send = h_send,
                                  .near = h_near, .state = h_state, .hmac = hmac};

static const char *hex(const uint8_t *p, size_t n)
{
    static char t[2 * RELAY_PACKET + 1];
    t[0] = 0;
    for (size_t i = 0; i < n; i++) {
        snprintf(t + 2 * i, 3, "%02x", p[i]);
    }
    return t;
}

// The bridge's end of it.
static struct {
    uint8_t its[8], mine;
    uint32_t counter;
} br;

static relay_to_t to(uint32_t counter)
{
    return (relay_to_t){.key = KEY, .session = br.its, .counter = counter, .hmac = hmac};
}

static void give(const uint8_t *p, size_t n)
{
    uint8_t *exact = malloc(n ? n : 1); // so that a byte too far is seen
    memcpy(exact, p, n);
    out.n = 0;
    carry_packet(exact, n, IP, PORT);
    free(exact);
}

static relay_packet_t *answer(void)
{
    static relay_packet_t o;
    memset(&o, 0, sizeof(o));
    return out.n && relay_read(out.p, out.n, KEY, hmac, &o) ? &o : &o;
}

static void hello(uint8_t first)
{
    uint8_t p[RELAY_PACKET], my[8];
    for (int i = 0; i < 8; i++) {
        my[i] = (uint8_t)(first + i);
    }
    const relay_to_t t = to(0);
    give(p, relay_hello(p, &t, my));
}

static void ping(uint32_t counter)
{
    uint8_t p[RELAY_PACKET];
    const relay_to_t t = to(counter);
    give(p, relay_ping(p, &t));
}

static void open_link(void)
{
    hello(++br.mine);
    CHECK(answer()->type == RELAY_WELCOME);
    memcpy(br.its, answer()->welcome.nonce, 8);
    br.counter = 1;
    ping(1);
    CHECK(answer()->type == RELAY_PONG);
}

static void anything_new(void)
{
    carry_begin(&HOST);
    carry_switch(true);
    carry_key(NULL);
    carry_key(KEY);
    n_near = 0;
    me.online = true;
    memset(&air, 0, sizeof(air));
    memset(&br, 0, sizeof(br));
    carry_tick(true);
}

static uint8_t *device(uint8_t id, uint8_t type, uint8_t age, uint8_t cost, bool sleepy)
{
    zb_neighbor_t *n = &near[n_near++];
    *n = (zb_neighbor_t){.ieee = {id, 2, 3, 4, 5, 6, 7, 8}, .node = (uint16_t)(0x1000 + id), .type = type, .lqi = 165, .age = age, .out_cost = cost, .sleepy = sleepy};
    return n->ieee;
}

// What came of a message with this counter: one of relay_result_t, or -1 for no answer.
static int send_as(uint32_t counter, const uint8_t dev[8], uint16_t ms, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    uint8_t p[RELAY_PACKET];
    const relay_to_t t = to(counter);
    zb_wr_t w = relay_begin(p, RELAY_SEND, br.its, counter);
    zb_w16(&w, ms);
    zb_wn(&w, dev, 8);
    zb_w16(&w, profile);
    zb_w16(&w, cluster);
    zb_w8(&w, ep);
    zb_wn(&w, data, len);
    give(p, relay_sign(&w, &t));
    if (!out.n) {
        return -1;
    }
    CHECK(answer()->type == RELAY_RESULT && answer()->of == counter);
    return answer()->result.is;
}

static int toggle(const uint8_t dev[8])
{
    static const uint8_t M[] = {0x01, 0x42, 0x02};
    return send_as(++br.counter, dev, 3000, 0x0104, 0x0006, 1, M, sizeof(M));
}

static void byte_by_byte(void)
{
    static const uint8_t SAYS[] = {0x18, 0x07, 0x0A, 0x00, 0x00, 0x10, 0x01}, TOGGLE[] = {0x01, 0x42, 0x02};
    const uint8_t lamp[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0x00, 0x4B, 0x12, 0x00};
    anything_new();
    memcpy(me.ieee, ME, 8);
    memcpy(device(1, 1, 3, 1, false), lamp, 8);
    near[0].node = 0x5D6E;
    nonce = 0xA1;
    uint8_t p[RELAY_PACKET];
    relay_to_t t = to(0);
    give(p, relay_hello(p, &t, MINE));
    memcpy(br.its, answer()->welcome.nonce, 8);
    ping(1);
    // The bridge's packet is the example's, and so is the answer.
    t = to(2);
    const relay_send_t m = {.ms = 3000, .dev = {0xEF, 0xBE, 0xAD, 0xDE, 0x00, 0x4B, 0x12, 0x00}, .ep = 1, .profile = 0x0104, .cluster = 6, .data = TOGGLE, .len = 3};
    size_t n = relay_send(p, &t, &m);
    CHECK_STR(hex(p, n), "5a520103a1a2a3a4a5a6a7a802000000b80befbeadde004b12000401060001014202e9e9de7d5cf4fce7caff440cbbe4092d");
    give(p, n);
    CHECK(!out.n && air.n == 1);
    carry_sent(air.tag, true);
    CHECK_STR(hex(out.p, out.n), "5a520183b1b2b3b4b5b6b7b8020000000200000001a5d2358a24f09c131dedfa24df2b416bea");
    // Heard 40 ms before a link is there: it is handed over as soon as there is one.
    anything_new();
    memcpy(device(1, 1, 3, 1, false), lamp, 8);
    near[0].node = 0x5D6E;
    nonce = 0xA1;
    CHECK(carry_heard(0x5D6E, 0x0104, 6, 1, 165, SAYS, sizeof(SAYS)));
    clock_ms += 40;
    t = to(0);
    give(p, relay_hello(p, &t, MINE));
    memcpy(br.its, answer()->welcome.nonce, 8);
    ping(1);
    ping(2);
    out.n = 0;
    carry_tick(true);
    CHECK_STR(hex(out.p, out.n), "5a520184b1b2b3b4b5b6b7b801000000280000006e5defbeadde004b12000401060001a518070a000010016a6346143b518af7d7a0efd8114fe59f");
    carry_status_t st;
    carry_status(&st);
    CHECK(st.linked && st.key && st.sent == 1 && !st.heard && st.used && st.bridge == IP);
    t = to(3);
    n = relay_got_it(p, &t, 1);
    CHECK_STR(hex(p, n), "5a520104a1a2a3a4a5a6a7a803000000010000005e936fdda2f19ba6ce3cf7a9071a000a");
    give(p, n);
    clock_ms += 30000;
    out.n = 0;
    carry_tick(true);
    carry_status(&st);
    CHECK(!out.n && st.heard == 1 && st.used && st.used_s == 30);
}

static void refused(void)
{
    static const uint8_t M[RELAY_PACKET] = {0x01, 0x42, 0x02};
    anything_new();
    const uint8_t *lamp = device(1, 1, 3, 1, false);
    open_link();
#define SEND(ms, profile, cluster, ep, len) send_as(++br.counter, lamp, ms, profile, cluster, ep, M, len)
    for (const uint16_t *c = (const uint16_t[]){0x0019, 0x0015, 0x0021, 0x0800, 0x1000, 0x0101, 0x0501, 0}; *c; c++) {
        CHECK(SEND(3000, 0x0104, *c, 1, 3) == RELAY_REFUSED);
        CHECK(!carry_heard(0x1001, 0x0104, *c, 1, 200, M, 3));
    }
    CHECK(SEND(3000, 0xC05E, 6, 1, 3) == RELAY_REFUSED && SEND(3000, 0x0000, 0x0005, 0, 3) == RELAY_REFUSED);
    CHECK(SEND(3000, 0x0104, 6, 1, ZB_RELAY_MAX + 1) == RELAY_REFUSED && SEND(3000, 0x0104, 6, 1, 200) == RELAY_REFUSED);
    CHECK(SEND(3000, 0x0104, 6, 1, 0) == -1 && !air.n);
    CHECK(SEND(0, 0x0104, 6, 1, 3) == RELAY_EXPIRED);
    // It stood still for 2 seconds: that is how old a packet may be by then.
    clock_ms += 2000;
    CHECK(SEND(2000, 0x0104, 6, 1, 3) == RELAY_EXPIRED && !air.n);
    CHECK(SEND(2001, 0x0104, 6, 1, 3) == -1 && air.n == 1);
    carry_sent(air.tag, false);
    CHECK(answer()->result.is == RELAY_UNDELIVERED);
    carry_tick(false);
    CHECK(SEND(1000, 0x0104, 6, 1, 3) == RELAY_EXPIRED); // some were left unread, so that doesn't count
    carry_tick(true);
    me.online = false;
    CHECK(SEND(3000, 0x0104, 6, 1, 3) == RELAY_OFFLINE);
    me.online = true;
    air.refuses = true;
    CHECK(SEND(3000, 0x0104, 6, 1, 3) == RELAY_UNDELIVERED && air.n == 2);
    air.refuses = false;

    // The radio says that nothing got there, but the device has answered it.
    static const uint8_t ON[] = {0x01, 0x42, 0x01}, MADE[] = {0x05, 0x5F, 0x11, 0x42, 0x01};
    static const struct {
        uint16_t node, cluster;
        uint8_t ep, len, data[8];
        bool mine;
    } SAID[] = {{0x1001, 6, 1, 5, {0x18, 0x42, 0x0B, 0x01, 0x00}, true},  // its default response
                {0x1001, 6, 1, 7, {0x18, 0x42, 0x01, 0, 0, 0, 0x10}, true}, // a reading
                {0x1001, 6, 1, 5, {0x18, 0x43, 0x0B, 0x01, 0x00}, false}, // to another one
                {0x1001, 6, 2, 5, {0x18, 0x42, 0x0B, 0x01, 0x00}, false}, // another of its keys
                {0x1001, 8, 1, 5, {0x18, 0x42, 0x0B, 0x01, 0x00}, false},
                {0x1002, 6, 1, 5, {0x18, 0x42, 0x0B, 0x01, 0x00}, false}, // another device
                {0x1001, 6, 1, 7, {0x18, 0x42, 0x0A, 0, 0, 0x10, 1}, false}, // a report has a number of its own
                {0x1001, 6, 1, 3, {0x19, 0x42, 0x01}, false}};
    for (size_t i = 0; i < 2 * sizeof(SAID) / sizeof(SAID[0]); i++) {
        const size_t k = i / 2;
        const bool made = i & 1;
        const uint8_t tag = air.tag;
        CHECK(send_as(++br.counter, lamp, 3000, 0x0104, 6, 1, made ? MADE : ON, made ? 5 : 3) == -1 && air.tag != tag);
        const uint32_t counter = br.counter;
        CHECK(carry_heard(SAID[k].node, 0x0104, SAID[k].cluster, SAID[k].ep, 200, SAID[k].data, SAID[k].len));
        CHECK(send_as(counter, lamp, 3000, 0x0104, 6, 1, made ? MADE : ON, made ? 5 : 3) == RELAY_WORKING); // the radio isn't done with it
        if (i % 3) {
            carry_sent(air.tag, false);
        } else { // or never says
            clock_ms += 8001;
            carry_tick(true);
        }
        CHECK(send_as(counter, lamp, 3000, 0x0104, 6, 1, made ? MADE : ON, made ? 5 : 3) == (SAID[k].mine ? RELAY_DELIVERED : RELAY_UNDELIVERED));
    }

    // A binding: only of that device, and only to this router.
    uint8_t b[22] = {9};
    memcpy(b + 1, lamp, 8);
    b[9] = 1, b[10] = 6, b[12] = 3, b[21] = 1;
    memcpy(b + 13, me.ieee, 8);
    int n = air.n;
#define BIND(cluster, len) send_as(++br.counter, lamp, 3000, 0, cluster, 0, b, len)
    CHECK(BIND(0x0021, 22) == -1 && air.n == n + 1 && !air.profile && air.cluster == 0x0021);
    carry_sent(air.tag, true);
    CHECK(BIND(0x0022, 22) == -1 && air.n == n + 2);
    carry_sent(air.tag, true);
    CHECK(BIND(0x0033, 2) == -1 && air.n == n + 3);
    carry_sent(air.tag, true);
    CHECK(BIND(0x0021, 21) == RELAY_REFUSED && BIND(0x0033, 3) == RELAY_REFUSED && BIND(0x0034, 22) == RELAY_REFUSED);
    CHECK(send_as(++br.counter, lamp, 3000, 0, 0x0021, 1, b, 22) == RELAY_REFUSED);
    for (const int *at = (const int[]){1, 12, 13, 21, 0}; *at; at++) {
        b[*at] ^= 4;
        CHECK(BIND(0x0021, 22) == RELAY_REFUSED);
        b[*at] ^= 4;
    }
    CHECK(air.n == n + 3);
}

static void who_is_near(void)
{
    static const struct {
        uint8_t type, age, cost;
        bool sleepy, near;
        uint8_t is;
    } IS[] = {{1, 3, 1, 0, 1, 2}, {1, 9, 1, 0, 1, 2}, {1, 10, 1, 0, 0, 3}, {1, 5, 0, 0, 1, 2}, {1, 6, 0, 0, 0, 3}, {2, 0, 0, 0, 1, 1}, {2, 0, 0, 1, 0, 1}};
    const int n = sizeof(IS) / sizeof(IS[0]);
    anything_new();
    for (int i = 0; i < n; i++) {
        device((uint8_t)(i + 1), IS[i].type, IS[i].age, IS[i].cost, IS[i].sleepy);
    }
    open_link();
    for (int i = 0; i < n; i++) {
        const int before = air.n;
        const int came = toggle(near[i].ieee);
        CHECK(IS[i].near ? came == -1 && air.n == before + 1 && air.node == near[i].node : came == RELAY_NOT_NEAR && air.n == before);
        carry_sent(air.tag, true);
    }
    CHECK(air.anew == 3); // the list was read anew for each that wasn't, before that was said
    const uint8_t gone[8] = {99};
    CHECK(toggle(gone) == RELAY_NOT_NEAR);
    // The list, 15 at a time.
    while (n_near < 18) {
        device((uint8_t)(n_near + 1), 1, 1, 1, false);
    }
    uint8_t p[RELAY_PACKET];
    for (int from = 0; from < 30; from += 15) {
        const relay_to_t t = to(++br.counter);
        give(p, relay_list(p, &t, (uint8_t)from));
        const relay_packet_t *a = answer();
        CHECK(a->type == RELAY_NEIGHBORS && a->of == br.counter && a->near.all == 18 && a->near.from == from && a->near.n == (from ? 3 : 15));
        for (int i = 0; i < a->near.n; i++) {
            CHECK(a->near.one[i].node == near[from + i].node && (from + i >= n || a->near.one[i].is == IS[from + i].is));
        }
    }
}

static void only_once(void)
{
    static const uint8_t M[] = {0x01, 0x42, 0x02};
    anything_new();
    const uint8_t *lamp = device(1, 1, 3, 1, false);
    open_link();
#define AGAIN(c) send_as(c, lamp, 3000, 0x0104, 6, 1, M, 3)
    CHECK(AGAIN(2) == -1 && AGAIN(2) == RELAY_WORKING && air.n == 1);
    const uint8_t first = air.tag;
    CHECK(AGAIN(3) == -1 && AGAIN(4) == -1 && AGAIN(5) == -1 && AGAIN(6) == RELAY_BUSY && air.n == 4);
    carry_sent(first, true);
    CHECK(answer()->of == 2 && AGAIN(2) == RELAY_DELIVERED && AGAIN(6) == RELAY_BUSY && air.n == 4);
    // Nothing comes back from the radio: it is given up.
    clock_ms += 8001;
    carry_tick(true);
    CHECK(AGAIN(3) == RELAY_UNDELIVERED && AGAIN(5) == RELAY_UNDELIVERED && air.n == 4);
    carry_sent(air.tag, true); // too late, which changes nothing
    CHECK(AGAIN(5) == RELAY_UNDELIVERED);
    // 7 was lost, and comes after 8 to 14: new all the same. Then 2 isn't known any more.
    for (uint32_t c = 8; c < 15; c++) {
        CHECK(AGAIN(c) == -1);
        carry_sent(air.tag, true);
    }
    CHECK(AGAIN(7) == -1 && air.n == 12);
    carry_sent(air.tag, true);
    CHECK(AGAIN(2) == RELAY_FORGOTTEN && air.n == 12);
    CHECK(AGAIN(60) == -1);
    carry_sent(air.tag, true);
    CHECK(AGAIN(28) == RELAY_FORGOTTEN && AGAIN(29) == -1 && air.n == 14); // 31 behind is the last that counts
    carry_sent(air.tag, true);

    // Any order, and each as often as it likes: once on the air.
    for (int round = 0; round < 300; round++) {
        int aired[64] = {0};
        anything_new();
        lamp = device(1, 1, 3, 1, false);
        open_link();
        uint32_t top = 2;
        for (int i = 0; i < 300; i++) {
            const uint32_t c = 2 + (uint32_t)rand() % (top + 3 < 62 ? top + 3 : 60);
            const int n = air.n;
            const int came = AGAIN(c);
            top = c > top ? c : top;
            aired[c] += air.n - n;
            CHECK(aired[c] <= 1 && (came != RELAY_DELIVERED || aired[c]));
            if (rand() % 3) {
                carry_sent(air.tag, true);
            }
            clock_ms += rand() % 900;
            carry_tick(true);
        }
    }
}

static void sessions(void)
{
    uint8_t p[RELAY_PACKET], old[8];
    anything_new();
    const uint8_t *lamp = device(1, 1, 3, 1, false);
    open_link();
    memcpy(old, br.its, 8);
    // A hello that somebody recorded changes nothing, one of the running session isn't answered.
    hello(br.mine);
    CHECK(!out.n);
    hello(0x55);
    CHECK(answer()->type == RELAY_WELCOME);
    const uint8_t welcome0 = answer()->welcome.nonce[0];
    hello(0x55);
    CHECK(answer()->welcome.nonce[0] == welcome0);
    CHECK(toggle(lamp) == -1 && air.n == 1);
    // The bridge has another address: it goes on there.
    const relay_to_t t = to(++br.counter);
    size_t n = relay_ping(p, &t);
    carry_packet(p, n, IP + 1, PORT + 1);
    CHECK(out.ip == IP + 1 && out.port == PORT + 1);
    carry_packet(p, n, IP + 2, PORT); // the same again from elsewhere doesn't move it
    CHECK(out.ip == IP + 1);
    // Another session, and the old one isn't known any more.
    open_link();
    CHECK(answer()->counter == 1);
    memcpy(br.its, old, 8);
    ping(9);
    CHECK(answer()->type == RELAY_UNKNOWN && answer()->of == 9 && !memcmp(answer()->session, old, 8));
    uint8_t q[RELAY_PACKET];
    const relay_to_t gone = to(10);
    const relay_send_t m = {.ms = 3000, .ep = 1, .profile = 0x0104, .cluster = 6, .data = MINE, .len = 3};
    give(q, relay_send(q, &gone, &m));
    CHECK(answer()->type == RELAY_UNKNOWN && answer()->of == 10 && air.n == 1);
    // Silence.
    open_link();
    ping(0); // no packet of the bridge's but the hello has this number
    CHECK(!out.n);
    carry_status_t st;
    clock_ms += 179000;
    carry_status(&st);
    CHECK(st.linked);
    clock_ms += 2000;
    carry_status(&st);
    CHECK(!st.linked && st.key);
    ping(++br.counter);
    carry_status(&st);
    CHECK(answer()->type == RELAY_PONG && st.linked); // it goes on where it was

    // Why there is no link, for the page. Never more than was asked.
    carry_switch(false);
    hello(0x60);
    relay_packet_t o;
    CHECK(out.n < 40 && relay_read(out.p, out.n, KEY, hmac, &o) && o.type == RELAY_NO_LINK && o.no_link.why == 1 && !memcmp(o.no_link.ieee, me.ieee, 8));
    ping(3);
    CHECK(!out.n && !carry_ready());
    carry_switch(true);
    carry_key(NULL);
    hello(0x60);
    CHECK(relay_read(out.p, out.n, KEY, hmac, &o) && o.no_link.why == 2);
    // No key isn't a key of zeros.
    static const uint8_t ZEROS[RELAY_KEY] = {0};
    uint8_t z[RELAY_PACKET];
    const relay_to_t zero = {.key = ZEROS, .session = br.its, .hmac = hmac};
    give(z, relay_hello(z, &zero, MINE));
    CHECK(relay_read(out.p, out.n, KEY, hmac, &o) && o.type == RELAY_NO_LINK && o.no_link.why == 2);
    CHECK(!carry_ready() && !carry_heard(0x1001, 0x0104, 6, 1, 200, MINE, 3));
    carry_key(OTHER);
    hello(0x60);
    CHECK(relay_read(out.p, out.n, KEY, hmac, &o) && o.no_link.why == 3);
    // Handed over once more, the same key ends nothing.
    carry_key(KEY);
    open_link();
    carry_key(KEY);
    ping(2);
    CHECK(answer()->type == RELAY_PONG);
    carry_key(OTHER);
    carry_status(&st);
    CHECK(!st.linked && !st.bridge);
}

static void heard(void)
{
    static const uint8_t M[RELAY_HEARD + 1] = {0x18, 1, 0x0A};
    anything_new();
    device(1, 1, 3, 1, false);
    CHECK(!carry_heard(0x1001, 0x0104, 6, 1, 200, M, 0) && !carry_heard(0x1001, 0x0104, 6, 1, 200, M, RELAY_HEARD + 1));
    // Without a link the last six wait.
    out.n = 0;
    for (uint8_t i = 0; i < 8; i++) {
        CHECK(carry_heard(0x1001, 0x0104, 6, i, 200, M, RELAY_HEARD) && !out.n);
        clock_ms += 1000;
    }
    open_link();
    out.packets = 0;
    carry_tick(true);
    CHECK(out.packets == 6 && answer()->heard.ep == 7 && answer()->heard.ago_ms == 1000 && answer()->heard.ieee[0] == 1 && answer()->heard.len == RELAY_HEARD);
    // Not confirmed: again and again with the same counter, seldom after a while, for a minute.
    const uint32_t last = answer()->counter;
    out.packets = 0;
    for (int i = 0; i < 700; i++) {
        ping(++br.counter);
        out.packets -= 1;
        clock_ms += 100;
        out.n = 0;
        carry_tick(true);
        CHECK(!out.n || answer()->type == RELAY_HEARD_ONE);
        CHECK(!out.n || answer()->heard.ep != 7 || answer()->counter == last);
    }
    CHECK(out.packets > 6 * 8 && out.packets < 6 * 14);
    out.n = 0;
    clock_ms += 10000;
    carry_tick(true);
    CHECK(!out.n);
    // From nobody it knows: the list is read anew, and without it there is no address. Its own word has its own.
    const int anew = air.anew;
    carry_heard(0x7777, 0x0104, 6, 1, 200, M, 3);
    CHECK(answer()->heard.node == 0x7777 && !answer()->heard.ieee[0] && air.anew == anew + 1);
    memcpy(me.ieee, ME, 8);
    carry_heard(me.node, 0x0104, 0xFCA0, 1, 0, M, 3);
    CHECK(!memcmp(answer()->heard.ieee, ME, 8));
    CHECK(carry_heard(0x1001, 0, 0x8021, 0, 200, M, 2) && !answer()->heard.profile);
    carry_switch(false);
    CHECK(!carry_heard(0x1001, 0x0104, 6, 1, 200, M, 3));
}

// Anything at all, signed right or not.
static void anything(void)
{
    uint8_t p[RELAY_PACKET + 40];
    anything_new();
    for (int i = 0; i < 5; i++) {
        device((uint8_t)(i + 1), (uint8_t)(1 + i % 2), 3, 1, false);
    }
    open_link();
    for (int i = 0; i < 300000; i++) {
        if (i % 1000 == 0) {
            open_link();
        }
        const size_t body = (size_t)rand() % 226;
        zb_wr_t w = relay_begin(p, (uint8_t)(rand() % 3 ? rand() % 7 : rand()), br.its, rand() % 500 == 0 ? (uint32_t)rand() : rand() % 5 || br.counter < 40 ? ++br.counter : br.counter - (uint32_t)rand() % 40);
        for (size_t k = 0; k < body && k < 224; k++) {
            zb_w8(&w, (uint8_t)(rand() % 2 ? rand() : 0));
        }
        if (body > 15 && rand() % 2) { // to one of its devices, now and then something it may carry
            memcpy(p + 18, near[rand() % 5].ieee, 8);
            if (rand() % 2) {
                memcpy(p + 26, "\x04\x01\x06\x00", 4);
            }
        }
        const relay_to_t t = to(0);
        size_t n = relay_sign(&w, &t);
        if (rand() % 4 == 0 && n) {
            p[(size_t)rand() % n] ^= (uint8_t)(1 << rand() % 8);
        }
        n = rand() % 8 ? n : (size_t)rand() % sizeof(p);
        give(p, n);
        if (rand() % 3 == 0) {
            carry_sent((uint8_t)rand(), rand() % 2);
        }
        clock_ms += rand() % 400;
        carry_tick(rand() % 2);
    }
    CHECK(air.n > 300);
}

int main(void)
{
    // Nobody has begun it: a bridge with a network of its own.
    carry_status_t st;
    carry_packet((const uint8_t *)"ZR\1", 3, IP, PORT);
    carry_tick(true);
    carry_sent(CARRY_TAG, true);
    carry_key(KEY);
    carry_switch(true);
    carry_status(&st);
    CHECK(!carry_ready() && !st.key && !carry_heard(1, 0x0104, 6, 1, 1, KEY, 3));
    byte_by_byte();
    refused();
    who_is_near();
    only_once();
    sessions();
    heard();
    anything();
    return report("test_carry");
}
