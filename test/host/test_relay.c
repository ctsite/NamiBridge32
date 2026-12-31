// SPDX-License-Identifier: GPL-3.0-or-later
//
// The packets between the bridge and a ZigRouter (relay.c): the protocol's own
// examples, byte by byte, and packets with anything in them.

#include <stdlib.h>

#include "check.h"
#include "nb_web_pbkdf2.h"
#include "relay.h"

static const uint8_t KEY[RELAY_KEY] = {0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F};
static const uint8_t LAMP[8] = {0xEF, 0xBE, 0xAD, 0xDE, 0x00, 0x4B, 0x12, 0x00};
static const uint8_t MINE[8] = {0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7, 0xB8}, ITS[8] = {0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8};
static const uint8_t ROUTER[8] = {0x0D, 0xF0, 0xFE, 0xCA, 0x00, 0x4B, 0x12, 0x00};

static const char WELCOME[] = "5a520181b1b2b3b4b5b6b7b800000000a1a2a3a4a5a6a7a80df0feca004b12007c3a01c00c00c0dd0370883e3381c6a390c3c02061f8";
static const char RESULT[] = "5a520183b1b2b3b4b5b6b7b8020000000200000001a5d2358a24f09c131dedfa24df2b416bea";
static const char HEARD[] = "5a520184b1b2b3b4b5b6b7b803000000280000006e5defbeadde004b12000401060001a518070a00001001929a33a2176ac196742748e60f29c6b5";

static bool hmac(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC])
{
    nb_hmac_t *h = nb_hmac_sha256_new(key, RELAY_KEY);
    const bool ok = nb_hmac_sha256_run(h, text, len, mac);
    nb_hmac_sha256_free(h);
    return ok;
}

static bool no_hmac(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC])
{
    (void)key, (void)text, (void)len, (void)mac;
    return false;
}

static const char *hex(const uint8_t *p, size_t n)
{
    static char t[2 * RELAY_PACKET + 1];
    t[0] = 0;
    for (size_t i = 0; i < n; i++) {
        snprintf(t + 2 * i, 3, "%02x", p[i]);
    }
    return t;
}

static size_t bytes(uint8_t *out, const char *t)
{
    size_t n = 0;
    for (unsigned v; sscanf(t + 2 * n, "%2x", &v) == 1; n++) {
        out[n] = (uint8_t)v;
    }
    return n;
}

static void written(void)
{
    uint8_t p[RELAY_PACKET];
    relay_to_t to = {.key = KEY, .session = ITS, .hmac = hmac};
    CHECK_STR(hex(p, relay_hello(p, &to, MINE)), "5a520101000000000000000000000000b1b2b3b4b5b6b7b813cd37bd5c9fb2dbb337dce3d973cc15");
    to.counter = 1;
    CHECK_STR(hex(p, relay_ping(p, &to)), "5a520102a1a2a3a4a5a6a7a801000000efcbd063be4fb47c1ed0ef21bab9a832");
    to.counter = 2;
    static const uint8_t TOGGLE[] = {0x01, 0x42, 0x02};
    relay_send_t m = {.ms = 3000, .ep = 1, .profile = 0x0104, .cluster = 0x0006, .data = TOGGLE, .len = 3};
    memcpy(m.dev, LAMP, 8);
    CHECK_STR(hex(p, relay_send(p, &to, &m)), "5a520103a1a2a3a4a5a6a7a802000000b80befbeadde004b12000401060001014202e9e9de7d5cf4fce7caff440cbbe4092d");
    to.counter = 3;
    CHECK_STR(hex(p, relay_got_it(p, &to, 3)), "5a520104a1a2a3a4a5a6a7a80300000003000000a49fc15c74a850982f9a5a0bbd550278");
    CHECK(relay_list(p, &to, 15) == RELAY_HEAD + 1 + RELAY_SIGN && p[3] == 5 && p[16] == 15);

    static const uint8_t LONG[ZB_RELAY_MAX + 1];
    m.data = LONG;
    m.len = ZB_RELAY_MAX;
    CHECK(relay_send(p, &to, &m) == RELAY_HEAD + 15 + ZB_RELAY_MAX + RELAY_SIGN);
    m.len++;
    CHECK(!relay_send(p, &to, &m));
    m.len = 0;
    CHECK(!relay_send(p, &to, &m));
    to.hmac = no_hmac;
    CHECK(!relay_ping(p, &to) && !relay_hello(p, &to, MINE));
}

static bool reads(const char *text, relay_packet_t *o)
{
    static uint8_t p[RELAY_PACKET];
    return relay_read(p, bytes(p, text), KEY, hmac, o);
}

static void read_back(void)
{
    relay_packet_t o;
    CHECK(reads(WELCOME, &o) && o.type == RELAY_WELCOME && !memcmp(o.session, MINE, 8) && !o.counter && !memcmp(o.welcome.nonce, ITS, 8));
    CHECK(!memcmp(o.welcome.state.ieee, ROUTER, 8) && o.welcome.state.node == 0x3A7C && o.welcome.state.online &&
          o.welcome.state.dbm == -64 && o.welcome.state.silent_s == 12);
    CHECK(reads(RESULT, &o) && o.type == RELAY_RESULT && o.counter == 2 && o.of == 2 && o.result.is == RELAY_DELIVERED && o.result.lqi == 165);
    CHECK(reads(HEARD, &o) && o.type == RELAY_HEARD_ONE && o.counter == 3 && o.heard.ago_ms == 40 && o.heard.node == 0x5D6E &&
          !memcmp(o.heard.ieee, LAMP, 8) && o.heard.profile == 0x0104 && o.heard.cluster == 6 && o.heard.ep == 1 && o.heard.lqi == 165);
    CHECK_STR(hex(o.heard.data, o.heard.len), "18070a00001001");
    // The bridge's own don't come back as something to read.
    CHECK(!reads("5a520104a1a2a3a4a5a6a7a80300000003000000a49fc15c74a850982f9a5a0bbd550278", &o));
}

// A packet as the router would write it.
static size_t made(uint8_t *p, uint8_t type, const uint8_t *body, size_t n)
{
    uint8_t mac[RELAY_MAC];
    bytes(p, "5a520100b1b2b3b4b5b6b7b807000000");
    p[3] = type;
    memcpy(p + RELAY_HEAD, body, n);
    if (type == RELAY_NO_LINK) {
        return RELAY_HEAD + n;
    }
    hmac(KEY, p, RELAY_HEAD + n, mac);
    memcpy(p + RELAY_HEAD + n, mac, RELAY_SIGN);
    return RELAY_HEAD + n + RELAY_SIGN;
}

static void others(void)
{
    uint8_t p[RELAY_PACKET + 64], b[240];
    relay_packet_t o;
    size_t n = bytes(b, "05000000" "0df0feca004b1200" "7c3a" "00" "c0" "ffff");
    CHECK(relay_read(p, made(p, RELAY_PONG, b, n), KEY, hmac, &o) && o.of == 5 && !o.pong.online && o.pong.silent_s == 0xFFFF);
    CHECK(!relay_read(p, made(p, RELAY_PONG, b, n - 1), KEY, hmac, &o) && relay_read(p, made(p, RELAY_PONG, b, n + 1), KEY, hmac, &o) && o.of == 5); // a later one may say more

    n = bytes(b, "09000000" "11" "0f" "6e5d" "efbeadde004b1200" "a5" "02" "3412" "0df0feca004b1200" "00" "01");
    CHECK(relay_read(p, made(p, RELAY_NEIGHBORS, b, n), KEY, hmac, &o) && o.of == 9 && o.near.all == 17 && o.near.from == 15 && o.near.n == 2);
    CHECK(o.near.one[0].node == 0x5D6E && !memcmp(o.near.one[0].ieee, LAMP, 8) && o.near.one[0].lqi == 165 && o.near.one[0].is == 2 &&
          o.near.one[1].node == 0x1234 && o.near.one[1].is == 1);
    CHECK(relay_read(p, made(p, RELAY_NEIGHBORS, b, 6), KEY, hmac, &o) && !o.near.n);
    CHECK(!relay_read(p, made(p, RELAY_NEIGHBORS, b, n - 1), KEY, hmac, &o));
    memset(b, 1, sizeof(b));
    CHECK(relay_read(p, made(p, RELAY_NEIGHBORS, b, 6 + 15 * 12), KEY, hmac, &o) && o.near.n == RELAY_NEAR);
    CHECK(!relay_read(p, made(p, RELAY_NEIGHBORS, b, 6 + 16 * 12), KEY, hmac, &o));

    // Said without a signature, and only that.
    n = bytes(b, "02" "0df0feca004b1200");
    const size_t len = made(p, RELAY_NO_LINK, b, n);
    CHECK(len == 25 && relay_read(p, len, KEY, no_hmac, &o) && o.no_link.why == 2 && !memcmp(o.no_link.ieee, ROUTER, 8) && !memcmp(o.session, MINE, 8));
    n = bytes(b, "07000000");
    CHECK(relay_read(p, made(p, RELAY_UNKNOWN, b, n), KEY, hmac, &o) && o.of == 7);
    CHECK(!relay_read(p, RELAY_HEAD + n, KEY, hmac, &o));
    b[4] = RELAY_FORGOTTEN + 1; // a result nobody knows
    b[5] = 0;
    CHECK(!relay_read(p, made(p, RELAY_RESULT, b, 6), KEY, hmac, &o));
    b[4] = RELAY_FORGOTTEN;
    CHECK(relay_read(p, made(p, RELAY_RESULT, b, 6), KEY, hmac, &o) && o.result.is == RELAY_FORGOTTEN);

    // A message of 100 bytes at the most, and at least one.
    memset(b, 1, sizeof(b));
    CHECK(relay_read(p, made(p, RELAY_HEARD_ONE, b, 20 + RELAY_HEARD), KEY, hmac, &o) && o.heard.len == RELAY_HEARD);
    CHECK(!relay_read(p, made(p, RELAY_HEARD_ONE, b, 20 + RELAY_HEARD + 1), KEY, hmac, &o));
    CHECK(!relay_read(p, made(p, RELAY_HEARD_ONE, b, 20), KEY, hmac, &o));
    CHECK(!relay_read(p, made(p, 0x86, b, 4), KEY, hmac, &o));
}

// Any bit of a signed packet that isn't as it was, and any length but its own.
static void spoiled(void)
{
    static const char *const ALL[] = {WELCOME, RESULT, HEARD};
    relay_packet_t o;
    for (size_t k = 0; k < sizeof(ALL) / sizeof(ALL[0]); k++) {
        uint8_t p[RELAY_PACKET];
        const size_t n = bytes(p, ALL[k]);
        for (size_t i = 0; i < 8 * n; i++) {
            p[i / 8] ^= (uint8_t)(1 << i % 8);
            const bool ok = relay_read(p, n, KEY, hmac, &o);
            CHECK(!ok);
            p[i / 8] ^= (uint8_t)(1 << i % 8);
        }
        for (size_t i = 0; i < n; i++) {
            uint8_t *cut = malloc(i ? i : 1); // so that a byte too far is seen
            memcpy(cut, p, i);
            CHECK(!relay_read(cut, i, KEY, hmac, &o));
            free(cut);
        }
    }
    // Signed all right, and anything in it.
    srand(12);
    for (int i = 0; i < 200000; i++) {
        uint8_t b[RELAY_PACKET];
        const size_t n = (size_t)rand() % (RELAY_PACKET - RELAY_HEAD - RELAY_SIGN);
        for (size_t k = 0; k < n; k++) {
            b[k] = (uint8_t)rand();
        }
        uint8_t p[RELAY_PACKET];
        const size_t len = made(p, (uint8_t)(rand() % 4 ? 0x81 + rand() % 15 : rand()), b, n);
        uint8_t *q = malloc(len);
        memcpy(q, p, len);
        if (relay_read(q, len, KEY, hmac, &o) && o.type == RELAY_HEARD_ONE) {
            CHECK(o.heard.data + o.heard.len == q + len - RELAY_SIGN);
        }
        free(q);
    }
}

static void addresses(void)
{
    uint8_t q[80];
    uint32_t ip = 0;
    const size_t n = relay_question(q, sizeof(q), "ZigRouter-5", 0x1234);
    static const uint8_t WANT[] = "\x12\x34\0\0\0\x01\0\0\0\0\0\0\x0BZigRouter-5\x05local\0\0\x01\x80\x01";
    CHECK(n == sizeof(WANT) - 1 && !memcmp(q, WANT, n));
    CHECK(!relay_question(q, 20, "ZigRouter-5", 1));
    static const char *const NOT[] = {"", "-a", "a-", "a b", "a.b", "a\"b", "\xE9", "123456789012345678901234567890123"};
    for (size_t i = 0; i < sizeof(NOT) / sizeof(NOT[0]); i++) {
        CHECK(!relay_host_valid(NOT[i]) && !relay_question(q, sizeof(q), NOT[i], 1));
    }
    CHECK(relay_host_valid("a") && relay_host_valid("12345678901234567890123456789012"));
    CHECK(!relay_address(q, n, "ZigRouter-5", &ip)); // the question is no answer

    // With the question in it and the name by a pointer, in other capitals;
    // another's record first.
    static const uint8_t A[] = "\x12\x34\x84\0\0\x01\0\x02\0\0\0\0\x0BZigRouter-5\x05local\0\0\x01\0\x01"
                               "\x05other\xC0\x18\0\x01\x80\x01\0\0\0\x78\0\x04\x01\x02\x03\x04"
                               "\xC0\x0C\0\x01\x80\x01\0\0\0\x78\0\x04\x0A\x01\x08\x1A";
    CHECK(relay_address(A, sizeof(A) - 1, "zigrouter-5", &ip) && ip == 0x0A01081A);
    CHECK(!relay_address(A, sizeof(A) - 1, "zigrouter-6", &ip) && !relay_address(A, sizeof(A) - 1, "zigrouter", &ip));
    for (size_t i = 0; i < sizeof(A) - 1; i++) {
        uint8_t *cut = malloc(i ? i : 1); // so that a byte too far is seen
        memcpy(cut, A, i);
        CHECK(!relay_address(cut, i, "zigrouter-5", &ip));
        free(cut);
    }
    static const uint8_t LOOP[] = "\0\0\x84\0\0\0\0\x01\0\0\0\0\xC0\x0C\0\x01\x80\x01\0\0\0\x78\0\x04\x01\x02\x03\x04";
    CHECK(!relay_address(LOOP, sizeof(LOOP) - 1, "a", &ip));
    srand(11);
    for (int i = 0; i < 200000; i++) {
        uint8_t *p = malloc(sizeof(A) - 1);
        memcpy(p, A, sizeof(A) - 1);
        for (int k = 1 + rand() % 4; k; k--) {
            p[(size_t)rand() % (sizeof(A) - 1)] = (uint8_t)rand();
        }
        relay_address(p, sizeof(A) - 1, "zigrouter-5", &ip);
        free(p);
    }
    checks++;
}

int main(void)
{
    written();
    read_back();
    others();
    spoiled();
    addresses();
    return report("test_relay");
}
