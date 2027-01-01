// SPDX-License-Identifier: GPL-3.0-or-later
//
// A coordinator on Silicon Labs' EmberZNet, through its NCP firmware (EZSP
// 14 to 19). The command layouts follow zigbee-herdsman's ember adapter; the
// link, the resets and the table reads follow ZigRouter, which runs them on
// the same module as a router.
//
// The network itself lives in the EFR32's tokens and survives its resets.
// Everything else (configuration, policies, endpoints, TX power) is forgotten
// at every reset and set again before networkInit.

#include "nb_features.h"
#ifdef USE_ZIGBEE_EZSP

#include "zb_radio_ezsp.h"

#include <stdio.h>

#define POLICY_TRUST_CENTER 0x00
#define JOINS_AND_REJOINS 0x03
#define REJOINS_ONLY 0x02

#define MANUF_SILABS 0x1049 // the stack's own
#define MANUF_LUMI 0x115F

#define KEY_NETWORK 1
#define KEY_TC_LINK 2

#define MCAST_SLOTS 16
#define APS_RETRY 0x0040
#define APS_OPTIONS (APS_RETRY | 0x0100 | 0x1000) // and route and address discovery

static const char *TAG = "radio";
const uint8_t EZ_WELL_KNOWN_KEY[ZB_KEY_LEN] = {'Z','i','g','B','e','e','A','l','l','i','a','n','c','e','0','9'};

static struct {
    const zb_port_t *port;
    const ez_role_t *role;  // NULL: the coordinator
    zb_radio_events_t ev;
    zb_radio_state_t state;
    uint32_t state_at;
    uint32_t retry_at;
    uint8_t failures;       // in a row
    uint8_t ieee[8];
    char version[32];
    uint16_t mcast[MCAST_SLOTS];
    uint8_t mcast_count;
    bool forming_done;      // write the tokens once the network is up
    uint8_t seq;
    uint16_t manuf;         // the manufacturer code it has now
    // The energy scan, collected from callbacks.
    int8_t *energy;
    bool energy_done;
    ezsp_frame_t r;         // the reply of the command in progress
    ezsp_frame_t cb;
} s;

static uint32_t now(void)
{
    return s.port->now_ms(s.port->ctx);
}

void ez_enter(zb_radio_state_t st)
{
    s.state_at = now();
    if (s.state != st) {
        s.state = st;
        s.ev.state(s.ev.ctx, st);
    }
}

// ---- Commands ---------------------------------------------------------------

// Sends a command whose reply starts with a 32-bit status.
uint32_t ez_cmd(uint16_t id, const zb_wr_t *w)
{
    if (!ezsp_cmd(id, w, &s.r)) {
        return 0xFFFFFFFFu;
    }
    return zb_u32(&s.r.r);
}

bool ez_expect(const char *what, uint32_t status)
{
    if (status != ST_OK) {
        zb_logf(s.port, 'W', TAG, "%s: status 0x%X", what, (unsigned)status);
    }
    return status == ST_OK;
}

static void config(uint8_t id, uint16_t value)
{
    ARGS(w, 3);
    zb_w8(&w, id);
    zb_w16(&w, value);
    char what[24];
    snprintf(what, sizeof(what), "Configuration 0x%02X", id);
    ez_expect(what, ez_cmd(CMD_SET_CONFIG, &w));
}

static uint32_t policy(uint8_t id, uint8_t decision)
{
    ARGS(w, 2);
    zb_w8(&w, id);
    zb_w8(&w, decision);
    return ez_cmd(CMD_SET_POLICY, &w);
}

uint32_t ez_value(uint8_t id, uint32_t v, uint8_t len)
{
    ARGS(w, 6);
    zb_w8(&w, id);
    zb_w8(&w, len);
    for (uint8_t i = 0; i < len; i++) {
        zb_w8(&w, (uint8_t)(v >> (8 * i)));
    }
    return ez_cmd(CMD_SET_VALUE, &w);
}

void ez_endpoint(uint8_t ep, uint16_t profile, uint16_t device, const uint16_t *in, uint8_t n_in,
                     const uint16_t *out, uint8_t n_out)
{
    ARGS(w, 80);
    zb_w8(&w, ep);
    zb_w16(&w, profile);
    zb_w16(&w, device);
    zb_w8(&w, 1); // device version
    zb_w8(&w, n_in);
    zb_w8(&w, n_out);
    for (uint8_t i = 0; i < n_in; i++) {
        zb_w16(&w, in[i]);
    }
    for (uint8_t i = 0; i < n_out; i++) {
        zb_w16(&w, out[i]);
    }
    ez_expect("Endpoint", ez_cmd(CMD_ADD_ENDPOINT, &w));
}

bool ez_ask(uint16_t id)
{
    return ezsp_cmd(id, NULL, &s.r);
}

zb_rd_t *ez_reply(void)
{
    return &s.r.r;
}

static bool set_multicast(uint8_t slot, uint16_t group, uint8_t ep)
{
    ARGS(w, 5);
    zb_w8(&w, slot);
    zb_w16(&w, group);
    zb_w8(&w, ep);
    zb_w8(&w, 0); // network index
    return ez_cmd(CMD_SET_MULTICAST, &w) == ST_OK;
}

static void set_manufacturer(uint16_t code)
{
    if (s.manuf != code) {
        ARGS(m, 2);
        zb_w16(&m, code);
        s.manuf = ezsp_cmd(CMD_SET_MANUFACTURER, &m, &s.r) ? code : 0;
    }
}

// What coordinator and router have in common; the endpoints come next.
void ez_configure(void)
{
    s.manuf = 0; // the reset undid it
    config(0x19, 2);     // trust center address cache
    config(0x12, 7680);  // indirect transmission timeout, ms
    config(0x10, 30);    // max hops
    config(0x2D, 1);     // supported networks
    ez_expect("Binding policy", policy(0x01, 0x12));
    ez_expect("Callback policy", policy(0x04, 0x40)); // the message tag only
    set_manufacturer(MANUF_SILABS);
    config(0x0C, 2);     // stack profile: Zigbee PRO
    config(0x0D, 5);     // security level: Zigbee 3.0
    config(0x11, 32);    // end device children
    config(0x13, 8);     // end device poll timeout, 2^8 minutes
    if (ezsp_cmd(CMD_GET_EUI64, NULL, &s.r)) {
        zb_bytes(&s.r.r, s.ieee, 8);
    }
    snprintf(s.version, sizeof(s.version), "EmberZNet %s", ezsp_stack_version());
}

static void configure(void)
{
    ez_configure();
    ez_expect("Transient device timeout", ez_value(0x43, 10000, 2));
    config(0x36, 300);   // transient key timeout, s
    ez_expect("CCA threshold", ez_value(0x15, 0, 1));

    static const uint16_t in[] = {0x0000, 0x0003, 0x0006, 0x0008, 0x000A, 0x0019, 0x0300};
    static const uint16_t out[] = {0x0000, 0x0003, 0x0004, 0x0005, 0x0006, 0x0008, 0x0020, 0x0300, 0x0400,
                                   0x0402, 0x0405, 0x0406, 0x0500, 0x0702, 0x0B04, 0xEF00};
    static const uint16_t gp[] = {0x0021};
    ez_endpoint(1, 0x0104, 0x0065, in, sizeof(in) / 2, out, sizeof(out) / 2);
    ez_endpoint(242, 0xA1E0, 0x0066, gp, 1, gp, 1);

    // Requests for the trust center's link key get it, application keys are
    // not handed out, and only devices that already know the network may come
    // back until joining is opened.
    ez_expect("Key request policy", policy(0x05, 0x51));
    ez_expect("Application key policy", policy(0x06, 0x60));
    ez_expect("Join policy", policy(POLICY_TRUST_CENTER, REJOINS_ONLY));

    for (uint8_t i = 0; i < s.mcast_count; i++) {
        set_multicast(i, s.mcast[i], s.mcast[i] == 0x0B84 ? 242 : 1);
    }
}

bool ez_get_network(uint8_t *node_type, zb_network_t *n)
{
    if (ez_cmd(CMD_GET_NETWORK, NULL) != ST_OK) {
        return false;
    }
    zb_rd_t *r = &s.r.r;
    *node_type = zb_u8(r);
    zb_bytes(r, n->ext_pan, 8);
    n->pan = zb_u16(r);
    n->tx_power = (int8_t)zb_u8(r);
    n->channel = zb_u8(r);
    zb_u8(r);  // join method
    zb_u16(r); // network manager
    n->update_id = zb_u8(r);
    return !r->bad;
}

static bool export_key(uint8_t type, uint8_t out[ZB_KEY_LEN])
{
    ARGS(w, 18);
    zb_w8(&w, type);
    zb_w8(&w, 0);        // key index
    zb_w16(&w, 0);       // derived type
    zb_wfill(&w, 0, 8);  // EUI64
    zb_w8(&w, 0);        // network
    zb_w8(&w, 0);        // flags
    zb_w32(&w, 0);       // PSA algorithm
    if (ez_cmd(CMD_EXPORT_KEY, &w) != ST_OK) {
        return false;
    }
    zb_bytes(&s.r.r, out, ZB_KEY_LEN);
    bool ok = !s.r.r.bad;
    memset(s.r.d, 0, sizeof(s.r.d));
    return ok;
}

void ez_up(void)
{
    ARGS(p, 1);
    zb_w8(&p, EZ_TX_POWER);
    ez_expect("Transmit power", ez_cmd(CMD_SET_POWER, &p));
    s.failures = 0;
}

static void went_online(void)
{
    ez_up();
    // A concentrator: devices keep a route to it, and it learns theirs.
    ARGS(c, 10);
    zb_w8(&c, 1);
    zb_w16(&c, 0xFFF9); // high RAM
    zb_w16(&c, 5);      // seconds between route requests, least
    zb_w16(&c, 60);     // and most
    zb_w8(&c, 3);       // route errors
    zb_w8(&c, 1);       // delivery failures
    zb_w8(&c, 0);       // hops: the default
    ez_expect("Concentrator", ez_cmd(CMD_SET_CONCENTRATOR, &c));
    ARGS(d, 1);
    zb_w8(&d, 2); // reschedule
    ezsp_cmd(CMD_ROUTE_DISCOVERY, &d, &s.r);
    if (s.forming_done) {
        s.forming_done = false;
        ez_expect("Writing tokens", ez_value(0x07, 1, 1));
    }
    if (s.state != ZB_RADIO_ONLINE) {
        zb_network_t n = {0};
        uint8_t type = 0;
        if (ez_get_network(&type, &n)) {
            zb_logf(s.port, 'I', TAG, "Network up on channel %u, %d dBm", n.channel, n.tx_power);
        }
    }
    ez_enter(ZB_RADIO_ONLINE);
}

static void start_network(void)
{
    configure();
    if (ezsp_link() != EZSP_UP) {
        return;
    }
    ARGS(w, 2);
    zb_w16(&w, 0x0003); // parent info in token, rejoin on reboot
    uint32_t st = ez_cmd(CMD_NETWORK_INIT, &w);
    if (st == ST_NOT_JOINED) {
        ez_enter(ZB_RADIO_NO_NETWORK);
        return;
    }
    if (!ez_expect("Network start", st)) {
        ez_enter(ZB_RADIO_NO_NETWORK);
        return;
    }
    // A module that was a router before (ZigRouter's, say) holds somebody
    // else's network: we are not its coordinator.
    zb_network_t n;
    uint8_t type = 0;
    if (ez_get_network(&type, &n) && type != 1) {
        zb_logf(s.port, 'W', TAG, "The radio was a member of another network, not its coordinator; leaving it");
        ARGS(l, 1);
        zb_w8(&l, 0);
        ez_cmd(CMD_LEAVE, &l);
        ez_enter(ZB_RADIO_LEAVING);
        return;
    }
    ez_enter(ZB_RADIO_RESUMING);
}

// ---- Callbacks --------------------------------------------------------------

static void on_incoming(zb_rd_t *r)
{
    zb_aps_in_t in = {0};
    uint8_t type = zb_u8(r);
    in.profile = zb_u16(r);
    in.cluster = zb_u16(r);
    in.src_ep = zb_u8(r);
    in.dst_ep = zb_u8(r);
    zb_u16(r); // options
    uint16_t group = zb_u16(r);
    zb_u8(r);  // sequence
    in.src = zb_u16(r);
    uint8_t skip[8];
    zb_bytes(r, skip, 8); // long address, seldom filled in
    zb_u8(r);  // binding index
    zb_u8(r);  // address index
    in.lqi = zb_u8(r);
    in.rssi = (int8_t)zb_u8(r);
    zb_u32(r); // timestamp
    in.len = zb_u8(r);
    in.data = zb_take(r, in.len);
    // 3 and 5 are our own multicasts and broadcasts, heard again.
    if (r->bad || type == 3 || type == 5) {
        return;
    }
    in.group = type == 2 ? group : 0;
    in.broadcast = type == 4;
    s.ev.aps(s.ev.ctx, &in);
}

static void on_message_sent(zb_rd_t *r)
{
    uint32_t st = zb_u32(r);
    zb_u8(r);            // type
    zb_u16(r);           // destination
    zb_take(r, 11);      // APS frame
    uint16_t tag = zb_u16(r);
    if (!r->bad && tag) {
        s.ev.sent(s.ev.ctx, tag, st == ST_OK);
    }
}

// Lumi's devices look at the coordinator's manufacturer code while they join
// and leave again after a while when it isn't theirs.
static bool is_lumi(const uint8_t ieee[8])
{
    static const uint8_t LUMI[][3] = {{0x54, 0xEF, 0x44}, {0x04, 0xCF, 0x8C}, {0x00, 0x15, 0x8D}};
    for (size_t i = 0; i < sizeof(LUMI) / sizeof(LUMI[0]); i++) {
        if (ieee[7] == LUMI[i][0] && ieee[6] == LUMI[i][1] && ieee[5] == LUMI[i][2]) {
            return true;
        }
    }
    return false;
}

static void on_tc_join(zb_rd_t *r)
{
    uint8_t ieee[8];
    uint16_t node = zb_u16(r);
    zb_bytes(r, ieee, 8);
    uint8_t update = zb_u8(r);
    uint8_t decision = zb_u8(r);
    uint16_t parent = zb_u16(r);
    if (r->bad) {
        return;
    }
    if (update != 2 && decision != 2) {
        set_manufacturer(is_lumi(ieee) ? MANUF_LUMI : MANUF_SILABS);
    }
    if (update == 2) {
        s.ev.join(s.ev.ctx, ZB_JOIN_LEFT, node, ieee, parent);
    } else if (decision != 2) { // 2: turned away
        s.ev.join(s.ev.ctx, update == 1 ? ZB_JOIN_NEW : ZB_JOIN_REJOIN, node, ieee, parent);
    }
}

static void on_stack_status(uint32_t st)
{
    if (st == ST_NETWORK_UP) {
        if (s.state != ZB_RADIO_LEAVING) {
            went_online();
        }
    } else if (st == ST_NETWORK_DOWN) {
        if (s.state == ZB_RADIO_LEAVING) {
            zb_logf(s.port, 'I', TAG, "Left the network");
        } else {
            zb_logf(s.port, 'W', TAG, "The network went down");
        }
        ez_enter(ZB_RADIO_NO_NETWORK);
    } else if (s.state == ZB_RADIO_FORMING) {
        zb_logf(s.port, 'W', TAG, "Forming a network failed: status 0x%X", (unsigned)st);
        ez_enter(ZB_RADIO_NO_NETWORK);
    }
}

static void dispatch(int max)
{
    while (max-- && ezsp_next(&s.cb)) {
        zb_rd_t *r = &s.cb.r;
        if (s.role && s.cb.id != CB_INCOMING && s.cb.id != CB_MESSAGE_SENT) {
            s.role->event(s.cb.id, r);
            continue;
        }
        switch (s.cb.id) {
        case CB_STACK_STATUS:
            on_stack_status(zb_u32(r));
            break;
        case CB_INCOMING:
            on_incoming(r);
            break;
        case CB_MESSAGE_SENT:
            on_message_sent(r);
            break;
        case CB_TC_JOIN:
            on_tc_join(r);
            break;
        case CB_ENERGY: {
            uint8_t ch = zb_u8(r);
            int8_t dbm = (int8_t)zb_u8(r);
            if (s.energy && ch >= 11 && ch <= 26 && !r->bad) {
                s.energy[ch - 11] = dbm;
            }
            break;
        }
        case CB_SCAN_COMPLETE:
            s.energy_done = true;
            break;
        default:
            break;
        }
    }
}

// ---- The interface ------------------------------------------------------------

static void hard_start(void)
{
    s.port->reset(s.port->ctx, false);
    ezsp_connect(s.port, true);
    ez_enter(ZB_RADIO_STARTING);
}

void ez_start_as(const ez_role_t *role, const zb_port_t *port, const zb_radio_events_t *ev)
{
    memset(&s, 0, sizeof(s));
    s.role = role;
    s.port = port;
    s.ev = *ev;
    // The scenes' global group, the group remotes are bound to by default,
    // and Green Power.
    s.mcast[0] = 0x0000;
    s.mcast[1] = 0x0385;
    s.mcast[2] = 0x0B84;
    s.mcast_count = 3;
    hard_start();
}

static void ez_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    ez_start_as(NULL, port, ev);
}

static void ez_stop(void)
{
    ezsp_stop();
    ez_enter(ZB_RADIO_OFF);
}

static void ez_poll(uint32_t wait_ms)
{
    if (s.state == ZB_RADIO_OFF || !s.port) {
        return;
    }
    if (s.state == ZB_RADIO_NO_ANSWER || s.state == ZB_RADIO_OLD_FIRMWARE) {
        uint8_t nobody[16]; // wait all the same: the caller's loop has no other pause
        s.port->read(s.port->ctx, nobody, sizeof(nobody), wait_ms);
        if (s.state == ZB_RADIO_NO_ANSWER && (int32_t)(now() - s.retry_at) >= 0) {
            if (s.port->next_line) {
                s.failures = 2; // room for both speeds
            }
            hard_start();
        }
        return;
    }
    ezsp_poll(wait_ms);
    ezsp_link_t link = ezsp_link();
    if (link == EZSP_OLD) {
        snprintf(s.version, sizeof(s.version), "EZSP %u", ezsp_version());
        ezsp_stop();
        ez_enter(ZB_RADIO_OLD_FIRMWARE);
        return;
    }
    if (link == EZSP_FAILED) {
        if (!ezsp_heard() && s.port->next_line) {
            s.port->next_line(s.port->ctx);
        }
        ezsp_stop();
        // A crash or a glitch is over with one reset; a radio that keeps
        // failing is tried once a minute.
        if (++s.failures < 4) {
            hard_start();
        } else {
            zb_logf(s.port, 'E', TAG, "The Zigbee radio doesn't answer");
            s.retry_at = now() + 60000;
            ez_enter(ZB_RADIO_NO_ANSWER);
        }
        return;
    }
    if (!ezsp_ready()) {
        return;
    }
    if (s.state == ZB_RADIO_STARTING) {
        s.role ? s.role->begin() : start_network();
        return;
    }
    dispatch(8);
    if (s.role) {
        s.role->tick();
        return;
    }
    if (s.state == ZB_RADIO_FORMING && now() - s.state_at > 15000) {
        zb_logf(s.port, 'W', TAG, "Forming a network took too long");
        ez_enter(ZB_RADIO_NO_NETWORK);
    } else if ((s.state == ZB_RADIO_RESUMING || s.state == ZB_RADIO_LEAVING) && now() - s.state_at > 15000) {
        hard_start();
    }
}

static zb_radio_state_t ez_state(void)
{
    return s.state;
}

static bool ez_form(const zb_network_t *n, bool restore)
{
    if (s.state != ZB_RADIO_NO_NETWORK || n->channel < 11 || n->channel > 26) {
        return false;
    }
    if (restore && !ez_expect("Frame counter", ez_value(0x23, n->frame_counter, 4))) {
        return false;
    }
    // Every device gets a link key of its own, derived from tc_key.
    uint16_t bits = 0x0004 | 0x0084 | 0x0100 | 0x0200 | 0x0800;
    if (restore) {
        bits |= 0x1000; // keep the frame counter just set
    }
    ARGS(w, 48);
    zb_w16(&w, bits);
    zb_wn(&w, n->tc_key, ZB_KEY_LEN);
    zb_wn(&w, n->key, ZB_KEY_LEN);
    zb_w8(&w, n->key_seq);
    zb_wfill(&w, 0, 8);
    uint32_t st = ez_cmd(CMD_SET_SECURITY, &w);
    memset(w_b, 0, sizeof(w_b));
    if (!ez_expect("Security state", st) || !ez_expect("Security options", ez_value(0x0A, 0x0010 | 0x0100, 2))) {
        return false;
    }
    if (!restore) {
        ez_expect("Key table", ez_cmd(CMD_CLEAR_KEYS, NULL));
    }
    ARGS(p, 20);
    zb_wn(&p, n->ext_pan, 8);
    zb_w16(&p, n->pan);
    zb_w8(&p, EZ_TX_POWER);
    zb_w8(&p, n->channel);
    zb_w8(&p, 0);  // MAC association
    zb_w16(&p, 0); // the coordinator manages the network
    zb_w8(&p, n->update_id);
    zb_w32(&p, EZ_CHANNELS);
    if (!ez_expect("Form", ez_cmd(CMD_FORM, &p))) {
        return false;
    }
    s.forming_done = true;
    ez_enter(ZB_RADIO_FORMING);
    return true;
}

static bool ez_leave(void)
{
    ARGS(w, 1);
    zb_w8(&w, 0);
    if (!ez_expect("Leave", ez_cmd(CMD_LEAVE, &w))) {
        return false;
    }
    ez_enter(ZB_RADIO_LEAVING);
    return true;
}

static bool ez_network(zb_network_t *n)
{
    memset(n, 0, sizeof(*n));
    uint8_t type;
    if (!ez_get_network(&type, n) || !export_key(KEY_NETWORK, n->key)) {
        return false;
    }
    export_key(KEY_TC_LINK, n->tc_key);
    if (ez_cmd(CMD_NETWORK_KEY_INFO, NULL) == ST_OK) {
        zb_u8(&s.r.r); // set
        zb_u8(&s.r.r); // alternate set
        n->key_seq = zb_u8(&s.r.r);
        zb_u8(&s.r.r);
        n->frame_counter = zb_u32(&s.r.r);
    }
    return true;
}

static bool ez_permit(uint8_t seconds)
{
    if (s.state != ZB_RADIO_ONLINE) {
        return false;
    }
    if (seconds) {
        // Devices without an install code join with the well-known link key.
        ARGS(k, 24);
        zb_wfill(&k, 0, 8);
        zb_wn(&k, EZ_WELL_KNOWN_KEY, ZB_KEY_LEN);
        if (!ez_expect("Joining key", ez_cmd(CMD_IMPORT_TRANSIENT_KEY, &k))) {
            return false;
        }
    }
    ez_expect("Join policy", policy(POLICY_TRUST_CENTER, seconds ? JOINS_AND_REJOINS : REJOINS_ONLY));
    ARGS(w, 1);
    zb_w8(&w, seconds);
    return ez_expect("Permit joining", ez_cmd(CMD_PERMIT, &w));
}

static void put_aps(zb_wr_t *w, const zb_aps_out_t *o)
{
    zb_w16(w, o->profile);
    zb_w16(w, o->cluster);
    zb_w8(w, o->src_ep);
    zb_w8(w, o->dst_ep);
    zb_w16(w, o->beside ? APS_RETRY : o->to == ZB_TO_NODE ? APS_OPTIONS : 0x0100 | 0x1000);
    zb_w16(w, o->to == ZB_TO_GROUP ? o->dst : 0);
    zb_w8(w, 0);
}

static bool ez_send(const zb_aps_out_t *o)
{
    if (s.state != ZB_RADIO_ONLINE || o->len > ZB_APS_MAX) {
        return false;
    }
    ARGS(w, ZB_APS_MAX + 40);
    uint16_t id;
    switch (o->to) {
    case ZB_TO_NODE:
        id = CMD_UNICAST;
        zb_w8(&w, 0); // direct
        zb_w16(&w, o->dst);
        put_aps(&w, o);
        break;
    case ZB_TO_GROUP:
        id = CMD_MULTICAST;
        put_aps(&w, o);
        zb_w8(&w, 30);       // hops
        zb_w16(&w, 0);       // broadcast address: the default
        zb_w16(&w, 0xFFFE);  // no alias
        zb_w8(&w, s.seq++);
        break;
    default:
        id = CMD_BROADCAST;
        zb_w16(&w, 0xFFFE);  // no alias
        zb_w16(&w, o->dst);
        zb_w8(&w, s.seq++);
        put_aps(&w, o);
        zb_w8(&w, 30);       // radius
        break;
    }
    zb_w16(&w, o->tag);
    zb_w8(&w, o->len);
    zb_wn(&w, o->data, o->len);
    uint32_t st = ez_cmd(id, &w);
    if (st != ST_OK) {
        zb_logf(s.port, 'D', TAG, "Not sent to 0x%04X, cluster 0x%04X: status 0x%X", o->dst, o->cluster, (unsigned)st);
    }
    return st == ST_OK;
}

static bool ez_listen(uint16_t group)
{
    for (uint8_t i = 0; i < s.mcast_count; i++) {
        if (s.mcast[i] == group) {
            return true;
        }
    }
    if (s.mcast_count >= MCAST_SLOTS || (ezsp_ready() && !set_multicast(s.mcast_count, group, 1))) {
        return false;
    }
    s.mcast[s.mcast_count++] = group;
    return true;
}

static bool ez_energy(int8_t dbm[16])
{
    memset(dbm, 0, 16);
    ARGS(w, 6);
    zb_w8(&w, 0); // energy
    zb_w32(&w, EZ_CHANNELS);
    zb_w8(&w, 3); // 2^3 + 1 superframes per channel, about 140 ms
    if (s.state != ZB_RADIO_NO_NETWORK || !ez_expect("Energy scan", ez_cmd(CMD_START_SCAN, &w))) {
        return false;
    }
    s.energy = dbm;
    s.energy_done = false;
    uint32_t t = now();
    while (!s.energy_done && now() - t < 8000 && ezsp_link() == EZSP_UP) {
        ezsp_poll(50);
        dispatch(8);
    }
    s.energy = NULL;
    return s.energy_done;
}

static int ez_neighbors(zb_neighbor_t *out, int max)
{
    int n = 0;
    uint8_t count = ezsp_cmd(CMD_NEIGHBOR_COUNT, NULL, &s.r) ? zb_u8(&s.r.r) : 0;
    for (uint8_t i = 0; i < count && n < max; i++) {
        ARGS(w, 1);
        zb_w8(&w, i);
        if (ez_cmd(CMD_GET_NEIGHBOR, &w) != ST_OK) {
            continue;
        }
        zb_rd_t *r = &s.r.r;
        out[n].node = zb_u16(r);
        out[n].lqi = zb_u8(r);
        zb_u8(r); // cost in
        out[n].out_cost = zb_u8(r);
        out[n].age = zb_u8(r);
        zb_bytes(r, out[n].ieee, 8);
        out[n].type = 1;
        out[n].sleepy = false;
        n += !r->bad;
    }
    uint8_t children = ezsp_cmd(CMD_PARENT_CHILD, NULL, &s.r) ? zb_u8(&s.r.r) : 0;
    for (uint8_t i = 0, seen = 0; i < 64 && seen < children && n < max; i++) {
        ARGS(w, 1);
        zb_w8(&w, i);
        if (ez_cmd(CMD_GET_CHILD, &w) != ST_OK) {
            continue;
        }
        zb_rd_t *r = &s.r.r;
        zb_bytes(r, out[n].ieee, 8);
        out[n].sleepy = zb_u8(r) == 4; // the stack's node type
        out[n].node = zb_u16(r);
        out[n].type = 2;
        out[n].lqi = out[n].age = out[n].out_cost = 0;
        seen++;
        n += !r->bad;
    }
    return n;
}

static uint16_t ez_next_hop(uint16_t node)
{
    for (uint8_t i = 0; i < 64; i++) {
        ARGS(w, 1);
        zb_w8(&w, i);
        if (ez_cmd(CMD_GET_ROUTE, &w) != ST_OK) {
            break;
        }
        uint16_t dest = zb_u16(&s.r.r), hop = zb_u16(&s.r.r);
        if (dest == node && zb_u8(&s.r.r) == 0) {
            return hop;
        }
    }
    return 0xFFFF;
}

static const uint8_t *ez_ieee(void)
{
    return s.ieee;
}

static const char *ez_version(void)
{
    return s.version;
}

const zb_radio_t zb_radio_ezsp = {
    .name = "ezsp",
    .start = ez_start,
    .stop = ez_stop,
    .poll = ez_poll,
    .state = ez_state,
    .form = ez_form,
    .leave = ez_leave,
    .network = ez_network,
    .permit = ez_permit,
    .send = ez_send,
    .listen = ez_listen,
    .energy = ez_energy,
    .neighbors = ez_neighbors,
    .next_hop = ez_next_hop,
    .ieee = ez_ieee,
    .version = ez_version,
};

#endif // USE_ZIGBEE_EZSP
