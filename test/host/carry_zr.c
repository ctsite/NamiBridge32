// SPDX-License-Identifier: GPL-3.0-or-later
//
// The relaying end of this project (carry.c) in the place of the made-up ZigRouter
// (fake_zr.c), so that the bridge's end is tested against it with the same tests.

#include "fake_zr.h"

#include <stdlib.h>
#include <string.h>

#include "carry.h"
#include "nb_web_pbkdf2.h"

fake_zr_t zr;
uint32_t zr_clock;

static zb_neighbor_t around[8]; // whoever was named, by the bridge or by itself
static int n_around;
static bool empty = true;

static bool h_hmac(const uint8_t key[RELAY_KEY], const void *text, size_t len, uint8_t mac[RELAY_MAC])
{
    nb_hmac_t *h = nb_hmac_sha256_new(key, RELAY_KEY);
    nb_hmac_sha256_run(h, text, len, mac);
    nb_hmac_sha256_free(h);
    return true;
}

// It has 64 bits there, and the tests' clock begins anew.
static int64_t h_now(void)
{
    static uint32_t last;
    static int64_t ms;
    ms += (uint32_t)(zr_clock - last);
    last = zr_clock;
    return ms;
}

static void h_random(uint8_t *out, size_t n)
{
    while (n--) {
        *out++ = (uint8_t)rand();
    }
}

static void h_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    zr.expired += p[3] == RELAY_RESULT && p[20] == RELAY_EXPIRED;
    zr_write(ip, port, p, n);
}

static bool h_send(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t tag, const uint8_t *data, uint8_t len)
{
    zr_air(around[node & 7].ieee, profile, cluster, ep, data, len, tag);
    return true;
}

static int h_near(const zb_neighbor_t **list, bool anew)
{
    (void)anew;
    for (int i = 0; i < n_around; i++) {
        around[i].age = zr_near(around[i].ieee) ? 3 : 20;
    }
    *list = around;
    return n_around;
}

static void h_state(relay_state_t *out)
{
    *out = (relay_state_t){.node = 0xCAFE, .online = zr.online, .dbm = -61, .silent_s = zr.silent_s};
    memcpy(out->ieee, zr.ieee, 8);
}

static void named(const uint8_t ieee[8])
{
    for (int i = 0; i < n_around; i++) {
        if (!memcmp(around[i].ieee, ieee, 8)) {
            return;
        }
    }
    const int i = n_around < 8 ? n_around++ : rand() % 8;
    around[i] = (zb_neighbor_t){.node = (uint16_t)(0xF000 + i), .type = 1, .lqi = 200, .out_cost = 1};
    memcpy(around[i].ieee, ieee, 8);
}

static void now(void)
{
    static const carry_host_t HOST = {.now_ms = h_now, .random = h_random, .write = h_write, .send = h_send,
                                      .near = h_near, .state = h_state, .hmac = h_hmac};
    carry_begin(&HOST);
    carry_switch(!zr.off);
    carry_key(zr.has_key ? zr.key : NULL);
}

void zr_restart(void)
{
    now();
    carry_key(NULL);
    empty = true;
    zr.restarts++;
}

void zr_packet(const uint8_t *p, size_t n, uint32_t ip, uint16_t port)
{
    now();
    if (n > 31 && p[0] == 'Z') {
        zr.hellos += p[3] == RELAY_HELLO;
        zr.pings += p[3] == RELAY_PING;
        zr.sends += p[3] == RELAY_SEND;
        if (p[3] == RELAY_SEND && n > 40) {
            named(p + 18);
        }
    }
    carry_status_t was, is;
    carry_status(&was);
    carry_packet(p, n, ip, port);
    carry_status(&is);
    zr.sessions += !was.bridge && is.bridge;
}

void zr_loop(void)
{
    now();
    carry_tick(empty);
}

void zr_heard(const uint8_t ieee[8], uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    now();
    named(ieee);
    for (int i = 0; i < n_around; i++) {
        if (!memcmp(around[i].ieee, ieee, 8)) {
            around[i].node = node;
        }
    }
    carry_heard(node, profile, cluster, ep, 180, data, len);
    for (int i = 0; i < n_around; i++) {
        around[i].node = (uint16_t)(0xF000 + i);
    }
}

void zr_sent(uint8_t tag, bool delivered)
{
    carry_sent(tag, delivered);
}
