// SPDX-License-Identifier: GPL-3.0-or-later
//
// The radio as a repeater in another network, against a simulated NCP: how it
// gets there, what it does there, and that the bridge's own network survives.

#include "check.h"
#include "fake_ncp.h"
#include "zb_router.h"
#include "zb_walk.h"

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

static void join_first(bool no_word)
{
    ncp_new();
    ncp.no_word = no_word;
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
    join_first(false);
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
    join_first(false);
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

// ---- The way to the first hop -----------------------------------------------------------

static struct {
    int asked, mute;        // questions, and the first so many get no answer
    uint32_t ms;            // the rest take so long
    uint16_t dst;
    bool wrong;             // answers of another number, and somebody else's
} hop;

static void on_ask(const zb_aps_out_t *m)
{
    if (m->profile || m->cluster != 0x0002) {
        return;
    }
    CHECK(m->src_ep == 0 && m->dst_ep == 0 && m->len == 3 && m->data[1] == (uint8_t)m->dst && m->data[2] == m->dst >> 8);
    hop.dst = m->dst;
    uint8_t a[] = {m->data[0], 0, m->data[1], m->data[2], 0x01, 0x40, 0x8E};
    if (hop.asked++ < hop.mute) {
        return;
    }
    if (hop.wrong) {
        ncp_incoming(5, 0x4444, 0, 0x8002, 0, 0, 0, 200, a, sizeof(a));
        a[0] ^= 0x11;
    }
    ncp_incoming(hop.ms, m->dst, 0, 0x8002, 0, 0, 0, 180, a, sizeof(a));
    hop.ms += 10;
}

static const zb_router_test_t *tested(int mute, uint32_t ms, bool wrong)
{
    memset(&hop, 0, sizeof(hop));
    hop.mute = mute;
    hop.ms = ms;
    hop.wrong = wrong;
    CHECK(zb_router_test() && !zb_router_test() && zb_router_status()->test.running && !zb_router_status()->test.sent);
    for (uint32_t t = ncp.clock; zb_router_status()->test.running && ncp.clock - t < 20000;) {
        RP->poll(5);
    }
    CHECK(!zb_router_status()->test.running && hop.asked == ZB_ROUTER_ASKS);
    return &zb_router_status()->test;
}

static void first_hop(void)
{
    ncp_new();
    start();
    CHECK(until("no_network", 5000));
    CHECK(!zb_router_test() && zb_router_status()->hop == 0xFFFF && !zb_router_status()->n_near);
    const uint8_t looked = zb_router_status()->looked;
    join_first(false);
    const zb_router_status_t *st = zb_router_status();
    CHECK(st->looked != looked && st->power == 20);
    CHECK(st->hop == 0xFFFF && !st->rssi && st->silent_s == UINT32_MAX);
    CHECK(!zb_router_test()); // no way to ask along
    ncp.way_home = 0xB222;
    ncp.neighbors[0] = 0xB222;
    ncp.child = 0xC111;
    run(RP, 16000);
    CHECK(st->hop == 0xB222 && !st->direct && st->n_near == 2 && st->children == 1);
    CHECK_STR(state(), "online");

    ncp.on_send = on_ask;
    const zb_router_test_t *t = tested(0, 20, false);
    CHECK(hop.dst == 0xB222 && t->sent == 4 && t->answered == 4);
    CHECK(t->min >= 20 && t->min <= 40 && t->max >= 50 && t->max <= 75 && t->avg >= t->min && t->avg <= t->max);
    CHECK(st->rssi == -60);     // of its answers
    t = tested(2, 20, false);
    CHECK(t->sent == 4 && t->answered == 2 && t->min && t->max < 60);
    CHECK(t->avg >= t->min && t->avg <= t->max); // nothing of the last test's
    t = tested(4, 20, false);
    CHECK(t->sent == 4 && !t->answered && !t->avg && !t->min && !t->max);
    t = tested(0, 20, true);    // nobody else's, and none to another question
    CHECK(!t->answered);
    t = tested(3, 3500, false); // too late
    CHECK(!t->answered);
    run(RP, 3000);
    CHECK(!zb_router_status()->test.answered);
    CHECK(zb_router_status()->silent_s == UINT32_MAX); // none of that was the coordinator

    // Another way: what the signal was belongs to the old one. The coordinator's word.
    ncp.way_home = 0x0000;
    ncp.neighbors[0] = 0x0000;
    ncp.neighbor_lqi[0] = 150;
    run(RP, 16000);
    CHECK(zb_router_status()->hop == 0x0000 && zb_router_status()->direct && !zb_router_status()->rssi);
    t = tested(0, 20, false);
    CHECK(hop.dst == 0x0000 && t->answered == 4 && zb_router_status()->rssi == -60 && zb_router_status()->silent_s <= 1);
    run(RP, 90000);
    CHECK(zb_router_status()->silent_s >= 89 && zb_router_status()->silent_s <= 92);

    // The radio starts anew in the middle of it.
    CHECK(zb_router_test());
    run(RP, 100);
    ncp_crash();
    for (uint32_t c = ncp.clock; !strcmp(state(), "online") && ncp.clock - c < 5000;) {
        RP->poll(20);
    }
    run(RP, 40);
    CHECK(strcmp(state(), "online") && !zb_router_status()->test.running);
    CHECK(until("online", 9000));
    run(RP, 16000);
    ncp.on_send = on_ask;

    // It ends with the network.
    CHECK(zb_router_test());
    run(RP, 100);
    ncp_removed(10);
    CHECK(until("no_network", 5000));
    CHECK(!zb_router_status()->test.running && !zb_router_status()->test.sent && zb_router_status()->hop == 0xFFFF);
    CHECK(!zb_router_status()->n_near && zb_router_status()->silent_s == UINT32_MAX && !zb_router_test());
    CHECK(above.others == 0 && ncp.bad_commands == 0);
}

// ---- For whoever carries messages ----------------------------------------------------

static struct {
    bool ready, keeps;
    uint32_t ip;
    uint8_t version, status;
    int keys, networks, gone, heard, sent;
    uint8_t key_len, ext[8];
    uint16_t node, profile, cluster;
    uint8_t ep, lqi, len, data[255], tag;
    bool ok;
} cy;

static struct {
    int n;
    uint16_t dst, profile, cluster, options;
    uint8_t src_ep, dst_ep, len, data[128];
} went;

static void c_about(char host[ZB_CARRY_HOST], uint32_t *ip, uint8_t *version)
{
    strcpy(host, "nb-up");
    *ip = cy.ip;
    *version = cy.version;
}

static bool c_ready(void)
{
    return cy.ready;
}

static uint8_t c_key(const uint8_t *key, uint8_t len)
{
    CHECK(!len || key[0] == 0x10);
    cy.keys++;
    cy.key_len = len;
    return cy.status;
}

static bool c_heard(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t lqi, const uint8_t *data, uint8_t len)
{
    cy.heard++;
    cy.node = node;
    cy.profile = profile;
    cy.cluster = cluster;
    cy.ep = ep;
    cy.lqi = lqi;
    cy.len = len;
    memcpy(cy.data, data, len);
    return cy.keeps;
}

static void c_sent(uint8_t tag, bool ok)
{
    cy.sent++;
    cy.tag = tag;
    cy.ok = ok;
}

static const char *c_build(void)
{
    return "9.8.7";
}
static void c_network(const uint8_t ext[8])
{
    if (ext) {
        cy.networks++;
        memcpy(cy.ext, ext, 8);
    } else {
        cy.gone++;
    }
}

static void on_any(const zb_aps_out_t *m)
{
    went.n++;
    went.dst = m->dst;
    went.profile = m->profile;
    went.cluster = m->cluster;
    went.options = ncp.options;
    went.src_ep = m->src_ep;
    went.dst_ep = m->dst_ep;
    went.len = m->len;
    memcpy(went.data, m->data, m->len);
}

static bool says(const char *want, size_t n)
{
    return went.len == n && !memcmp(went.data, want, n);
}
#define SAYS(text) says(text, sizeof(text) - 1)

static void from(uint16_t src, uint16_t profile, uint16_t cluster, uint8_t ep, const char *hex)
{
    uint8_t d[64];
    uint8_t n = 0;
    for (unsigned x; sscanf(hex + 2 * n, "%2x", &x) == 1; n++) {
        d[n] = (uint8_t)x;
    }
    went.n = cy.heard = cy.keys = 0;
    ncp_incoming(10, src, profile, cluster, ep, profile ? 1 : 0, 0, 170, d, n);
    run(RP, 200);
}

static void carrying(void)
{
    static const zb_carrier_t C = {.about = c_about, .ready = c_ready, .key = c_key, .heard = c_heard, .sent = c_sent, .network = c_network, .build = c_build};
    memset(&cy, 0, sizeof(cy));
    memset(&went, 0, sizeof(went));
    cy.version = 1;
    cy.ip = 0xC0A80A05;
    cy.keeps = true;
    zb_router_carrier(&C);
    join_first(true); // which network it is in is told once the radio says it
    ncp.on_send = on_any;
    CHECK(!cy.networks);
    ncp.no_word = false;
    run(RP, 16000);
    CHECK(cy.networks && !memcmp(cy.ext, ncp.net.ext_pan, 8));
    const int gone = cy.gone; // it was in none before
    zb_router_self_t me;
    zb_router_self(&me);
    CHECK(me.online && me.node == 0x3A7C && !memcmp(me.ieee, ncp_eui, 8) && me.silent_s == UINT32_MAX);

    // What it is, where, and whether it carries. Of the last, 0 is no.
    from(0x0000, 0x0104, 0xFCA0, 7, "004200080009000A000B00");
    CHECK(went.n == 1 && went.dst_ep == 7 && SAYS("\x18\x42\x01\x08\x00\x00\x42\x05nb-up\x09\x00\x00\x23\x05\x0A\xA8\xC0\x0A\x00\x00\x20\x01\x0B\x00\x86"));
    // How it is connected: the first hop, LQI, RSSI, children, neighbors, versions.
    from(0x0000, 0x0104, 0xFCA0, 7, "004200010002000300040005000600");
    CHECK(SAYS("\x18\x42\x01\x01\x00\x00\x21\xFF\xFF\x02\x00\x00\x20\x00\x03\x00\x00\x28\xC4\x04\x00\x00\x20\x01\x05\x00\x00\x20\x01"
               "\x06\x00\x00\x42\x05""9.8.7"));
    from(0x0000, 0x0104, 0xFCA0, 7, "00420007000000");
    CHECK(went.n == 1 && went.len >= 13 && !memcmp(went.data, "\x18\x42\x01\x07\x00\x00\x42\x07""9.1.2.0", 15));
    cy.version = 0;
    from(0x0000, 0x0104, 0xFCA0, 7, "0042000A00");
    CHECK(SAYS("\x18\x42\x01\x0A\x00\x00\x20\x00"));
    cy.version = 1;

    // The key: from the coordinator, and nobody else.
    from(0x0000, 0x0104, 0xFCA0, 1, "014300101112131415161718191A1B1C1D1E1F");
    CHECK(cy.keys == 1 && cy.key_len == 16 && went.n == 1 && SAYS("\x18\x43\x0B\x00\x00"));
    from(0x0000, 0x0104, 0xFCA0, 1, "014400");
    CHECK(cy.keys == 1 && cy.key_len == 0 && SAYS("\x18\x44\x0B\x00\x00"));
    from(0x5522, 0x0104, 0xFCA0, 1, "014500101112131415161718191A1B1C1D1E1F");
    CHECK(!cy.keys && went.n == 1 && went.dst == 0x5522 && SAYS("\x18\x45\x0B\x00\x7E"));
    cy.status = 0x85;
    from(0x0000, 0x0104, 0xFCA0, 1, "1146001011");
    CHECK(cy.keys == 1 && cy.key_len == 2 && SAYS("\x18\x46\x0B\x00\x85")); // told though nobody asked
    cy.status = 0;
    from(0x0000, 0x0104, 0xFCA0, 1, "114700101112131415161718191A1B1C1D1E1F");
    CHECK(cy.keys == 1 && !went.n);

    // Without a key it says nothing by itself, and what devices command is not for it.
    went.n = 0;
    run(RP, 400000);
    CHECK(!went.n);
    cy.keeps = false;
    from(0xB222, 0x0104, 0x0006, 3, "010502");
    CHECK(went.n == 1 && SAYS("\x18\x05\x0B\x02\x81"));
    cy.keeps = true;

    // With one it tells where it is, every five minutes and as soon as that changes.
    ncp.deliver = 0;
    ncp.neighbors[0] = 0xB222;
    cy.ready = true;
    went.n = cy.heard = 0;
    run(RP, 500);
    CHECK(went.n == 1 && went.dst == 0x0000 && went.profile == 0x0104 && went.cluster == 0xFCA0 && went.src_ep == 1 && went.dst_ep == 1);
    CHECK(went.data[0] == 0x18 && went.data[2] == 0x0A && !memcmp(went.data + 3, "\x08\x00\x42\x05nb-up\x09\x00\x23\x05\x0A\xA8\xC0", 16) && went.len == 19);
    CHECK(went.options != 0x0040 && !cy.heard); // that one may look for a route
    run(RP, 2000);
    CHECK(cy.heard == 1 && cy.node == 0x3A7C && cy.cluster == 0xFCA0 && cy.len == 19 && !memcmp(cy.data, went.data, 19)); // the other way
    zb_router_self(&me);
    CHECK(me.silent_s >= 400 && me.silent_s < 420); // since it answered the coordinator
    ncp.deliver = 1;
    went.n = 0;
    run(RP, 290000);
    CHECK(!went.n);
    run(RP, 10000);
    CHECK(went.n == 1 && cy.heard == 1);
    zb_router_self(&me);
    CHECK(me.silent_s < 10);
    cy.ip++;
    run(RP, 300);
    CHECK(went.n == 2 && went.data[15] == 0x06);
    cy.ip = 0; // off the home's network
    run(RP, 700000);
    CHECK(went.n == 2);
    zb_router_self(&me);
    CHECK(me.silent_s >= 699 && me.silent_s < 720);
    from(0x5522, 0x0104, 0x0000, 1, "0042000500");
    run(RP, 300);
    zb_router_self(&me);
    CHECK(went.n == 1 && me.silent_s >= 699); // what somebody else got says nothing of the coordinator
    cy.ip = 0xC0A80A05;
    run(RP, 300);
    CHECK(went.n == 2);
    zb_router_self(&me);
    CHECK(me.silent_s < 10);

    // A device's own word is handed on, and answered if it was kept and the device wants to know.
    from(0xB222, 0x0104, 0x0006, 3, "08070A00001001");
    CHECK(cy.heard == 1 && cy.node == 0xB222 && cy.profile == 0x0104 && cy.cluster == 6 && cy.ep == 3 && cy.lqi == 170 && cy.len == 7 && cy.data[6] == 1);
    CHECK(went.n == 1 && went.dst == 0xB222 && went.cluster == 6 && went.src_ep == 1 && went.dst_ep == 3 && SAYS("\x10\x07\x0B\x0A\x00"));
    CHECK(went.options == 0x0040); // straight to it
    from(0xB222, 0x0104, 0x0006, 3, "18070A00001001");
    CHECK(cy.heard == 1 && !went.n);
    from(0xB222, 0x0104, 0x0006, 3, "0807010000001001"); // the answer to a read
    CHECK(cy.heard == 1 && !went.n);
    from(0xB222, 0x0104, 0x0006, 3, "0C5F1107FD01"); // a maker's own command
    CHECK(cy.heard == 1 && !went.n);
    from(0xB222, 0x0104, 0x0006, 3, "0D5F1107FD01");
    CHECK(cy.heard == 1 && went.n == 1 && SAYS("\x14\x5F\x11\x07\x0B\xFD\x00"));
    from(0xB222, 0x0104, 0x0006, 3, "010502"); // a key, bound to this router
    CHECK(cy.heard == 1 && went.n == 1 && SAYS("\x18\x05\x0B\x02\x00"));
    cy.keeps = false;
    from(0xB222, 0x0104, 0x0006, 3, "08070A00001001");
    CHECK(cy.heard == 1 && !went.n);
    cy.keeps = true;
    from(0xB222, 0, 0x8021, 0, "0900");
    CHECK(cy.heard == 1 && !cy.profile && cy.cluster == 0x8021 && !cy.ep && cy.len == 2 && !went.n);
    from(0xB222, 0, 0x0006, 0, "0900");
    CHECK(!cy.heard);
    from(0xB222, 0x0104, 0x0000, 3, "0042000500"); // what this is, is nobody else's to say
    CHECK(!cy.heard && went.n == 1 && went.dst == 0xB222);
    from(0x0000, 0x0104, 0x0006, 7, "014302");
    CHECK(!cy.heard && SAYS("\x18\x43\x0B\x02\x81"));

    // Who is near, read anew when that is wanted and it isn't fresh.
    const zb_neighbor_t *near;
    ncp.child = 0xC111;
    run(RP, 31000);
    CHECK(zb_router_near(&near, false) == 2 && near[0].node == 0xB222 && near[0].ieee[0] == 0x22 && near[0].ieee[2] == 0xB2 && near[1].node == 0xC111 && near[1].ieee[0] == 0xC1);
    ncp.neighbors[1] = 0xB333;
    ncp.neighbor_lqi[1] = 90;
    CHECK(zb_router_near(&near, false) == 2);
    int commands = ncp.commands;
    run(RP, 100);
    commands = ncp.commands;
    zb_router_near(&near, false);
    CHECK(ncp.commands == commands);
    uint32_t t = ncp.clock;
    while (zb_router_near(&near, true) != 3 && ncp.clock - t < 4000) {
        run(RP, 100);
    }
    CHECK(near[1].node == 0xB333 || near[2].node == 0xB333);
    commands = ncp.commands;
    zb_router_near(&near, true);
    CHECK(ncp.commands == commands);

    // To one of them, and what became of it. No number goes to the coordinator's.
    went.n = cy.sent = 0;
    CHECK(zb_router_send(0xB222, 0x0104, 0x0006, 3, 0x85, (const uint8_t *)"\x01\x42\x02", 3));
    run(RP, 200);
    CHECK(went.n == 1 && went.dst == 0xB222 && went.src_ep == 1 && went.dst_ep == 3 && went.options == 0x0040 && SAYS("\x01\x42\x02"));
    CHECK(cy.sent == 1 && cy.tag == 0x85 && cy.ok);
    ncp.deliver = 0;
    CHECK(zb_router_send(0xB222, 0, 0x0021, 0, 0xFF, (const uint8_t *)"\x09\x01", 2));
    run(RP, 3000);
    CHECK(went.src_ep == 0 && went.dst_ep == 0 && cy.sent == 2 && cy.tag == 0xFF && !cy.ok);
    zb_router_self(&me);
    CHECK(me.silent_s > 30);
    ncp.deliver = 1;
    ncp.refuse_sends = true;
    CHECK(!zb_router_send(0xB222, 0x0104, 0x0006, 3, 0x86, (const uint8_t *)"\x01\x42\x02", 3));
    ncp.refuse_sends = false;

    // The module starts anew, and it is the same network.
    ncp_crash();
    run(RP, 10000);
    CHECK_STR(state(), "online");
    CHECK(cy.gone == gone && !memcmp(cy.ext, ncp.net.ext_pan, 8));
    // Out of it: told once, and nobody is near any more.
    ncp_removed(10);
    CHECK(until("no_network", 5000));
    CHECK(cy.gone == gone + 1 && zb_router_near(&near, true) == 0);
    zb_router_self(&me);
    CHECK(!me.online && me.silent_s == UINT32_MAX);
    went.n = 0;
    run(RP, 400000);
    CHECK(!went.n);
    CHECK(ncp.bad_commands == 0);
    zb_router_carrier(NULL);
}

// ---- The map ---------------------------------------------------------------------------

static struct {
    int asked, late;        // questions; the coordinator answers none while late is set
    uint16_t options;
} walk;

static void nothing(void) {}
static int64_t some_time(void)
{
    return 1700000000;
}

// The coordinator hears two routers, and each of them the other one.
static void on_walk(const zb_aps_out_t *m)
{
    on_any(m);
    if (m->profile || (m->cluster != 0x0031 && m->cluster != 0x0032)) {
        return;
    }
    CHECK(m->to == ZB_TO_NODE && !m->src_ep && !m->dst_ep && m->len == 2);
    walk.asked++;
    walk.options = ncp.options;
    uint8_t b[60] = {m->data[0], 0};
    zb_wr_t w = zb_wr(b, sizeof(b));
    w.len = 2;
    if (m->cluster == 0x0032) {
        zb_wn(&w, (const uint8_t *)"\x01\x00\x01\x00\x00\x00\x00\x00", 8);
    } else {
        const uint16_t to = m->dst == 0xB222 ? 0xB333 : 0xB222;
        zb_wn(&w, (const uint8_t *)"\x01\x00\x01", 3);
        zb_wfill(&w, 0, 16);
        zb_w16(&w, to);
        zb_wn(&w, (const uint8_t *)"\x25\x02\x01\xB4", 4);
    }
    if (!walk.late || m->dst) {
        ncp_incoming(50, m->dst, 0, m->cluster | 0x8000, 0, 0, 0, 180, b, w.len);
    }
}

static void drawing(void)
{
    static const zb_carrier_t C = {.about = c_about, .ready = c_ready, .key = c_key, .heard = c_heard, .sent = c_sent,
                                   .network = c_network, .build = c_build};
    memset(&cy, 0, sizeof(cy));
    memset(&walk, 0, sizeof(walk));
    ncp_new();
    zb_router_carrier(&C);
    zb_walk_host(nothing, nothing, some_time);
    start();
    CHECK(until("no_network", 5000));
    CHECK(!zb_router_map() && !zb_walk(true));
    join_first(false);
    ncp.way_home = ncp.neighbors[0] = 0xB222;
    ncp.child = 0xC111;
    ncp.on_send = on_walk;
    ncp.deliver = 1;
    run(RP, 3000);
    walk.late = 1;
    CHECK(zb_router_map() && zb_walk(true) && !zb_router_map());
    CHECK(zb_walk(true)->n_nodes == 4 && zb_walk(true)->map.n_links == 2 && zb_walk(true)->map.n_routes == 1);
    run(RP, 1000);
    // Whoever carries messages goes on meanwhile, in both directions.
    CHECK(zb_walk(true) && walk.asked);
    const int asked = walk.asked, gone = cy.gone;
    CHECK(zb_router_send(0xB222, 0x0104, 0x0006, 3, 0x85, (const uint8_t *)"\x01\x42\x02", 3));
    run(RP, 200);
    CHECK(cy.sent == 1 && cy.tag == 0x85 && cy.ok);
    cy.ready = cy.keeps = true;
    from(0xB222, 0x0104, 0x0006, 3, "18420A00001001");
    CHECK(cy.heard == 1 && walk.asked == asked);
    CHECK(until("online", 100));
    run(RP, 8000);
    CHECK(!zb_walk(true) && zb_walk(false)->map.at && zb_walk(false)->map.n_silent == 1 && !zb_walk(false)->map.silent[0]);
    CHECK(walk.options & 0x0100); // over as many steps as it takes
    walk.late = 0;
    CHECK(zb_router_map());
    run(RP, 2000);
    const zb_walk_t *w = zb_walk(false);
    CHECK(!zb_walk(true) && w->n_nodes == 5 && w->map.n_links == 5 && w->map.n_routes == 3 && !w->map.n_silent && w->map.asked == 3);
    CHECK(cy.gone == gone && above.others == 0);

    // While the first hop is tried nothing else is asked.
    zb_aps_in_t in = {.src = 0xB222};
    zb_walk_told(&in); // to nothing
    CHECK(zb_router_map());
    run(RP, 40);
    CHECK(zb_router_test());
    walk.asked = 0;
    run(RP, 6000);
    CHECK(zb_router_status()->test.sent == 2 && zb_router_status()->test.running && !walk.asked && zb_walk(true));
    run(RP, 20000);
    CHECK(!zb_router_status()->test.running && !zb_walk(true) && zb_walk(false)->n_nodes == 5);

    // The module starts anew in the middle of it: the one before is still the network's.
    CHECK(zb_router_map());
    run(RP, 40);
    ncp_crash();
    run(RP, 10000);
    CHECK_STR(state(), "online");
    CHECK(!zb_walk(true) && zb_walk(false)->n_nodes == 5);
    CHECK(zb_router_map());
    run(RP, 40);
    CHECK(zb_walk(true));
    ncp_removed(10);
    CHECK(until("no_network", 5000));
    CHECK(!zb_walk(true) && !zb_walk(false)->n_nodes && !zb_router_map());
    CHECK(above.others == 0 && ncp.bad_commands == 0);
    zb_router_carrier(NULL);
}

int main(int argc, char **argv)
{
    ncp_verbose = argc > 1 && !strcmp(argv[1], "-v");
    there_and_back();
    choosing();
    trouble();
    answering();
    first_hop();
    carrying();
    drawing();
    return report("test_zb_router");
}
