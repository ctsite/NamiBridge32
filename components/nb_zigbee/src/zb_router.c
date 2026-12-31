// SPDX-License-Identifier: GPL-3.0-or-later
//
// See zb_router.h. The order of the commands is ZigRouter's, which does this
// on the same module.

#include "nb_features.h"
#ifdef USE_ZIGBEE_REPEATER

#include "zb_router.h"

#include "zb_radio_ezsp.h"
#include "zb_walk.h"
#include "zb_zcl.h"

#include <stdio.h>
#include <stdlib.h>

#define SEARCH_MS 30000     // passes of about 4 s repeat until something is found
#define HOPS_MAX 40
#define CARRY 0xFCA0        // the cluster of routers that carry messages over Wi-Fi
#define TAG_TELL 1          // the report with its name and address,
#define TAG_HOME 2          // and answers to the coordinator
#define TELL_MS 300000
#define NEAR_MS 2000
#define ASK_MS 3000         // for an answer to the test,
#define ASK_GAP_MS 500      // and from one question to the next

static const char *TAG = "repeater";
static const char SEARCHING[] = "searching", CHOOSING[] = "choosing", JOINING[] = "joining";

static struct {
    const zb_port_t *port;
    const char *doing;      // one of the above, else NULL: the radio's state
    zb_router_status_t st;
    bool closed;            // heard one that takes nobody
    uint32_t at;            // when this state began, or was last looked at
    uint32_t search_at;
    zb_neighbor_t *near;    // HOPS_MAX of them, on the heap: a bridge with a network of its own needs none
    int n_near;
    uint32_t near_ms;
    uint16_t node;
    bool told, heard;       // it was told where this is; the coordinator confirmed something,
    uint32_t told_ms, told_ip;
    uint32_t heard_ms;      // at this time
    uint8_t seq, tell[80], n_tell;
    bool spoke;             // the coordinator said something,
    uint32_t spoke_ms;      // at this time
    struct {
        uint16_t node;
        uint8_t seq;
        bool waiting;
        uint32_t at, total;
    } ask;                  // the question of the test that is out
} r;

static uint64_t up_ms;      // since the bridge began, whatever becomes of the radio
static uint32_t up_seen;

static const zb_carrier_t *carrier;

static uint32_t now(void)
{
    return r.port->now_ms(r.port->ctx);
}

static zb_radio_state_t radio(void)
{
    return zb_radio_ezsp.state();
}

static void no_network(const char *why)
{
    r.doing = NULL;
    const uint8_t looked = r.st.looked;
    memset(&r.st, 0, sizeof(r.st));
    r.st.error = why;
    r.st.hop = 0xFFFF;
    r.st.looked = looked + 1;
    r.n_near = 0;
    r.told = r.heard = r.spoke = false;
    zb_walk_drop(); // the next network is another
    ez_enter(ZB_RADIO_NO_NETWORK);
}

static void left(void)
{
    if (carrier) {
        carrier->network(NULL);
    }
}

static void begin_state(zb_radio_state_t st)
{
    r.doing = NULL;
    r.at = now();
    ez_enter(st);
}

// ---- On a network -----------------------------------------------------------

static void look(void)
{
    zb_network_t n = {0};
    uint8_t type;
    if (ez_get_network(&type, &n)) {
        r.st.channel = n.channel;
        r.st.pan = n.pan;
        if (carrier) {
            carrier->network(n.ext_pan);
        }
    }
    if (ez_ask(CMD_GET_NODE_ID)) {
        const uint16_t node = zb_u16(ez_reply());
        r.node = ez_reply()->bad ? r.node : node;
    }
    zb_neighbor_t *near = r.near;
    const int count = r.n_near = near ? zb_radio_ezsp.neighbors(near, HOPS_MAX) : 0;
    r.near_ms = now();
    const uint16_t was = r.st.hop;
    uint16_t hop = zb_radio_ezsp.next_hop(0x0000);
    r.st.children = 0;
    r.st.lqi = 0;
    for (int i = 0; i < count && hop == 0xFFFF; i++) {
        if (near[i].type == 1 && near[i].node == 0x0000) {
            hop = 0x0000; // a coordinator in range needs no route
        }
    }
    for (int i = 0; i < count; i++) {
        if (near[i].type == 2) {
            r.st.children++;
        } else if (near[i].node == hop) {
            r.st.lqi = near[i].lqi;
        }
    }
    r.st.direct = hop == 0x0000;
    r.st.hop = hop;
    r.st.rssi = hop == was ? r.st.rssi : 0;
    r.st.power = EZ_TX_POWER;
    r.st.n_near = (uint8_t)count;
    r.st.looked++;
}

static void online(void)
{
    ez_up();
    zb_logf(r.port, 'I', TAG, "On the network");
    r.st.error = "";
    begin_state(ZB_RADIO_ONLINE);
    look();
}

// The coordinator can remove a router or have it rejoin at any time, and the
// stack's callback comes while that is still going on. What counts is the
// state, asked again until it settles.
static void check(void)
{
    if (!ez_ask(CMD_NETWORK_STATE)) {
        return;
    }
    const uint8_t net = zb_u8(ez_reply());
    if (ez_reply()->bad) {
        return;
    }
    if (net == 0) {
        zb_logf(r.port, 'W', TAG, "Removed from the network");
        no_network("removed");
        left();
    } else if (net != 2) {
        if (radio() == ZB_RADIO_ONLINE) {
            begin_state(ZB_RADIO_RESUMING);
        }
    } else if (radio() == ZB_RADIO_ONLINE) {
        look();
    } else {
        online();
    }
}

static void rt_begin(void)
{
    static const uint16_t in[] = {0x0000, CARRY};
    ez_configure();
    ez_endpoint(1, 0x0104, 0x0008, in, carrier ? 2 : 1, NULL, 0); // a range extender
    if (ezsp_link() != EZSP_UP) {
        return;
    }
    ARGS(w, 2);
    zb_w16(&w, 0);
    const uint32_t st = ez_cmd(CMD_NETWORK_INIT, &w);
    zb_network_t n;
    uint8_t type = 0;
    if (st != ST_OK) {
        if (st != ST_NOT_JOINED) {
            ez_expect("Network start", st);
        } else {
            left();
        }
        no_network("");
    } else if (ez_get_network(&type, &n) && type == 1) {
        zb_logf(r.port, 'W', TAG, "Leaving the bridge's own network; the settings have it");
        zb_router_leave();
    } else {
        begin_state(ZB_RADIO_RESUMING);
    }
}

// ---- Finding one ------------------------------------------------------------

static bool pass(void)
{
    ARGS(w, 6);
    zb_w8(&w, 1); // active: asks each channel who is there
    zb_w32(&w, EZ_CHANNELS);
    zb_w8(&w, 4);
    if (!ez_expect("Search", ez_cmd(CMD_START_SCAN, &w))) {
        no_network("failed");
        return false;
    }
    r.doing = SEARCHING;
    r.at = now();
    return true;
}

static void found(zb_rd_t *f)
{
    zb_router_status_t *s = &r.st;
    zb_open_t n;
    n.channel = zb_u8(f);
    n.pan = zb_u16(f);
    zb_bytes(f, n.ext, 8);
    const bool open = zb_u8(f);
    const uint8_t profile = zb_u8(f);
    n.update_id = zb_u8(f);
    n.lqi = zb_u8(f);
    if (r.doing != SEARCHING || f->bad || profile != 2) {
        return;
    }
    if (!open) {
        r.closed = true;
        return;
    }
    int i = 0;
    while (i < s->n_open && memcmp(s->open[i].ext, n.ext, 8)) {
        i++;
    }
    if (i == s->n_open && i < ZB_OPEN_MAX) {
        s->open[s->n_open++] = n;
    } else if (i < s->n_open && n.lqi > s->open[i].lqi) {
        s->open[i] = n; // the same network, from a nearer router
    }
}

// Joins with the well-known link key, as devices without an install code do;
// the network's key comes encrypted with it.
static void join(int i)
{
    const zb_open_t n = r.st.open[i];
    ARGS(w, 48);
    zb_w16(&w, 0x0004 | 0x0100 | 0x0800 | 0x1000);
    zb_wn(&w, EZ_WELL_KNOWN_KEY, ZB_KEY_LEN);
    zb_wfill(&w, 0, ZB_KEY_LEN + 1 + 8);
    ARGS(k, 24);
    zb_wfill(&k, 0, 8);
    zb_wn(&k, EZ_WELL_KNOWN_KEY, ZB_KEY_LEN);
    ARGS(j, 24);
    zb_w8(&j, 2); // a router
    zb_wn(&j, n.ext, 8);
    zb_w16(&j, n.pan);
    zb_w8(&j, EZ_TX_POWER);
    zb_w8(&j, n.channel);
    zb_w8(&j, 0);
    zb_w16(&j, 0);
    zb_w8(&j, n.update_id);
    zb_w32(&j, EZ_CHANNELS);
    if (!ez_expect("Security state", ez_cmd(CMD_SET_SECURITY, &w)) ||
        !ez_expect("Security options", ez_value(0x0A, 0x0010 | 0x0020, 2)) ||
        !ez_expect("Key table", ez_cmd(CMD_CLEAR_KEYS, NULL)) ||
        !ez_expect("Joining key", ez_cmd(CMD_IMPORT_TRANSIENT_KEY, &k)) || !ez_expect("Join", ez_cmd(CMD_JOIN, &j))) {
        no_network("failed");
        return;
    }
    zb_logf(r.port, 'I', TAG, "Joining a network on channel %u", n.channel);
    r.doing = JOINING;
    r.at = now();
}

static void pass_done(zb_rd_t *f)
{
    zb_u8(f); // channel
    // With a status it is about one channel; the last one is OK.
    if (zb_u32(f) != ST_OK || r.doing != SEARCHING) {
        return;
    }
    if (!r.st.n_open && now() - r.search_at < SEARCH_MS) {
        pass();
    } else if (!r.st.n_open) {
        no_network(r.closed ? "closed" : "none");
    } else if (r.st.n_open == 1) {
        join(0);
    } else {
        r.doing = CHOOSING; // which of them is not for us to guess
        r.at = now();
    }
}

// ---- Callbacks and time -----------------------------------------------------

static void rt_event(uint16_t id, zb_rd_t *f)
{
    if (id == CB_NETWORK_FOUND) {
        found(f);
    } else if (id == CB_SCAN_COMPLETE) {
        pass_done(f);
    } else if (id == CB_STACK_STATUS) {
        const uint32_t st = zb_u32(f);
        const zb_radio_state_t was = radio();
        if (was == ZB_RADIO_LEAVING) {
            if (st == ST_NETWORK_DOWN) {
                zb_logf(r.port, 'I', TAG, "Left the network");
                no_network("");
                left();
            }
        } else if (st == ST_NETWORK_UP) {
            online();
        } else if (r.doing == JOINING) {
            zb_logf(r.port, 'W', TAG, "Joining failed: status 0x%X", (unsigned)st);
            no_network("failed");
        } else if (was == ZB_RADIO_ONLINE || was == ZB_RADIO_RESUMING) {
            check();
        }
    }
}

// Tells the coordinator where it is on the home's network: every five minutes, and
// as soon as that changes. That the coordinator confirms it is how it knows that
// the way over Zigbee is open.
static void tell_tick(void)
{
    if (!carrier || r.doing || radio() != ZB_RADIO_ONLINE || !carrier->ready()) {
        return;
    }
    char host[ZB_CARRY_HOST] = "";
    uint32_t ip = 0;
    uint8_t version = 0;
    carrier->about(host, &ip, &version);
    if (!ip || (r.told && ip == r.told_ip && now() - r.told_ms < TELL_MS)) {
        return;
    }
    zb_wr_t w = zb_wr(r.tell, sizeof(r.tell));
    zb_w8(&w, 0x18);
    zb_w8(&w, r.seq++);
    zb_w8(&w, 0x0A);
    zb_w16(&w, 0x0008);
    zb_w8(&w, ZT_STRING);
    zb_w8(&w, (uint8_t)strlen(host));
    zb_wn(&w, (const uint8_t *)host, strlen(host));
    zb_w16(&w, 0x0009);
    zb_w8(&w, ZT_U32);
    zb_w32(&w, ip);
    r.n_tell = (uint8_t)w.len;
    const zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = 0x0000, .profile = 0x0104, .cluster = CARRY, .src_ep = 1, .dst_ep = 1,
                            .tag = TAG_TELL, .data = r.tell, .len = r.n_tell};
    r.told = true;
    r.told_ip = ip;
    r.told_ms = now();
    zb_radio_ezsp.send(&o);
}

// ---- The way to the first hop -----------------------------------------------------

static void test_tick(void)
{
    zb_router_test_t *t = &r.st.test;
    if (!t->running || r.doing || radio() != ZB_RADIO_ONLINE) {
        return;
    }
    const uint32_t since = now() - r.ask.at;
    if (r.ask.waiting && since >= ASK_MS) {
        r.ask.waiting = false;
    }
    if (r.ask.waiting || (t->sent && since < ASK_GAP_MS)) {
        return;
    }
    if (t->sent == ZB_ROUTER_ASKS) {
        t->running = false;
        zb_logf(r.port, 'I', TAG, "Asked 0x%04X %u times: %u answers, %u ms on average", r.ask.node, t->sent, t->answered, t->avg);
        return;
    }
    r.ask.seq = r.seq++ & 0x7F; // the stack uses the upper half
    const uint8_t who[] = {r.ask.seq, (uint8_t)r.ask.node, (uint8_t)(r.ask.node >> 8)};
    r.ask.at = now();
    r.ask.waiting = zb_router_send(r.ask.node, 0, 0x0002, 0, 0, who, sizeof(who));
    t->sent++;
}

// An answer to that, a node descriptor.
static void answered(const zb_aps_in_t *in)
{
    zb_router_test_t *t = &r.st.test;
    if (!r.ask.waiting || in->src != r.ask.node || !in->len || in->data[0] != r.ask.seq) {
        return;
    }
    const uint32_t took = now() - r.ask.at;
    const uint16_t ms = took ? (uint16_t)took : 1; // less than ASK_MS
    r.ask.waiting = false;
    r.ask.total = t->answered ? r.ask.total + ms : ms;
    t->min = !t->answered || ms < t->min ? ms : t->min;
    t->max = ms > t->max ? ms : t->max;
    t->answered++;
    t->avg = (uint16_t)((r.ask.total + t->answered / 2) / t->answered);
}

// ---- The map ------------------------------------------------------------------------

static bool ask_far(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len)
{
    const zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = node, .cluster = cluster, .data = data, .len = len};
    return zb_radio_ezsp.send(&o);
}

static void draw_tick(void)
{
    const zb_radio_state_t st = radio();
    if (st == ZB_RADIO_ONLINE && !r.doing) {
        if (!r.st.test.running) { // that one measures how long an answer takes
            zb_walk_tick(now(), ask_far);
        }
    } else if (st != ZB_RADIO_RESUMING && st != ZB_RADIO_STARTING) {
        zb_walk_stop();
    }
}

bool zb_router_map(void)
{
    const zb_neighbor_t *near;
    if (r.doing || radio() != ZB_RADIO_ONLINE) {
        return false;
    }
    const int n = zb_router_near(&near, true);
    return radio() == ZB_RADIO_ONLINE && zb_walk_start(r.node, r.st.hop, near, n, now());
}

static void rt_tick(void)
{
    up_ms += now() - up_seen;
    up_seen = now();
    tell_tick();
    test_tick();
    draw_tick();
    const uint32_t since = now() - r.at;
    if (r.doing) {
        if (since > (r.doing == CHOOSING ? 180000 : 30000)) {
            no_network(r.doing == CHOOSING ? "" : "failed");
        }
    } else if (radio() == ZB_RADIO_LEAVING && since > 10000) {
        ez_enter(ZB_RADIO_STARTING); // from the beginning
    } else if ((radio() == ZB_RADIO_RESUMING && since > 2000) || (radio() == ZB_RADIO_ONLINE && since > 15000)) {
        r.at = now();
        check();
    }
}

// One attribute's value with its type before it. False: there is none.
static bool put_attribute(zb_wr_t *w, uint16_t cluster, uint16_t attr)
{
    char host[ZB_CARRY_HOST] = "";
    const char *text = NULL;
    uint32_t v = 0;
    uint8_t type = 0;
    if (cluster == 0x0000) {
        text = attr == 0x0004 ? "NamiBridge32" : attr == 0x0005 ? "Repeater" : NULL;
        type = text ? ZT_STRING : attr == 0x0000 ? ZT_U8 : attr == 0x0007 ? ZT_ENUM8 : 0;
        v = attr == 0x0000 ? 8 : 1; // ZCL version; on mains power
    } else if (cluster == CARRY && carrier) {
        uint32_t ip = 0;
        uint8_t version = 0;
        carrier->about(host, &ip, &version);
        // Since when it runs, the first hop with its LQI and RSSI, how many children
        // and neighbors, both versions, and where it is on the home's network.
        const uint32_t num[] = {(uint32_t)(up_ms / 1000), r.st.hop, r.st.lqi, (uint8_t)r.st.rssi, r.st.children,
                                (uint32_t)(r.st.n_near - r.st.children), 0, 0, 0, ip, version};
        static const uint8_t TYPE[] = {ZT_U32, ZT_U16, ZT_U8, ZT_S8, ZT_U8, ZT_U8, ZT_STRING, ZT_STRING, ZT_STRING, ZT_U32, ZT_U8};
        const char *radio = strrchr(zb_radio_ezsp.version(), ' '); // without its name
        text = attr == 0x0006 ? carrier->build() : attr == 0x0007 ? (radio ? radio + 1 : "") : attr == 0x0008 ? host : NULL;
        type = attr < sizeof(TYPE) ? TYPE[attr] : 0;
        v = type ? num[attr] : 0;
    }
    if (!type) {
        return false;
    }
    zb_w8(w, 0);
    zb_w8(w, type);
    if (text) {
        zb_w8(w, (uint8_t)strlen(text));
        zb_wn(w, (const uint8_t *)text, strlen(text));
    } else if (type == ZT_U32) {
        zb_w32(w, v);
    } else if (type == ZT_U16) {
        zb_w16(w, (uint16_t)v);
    } else {
        zb_w8(w, (uint8_t)v);
    }
    return true;
}

// A device's own word, for the bridge that has it carried. If the device wants to
// know that it arrived, it asks this router. False: nobody takes it.
static bool hand_on(const zb_aps_in_t *in, const zcl_hdr_t *h)
{
    if (in->len > 255 || !carrier->heard(in->src, in->profile, in->cluster, in->src_ep, in->lqi, in->data, (uint8_t)in->len)) {
        return false;
    }
    if (h->no_default_rsp || (!h->cluster_specific && h->cmd != 0x0A)) {
        return true;
    }
    const zcl_hdr_t a = {.manuf_specific = h->manuf_specific, .from_server = !h->from_server, .no_default_rsp = true,
                         .manuf = h->manuf, .seq = h->seq, .cmd = 0x0B};
    ARGS(w, 16);
    zcl_put_header(&w, &a);
    zb_w8(&w, h->cmd);
    zb_w8(&w, 0);
    zb_router_send(in->src, in->profile, in->cluster, in->src_ep, 0, w_b, (uint8_t)w.len);
    return true;
}

// Somebody in that network asks what this is, or tells something.
static void rt_aps(void *ctx, const zb_aps_in_t *in)
{
    (void)ctx;
    zb_rd_t f = zb_rd(in->data, in->len);
    zcl_hdr_t h;
    if (in->broadcast || in->group) {
        return;
    }
    // What the coordinator says comes the same way, as a rule.
    if (in->src == 0x0000 || in->src == r.st.hop) {
        r.st.rssi = in->rssi;
    }
    if (in->src == 0x0000) {
        r.spoke = true;
        r.spoke_ms = now();
    }
    if (!in->profile && in->cluster == 0x8002) {
        answered(in);
        return;
    }
    if (!in->profile && (in->cluster == 0x8031 || in->cluster == 0x8032)) {
        zb_walk_told(in);
        return;
    }
    if (!in->profile && (in->cluster == 0x8021 || in->cluster == 0x8022 || in->cluster == 0x8033)) {
        if (carrier && in->len <= 255) {
            carrier->heard(in->src, 0, in->cluster, 0, in->lqi, in->data, (uint8_t)in->len); // the answer to a binding
        }
        return;
    }
    if (in->profile != 0x0104 || in->dst_ep != 1 || !zcl_header(&f, &h)) {
        return;
    }
    if (carrier && in->src != 0x0000 && (h.from_server || (in->cluster != 0x0000 && in->cluster != CARRY)) && hand_on(in, &h)) {
        return;
    }
    if (h.from_server) {
        return;
    }
    const bool general = !h.cluster_specific, read = general && h.cmd == 0x00;
    const bool answer = general && (h.cmd == 0x01 || h.cmd == 0x04 || h.cmd == 0x07 || h.cmd == 0x0A || h.cmd == 0x0B);
    uint8_t status = general ? 0x82 : 0x81; // not known here
    if (carrier && !general && !h.manuf_specific && in->cluster == CARRY && h.cmd == 0x00) {
        // Only the coordinator may have messages sent.
        status = in->src == 0x0000 ? carrier->key(f.p + f.pos, (uint8_t)zb_left(&f)) : 0x7E;
        if (status && h.no_default_rsp) {
            h.no_default_rsp = false; // that it wasn't taken is told in any case
        }
    }
    if (answer || (!read && h.no_default_rsp)) {
        return;
    }
    const zcl_hdr_t a = {.manuf_specific = h.manuf_specific, .from_server = true, .no_default_rsp = true,
                         .manuf = h.manuf, .seq = h.seq, .cmd = read ? 0x01 : 0x0B};
    ARGS(w, ZB_APS_MAX);
    zcl_put_header(&w, &a);
    if (!read) {
        zb_w8(&w, h.cmd);
        zb_w8(&w, status);
    }
    while (read && zb_left(&f) >= 2 && w.len < 80) {
        const uint16_t attr = zb_u16(&f);
        zb_w16(&w, attr);
        if (h.manuf_specific || !put_attribute(&w, in->cluster, attr)) {
            zb_w8(&w, 0x86); // no such attribute
        }
    }
    const zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = in->src, .profile = in->profile, .cluster = in->cluster,
                            .src_ep = 1, .dst_ep = in->src_ep, .tag = in->src ? 0 : TAG_HOME, .data = w_b, .len = (uint8_t)w.len};
    zb_radio_ezsp.send(&o);
}

static void rt_state(void *ctx, zb_radio_state_t st)
{
    (void)ctx;
    (void)st;
}

static void rt_sent(void *ctx, uint16_t tag, bool ok)
{
    (void)ctx;
    const uint8_t low = (uint8_t)tag; // all that the radio gives back
    if (low & ZB_CARRY_TAG) {
        if (carrier) {
            carrier->sent(low, ok);
        }
    } else if (ok && low) { // both are to the coordinator, and nothing else is
        r.heard = r.spoke = true;
        r.heard_ms = r.spoke_ms = now();
    } else if (low == TAG_TELL && carrier) {
        carrier->heard(r.node, 0x0104, CARRY, 1, 0, r.tell, r.n_tell); // it gets there the other way
    }
}

static void rt_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    static const zb_radio_events_t MINE = {.state = rt_state, .aps = rt_aps, .sent = rt_sent};
    static const ez_role_t ROUTER = {.begin = rt_begin, .event = rt_event, .tick = rt_tick};
    zb_neighbor_t *near = r.near ? r.near : malloc(HOPS_MAX * sizeof(*near));
    const uint8_t looked = r.st.looked;
    memset(&r, 0, sizeof(r));
    r.near = near;
    r.port = port;
    r.st.error = "";
    r.st.hop = 0xFFFF;
    r.st.looked = looked + 1;
    zb_walk_stop();
    ez_start_as(&ROUTER, port, &MINE);
    ev->state(ev->ctx, ZB_RADIO_OFF);
}

static void rt_stop(void)
{
    r.doing = NULL;
    zb_radio_ezsp.stop();
}

static void rt_poll(uint32_t wait_ms)
{
    zb_radio_ezsp.poll(wait_ms);
}

static const char *rt_version(void)
{
    return zb_radio_ezsp.version();
}

// Nothing else is called while the radio is off.
const zb_radio_t zb_radio_router = {
    .name = "router", .start = rt_start, .stop = rt_stop, .poll = rt_poll, .version = rt_version};

const zb_router_status_t *zb_router_status(void)
{
    // A link that was lost ends what was under way.
    if (r.doing && radio() != ZB_RADIO_NO_NETWORK) {
        r.doing = NULL;
    }
    r.st.test.running &= radio() == ZB_RADIO_ONLINE;
    const uint32_t gone = now() - r.search_at;
    r.st.state = r.doing ? r.doing : zb_radio_state_name(radio());
    r.st.version = zb_radio_ezsp.version();
    r.st.left = r.doing == SEARCHING && gone < SEARCH_MS ? (uint8_t)((SEARCH_MS - gone + 999) / 1000) : 0;
    r.st.silent_s = r.spoke ? (now() - r.spoke_ms) / 1000 : UINT32_MAX;
    return &r.st;
}

bool zb_router_test(void)
{
    if (r.doing || radio() != ZB_RADIO_ONLINE || r.st.hop == 0xFFFF || r.st.test.running) {
        return false;
    }
    r.st.test = (zb_router_test_t){.running = true};
    r.ask.node = r.st.hop;
    r.ask.waiting = false;
    return true;
}

bool zb_router_search(void)
{
    if (radio() != ZB_RADIO_NO_NETWORK || (r.doing && r.doing != CHOOSING)) {
        return false;
    }
    no_network("");
    r.closed = false;
    r.search_at = now();
    return pass();
}

bool zb_router_join(uint16_t pan)
{
    for (int i = 0; r.doing == CHOOSING && i < r.st.n_open; i++) {
        if (r.st.open[i].pan == pan) {
            join(i);
            return true;
        }
    }
    return false;
}

bool zb_router_leave(void)
{
    r.doing = NULL;
    r.at = now();
    return zb_radio_ezsp.leave();
}

// ---- For whoever carries messages -----------------------------------------------

void zb_router_carrier(const zb_carrier_t *c)
{
    carrier = c;
}

void zb_router_self(zb_router_self_t *out)
{
    const uint8_t *ieee = zb_radio_ezsp.ieee();
    memset(out, 0, sizeof(*out));
    if (ieee) {
        memcpy(out->ieee, ieee, 8);
    }
    out->node = r.node;
    out->online = !r.doing && radio() == ZB_RADIO_ONLINE;
    out->silent_s = r.heard ? (now() - r.heard_ms) / 1000 : UINT32_MAX;
}

int zb_router_near(const zb_neighbor_t **list, bool anew)
{
    if (anew && !r.doing && radio() == ZB_RADIO_ONLINE && now() - r.near_ms >= NEAR_MS) {
        look();
    }
    *list = r.near;
    return r.n_near;
}

bool zb_router_send(uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t tag, const uint8_t *data, uint8_t len)
{
    const zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = node, .profile = profile, .cluster = cluster, .src_ep = profile ? 1 : 0,
                            .dst_ep = ep, .tag = tag, .data = data, .len = len, .beside = true};
    return zb_radio_ezsp.send(&o);
}

#endif // USE_ZIGBEE_REPEATER
