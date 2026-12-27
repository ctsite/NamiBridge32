// SPDX-License-Identifier: GPL-3.0-or-later
//
// A coordinator on TI's Z-Stack 3.x.0 (CC2652, CC1352), through its network
// processor's protocol. The commands and what the NV memory holds follow
// zigbee-herdsman's z-stack adapter and zigpy-znp; the start follows Tasmota.
//
// The network lives in the radio's NV memory. NV_CONFIGURED says that it is
// complete, for Tasmota as for us: a network without it is one we were still
// building when something went wrong, and it isn't resumed.
//
// A network that existed before (restore) can't simply be formed again:
// Z-Stack looks around first, hears the routers of that very network and
// takes another PAN. So a made-up network is formed, and its records are then
// written over, one or two for each poll().

#include "nb_features.h"
#ifdef USE_ZIGBEE_ZNP

#include <stdio.h>
#include <string.h>

#include "zb_radio.h"
#include "zb_tasmota.h"
#include "zb_znp.h"

#define TAG "radio"

#define CHANNELS 0x07FFF800u
#define TX_POWER 20             // dBm, what a CC2652P has
#define RESET_MS 6000
#define FORM_MS 60000
#define SETTLE_MS 1000
#define PING_MS 60000
#define CONFIRM_MS 15000
#define ROUTES_MS 10000

#define COORDINATOR 9           // the device state once the network runs
#define CONFIGURED 0x55

#define NIB_LEN 116             // as the CC2652 aligns it
#define NIB_SECURITY 12
#define NIB_CHANNEL 24
#define NIB_PAN 36
#define NIB_CHANLIST 40
#define NIB_EXT_PAN 57
#define NIB_UPDATE 114

#define GROUPS 16
#define FLYING 16
#define ROUTES 64

#define ARGS(name, cap)     \
    uint8_t name##_b[cap]; \
    zb_wr_t name = zb_wr(name##_b, sizeof(name##_b))

// What the next announcement of a reset, or the time, leads to.
typedef enum {
    ST_BOOT,            // a normal start
    ST_CLEARED,         // empty: form
    ST_FORMING,         // waits for the coordinator to run
    ST_SETTLING,        // it runs; its records appear a moment later
    ST_REWRITE,         // after a reset: write the real network over it
    ST_REWRITING,       // in the middle of that
    ST_WRITTEN,         // after the next reset: run it
    ST_RUNNING,         // waits for the coordinator to run
    ST_LEFT,            // empty: stay so
} step_t;

static struct {
    const zb_port_t *port;
    zb_radio_events_t ev;
    zb_radio_state_t state;
    step_t step;
    bool waiting;               // for the announcement of a reset
    uint32_t due;               // or give up
    uint32_t retry_at, ping_at;
    uint8_t failures;           // in a row
    uint8_t ieee[8];
    char version[32];
    uint16_t groups[GROUPS];
    uint8_t n_groups;
    bool permit;

    // The network being made.
    zb_network_t net;
    bool restore;
    int at;                     // the next record
    int n_tclk, n_addr, n_links;

    // Unicasts the radio will confirm, and those it won't.
    struct {
        bool used, done;
        uint8_t id;
        uint16_t tag;
        uint32_t ms;
    } fly[FLYING];
    uint8_t trans;

    struct {
        uint16_t dst, via;
    } route[ROUTES];
    int n_route;
    uint32_t route_ms;
    bool route_known;
    znp_frame_t f;
} s;

static uint32_t now(void)
{
    return s.port->now_ms(s.port->ctx);
}

static bool past(uint32_t due)
{
    return (int32_t)(now() - due) >= 0;
}

static void enter(zb_radio_state_t st)
{
    if (s.state != st) {
        s.state = st;
        s.ev.state(s.ev.ctx, st);
    }
}

static bool expect(const char *what, uint8_t status)
{
    if (status) {
        zb_logf(s.port, 'W', TAG, "%s: status 0x%02X", what, status);
    }
    return status == 0;
}

// ---- Resets ----------------------------------------------------------------------

static void hard_start(void)
{
    znp_open(s.port);
    s.port->reset(s.port->ctx, false);
    s.step = ST_BOOT;
    s.waiting = true;
    s.due = now() + RESET_MS;
    memset(s.fly, 0, sizeof(s.fly));
    enter(ZB_RADIO_STARTING);
}

static void restart_into(step_t step)
{
    ARGS(w, 1);
    zb_w8(&w, 1); // software only
    s.step = step;
    s.waiting = true;
    s.due = now() + RESET_MS;
    znp_tell(SYS_RESET, &w);
}

static void failed(void)
{
    // A crash or a glitch is over with one reset; a radio that keeps failing
    // is tried once a minute.
    if (++s.failures < 4) {
        hard_start();
    } else {
        zb_logf(s.port, 'E', TAG, "The Zigbee radio doesn't answer");
        s.retry_at = now() + 60000;
        enter(ZB_RADIO_NO_ANSWER);
    }
}

// Empties it. What is left is no network, and the next start knows it.
static bool clear(void)
{
    // The mark first: whatever happens from here on, it isn't resumed.
    bool ok = znp_nv_delete(NV_CONFIGURED);
    ok &= znp_nv_delete(NV_ON_A_NETWORK);
    ok &= znp_nv_delete(NV_NIB);
    ok &= znp_nv_write8(NV_STARTUP_OPTION, 3); // forget state and configuration
    return ok;
}

static void form_failed(const char *why)
{
    zb_logf(s.port, 'W', TAG, "Forming a network failed: %s", why);
    memset(&s.net, 0, sizeof(s.net));
    clear();
    restart_into(ST_LEFT);
}

// ---- Starting --------------------------------------------------------------------

static bool identify(void)
{
    if (!znp_req(SYS_VERSION, NULL, &s.f)) {
        return false;
    }
    zb_u8(&s.f.r); // of the protocol
    const uint8_t product = zb_u8(&s.f.r), major = zb_u8(&s.f.r), minor = zb_u8(&s.f.r), maint = zb_u8(&s.f.r);
    const uint32_t revision = zb_left(&s.f.r) >= 4 ? zb_u32(&s.f.r) : 0;
    if (product != 1) {
        // Z-Stack 1.2 or 3.0, or not a coordinator at all: what this board's
        // maker ships for its own bridge says 0.
        snprintf(s.version, sizeof(s.version), "ZNP %u.%u.%u", major, minor, maint);
        return true;
    }
    snprintf(s.version, sizeof(s.version), "Z-Stack %u", (unsigned)revision);
    if (!znp_req(SYS_EXTADDR, NULL, &s.f)) {
        return false;
    }
    zb_bytes(&s.f.r, s.ieee, 8);
    return !s.f.r.bad;
}

static void endpoint(uint8_t ep, uint16_t profile, uint16_t device, const uint16_t *in, uint8_t n_in,
                     const uint16_t *out, uint8_t n_out)
{
    ARGS(w, 80);
    zb_w8(&w, ep);
    zb_w16(&w, profile);
    zb_w16(&w, device);
    zb_w8(&w, 0); // device version
    zb_w8(&w, 0); // latency
    zb_w8(&w, n_in);
    for (uint8_t i = 0; i < n_in; i++) {
        zb_w16(&w, in[i]);
    }
    zb_w8(&w, n_out);
    for (uint8_t i = 0; i < n_out; i++) {
        zb_w16(&w, out[i]);
    }
    const uint8_t st = znp_status(AF_REGISTER, &w);
    if (st != 0xB8) { // there already
        expect("Endpoint", st);
    }
}

static bool add_group(uint16_t group)
{
    ARGS(w, 4);
    zb_w8(&w, group == 0x0B84 ? 242 : 1);
    zb_w16(&w, group);
    zb_w8(&w, 0); // no name
    const uint8_t st = znp_status(ZDO_ADD_GROUP, &w);
    return st == 0 || st == 0xB8;
}

static bool nib_get(uint8_t nib[NIB_LEN])
{
    return znp_nv_read(NV_NIB, nib, NIB_LEN) == NIB_LEN && nib[NIB_CHANNEL] >= 11 && nib[NIB_CHANNEL] <= 26 &&
           (nib[NIB_PAN] | nib[NIB_PAN + 1] << 8) < 0xFFFE;
}

static bool commission(uint32_t mask)
{
    ARGS(a, 5);
    zb_w8(&a, 1);
    zb_w32(&a, mask);
    ARGS(b, 5);
    zb_w8(&b, 0);
    zb_w32(&b, 0);
    ARGS(c, 1);
    zb_w8(&c, 4); // form
    return expect("Channel", znp_status(APP_BDB_CHANNEL, &a)) && expect("Second channel", znp_status(APP_BDB_CHANNEL, &b)) &&
           expect("Form", znp_status(APP_BDB_START, &c));
}

static void run_it(void)
{
    ARGS(w, 2);
    zb_w16(&w, 100); // ms from now
    znp_frame_t r;
    s.step = ST_RUNNING;
    s.due = now() + FORM_MS;
    if (!znp_req(ZDO_STARTUP, &w, &r)) {
        failed();
    }
}

static void went_online(void)
{
    static const uint16_t in[] = {0x0000, 0x0003, 0x0006, 0x0008, 0x000A, 0x0019, 0x0300};
    static const uint16_t out[] = {0x0000, 0x0003, 0x0004, 0x0005, 0x0006, 0x0008, 0x0020, 0x0300, 0x0400,
                                   0x0402, 0x0405, 0x0406, 0x0500, 0x0702, 0x0B04, 0xEF00};
    static const uint16_t gp[] = {0x0021};
    endpoint(1, 0x0104, 0x0005, in, sizeof(in) / 2, out, sizeof(out) / 2);
    endpoint(242, 0xA1E0, 0x0066, gp, 1, gp, 1);
    ARGS(a, 2);
    zb_w16(&a, 0xFFFF); // every ZDO message
    expect("ZDO messages", znp_status(ZDO_CB_REGISTER, &a));
    for (uint8_t i = 0; i < s.n_groups; i++) {
        add_group(s.groups[i]);
    }
    ARGS(p, 1);
    zb_w8(&p, TX_POWER);
    expect("Transmit power", znp_status(SYS_TX_POWER, &p));
    // Joining was open for a while after a reset with some versions.
    ARGS(j, 5);
    zb_w8(&j, 2);
    zb_w16(&j, 0);
    zb_w8(&j, 0);
    zb_w8(&j, 0);
    znp_status(ZDO_MGMT_PERMIT, &j);
    s.permit = false;
    s.route_known = false;
    s.failures = 0;
    s.ping_at = now() + PING_MS;
    memset(&s.net, 0, sizeof(s.net));
    if (znp_req(SYS_EXTADDR, NULL, &s.f)) {
        zb_bytes(&s.f.r, s.ieee, 8);
    }
    uint8_t nib[NIB_LEN];
    if (nib_get(nib)) {
        zb_logf(s.port, 'I', TAG, "Network up on channel %u, %d dBm", nib[NIB_CHANNEL], TX_POWER);
    }
    enter(ZB_RADIO_ONLINE);
}

static void boot(void)
{
    if (!identify()) {
        failed();
        return;
    }
    if (strncmp(s.version, "Z-Stack", 7)) {
        zb_logf(s.port, 'E', TAG, "The radio's firmware is no coordinator we can use: %s", s.version);
        enter(ZB_RADIO_OLD_FIRMWARE);
        return;
    }
    uint8_t mark = 0, type = 0, nib[NIB_LEN];
    znp_nv_read(NV_CONFIGURED, &mark, 1);
    znp_nv_read(NV_LOGICAL_TYPE, &type, 1);
    const bool has = mark == CONFIGURED && type == 0 && nib_get(nib);
    if (znp_unanswered()) {
        failed();
        return;
    }
    s.failures = 0;
    if (has) {
        enter(ZB_RADIO_RESUMING);
        run_it();
    } else {
        s.step = ST_BOOT;
        enter(ZB_RADIO_NO_NETWORK);
    }
}

// ---- Making a network -----------------------------------------------------------

static bool settings(const zb_network_t *n)
{
    uint8_t mask[4], pan[2] = {(uint8_t)n->pan, (uint8_t)(n->pan >> 8)};
    for (int i = 0; i < 4; i++) {
        mask[i] = (uint8_t)((1u << n->channel) >> (8 * i));
    }
    return znp_nv_write8(NV_STARTUP_OPTION, 0) && znp_nv_write8(NV_LOGICAL_TYPE, 0) &&
           znp_nv_write8(NV_ZDO_DIRECT_CB, 1) && znp_nv_write(NV_CHANLIST, mask, 4) && znp_nv_write(NV_PAN, pan, 2) &&
           znp_nv_write(NV_EXT_PAN, n->ext_pan, 8) && znp_nv_write(NV_USE_EXT_PAN, n->ext_pan, 8) &&
           znp_nv_write(NV_PRECFGKEY, n->key, ZB_KEY_LEN) && znp_nv_write8(NV_PRECFGKEYS_ENABLE, 0);
}

static void form_first(void)
{
    zb_network_t n = s.net;
    if (s.restore) {
        // The made-up one, away from the real one.
        void *ctx = s.port->ctx;
        do {
            s.port->random(ctx, (uint8_t *)&n.pan, sizeof(n.pan));
        } while (!n.pan || n.pan >= 0xFFF0 || n.pan == s.net.pan);
        s.port->random(ctx, n.ext_pan, 8);
        s.port->random(ctx, n.key, ZB_KEY_LEN);
    }
    const bool ok = settings(&n) && commission(1u << n.channel);
    memset(n.key, 0, sizeof(n.key));
    if (!ok) {
        form_failed("the radio didn't take the settings");
        return;
    }
    s.step = ST_FORMING;
    s.due = now() + FORM_MS;
}

static int table_size(uint16_t table, uint8_t want, int max)
{
    uint8_t e[32];
    int n = 0;
    while (n < max && znp_ex_read(table, (uint16_t)n, e, sizeof(e)) == want) {
        n++;
    }
    return n;
}

// How far the seed is turned for this device's key, -1: it isn't made from it.
static int turned(const zb_link_key_t *k)
{
    for (int shift = 0; shift < 16; shift++) {
        int i = 0;
        while (i < 16 && k->key[i] == (s.net.tc_key[(i + shift) % 16] ^ k->ieee[i % 8])) {
            i++;
        }
        if (i == 16) {
            return shift;
        }
    }
    return -1;
}

static bool write_network(void)
{
    const zb_network_t *n = &s.net;
    uint8_t nib[NIB_LEN];
    if (!nib_get(nib)) {
        return false;
    }
    nib[NIB_SECURITY] = 5;
    nib[NIB_CHANNEL] = n->channel;
    nib[NIB_PAN] = (uint8_t)n->pan;
    nib[NIB_PAN + 1] = (uint8_t)(n->pan >> 8);
    for (int i = 0; i < 4; i++) {
        nib[NIB_CHANLIST + i] = (uint8_t)((1u << n->channel) >> (8 * i));
    }
    memcpy(nib + NIB_EXT_PAN, n->ext_pan, 8);
    nib[NIB_UPDATE] = n->update_id;
    uint8_t key[1 + ZB_KEY_LEN];
    key[0] = n->key_seq;
    memcpy(key + 1, n->key, ZB_KEY_LEN);
    // Frames older than what the devices have heard are dropped, and they
    // heard them from whoever had this address: the counter goes on.
    uint8_t sec[12], all[12];
    for (int i = 0; i < 4; i++) {
        sec[i] = all[i] = (uint8_t)(n->frame_counter >> (8 * i));
    }
    memcpy(sec + 4, n->ext_pan, 8);
    memset(all + 4, 0xFF, 8); // for any network
    static const uint8_t NONE[12];
    const int n_sec = table_size(EX_NWK_SEC, sizeof(sec), 8);
    bool ok = n_sec > 0 && (!zb_ieee_set(n->ieee) || znp_nv_write(NV_EXTADDR, n->ieee, 8)) &&
              znp_nv_write(NV_NIB, nib, sizeof(nib)) && znp_nv_write(NV_ACTIVE_KEY, key, sizeof(key)) &&
              znp_nv_write(NV_ALTERN_KEY, key, sizeof(key)) && znp_nv_write(NV_TCLK_SEED, n->tc_key, ZB_KEY_LEN);
    for (int i = 0; ok && i < n_sec; i++) {
        ok = znp_ex_write(EX_NWK_SEC, (uint16_t)i, i == 0 ? sec : i == n_sec - 1 ? all : NONE, sizeof(sec));
    }
    memset(key, 0, sizeof(key));
    return ok && settings(n);
}

// One device's key: where it is, and who has the address.
static bool write_key(const zb_link_key_t *k)
{
    const int shift = turned(k);
    if (shift < 0) {
        return true;
    }
    uint8_t e[20] = {0}, a[12];
    const uint32_t tx = k->tx + 2500;
    for (int i = 0; i < 4; i++) {
        e[i] = (uint8_t)(tx >> (8 * i));
        e[4 + i] = (uint8_t)(k->rx >> (8 * i));
    }
    memcpy(e + 8, k->ieee, 8);
    e[16] = 2; // verified
    e[18] = (uint8_t)shift;
    a[0] = 2; // known for its key
    a[1] = 0xFF;
    a[2] = (uint8_t)k->node;
    a[3] = (uint8_t)(k->node >> 8);
    memcpy(a + 4, k->ieee, 8);
    if (s.n_links >= s.n_tclk || s.n_links >= s.n_addr) {
        zb_logf(s.port, 'W', TAG, "The radio has no room for more than %d link keys", s.n_links);
        s.at = s.net.n_keys;
        return true;
    }
    const uint16_t at = (uint16_t)s.n_links++;
    return znp_ex_write(EX_TCLK, at, e, sizeof(e)) && znp_ex_write(EX_ADDRMGR, at, a, sizeof(a));
}

static void rewrite(void)
{
    if (s.at < 0) {
        s.at = 0;
        s.n_links = 0;
        if (s.net.n_keys) {
            // Only as far as they are needed: each entry is asked for.
            s.n_tclk = table_size(EX_TCLK, 20, s.net.n_keys);
            s.n_addr = table_size(EX_ADDRMGR, 12, s.net.n_keys);
        }
        if (!write_network()) {
            form_failed("the radio's memory can't be written");
        }
        return;
    }
    if (s.at < s.net.n_keys) {
        if (!write_key(&s.net.keys[s.at++])) {
            form_failed("a link key can't be written");
        }
        return;
    }
    if (s.net.n_keys) {
        zb_logf(s.port, 'I', TAG, "%d of %d link keys brought over", s.n_links, s.net.n_keys);
    }
    restart_into(ST_WRITTEN);
}

static void on_reset(void)
{
    s.waiting = false;
    uint8_t nib[NIB_LEN];
    switch (s.step) {
    case ST_CLEARED:
        form_first();
        break;
    case ST_REWRITE:
        s.at = -1;
        s.step = ST_REWRITING;
        s.due = now() + FORM_MS;
        break;
    case ST_WRITTEN:
        if (nib_get(nib)) {
            run_it();
        } else {
            form_failed("the radio lost its settings");
        }
        break;
    case ST_LEFT:
        znp_nv_write8(NV_STARTUP_OPTION, 0);
        s.step = ST_BOOT;
        if (s.state == ZB_RADIO_LEAVING) {
            zb_logf(s.port, 'I', TAG, "Left the network");
        }
        if (znp_req(SYS_EXTADDR, NULL, &s.f)) {
            zb_bytes(&s.f.r, s.ieee, 8);
        }
        enter(ZB_RADIO_NO_NETWORK);
        break;
    default:
        boot();
        break;
    }
}

static void on_running(void)
{
    if (s.step == ST_FORMING) {
        s.step = ST_SETTLING;
        s.at = 0;
        s.due = now() + SETTLE_MS;
    } else if (s.step == ST_RUNNING) {
        s.step = ST_BOOT;
        if (s.state == ZB_RADIO_FORMING && !znp_nv_write8(NV_CONFIGURED, CONFIGURED)) {
            form_failed("the mark can't be written");
            return;
        }
        went_online();
    }
}

static void settled(void)
{
    uint8_t nib[NIB_LEN];
    if (!nib_get(nib)) {
        if (++s.at > 20) {
            form_failed("the network didn't come up");
        }
        s.due = now() + SETTLE_MS;
    } else if (s.restore) {
        restart_into(ST_REWRITE);
    } else if (znp_nv_write8(NV_CONFIGURED, CONFIGURED)) {
        s.step = ST_BOOT;
        went_online();
    } else {
        form_failed("the mark can't be written");
    }
}

// ---- What the radio says -----------------------------------------------------------

static void sent(uint8_t id, bool ok)
{
    for (int i = 0; i < FLYING; i++) {
        if (s.fly[i].used && !s.fly[i].done && s.fly[i].id == id) {
            s.fly[i].used = false;
            s.ev.sent(s.ev.ctx, s.fly[i].tag, ok);
            return;
        }
    }
}

static void on_af(zb_rd_t *r, bool ext)
{
    zb_aps_in_t in = {0};
    in.group = zb_u16(r);
    in.cluster = zb_u16(r);
    if (ext) {
        const uint8_t mode = zb_u8(r);
        in.src = zb_u16(r);
        zb_take(r, 6);
        in.src_ep = zb_u8(r);
        zb_u16(r); // its PAN
        if (mode != 2) {
            return;
        }
    } else {
        in.src = zb_u16(r);
        in.src_ep = zb_u8(r);
    }
    in.dst_ep = zb_u8(r);
    in.broadcast = zb_u8(r) != 0;
    in.lqi = zb_u8(r);
    zb_u8(r);  // security
    zb_u32(r); // timestamp
    zb_u8(r);  // transaction
    in.len = ext ? zb_u16(r) : zb_u8(r);
    in.data = zb_take(r, in.len);
    in.profile = in.dst_ep == 242 ? 0xA1E0 : 0x0104; // it doesn't say
    if (r->bad) {
        zb_logf(s.port, 'W', TAG, "A message of %u bytes from 0x%04X is too long", in.len, in.src);
        return;
    }
    if (in.src != 0) { // not our own, heard again
        s.ev.aps(s.ev.ctx, &in);
    }
}

// The transaction number comes apart from the message it is the first byte of.
static void on_zdo(zb_rd_t *r)
{
    uint8_t d[ZNP_DATA_MAX];
    zb_aps_in_t in = {.data = d};
    in.src = zb_u16(r);
    in.broadcast = zb_u8(r) != 0;
    in.cluster = zb_u16(r);
    zb_u8(r); // security
    d[0] = zb_u8(r);
    zb_u16(r); // the address it came to
    const uint16_t n = zb_left(r);
    zb_bytes(r, d + 1, n);
    in.len = (uint16_t)(n + 1);
    if (!r->bad && in.src != 0) {
        s.ev.aps(s.ev.ctx, &in);
    }
}

static void on_join(zb_rd_t *r)
{
    uint8_t ieee[8];
    const uint16_t node = zb_u16(r);
    zb_bytes(r, ieee, 8);
    const uint16_t parent = zb_u16(r);
    if (!r->bad) {
        // It doesn't say whether the device was here before.
        s.ev.join(s.ev.ctx, s.permit ? ZB_JOIN_NEW : ZB_JOIN_REJOIN, node, ieee, parent);
    }
}

static void on_leave(zb_rd_t *r)
{
    uint8_t ieee[8];
    const uint16_t node = zb_u16(r);
    zb_bytes(r, ieee, 8);
    zb_u8(r); // asked to
    zb_u8(r); // with its children
    const bool rejoin = zb_u8(r) != 0;
    if (!r->bad && !rejoin) {
        s.ev.join(s.ev.ctx, ZB_JOIN_LEFT, node, ieee, 0);
    }
}

static void dispatch(int max)
{
    while (max-- && znp_next(&s.f)) {
        zb_rd_t *r = &s.f.r;
        if (s.f.id == SYS_RESET_IND) {
            if (!s.waiting) {
                zb_logf(s.port, 'W', TAG, "The radio restarted by itself");
                s.step = ST_BOOT;
                memset(s.fly, 0, sizeof(s.fly));
                enter(ZB_RADIO_STARTING);
            }
            on_reset();
        } else if (s.waiting) {
            continue; // from before the reset
        } else if (s.f.id == ZDO_STATE_IND) {
            if (zb_u8(r) == COORDINATOR) {
                on_running();
            }
        } else if (s.state != ZB_RADIO_ONLINE) {
            continue;
        } else if (s.f.id == AF_INCOMING || s.f.id == AF_INCOMING_EXT) {
            on_af(r, s.f.id == AF_INCOMING_EXT);
        } else if (s.f.id == ZDO_MSG_IN) {
            on_zdo(r);
        } else if (s.f.id == AF_CONFIRM) {
            const uint8_t st = zb_u8(r);
            zb_u8(r); // endpoint
            sent(zb_u8(r), st == 0);
        } else if (s.f.id == ZDO_TC_DEV_IND) {
            on_join(r);
        } else if (s.f.id == ZDO_LEAVE_IND) {
            on_leave(r);
        }
    }
}

// ---- The interface ----------------------------------------------------------------

static void zn_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    memset(&s, 0, sizeof(s));
    s.port = port;
    s.ev = *ev;
    // The scenes' global group, the group remotes are bound to by default,
    // and Green Power.
    s.groups[0] = 0x0000;
    s.groups[1] = 0x0385;
    s.groups[2] = 0x0B84;
    s.n_groups = 3;
    hard_start();
}

static void zn_stop(void)
{
    if (s.port) {
        znp_open(s.port);
        enter(ZB_RADIO_OFF);
    }
}

static void zn_poll(uint32_t wait_ms)
{
    if (s.state == ZB_RADIO_OFF || !s.port) {
        return;
    }
    if (s.state == ZB_RADIO_NO_ANSWER || s.state == ZB_RADIO_OLD_FIRMWARE) {
        uint8_t nobody[16]; // wait all the same: the caller's loop has no other pause
        s.port->read(s.port->ctx, nobody, sizeof(nobody), wait_ms);
        if (s.state == ZB_RADIO_NO_ANSWER && past(s.retry_at)) {
            hard_start();
        }
        return;
    }
    znp_poll(wait_ms);
    dispatch(8);
    if (s.state == ZB_RADIO_OFF || s.state == ZB_RADIO_NO_ANSWER || s.state == ZB_RADIO_OLD_FIRMWARE) {
        return;
    }
    if (znp_unanswered() >= 3) {
        failed();
    } else if (s.waiting) {
        if (past(s.due)) {
            failed();
        }
    } else if (s.step == ST_REWRITING) {
        rewrite();
    } else if (s.step == ST_SETTLING) {
        if (past(s.due)) {
            settled();
        }
    } else if (s.step == ST_FORMING && past(s.due)) {
        form_failed("the radio didn't start one in time");
    } else if (s.step == ST_RUNNING && past(s.due)) {
        zb_logf(s.port, 'W', TAG, "The network doesn't start");
        failed();
    } else if (s.state == ZB_RADIO_ONLINE) {
        for (int i = 0; i < FLYING; i++) {
            // Those it never confirms count as sent; those it should have don't.
            if (s.fly[i].used && (s.fly[i].done || now() - s.fly[i].ms > CONFIRM_MS)) {
                s.fly[i].used = false;
                s.ev.sent(s.ev.ctx, s.fly[i].tag, s.fly[i].done);
            }
        }
        if (past(s.ping_at)) {
            s.ping_at = now() + PING_MS;
            znp_req(SYS_PING, NULL, &s.f);
        }
    }
}

static zb_radio_state_t zn_state(void)
{
    return s.state;
}

static bool zn_form(const zb_network_t *n, bool restore)
{
    if (s.state != ZB_RADIO_NO_NETWORK || s.waiting || n->channel < 11 || n->channel > 26) {
        return false;
    }
    s.net = *n;
    s.restore = restore;
    // An address from another coordinator belongs to its network only. The
    // radio takes its own again once the item is gone.
    if (!clear() || (!restore && !znp_nv_delete(NV_EXTADDR))) {
        memset(&s.net, 0, sizeof(s.net));
        return false;
    }
    enter(ZB_RADIO_FORMING);
    restart_into(ST_CLEARED);
    return true;
}

static bool zn_leave(void)
{
    if (!clear() || !znp_nv_delete(NV_EXTADDR)) {
        return false;
    }
    enter(ZB_RADIO_LEAVING);
    restart_into(ST_LEFT);
    return true;
}

static bool zn_network(zb_network_t *n)
{
    memset(n, 0, sizeof(*n));
    uint8_t nib[NIB_LEN], key[1 + ZB_KEY_LEN];
    if (!nib_get(nib) || znp_nv_read(NV_ACTIVE_KEY, key, sizeof(key)) != sizeof(key)) {
        return false;
    }
    n->channel = nib[NIB_CHANNEL];
    n->pan = (uint16_t)(nib[NIB_PAN] | nib[NIB_PAN + 1] << 8);
    n->update_id = nib[NIB_UPDATE];
    memcpy(n->ext_pan, nib + NIB_EXT_PAN, 8);
    n->key_seq = key[0];
    memcpy(n->key, key + 1, ZB_KEY_LEN);
    memset(key, 0, sizeof(key));
    znp_nv_read(NV_TCLK_SEED, n->tc_key, ZB_KEY_LEN);
    memcpy(n->ieee, s.ieee, 8);
    n->tx_power = TX_POWER;
    uint8_t e[12];
    for (uint16_t i = 0; i < 8 && znp_ex_read(EX_NWK_SEC, i, e, sizeof(e)) == sizeof(e); i++) {
        if (!memcmp(e + 4, n->ext_pan, 8)) {
            n->frame_counter = (uint32_t)e[0] | (uint32_t)e[1] << 8 | (uint32_t)e[2] << 16 | (uint32_t)e[3] << 24;
            break;
        }
    }
    return true;
}

static int zn_links(zb_link_key_t *out, int max)
{
    uint8_t seed[ZB_KEY_LEN], e[ZB_TAS_LINK_LEN];
    int n = -1;
    if (znp_nv_read(NV_TCLK_SEED, seed, sizeof(seed)) == sizeof(seed)) {
        n = 0;
        for (uint16_t i = 0; n < max && znp_ex_read(EX_TCLK, i, e, sizeof(e)) == sizeof(e); i++) {
            n += zb_tas_link(seed, e, &out[n]);
        }
    }
    memset(seed, 0, sizeof(seed));
    return n;
}

static bool permit(uint8_t mode, uint16_t dst, uint8_t seconds)
{
    ARGS(w, 5);
    zb_w8(&w, mode);
    zb_w16(&w, dst);
    zb_w8(&w, seconds);
    zb_w8(&w, 0);
    return expect("Permit joining", znp_status(ZDO_MGMT_PERMIT, &w));
}

static bool zn_permit(uint8_t seconds)
{
    if (s.state != ZB_RADIO_ONLINE || !permit(2, 0, seconds)) {
        return false;
    }
    s.permit = seconds != 0;
    return true;
}

static bool zn_send(const zb_aps_out_t *o)
{
    if (s.state != ZB_RADIO_ONLINE || o->len > ZB_APS_MAX) {
        return false;
    }
    int at = 0;
    while (at < FLYING && s.fly[at].used) {
        at++;
    }
    if (at == FLYING) {
        return false;
    }
    const bool zdo = o->dst_ep == 0;
    const uint8_t id = ++s.trans;
    if (zdo && o->cluster == 0x0036 && o->len >= 2) {
        // Z-Stack must know itself that joining is open elsewhere, or it
        // doesn't hand out the network's key.
        if (!permit(o->to == ZB_TO_ALL ? 15 : 2, o->dst, o->data[1])) {
            return false;
        }
    } else {
        ARGS(w, ZB_APS_MAX + 24);
        zb_w8(&w, o->to == ZB_TO_NODE ? 2 : o->to == ZB_TO_GROUP ? 1 : 15);
        zb_w16(&w, o->dst);
        zb_wfill(&w, 0, 6);
        zb_w8(&w, o->to == ZB_TO_GROUP ? 0xFF : o->dst_ep);
        zb_w16(&w, 0); // our PAN
        zb_w8(&w, o->src_ep);
        zb_w16(&w, o->cluster);
        zb_w8(&w, id);
        zb_w8(&w, o->to == ZB_TO_NODE && !zdo ? 0x30 : 0x20); // acknowledged; find a route
        zb_w8(&w, 30);  // hops
        zb_w16(&w, o->len);
        zb_wn(&w, o->data, o->len);
        const uint8_t st = znp_status(AF_SEND, &w);
        if (st) {
            zb_logf(s.port, 'D', TAG, "Not sent to 0x%04X, cluster 0x%04X: status 0x%02X", o->dst, o->cluster, st);
            return false;
        }
    }
    if (o->tag) {
        s.fly[at].used = true;
        s.fly[at].done = zdo || o->to != ZB_TO_NODE; // no confirmation follows
        s.fly[at].id = id;
        s.fly[at].tag = o->tag;
        s.fly[at].ms = now();
    }
    return true;
}

static bool zn_listen(uint16_t group)
{
    for (uint8_t i = 0; i < s.n_groups; i++) {
        if (s.groups[i] == group) {
            return true;
        }
    }
    if (s.n_groups >= GROUPS || (s.state == ZB_RADIO_ONLINE && !add_group(group))) {
        return false;
    }
    s.groups[s.n_groups++] = group;
    return true;
}

// The radio's own tables, by the messages other devices ask for them with.
static uint16_t s_cluster;

static bool own_answer(znp_frame_t *f)
{
    if (f->id != ZDO_MSG_IN) {
        return false;
    }
    const uint16_t src = zb_u16(&f->r);
    zb_u8(&f->r);
    return src == 0 && zb_u16(&f->r) == s_cluster && !f->r.bad;
}

// Leaves the reader behind the status. NULL: no answer, or a bad one.
static zb_rd_t *own(uint16_t cluster, uint16_t cmd, const zb_wr_t *w, uint32_t ms)
{
    s_cluster = cluster;
    while (znp_wait(own_answer, &s.f, 0)) { // of an earlier question
    }
    if (znp_status(cmd, w) || !znp_wait(own_answer, &s.f, ms)) {
        return NULL;
    }
    zb_take(&s.f.r, 9); // source, broadcast, cluster, security, transaction, destination
    return zb_u8(&s.f.r) == 0 ? &s.f.r : NULL;
}

static bool zn_energy(int8_t dbm[16])
{
    memset(dbm, 0, 16);
    if (s.state != ZB_RADIO_ONLINE && s.state != ZB_RADIO_NO_NETWORK) {
        return false;
    }
    ARGS(w, 11);
    zb_w16(&w, 0);
    zb_w8(&w, 2);
    zb_w32(&w, CHANNELS);
    zb_w8(&w, 3);  // 2^3 + 1 superframes per channel, about 140 ms
    zb_w8(&w, 1);  // once
    zb_w16(&w, 0);
    zb_rd_t *r = own(0x8038, ZDO_MGMT_UPDATE, &w, 5000);
    if (!r) {
        return false;
    }
    const uint32_t mask = zb_u32(r);
    zb_u32(r); // messages sent, and lost
    uint8_t n = zb_u8(r);
    for (int ch = 11; ch <= 26 && n; ch++) {
        if (mask & 1u << ch) {
            dbm[ch - 11] = (int8_t)(-87 + zb_u8(r) * 77 / 255);
            n--;
        }
    }
    return !r->bad;
}

static int zn_neighbors(zb_neighbor_t *out, int max)
{
    int n = 0;
    for (int at = 0, total = 1; at < total && n < max;) {
        ARGS(w, 3);
        zb_w16(&w, 0);
        zb_w8(&w, (uint8_t)at);
        zb_rd_t *r = own(0x8031, ZDO_MGMT_LQI, &w, 2000);
        if (!r) {
            break;
        }
        total = zb_u8(r);
        zb_u8(r); // from
        const uint8_t count = zb_u8(r);
        for (uint8_t i = 0; i < count && n < max; i++) {
            zb_take(r, 8); // the network
            zb_bytes(r, out[n].ieee, 8);
            out[n].node = zb_u16(r);
            const uint8_t kind = zb_u8(r);
            zb_u8(r); // joining
            zb_u8(r); // depth
            const uint8_t lqi = zb_u8(r);
            const uint8_t rel = kind >> 4 & 7;
            out[n].type = kind & 3;
            out[n].lqi = rel == 1 && !lqi ? 0 : lqi;
            n += !r->bad && out[n].type != 0;
        }
        if (!count || r->bad) {
            break;
        }
        at += count;
    }
    return n;
}

static void read_routes(void)
{
    s.n_route = 0;
    for (int at = 0, total = 1; at < total;) {
        ARGS(w, 3);
        zb_w16(&w, 0);
        zb_w8(&w, (uint8_t)at);
        zb_rd_t *r = own(0x8032, ZDO_MGMT_RTG, &w, 2000);
        if (!r) {
            break;
        }
        total = zb_u8(r);
        zb_u8(r);
        const uint8_t count = zb_u8(r);
        for (uint8_t i = 0; i < count; i++) {
            const uint16_t dst = zb_u16(r);
            const uint8_t st = zb_u8(r);
            const uint16_t via = zb_u16(r);
            if (!r->bad && (st & 7) == 0 && s.n_route < ROUTES) { // active
                s.route[s.n_route].dst = dst;
                s.route[s.n_route++].via = via;
            }
        }
        if (!count || r->bad) {
            break;
        }
        at += count;
    }
    s.route_ms = now();
    s.route_known = true;
}

static uint16_t zn_next_hop(uint16_t node)
{
    if (s.state != ZB_RADIO_ONLINE) {
        return 0xFFFF;
    }
    // The map asks for one node after the other.
    if (!s.route_known || now() - s.route_ms > ROUTES_MS) {
        read_routes();
    }
    for (int i = 0; i < s.n_route; i++) {
        if (s.route[i].dst == node) {
            return s.route[i].via;
        }
    }
    return 0xFFFF;
}

static const uint8_t *zn_ieee(void)
{
    return s.ieee;
}

static const char *zn_version(void)
{
    return s.version;
}

const zb_radio_t zb_radio_znp = {
    .name = "znp",
    .start = zn_start,
    .stop = zn_stop,
    .poll = zn_poll,
    .state = zn_state,
    .form = zn_form,
    .leave = zn_leave,
    .network = zn_network,
    .permit = zn_permit,
    .send = zn_send,
    .listen = zn_listen,
    .energy = zn_energy,
    .neighbors = zn_neighbors,
    .next_hop = zn_next_hop,
    .ieee = zn_ieee,
    .version = zn_version,
    .links = zn_links,
};

#endif // USE_ZIGBEE_ZNP
