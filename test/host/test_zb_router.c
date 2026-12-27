// SPDX-License-Identifier: GPL-3.0-or-later
//
// The radio as a repeater in another network, against a simulated NCP: how it
// gets there, what it does there, and that the bridge's own network survives.

#include "check.h"
#include "fake_ncp.h"
#include "zb_router.h"

static const zb_radio_t *const OWN = &zb_radio_ezsp, *const RP = &zb_radio_router;

static struct {
    int states, others;
    zb_radio_state_t last;
} above; // what the network code above is told

static void on_state(void *ctx, zb_radio_state_t st)
{
    (void)ctx;
    above.states++;
    above.last = st;
}
static void on_aps(void *ctx, const zb_aps_in_t *in)
{
    (void)ctx;
    (void)in;
    above.others++;
}
static void on_sent(void *ctx, uint16_t tag, bool ok)
{
    (void)ctx;
    (void)tag;
    (void)ok;
    above.others++;
}
static const zb_radio_events_t EV = {.state = on_state, .aps = on_aps, .sent = on_sent};

static const char *state(void)
{
    return zb_router_status()->state;
}

static void run(const zb_radio_t *r, uint32_t ms)
{
    for (uint32_t t = ncp.clock; ncp.clock - t < ms;) {
        r->poll(20);
    }
}

static bool until(const char *st, uint32_t ms)
{
    for (uint32_t t = ncp.clock; strcmp(state(), st) && ncp.clock - t < ms;) {
        RP->poll(20);
    }
    return !strcmp(state(), st);
}

static bool own_until(zb_radio_state_t st)
{
    for (uint32_t t = ncp.clock; OWN->state() != st && ncp.clock - t < 5000;) {
        OWN->poll(20);
    }
    return OWN->state() == st;
}

static zb_network_t network(uint16_t pan, uint8_t channel, uint8_t seed)
{
    zb_network_t n = {.pan = pan, .channel = channel, .tx_power = 20};
    for (uint8_t i = 0; i < 16; i++) {
        n.key[i] = (uint8_t)(seed + i);
        n.tc_key[i] = (uint8_t)(seed + 0x40 + i);
        n.ext_pan[i / 2] = (uint8_t)(seed ^ i);
    }
    return n;
}

static void air(int i, uint16_t pan, uint8_t channel, bool open)
{
    ncp.air[i].net = network(pan, channel, (uint8_t)(0x61 + 9 * i));
    ncp.air[i].open = open;
    ncp.air[i].lqi = (uint8_t)(180 - 20 * i);
}

static void start(void)
{
    memset(&above, 0, sizeof(above));
    RP->start(ncp_port(), &EV);
}

static void there_and_back(void)
{
    ncp_new();
    zb_network_t own = network(0x1234, 20, 0x11), n;
    own.frame_counter = 0;
    OWN->start(ncp_port(), &EV);
    CHECK(own_until(ZB_RADIO_NO_NETWORK) && OWN->form(&own, false) && own_until(ZB_RADIO_ONLINE));
    CHECK(OWN->network(&n) && ncp.concentrator == 1);
    ncp.net.frame_counter = 70000;
    ncp.exports = ncp.policies = ncp.concentrator = 0;

    // Its own network is left, once.
    start();
    CHECK(until("no_network", 5000));
    CHECK(ncp.leaves == 1 && !ncp.joined && !*zb_router_status()->error);
    CHECK(ncp.endpoints == 1);
    CHECK_STR(RP->version(), "EmberZNet 9.1.2.0");
    run(RP, 60000);
    CHECK(ncp.scans == 0 && ncp.joins == 0); // nothing by itself

    // Networks that take nobody don't count.
    air(0, 0x5511, 15, false);
    CHECK(zb_router_search() && !zb_router_search());
    CHECK_STR(state(), "searching");
    CHECK(zb_router_status()->left == 30);
    run(RP, 10000);
    CHECK(zb_router_status()->left >= 18 && zb_router_status()->left <= 20);
    CHECK(until("no_network", 40000));
    CHECK_STR(zb_router_status()->error, "closed");
    CHECK(ncp.scans > 5 && ncp.joins == 0);
    ncp.air[0].net.channel = 0;
    CHECK(zb_router_search() && until("no_network", 40000));
    CHECK_STR(zb_router_status()->error, "none");

    // One is opened while the search is on.
    air(0, 0x5511, 15, false);
    air(1, 0x5522, 25, false);
    CHECK(zb_router_search());
    CHECK_STR(zb_router_status()->error, "");
    run(RP, 9000);
    ncp.air[0].open = true;
    CHECK(until("joining", 9000) && until("online", 5000));
    CHECK(ncp.joins == 1 && ncp.node_type == 2 && ncp.net.pan == 0x5511);
    CHECK(zb_router_status()->channel == 15 && zb_router_status()->pan == 0x5511);

    // How it hears its way to the coordinator.
    CHECK(zb_router_status()->lqi == 0); // no route yet
    ncp.way_home = 0xB222;
    run(RP, 16000);
    CHECK(zb_router_status()->lqi == 200 && !zb_router_status()->direct && zb_router_status()->children == 1);
    ncp.neighbors[0] = 0x0001;
    ncp.neighbors[1] = 0xB222;
    ncp.neighbor_lqi[1] = 90;
    run(RP, 16000);
    CHECK(zb_router_status()->lqi == 90);

    // Restarts of the bridge and crashes of the radio cost nothing.
    start();
    CHECK(until("online", 5000));
    ncp_crash();
    run(RP, 3000);
    CHECK(until("online", 9000) && ncp.leaves == 1 && ncp.joins == 1);

    // The other network's key never came out, nothing was heard above, and it
    // behaved like a guest.
    CHECK(ncp.exports == 0 && ncp.policies == 0 && ncp.concentrator == 0 && ncp.forms == 1);
    CHECK(above.others == 0 && above.states == 1 && above.last == ZB_RADIO_OFF);
    CHECK(!RP->network && !RP->form && !RP->permit);
    CHECK(ncp.bad_commands == 0);

    // The way back, which is also what older firmware does with this radio.
    OWN->start(ncp_port(), &EV);
    CHECK(own_until(ZB_RADIO_LEAVING) && own_until(ZB_RADIO_NO_NETWORK) && ncp.leaves == 2);
    own.frame_counter = 70000 + 100000;
    CHECK(OWN->form(&own, true) && own_until(ZB_RADIO_ONLINE));
    CHECK(OWN->network(&n) && n.pan == 0x1234 && n.channel == 20 && !memcmp(n.key, own.key, 16) &&
          !memcmp(n.tc_key, own.tc_key, 16) && !memcmp(n.ext_pan, own.ext_pan, 8) && n.frame_counter == 170000);
    CHECK((ncp.security_bits & 0x1000) && ncp.join_policy == 2);
    CHECK(ncp.bad_commands == 0);
}

static void join_first(void)
{
    ncp_new();
    air(0, 0x5511, 15, true);
    start();
    CHECK(until("no_network", 5000) && ncp.leaves == 0);
    CHECK(zb_router_search() && until("online", 9000));
}

static void choosing(void)
{
    ncp_new();
    air(0, 0x5511, 15, true);
    air(1, 0x5522, 25, true);
    start();
    CHECK(until("no_network", 5000) && !zb_router_join(0x5511));
    CHECK(zb_router_search() && until("choosing", 9000));
    CHECK(ncp.joins == 0 && zb_router_status()->n_open == 2);
    CHECK(zb_router_status()->open[1].pan == 0x5522 && zb_router_status()->open[1].channel == 25);
    CHECK(zb_router_status()->open[1].lqi == 159); // the better of two answers
    CHECK(!zb_router_join(0x1111) && zb_router_join(0x5522));
    CHECK(until("online", 5000) && ncp.net.pan == 0x5522 && ncp.joins == 1);
    ncp.neighbors[1] = 0x0000;
    ncp.neighbor_lqi[1] = 77;
    run(RP, 16000);
    CHECK(zb_router_status()->lqi == 77 && zb_router_status()->direct); // in range, no route needed

    CHECK(zb_router_leave());
    CHECK_STR(state(), "leaving");
    CHECK(until("no_network", 5000) && !*zb_router_status()->error && !zb_router_status()->channel);

    // Nobody chooses.
    CHECK(zb_router_search() && until("choosing", 9000));
    CHECK(until("no_network", 200000) && ncp.joins == 1);
    CHECK_STR(zb_router_status()->error, "");
}

static void trouble(void)
{
    // Thrown out: it stays out until someone asks.
    join_first();
    ncp_removed(100);
    CHECK(until("no_network", 5000));
    CHECK_STR(zb_router_status()->error, "removed");
    run(RP, 60000);
    CHECK(ncp.joins == 1 && !ncp.joined);

    // The network closes before the join.
    CHECK(zb_router_search());
    run(RP, 2000);
    ncp.air[0].open = false;
    CHECK(until("no_network", 40000) && ncp.joins == 2);
    CHECK_STR(zb_router_status()->error, "failed");

    // The radio starts over during a search.
    CHECK(zb_router_search());
    run(RP, 1000);
    ncp_crash();
    CHECK(until("no_network", 30000));
    run(RP, 60000);
    CHECK_STR(state(), "no_network");
    CHECK(zb_router_search());

    // Firmware too old, and none at all: either is said, and the loop waits.
    ncp_new();
    ncp.version = 13;
    start();
    CHECK(until("old_firmware", 5000) && !zb_router_search());
    uint32_t t = ncp.clock;
    RP->poll(20);
    CHECK(ncp.clock - t == 20);
    ncp_new();
    ncp.silent = true;
    start();
    CHECK(until("no_answer", 60000) && !zb_router_search() && !zb_router_leave());
    RP->stop();
    CHECK_STR(state(), "off");

    // A line that loses frames.
    ncp_new();
    air(0, 0x5511, 15, true);
    ncp.lose_percent = ncp.garble_percent = 8;
    start();
    CHECK(until("no_network", 20000) && zb_router_search());
    CHECK(until("online", 60000));
}

static uint8_t heard[128];
static int heard_n, answers;

static void on_send(const zb_aps_out_t *m)
{
    answers++;
    heard_n = m->len;
    memcpy(heard, m->data, m->len);
    CHECK(m->dst == 0x0000 && m->profile == 0x0104 && m->src_ep == 1 && m->dst_ep == 7);
}

static void ask(uint16_t cluster, uint16_t group, const char *hex)
{
    uint8_t d[64];
    uint8_t n = 0;
    for (unsigned x; sscanf(hex + 2 * n, "%2x", &x) == 1; n++) {
        d[n] = (uint8_t)x;
    }
    answers = 0;
    ncp.on_send = on_send;
    ncp_incoming(10, 0x0000, 0x0104, cluster, 7, 1, group, 200, d, n);
    run(RP, 200);
}

static void answering(void)
{
    join_first();
    // Version, manufacturer, model, power source, and one it doesn't have.
    ask(0x0000, 0, "0042000000040005000700FE7F");
    static const char want[] = "\x18\x42\x01\x00\x00\x00\x20\x08\x04\x00\x00\x42\x0CNamiBridge32\x05\x00\x00\x42\x08Repeater"
                               "\x07\x00\x00\x30\x01\xFE\x7F\x86";
    CHECK(answers == 1 && heard_n == sizeof(want) - 1 && !memcmp(heard, want, sizeof(want) - 1));
    ask(0x0006, 0, "014302");
    CHECK(answers == 1 && heard_n == 5 && !memcmp(heard, "\x18\x43\x0B\x02\x81", 5));
    ask(0x0006, 0, "114302");       // and wants no answer
    CHECK(answers == 0);
    ask(0x0000, 0, "18440B0000");   // an answer
    CHECK(answers == 0);
    ask(0x0000, 0x0100, "00450000"); // to a group
    CHECK(answers == 0);
    ask(0x0000, 0, "04");           // too short
    CHECK(answers == 0);
    CHECK(above.others == 0 && ncp.bad_commands == 0);
}

int main(int argc, char **argv)
{
    ncp_verbose = argc > 1 && !strcmp(argv[1], "-v");
    there_and_back();
    choosing();
    trouble();
    answering();
    return report("test_zb_router");
}
