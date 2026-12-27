// SPDX-License-Identifier: GPL-3.0-or-later
//
// The ZNP coordinator against a simulated CC2652 (fake_znp.c).

#include <stdlib.h>

#include "check.h"
#include "fake_znp.h"

static const zb_radio_t *const R = &zb_radio_znp;

static struct {
    zb_radio_state_t state;
    int aps, sent_ok, sent_failed, joins, starts;
    zb_aps_in_t last;
    uint8_t data[256];
    zb_join_t how;
    uint16_t node, parent, tag;
} got;

static void on_state(void *ctx, zb_radio_state_t st)
{
    (void)ctx;
    got.state = st;
    got.starts += st == ZB_RADIO_ONLINE;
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
    got.tag = tag;
    ok ? got.sent_ok++ : got.sent_failed++;
}
static void on_join(void *ctx, zb_join_t how, uint16_t node, const uint8_t ieee[8], uint16_t parent)
{
    (void)ctx;
    (void)ieee;
    got.joins++;
    got.how = how;
    got.node = node;
    got.parent = parent;
}

static void start(void)
{
    memset(&got, 0, sizeof(got));
    static const zb_radio_events_t ev = {.state = on_state, .aps = on_aps, .sent = on_sent, .join = on_join};
    R->start(znp_port(), &ev);
}

static bool until(zb_radio_state_t st, uint32_t ms)
{
    for (uint32_t t = znp.clock; znp.clock - t < ms;) {
        if (R->state() == st) {
            return true;
        }
        const uint32_t before = znp.clock;
        R->poll(20);
        if (znp.clock == before) {
            znp.clock++;
        }
    }
    return R->state() == st;
}

static void run(uint32_t ms)
{
    for (uint32_t t = znp.clock; znp.clock - t < ms;) {
        const uint32_t before = znp.clock;
        R->poll(20);
        if (znp.clock == before) {
            znp.clock++;
        }
    }
}

static zb_network_t made_up(void)
{
    zb_network_t n = {.pan = 0x1234, .channel = 20};
    for (uint8_t i = 0; i < 16; i++) {
        n.key[i] = (uint8_t)(0xF8 + i); // with the byte frames begin with
        n.tc_key[i] = (uint8_t)(0x10 + 3 * i);
        n.ext_pan[i / 2] = (uint8_t)(0xE0 + i);
    }
    return n;
}

static void online(void)
{
    znp_new();
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    zb_network_t n = made_up();
    CHECK(R->form(&n, false));
    CHECK(until(ZB_RADIO_ONLINE, 30000));
}

static void forming(void)
{
    online();
    CHECK(znp.hw_resets == 1 && znp.sw_resets == 1 && znp.forms == 1);
    CHECK(znp.endpoints == 2 && znp.power == 20 && znp.bad_commands == 0);
    CHECK(znp.n_groups == 3 && znp.groups[1] == 0x0385 && znp.groups[2] == 0x0B84);
    CHECK_STR(R->version(), "Z-Stack 20250321");
    CHECK(!memcmp(R->ieee(), znp.hw_ieee, 8));
    zb_network_t n, want = made_up();
    CHECK(R->network(&n));
    CHECK(n.pan == want.pan && n.channel == 20 && !memcmp(n.key, want.key, 16) && !memcmp(n.ext_pan, want.ext_pan, 8));
    CHECK(!memcmp(n.ieee, znp.hw_ieee, 8) && !memcmp(n.tc_key, znp.net.tc_key, 16));
    CHECK(!R->form(&want, false)); // it has one

    // The bridge restarts: the network is still there, and isn't formed again.
    start();
    CHECK(until(ZB_RADIO_ONLINE, 15000));
    CHECK(znp.running && znp.net.pan == 0x1234 && znp.endpoints == 2 && znp.forms == 1);

    // So does the radio, by itself.
    znp_crash();
    run(600);
    CHECK(until(ZB_RADIO_ONLINE, 15000));
    CHECK(znp.net.pan == 0x1234 && znp.endpoints == 2 && got.starts == 2);

    CHECK(R->leave());
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(!znp.running && !znp_nv_has(0x0021) && !R->network(&n));
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
}

// A network from another bridge, whose routers are on the air.
static void restoring(void)
{
    znp_new();
    znp.pan_on_air = 0x1234;
    start();
    CHECK(until(ZB_RADIO_NO_NETWORK, 5000));
    zb_network_t want = made_up(), n;
    static const uint8_t ieee[8] = {0xAA, 0xBB, 0xCC, 0xDD, 0, 0x4B, 0x12, 0};
    memcpy(want.ieee, ieee, 8);
    want.frame_counter = 1234567;
    want.key_seq = 3;
    want.update_id = 2;
    zb_link_key_t keys[ZNP_LINKS + 2] = {0};
    for (int i = 0; i < ZNP_LINKS + 2; i++) {
        zb_link_key_t *k = &keys[i];
        for (int b = 0; b < 8; b++) {
            k->ieee[b] = (uint8_t)(i * 16 + b + 1);
        }
        k->node = (uint16_t)(0x1000 + i);
        k->rx = 100u + (uint32_t)i;
        k->tx = 70000;
        for (int b = 0; b < 16; b++) {
            k->key[b] = want.tc_key[(b + i * 5) % 16] ^ k->ieee[b % 8];
        }
    }
    keys[1].key[0] ^= 1; // not made from this seed
    want.keys = keys;
    want.n_keys = 4;
    CHECK(R->form(&want, true));
    CHECK(until(ZB_RADIO_ONLINE, 60000));
    CHECK(R->network(&n));
    CHECK(n.pan == 0x1234 && n.channel == 20 && n.key_seq == 3 && n.update_id == 2);
    CHECK(!memcmp(n.key, want.key, 16) && !memcmp(n.ext_pan, want.ext_pan, 8) && !memcmp(n.tc_key, want.tc_key, 16));
    CHECK(!memcmp(R->ieee(), ieee, 8) && !memcmp(n.ieee, ieee, 8));
    CHECK(znp.net.pan == 0x1234 && znp.net.frame_counter >= 1234567 && znp.net.key_seq == 3);
    CHECK(!memcmp(znp.net.ieee, ieee, 8) && znp.bad_commands == 0);
    zb_link_key_t k;
    CHECK(znp_link(0, &k) && k.node == 0x1000 && k.tx == 72500 && k.rx == 100 && !memcmp(k.key, keys[0].key, 16));
    CHECK(znp_link(1, &k) && !memcmp(k.ieee, keys[2].ieee, 8) && !memcmp(k.key, keys[2].key, 16));
    CHECK(znp_link(2, &k) && k.node == 0x1003 && !memcmp(k.key, keys[3].key, 16));
    CHECK(!znp_link(3, &k));

    // It is the same after a restart, and can be read back for the next time.
    start();
    CHECK(until(ZB_RADIO_ONLINE, 15000));
    zb_link_key_t back[ZNP_LINKS];
    CHECK(R->links(back, ZNP_LINKS) == 3 && !memcmp(back[2].key, keys[3].key, 16) && !memcmp(back[2].ieee, keys[3].ieee, 8) &&
          back[0].tx == 72500 && R->links(back, 2) == 2);
    CHECK(znp.net.pan == 0x1234 && !memcmp(znp.net.key, want.key, 16) && znp.net.frame_counter >= 1234567);

    // Leaving gives the radio its own address back.
    CHECK(R->leave());
    CHECK(until(ZB_RADIO_NO_NETWORK, 10000));
    CHECK(!memcmp(R->ieee(), znp.hw_ieee, 8));

    // More devices than the radio has room for: the network comes up all the same.
    want.n_keys = ZNP_LINKS + 2;
    keys[1].key[0] ^= 1;
    CHECK(R->form(&want, true));
    CHECK(until(ZB_RADIO_ONLINE, 60000));
    CHECK(znp_link(ZNP_LINKS - 1, &k) && znp.net.pan == 0x1234);
}

// The power goes, or the radio restarts, at any moment of a restore. Either
// the network is there afterwards, or there is none: never half of one.
static void interrupted(void)
{
    int whole = 0, none = 0;
    for (int at = 1; at < 60; at++) {
        znp_new();
        start();
        until(ZB_RADIO_NO_NETWORK, 5000);
        zb_network_t want = made_up(), n;
        want.frame_counter = 5000000;
        want.ieee[0] = 0xAA;
        znp.crash_at_write = at;
        if (!R->form(&want, true)) {
            continue;
        }
        const uint32_t limit = znp.clock + 90000;
        while (znp.crash_at_write && R->state() != ZB_RADIO_ONLINE && znp.clock < limit) {
            R->poll(20);
        }
        const bool struck = !znp.crash_at_write;
        znp.crash_at_write = 0;
        start(); // the bridge lost its power as well
        run(30000);
        if (R->state() == ZB_RADIO_ONLINE) {
            whole++;
            CHECK(R->network(&n) && n.pan == want.pan && !memcmp(n.key, want.key, 16) && n.ieee[0] == 0xAA &&
                  n.frame_counter >= 5000000);
        } else {
            none++;
            CHECK(R->state() == ZB_RADIO_NO_NETWORK);
            CHECK(R->form(&want, true));
            CHECK(until(ZB_RADIO_ONLINE, 90000));
            CHECK(R->network(&n) && n.pan == want.pan && !memcmp(n.key, want.key, 16));
        }
        if (!struck) {
            break;
        }
    }
    CHECK(none > 20 && whole >= 1);

    // Only the radio restarts: it isn't left in between either.
    for (int at = 1; at < 60; at += 3) {
        znp_new();
        start();
        until(ZB_RADIO_NO_NETWORK, 5000);
        zb_network_t want = made_up(), n;
        znp.crash_at_write = at;
        bool ok = R->form(&want, true);
        for (int i = 0; i < 3 && R->state() != ZB_RADIO_ONLINE; i++) {
            run(ok ? 70000 : 5000);
            if (R->state() == ZB_RADIO_NO_NETWORK) {
                ok = R->form(&want, true);
            }
        }
        CHECK(until(ZB_RADIO_ONLINE, 90000));
        CHECK(R->network(&n) && n.pan == want.pan && !memcmp(n.key, want.key, 16));
    }

    // A memory that takes nothing.
    znp_new();
    start();
    until(ZB_RADIO_NO_NETWORK, 5000);
    znp.deaf_nv = true;
    zb_network_t want = made_up();
    if (R->form(&want, false)) {
        run(70000);
    }
    CHECK(R->state() == ZB_RADIO_NO_NETWORK);
}

static void messages(void)
{
    online();
    static const uint8_t data[] = {0x01, 0xFE, 0xFE, 0x11, 0x13, 0x18, 0x1A, 0x00};
    zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = 0x1A2B, .profile = 0x0104, .cluster = 6, .src_ep = 1, .dst_ep = 3,
                      .tag = 7, .data = data, .len = sizeof(data)};
    CHECK(R->send(&o));
    CHECK(znp.last_mode == 2 && znp.last.dst == 0x1A2B && znp.last.dst_ep == 3 && znp.last.cluster == 6 &&
          znp.last.len == sizeof(data) && !memcmp(znp.last_data, data, sizeof(data)));
    CHECK(!got.sent_ok); // not before the radio says so
    run(100);
    CHECK(got.sent_ok == 1 && got.tag == 7);
    o.to = ZB_TO_GROUP;
    o.dst = 100;
    o.tag = 8;
    CHECK(R->send(&o) && znp.last_mode == 1 && znp.last.dst == 100);
    o.to = ZB_TO_ALL;
    o.dst = 0xFFFD;
    o.tag = 9;
    CHECK(R->send(&o) && znp.last_mode == 15 && znp.last.dst == 0xFFFD);
    run(500);
    CHECK(znp.sends == 3 && got.sent_ok == 3 && !got.sent_failed);
    znp.deliver = 0;
    o.to = ZB_TO_NODE;
    CHECK(R->send(&o));
    run(500);
    CHECK(got.sent_failed == 1);

    // As many as there are at once, and one more.
    int taken = 0;
    for (int i = 0; i < 20; i++) {
        taken += R->send(&o);
    }
    CHECK(taken == 16);
    run(500);
    CHECK(got.sent_failed == 17);
    znp.deliver = 1;

    // ZCL: group, cluster, source, endpoints, broadcast, quality, security, time, transaction, length
    static const uint8_t af[] = {100, 0, 6, 0, 0x2B, 0x1A, 2, 1, 0, 87, 0, 1, 2, 3, 4, 9, 3, 0x18, 0xFE, 0x0A, 0, 0};
    znp_say(10, 0x4481, af, sizeof(af));
    run(100);
    CHECK(got.aps == 1 && got.last.src == 0x1A2B && got.last.cluster == 6 && got.last.src_ep == 2 &&
          got.last.dst_ep == 1 && got.last.lqi == 87 && got.last.group == 100 && got.last.profile == 0x0104 &&
          got.last.len == 3 && got.data[1] == 0xFE);
    // ZDO: an announcement
    static const uint8_t zdo[] = {0x2B, 0x1A, 1, 0x13, 0, 0, 0x81, 0xFD, 0xFF, 0x2B, 0x1A, 1, 2, 3, 4, 5, 6, 7, 8, 0x8E};
    znp_say(10, 0x45FF, zdo, sizeof(zdo));
    run(100);
    CHECK(got.aps == 2 && got.last.profile == 0 && got.last.cluster == 0x0013 && got.last.broadcast &&
          got.last.len == 12 && got.data[0] == 0x81 && got.data[1] == 0x2B && got.data[11] == 0x8E);
    // Cut short, too long, or our own: dropped.
    znp_say(10, 0x4481, af, 18);
    static const uint8_t own[] = {0, 0, 6, 0, 0, 0, 1, 1, 0, 87, 0, 1, 2, 3, 4, 9, 1, 0x18, 0, 0};
    znp_say(20, 0x4481, own, sizeof(own));
    run(100);
    CHECK(got.aps == 2);
    // Rubbish on the line, with a beginning in it.
    static const uint8_t noise[] = {0x00, 0xFE, 0x03, 0x44, 0xFE, 0xFF, 0x12};
    znp_noise(noise, sizeof(noise));
    for (int i = 0; i < 3; i++) {
        znp_say(10, 0x4481, af, sizeof(af));
    }
    run(200);
    CHECK(got.aps == 5);

    CHECK(R->listen(100) && R->listen(100));
    CHECK(znp.groups[3] == 100 && znp.n_groups == 4);

    // ZDO questions aren't confirmed; permitting goes through Z-Stack.
    const int sends = znp.sends;
    static const uint8_t permit[] = {0x42, 60, 1};
    got.sent_ok = 0;
    zb_aps_out_t z = {.to = ZB_TO_ALL, .dst = 0xFFFC, .cluster = 0x0036, .tag = 3, .data = permit, .len = 3};
    CHECK(R->send(&z) && znp.permit == 60 && znp.permit_to == 0xFFFC && znp.sends == sends);
    z.to = ZB_TO_NODE;
    z.dst = 0x1A2B;
    z.cluster = 0x0005;
    CHECK(R->send(&z) && znp.sends == sends + 1 && znp.last.dst_ep == 0 && znp.last_data[0] == 0x42);
    run(100);
    CHECK(got.sent_ok == 2);

    static const uint8_t join[] = {0x44, 0x44, 1, 2, 3, 4, 5, 6, 7, 8, 0x22, 0xB2};
    CHECK(R->permit(60) && znp.permit == 60);
    znp_say(10, 0x45CA, join, sizeof(join));
    run(100);
    CHECK(got.joins == 1 && got.how == ZB_JOIN_NEW && got.node == 0x4444 && got.parent == 0xB222);
    CHECK(R->permit(0) && znp.permit == 0);
    znp_say(10, 0x45CA, join, sizeof(join));
    run(100);
    CHECK(got.joins == 2 && got.how == ZB_JOIN_REJOIN);
    uint8_t leave[] = {0x44, 0x44, 1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 1};
    znp_say(10, 0x45C9, leave, sizeof(leave)); // it says it will be back
    run(100);
    CHECK(got.joins == 2);
    leave[12] = 0;
    znp_say(10, 0x45C9, leave, sizeof(leave));
    run(100);
    CHECK(got.joins == 3 && got.how == ZB_JOIN_LEFT);

    zb_neighbor_t nb[8];
    CHECK(R->neighbors(nb, 8) == 3);
    CHECK(nb[0].node == 0xA011 && nb[0].lqi == 200 && nb[0].type == 1 && nb[1].type == 2 && nb[2].node == 0xA033);
    CHECK(R->neighbors(nb, 1) == 1);
    CHECK(R->next_hop(0xD333) == 0xB222);
    const int asked = znp.commands;
    CHECK(R->next_hop(0xD444) == 0xFFFF && R->next_hop(0x9999) == 0xFFFF); // one isn't active
    CHECK(znp.commands == asked); // from what it just read
    int8_t dbm[16];
    CHECK(R->energy(dbm) && dbm[0] == -87 && dbm[15] == (int8_t)(-87 + 150 * 77 / 255));
    CHECK(znp.bad_commands == 0);
}

static void trouble(void)
{
    // A burst while it waits for a reply.
    online();
    static const uint8_t af[] = {0, 0, 6, 0, 0x2B, 0x1A, 2, 1, 0, 87, 0, 1, 2, 3, 4, 9, 3, 0x18, 0xFE, 0x0A, 0, 0};
    for (int i = 0; i < 60; i++) {
        znp_say(1, 0x4481, af, sizeof(af));
    }
    zb_neighbor_t nb[8];
    CHECK(R->neighbors(nb, 8) == 3);
    run(500);
    CHECK(got.aps == 60);

    // A quiet network is asked whether it is still there.
    const int before = znp.commands;
    run(200000);
    CHECK(znp.commands - before >= 3 && znp.commands - before <= 4);
    CHECK(R->state() == ZB_RADIO_ONLINE);
    znp.silent = true;
    CHECK(until(ZB_RADIO_NO_ANSWER, 400000));
    znp.silent = false;
    CHECK(until(ZB_RADIO_ONLINE, 90000));
    CHECK(znp.net.pan == 0x1234 && znp.forms == 1);

    znp_new();
    znp.silent = true;
    start();
    CHECK(until(ZB_RADIO_NO_ANSWER, 60000));
    znp.silent = false;
    CHECK(until(ZB_RADIO_NO_NETWORK, 70000));

    // The maker's own firmware.
    znp_new();
    znp.product = 0;
    start();
    CHECK(until(ZB_RADIO_OLD_FIRMWARE, 5000));
    CHECK_STR(R->version(), "ZNP 2.7.1");
    R->stop();
    CHECK(R->state() == ZB_RADIO_OFF);
}

int main(void)
{
    forming();
    restoring();
    interrupted();
    messages();
    trouble();
    return report("test_zb_znp");
}
