// SPDX-License-Identifier: GPL-3.0-or-later
//
// See zb_router.h. The order of the commands is ZigRouter's, which does this
// on the same module.

#include "nb_features.h"
#ifdef USE_ZIGBEE_REPEATER

#include "zb_router.h"

#include "zb_radio_ezsp.h"
#include "zb_zcl.h"

#include <stdio.h>

#define SEARCH_MS 30000     // passes of about 4 s repeat until something is found
#define HOPS_MAX 40

static const char *TAG = "repeater";
static const char SEARCHING[] = "searching", CHOOSING[] = "choosing", JOINING[] = "joining";

static struct {
    const zb_port_t *port;
    const char *doing;      // one of the above, else NULL: the radio's state
    zb_router_status_t st;
    bool closed;            // heard one that takes nobody
    uint32_t at;            // when this state began, or was last looked at
    uint32_t search_at;
} r;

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
    memset(&r.st, 0, sizeof(r.st));
    r.st.error = why;
    ez_enter(ZB_RADIO_NO_NETWORK);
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
    }
    zb_neighbor_t near[HOPS_MAX];
    const int count = zb_radio_ezsp.neighbors(near, HOPS_MAX);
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
    static const uint16_t in[] = {0x0000};
    ez_configure();
    ez_endpoint(1, 0x0104, 0x0008, in, 1, NULL, 0); // a range extender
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

static void rt_tick(void)
{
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

// Somebody in that network asks what this is.
static void rt_aps(void *ctx, const zb_aps_in_t *in)
{
    (void)ctx;
    zb_rd_t f = zb_rd(in->data, in->len);
    zcl_hdr_t h;
    if (in->profile != 0x0104 || in->dst_ep != 1 || in->broadcast || in->group || !zcl_header(&f, &h) || h.from_server) {
        return;
    }
    const bool general = !h.cluster_specific, read = general && h.cmd == 0x00;
    const bool answer = general && (h.cmd == 0x01 || h.cmd == 0x04 || h.cmd == 0x07 || h.cmd == 0x0A || h.cmd == 0x0B);
    if (answer || (!read && h.no_default_rsp)) {
        return;
    }
    const zcl_hdr_t a = {.manuf_specific = h.manuf_specific, .from_server = true, .no_default_rsp = true,
                         .manuf = h.manuf, .seq = h.seq, .cmd = read ? 0x01 : 0x0B};
    ARGS(w, ZB_APS_MAX);
    zcl_put_header(&w, &a);
    if (!read) {
        zb_w8(&w, h.cmd);
        zb_w8(&w, general ? 0x82 : 0x81); // not known here
    }
    while (read && zb_left(&f) >= 2 && w.len < 80) {
        const uint16_t attr = zb_u16(&f);
        const char *text = attr == 0x0004 ? "NamiBridge32" : attr == 0x0005 ? "Repeater" : NULL;
        const uint8_t byte = attr == 0x0000 ? 8 : 1; // ZCL version; on mains power
        zb_w16(&w, attr);
        if (in->cluster != 0x0000 || h.manuf_specific || (!text && attr != 0x0000 && attr != 0x0007)) {
            zb_w8(&w, 0x86); // no such attribute
            continue;
        }
        zb_w8(&w, 0);
        zb_w8(&w, text ? ZT_STRING : attr ? ZT_ENUM8 : ZT_U8);
        zb_w8(&w, text ? (uint8_t)strlen(text) : byte);
        if (text) {
            zb_wn(&w, (const uint8_t *)text, strlen(text));
        }
    }
    const zb_aps_out_t o = {.to = ZB_TO_NODE, .dst = in->src, .profile = in->profile, .cluster = in->cluster,
                            .src_ep = 1, .dst_ep = in->src_ep, .data = w_b, .len = (uint8_t)w.len};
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
    (void)tag;
    (void)ok;
}

static void rt_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    static const zb_radio_events_t MINE = {.state = rt_state, .aps = rt_aps, .sent = rt_sent};
    static const ez_role_t ROUTER = {.begin = rt_begin, .event = rt_event, .tick = rt_tick};
    memset(&r, 0, sizeof(r));
    r.port = port;
    r.st.error = "";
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
    const uint32_t gone = now() - r.search_at;
    r.st.state = r.doing ? r.doing : zb_radio_state_name(radio());
    r.st.version = zb_radio_ezsp.version();
    r.st.left = r.doing == SEARCHING && gone < SEARCH_MS ? (uint8_t)((SEARCH_MS - gone + 999) / 1000) : 0;
    return &r.st;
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

#endif // USE_ZIGBEE_REPEATER
