// SPDX-License-Identifier: GPL-3.0-or-later
//
// The EZSP coordinator against a simulated NCP.

#include <stdlib.h>

#include "check.h"
#include "fake_ncp.h"

static const zb_radio_t *const R = &zb_radio_ezsp;

static struct {
    zb_radio_state_t state;
    int aps, sent_ok, sent_failed, joins;
    zb_aps_in_t last;
    uint8_t data[128];
    zb_join_t how;
    uint16_t node;
} got;

static void on_state(void *ctx, zb_radio_state_t st)
{
    (void)ctx;
    got.state = st;
}
static void on_aps(void *ctx, const zb_aps_in_t *in)
{
    (void)ctx;
    got.aps++;
    got.last = *in;
    memcpy(got.data, in->data, in->len);
}
static void on_sent(void *ctx, uint16_t tag, bool ok)
{
    (void)ctx;
    (void)tag;
    ok ? got.sent_ok++ : got.sent_failed++;
}
static void on_join(void *ctx, zb_join_t how, uint16_t node, const uint8_t ieee[8], uint16_t parent)
{
    (void)ctx;
    (void)ieee;
    (void)parent;
    got.joins++;
    got.how = how;
    got.node = node;
}

static void start(void)
{
    memset(&got, 0, sizeof(got));
    static const zb_radio_events_t ev = {.state = on_state, .aps = on_aps, .sent = on_sent, .join = on_join};
    R->start(ncp_port(), &ev);
}

static bool until(zb_radio_state_t st, uint32_t ms)
{
    for (uint32_t t = ncp.clock; ncp.clock - t < ms;) {
        if (R->state() == st) {
            return true;
        }
        uint32_t before = ncp.clock;
        R->poll(20);
        if (ncp.clock == before) {
            ncp.clock++; // a stopped radio doesn't wait
        }
    }
    return R->state() == st;
}

static void run(uint32_t ms)
{
    for (uint32_t t = ncp.clock; ncp.clock - t < ms;) {
        R->poll(20);
    }
}

static zb_network_t made_up(void)
{
    zb_network_t n = {.pan = 0x1234, .channel = 20, .update_id = 0, .key_seq = 0};
    for (uint8_t i = 0; i < 16; i++) {
        n.key[i] = (uint8_t)(0x7D + i); // includes bytes ASH has to escape
        n.tc_key[i] = (uint8_t)(0x10 + i);
        n.ext_pan[i / 2] = (uint8_t)(0xE0 + i);
    }
    return n;
}

static void online(void)
{
    ncp_new();
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    zb_network_t n = made_up();
    CHECK(R->form(&n, false));
    CHECK(until(ZB_RADIO_ONLINE, 5000));
}

static void forming(void)
{
    online();
    CHECK(ncp.hw_resets == 1 && ncp.sw_resets == 0);
    CHECK(ncp.endpoints == 2);
    CHECK(ncp.join_policy == 2);        // nobody new until joining is opened
    CHECK(!(ncp.security_bits & 0x1000));
    CHECK(ncp.bad_commands == 0);
    CHECK(R->ieee()[0] == 0xEF);
    CHECK_STR(R->version(), "EmberZNet 9.1.2.0");
    zb_network_t n, want = made_up();
    CHECK(R->network(&n));
    CHECK(n.pan == want.pan && n.channel == 20 && !memcmp(n.key, want.key, 16) && !memcmp(n.tc_key, want.tc_key, 16));
    CHECK(!R->form(&want, false)); // it has one

    // The bridge restarts: the network is still there.
    start();
    CHECK(until(ZB_RADIO_ONLINE, 5000));
    CHECK(ncp.joined && ncp.net.pan == 0x1234 && ncp.endpoints == 2);

    CHECK(R->leave());
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    CHECK(!ncp.joined);

    // A backup comes back with its counter.
    want.frame_counter = 1234567;
    want.key_seq = 3;
    CHECK(R->form(&want, true));
    CHECK(until(ZB_RADIO_ONLINE, 5000));
    CHECK(R->network(&n) && n.frame_counter == 1234567 && n.key_seq == 3);
    CHECK(ncp.bad_commands == 0);
}

// Whatever the keys are made of, they come back as they went in.
static void any_key(void)
{
    ncp_new();
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    srand(7);
    for (int i = 0; i < 3000; i++) {
        zb_network_t n, want = made_up();
        const bool few = i % 3 == 0; // of the bytes that are something to ASH
        for (int k = 0; k < 40; k++) {
            const uint8_t v = few ? (const uint8_t[]){0x7E, 0x7D, 0x11, 0x13, 0x18, 0x1A, 0xFF, 0}[rand() & 7] : (uint8_t)rand();
            *(k < 16 ? &want.key[k] : k < 32 ? &want.tc_key[k - 16] : &want.ext_pan[k - 32]) = v;
        }
        want.pan = (uint16_t)(1 + rand() % 0xFFFD);
        want.key_seq = (uint8_t)rand();
        want.frame_counter = (uint32_t)rand();
        CHECK(R->form(&want, true) && until(ZB_RADIO_ONLINE, 5000) && R->network(&n));
        CHECK(n.pan == want.pan && !memcmp(n.key, want.key, 16) && !memcmp(n.tc_key, want.tc_key, 16) &&
              !memcmp(n.ext_pan, want.ext_pan, 8) && n.key_seq == want.key_seq && n.frame_counter == want.frame_counter);
        CHECK(R->leave() && until(ZB_RADIO_NO_NETWORK, 5000));
    }
    CHECK(ncp.bad_commands == 0);
}

static void messages(void)
{
    online();
    static const uint8_t data[] = {0x01, 0x7E, 0x7D, 0x11, 0x13, 0x18, 0x1A, 0x00};
    zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = 0x1A2B, .profile = 0x0104, .cluster = 6, .src_ep = 1, .dst_ep = 1,
                      .tag = 7, .data = data, .len = sizeof(data)};
    CHECK(R->send(&o));
    o.to = ZB_TO_GROUP;
    o.dst = 100;
    o.tag = 8;
    CHECK(R->send(&o));
    o.to = ZB_TO_ALL;
    o.dst = 0xFFFD;
    o.tag = 9;
    CHECK(R->send(&o));
    run(500);
    CHECK(ncp.sends == 3 && got.sent_ok == 3 && !got.sent_failed);
    ncp.deliver = 0;
    o.to = ZB_TO_NODE;
    CHECK(R->send(&o));
    run(3000);
    CHECK(got.sent_failed == 1);
    ncp.refuse_sends = true;
    CHECK(!R->send(&o));
    CHECK(R->state() == ZB_RADIO_ONLINE);

    ncp_incoming(10, 0x1A2B, 0x0104, 0x0006, 2, 1, 0, 87, data, sizeof(data));
    run(100);
    CHECK(got.aps == 1 && got.last.src == 0x1A2B && got.last.cluster == 6 && got.last.src_ep == 2 &&
          got.last.lqi == 87 && got.last.rssi == -60 && !got.last.group && !memcmp(got.data, data, sizeof(data)));
    ncp_incoming(10, 0x1A2B, 0x0104, 0x0006, 2, 1, 100, 87, data, sizeof(data));
    run(100);
    CHECK(got.aps == 2 && got.last.group == 100);

    CHECK(R->listen(100) && R->listen(100));
    CHECK(ncp.groups[3] == 100 && ncp.groups[4] == 0);
    CHECK(R->permit(60));
    CHECK(ncp.permit == 60 && ncp.key_for_joining && ncp.join_policy == 3);
    static const uint8_t ieee[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    ncp_joined(10, 0x4444, ieee, 1, 0);
    run(100);
    CHECK(got.joins == 1 && got.how == ZB_JOIN_NEW && got.node == 0x4444);
    CHECK(R->permit(0) && ncp.join_policy == 2);
    ncp_joined(10, 0x5555, ieee, 1, 0); // turned away
    ncp_joined(20, 0x4444, ieee, 2, 0);
    run(100);
    CHECK(got.joins == 2 && got.how == ZB_JOIN_LEFT);

    zb_neighbor_t nb[8];
    CHECK(R->neighbors(nb, 8) == 2);
    CHECK(nb[0].node == 0xB222 && nb[0].lqi == 200 && nb[0].type == 1 && nb[1].node == 0xC111 && nb[1].type == 2);
    CHECK(R->neighbors(nb, 1) == 1);
    CHECK(R->next_hop(0xD333) == 0xB222 && R->next_hop(0x9999) == 0xFFFF);
    CHECK(ncp.bad_commands == 0);
}

static void trouble(void)
{
    // The radio restarts by itself: back online without help.
    online();
    ncp_crash();
    run(400);
    CHECK(until(ZB_RADIO_ONLINE, 10000));
    CHECK(ncp.joined && ncp.net.pan == 0x1234 && ncp.endpoints == 2);

    // A bad line: everything still gets through, once.
    ncp.lose_percent = 5;
    ncp.garble_percent = 5;
    int before = ncp.sends;
    int taken = 0;
    static const uint8_t data[] = {1, 2, 3};
    zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = 0x1A2B, .profile = 0x0104, .cluster = 6, .src_ep = 1, .dst_ep = 1,
                      .tag = 7, .data = data, .len = sizeof(data)};
    got.sent_ok = got.aps = 0;
    for (int i = 0; i < 300; i++) {
        taken += R->send(&o);
        ncp_incoming(5, 0x1A2B, 0x0104, 0x0006, 1, 1, 0, 87, data, sizeof(data));
        run(50);
    }
    run(5000);
    CHECK(taken == 300 && ncp.sends - before == 300 && got.sent_ok == 300 && got.aps == 300);
    CHECK(R->state() == ZB_RADIO_ONLINE);

    // Nothing answers: it says so, and finds the radio when it is back.
    ncp_new();
    ncp.silent = true;
    start();
    CHECK(until(ZB_RADIO_NO_ANSWER, 60000));
    ncp.silent = false;
    CHECK(until(ZB_RADIO_NO_NETWORK, 70000));

    ncp_new();
    ncp.version = 8;
    start();
    CHECK(until(ZB_RADIO_OLD_FIRMWARE, 5000));
    CHECK(!strcmp(zb_radio_ezsp.version(), "EZSP 8"));

    // A radio that was somebody's router leaves that network.
    ncp_new();
    ncp.joined = true;
    ncp.node_type = 2;
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(!ncp.joined);

    int8_t dbm[16];
    CHECK(R->energy(dbm));
    CHECK(dbm[20 - 11] == -92 && dbm[0] == -71 && dbm[15] == -86);
    R->stop();
    CHECK(R->state() == ZB_RADIO_OFF);
}

// A radio whose firmware comes in two speeds.
static void speeds(void)
{
    ncp_new();
    ncp.lines = 2;
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    CHECK(ncp.hw_resets == 1 && ncp.host_line == 0);

    // The other one: found after one try, and nothing was said at the wrong one.
    ncp_new();
    ncp.lines = 2;
    ncp.line = 1;
    start();
    uint32_t from = ncp.clock;
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(ncp.host_line == 1 && ncp.hw_resets == 2 && !ncp.unheard);
    CHECK(ncp.clock - from < 5000);

    // It stays with it through a crash of the radio.
    ncp_crash();
    run(5000);
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(ncp.host_line == 1 && !ncp.unheard);

    // Firmware of the other speed went in: an update ends with a start.
    ncp.line = 0;
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(ncp.host_line == 0);

    // Too old at the second speed is still too old, and not silent.
    ncp_new();
    ncp.lines = 2;
    ncp.line = 1;
    ncp.version = 13;
    start();
    CHECK(until(ZB_RADIO_OLD_FIRMWARE, 10000));
    CHECK(!strcmp(zb_radio_ezsp.version(), "EZSP 13"));

    // Nobody there: both are tried, twice, and again a minute later.
    ncp_new();
    ncp.lines = 2;
    ncp.line = 1;
    ncp.silent = true;
    start();
    CHECK(until(ZB_RADIO_NO_ANSWER, 20000));
    CHECK(ncp.hw_resets == 4);
    ncp.silent = false;
    CHECK(until(ZB_RADIO_NO_NETWORK, 80000));
}

int main(int argc, char **argv)
{
    ncp_verbose = argc > 1 && !strcmp(argv[1], "-v");
    forming();
    any_key();
    messages();
    trouble();
    speeds();
    return report("test_zb_radio");
}
