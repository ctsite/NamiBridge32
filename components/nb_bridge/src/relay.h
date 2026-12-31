// SPDX-License-Identifier: GPL-3.0-or-later
//
// The packets of the way over Wi-Fi (docs/wifi-backup.md): what is written to a
// ZigRouter beside a device, and what is read from it. The protocol is ZigRouter's
// (docs/wifi-link.md in its repository), version 1. No sockets here, no clock and
// nothing remembered: nb_relay.c has those.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "zb_buf.h"
#include "zb_net.h"

#define RELAY_PORT 64672
#define RELAY_VERSION 1
#define RELAY_KEY 16
#define RELAY_NONCE 8
#define RELAY_MAC 32            // of an HMAC, of which RELAY_SIGN go along
#define RELAY_SIGN 16
#define RELAY_HEAD 16
#define RELAY_PACKET 256        // the most there is
#define RELAY_HEARD 100         // bytes of a device's message
#define RELAY_NEAR 15           // neighbors in one packet
#define RELAY_HOST 33           // of a hostname, with its end

// ---- Everything that waits, in one place ------------------------------------------

#define RELAY_AGAIN_MS 300      // without an answer the same packet goes out again, then after twice as long,
#define RELAY_AGAIN_MAX_MS 1500 // and no less often than this
#define RELAY_SILENT_MS 3000    // nothing at all came back for so long: it isn't there
#define RELAY_TTL_MS 3000       // the most a message may wait at the router
#define RELAY_AFTER_MS 9000     // after that it has surely said what came of it
#define RELAY_PING_MS 60000     // the link is kept open so often. The router forgets it after 180 s
#define RELAY_FIND_MS 500       // between two questions for its address
#define RELAY_LOOK_MS 30000     // one that wasn't there is looked for after this, then twice as long,
#define RELAY_LOOK_MAX_MS 600000 // and no less often than that

// HMAC-SHA256; the firmware's is PSA's, the tests have one of their own.
typedef bool (*relay_hmac_t)(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC]);

typedef enum {
    RELAY_HELLO = 0x01,
    RELAY_PING,
    RELAY_SEND,
    RELAY_GOT_IT,
    RELAY_LIST,
    RELAY_WELCOME = 0x81,       // and up: the router's
    RELAY_PONG,
    RELAY_RESULT,
    RELAY_HEARD_ONE,
    RELAY_NEIGHBORS,
    RELAY_NO_LINK = 0x8E,
    RELAY_UNKNOWN = 0x8F,
} relay_type_t;

// ---- What is written. The size, or 0: it doesn't fit, or can't be signed ----

typedef struct {
    const uint8_t *key, *session; // the nonce of the router; ignored in a hello
    uint32_t counter;
    relay_hmac_t hmac;
} relay_to_t;

size_t relay_hello(uint8_t out[RELAY_PACKET], const relay_to_t *to, const uint8_t mine[RELAY_NONCE]);
size_t relay_ping(uint8_t out[RELAY_PACKET], const relay_to_t *to);
size_t relay_got_it(uint8_t out[RELAY_PACKET], const relay_to_t *to, uint32_t counter);
size_t relay_list(uint8_t out[RELAY_PACKET], const relay_to_t *to, uint8_t from);

typedef struct {
    uint16_t ms;                // for how long from now it may still go out
    uint8_t dev[8], ep;         // little-endian, as on the air
    uint16_t profile, cluster;
    const uint8_t *data;
    uint8_t len;                // 1 to ZB_RELAY_MAX
} relay_send_t;

size_t relay_send(uint8_t out[RELAY_PACKET], const relay_to_t *to, const relay_send_t *m);

// Any packet, for carry.c, which writes the router's: its head, and the signature
// after its body, for which `to` only needs a key.
zb_wr_t relay_begin(uint8_t *out, uint8_t type, const uint8_t *session, uint32_t counter);
size_t relay_sign(zb_wr_t *w, const relay_to_t *to);

// ---- What is read ----

typedef struct {
    uint8_t ieee[8];
    uint16_t node;
    bool online;                // on its Zigbee network
    int8_t dbm;                 // of its Wi-Fi
    uint16_t silent_s;          // since the coordinator confirmed it anything; 0xFFFF: longer, or never
} relay_state_t;

typedef enum {
    RELAY_WORKING,
    RELAY_DELIVERED,
    RELAY_UNDELIVERED,          // it went out, and nobody confirmed it
    RELAY_NOT_NEAR,             // from here on surely nothing went out,
    RELAY_OFFLINE,
    RELAY_EXPIRED,
    RELAY_REFUSED,
    RELAY_BUSY,
    RELAY_FORGOTTEN,            // but here perhaps
} relay_result_t;

typedef struct {
    relay_type_t type;
    uint8_t session[RELAY_NONCE]; // ours, but in an "unknown", which has the router's
    uint32_t counter;           // the router's
    uint32_t of;                // the counter of ours it answers
    union {
        struct {
            uint8_t nonce[RELAY_NONCE];
            relay_state_t state;
        } welcome;
        relay_state_t pong;
        struct {
            relay_result_t is;
            uint8_t lqi;
        } result;
        struct {
            uint32_t ago_ms;
            uint16_t node, profile, cluster;
            uint8_t ieee[8], ep, lqi, len; // all zero: it doesn't know whose address that is
            const uint8_t *data; // in the packet
        } heard;
        struct {
            uint8_t all, from, n;
            struct {
                uint16_t node;
                uint8_t ieee[8], lqi, is; // 1 a child, 2 a neighbor, 3 one that has been silent for long
            } one[RELAY_NEAR];
        } near;
        struct {
            uint8_t why, ieee[8]; // 1 switched off, 2 no key, 3 another key
        } no_link;              // nobody signed it
    };
} relay_packet_t;

// The session a packet says that it is of, which is how the router it came from is
// found. NULL: no such packet.
const uint8_t *relay_session(const uint8_t *p, size_t len);

// False: nothing of the router's, not signed with the key, or not as it should be.
bool relay_read(const uint8_t *p, size_t len, const uint8_t key[RELAY_KEY], relay_hmac_t hmac, relay_packet_t *out);

// ---- Its address ----

// The question who <host>.local is, for 224.0.0.251:5353, and an answer to it.
// 0: it doesn't fit, or the name isn't one.
size_t relay_question(uint8_t *out, size_t size, const char *host, uint16_t id);
bool relay_address(const uint8_t *p, size_t len, const char *host, uint32_t *ip); // a.b.c.d is a << 24 | …

// What a router tells of itself at 0x0008 may be anything; only a name of
// letters, digits and hyphens is one.
bool relay_host_valid(const char *host);
