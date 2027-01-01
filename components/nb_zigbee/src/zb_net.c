// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_net.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "zb_net_i.h"
#include "zb_twins.h"
#include "zb_ts0601.h"

#define TAG "zigbee"

#define Q_MAX 160               // every key of a large home, all at once
#define Q_BACKGROUND_MAX 32     // so that a command always finds room
#define FLYING_MAX 4            // unicasts waiting for their acknowledgement
#define LATE_MS 1000            // after that one doesn't hold up the others,
#define LATE_MAX 8              // up to so many
#define PACE_MS 40
// Homebridge reads every key of the home at once when it starts. Nobody waits
// for those as for a light, so they go a few at a time, until answered.
#define ASKING_MAX 2            // under way at once,
#define ASKING_LATE_MS 1500     // or for so long without a word,
#define ASKING_ALL 4            // but no more than this
#define ASK_TRIES 3
#define ASK_EXPIRES_MS 120000
// A slider sends more than a lamp can follow. The first goes at once, then
// only the newest, this long after the one before; a group's as often as
// routers remember broadcasts.
#define EASE_MS 300
#define EASE_GROUP_MS (BCAST_MS / BCAST_MAX)
#define EASED_MAX 16
#define USER_EXPIRES_MS 10000   // a light that switches later than that is a fright
#define OTHER_EXPIRES_MS 60000
#define PROBE_EXPIRES_MS 3000   // it slept again by then, and is asked anew when it wakes
#define SENT_TIMEOUT_MS 20000
// A router remembers only so many broadcasts for 9 s and drops the rest.
#define BCAST_MAX 9
#define BCAST_MS 9000
#define GONE_MS 10000           // a removed device is told to leave no more often

#define DEBOUNCE_MS 200
#define PRESSES 8               // of Tuya's remotes, the last ones
#define PRESS_AGAIN_MS 10000    // one that wasn't confirmed came again after 1.4 s, and the next may be between
#define OCCUPANCY_MS 90000
#define JUST_HEARD_MS 30000     // whoever spoke within that is there, whatever it missed
#define CHECKS Q_MAX
#define WAY_AGAIN_MS 600000     // Zigbee is tried first again when nobody reached the device for so long
#define RELAY_LATER_MS 200      // it had too much to do
#define LOOK_MS 1500            // a device that got a question has answered it by then
#define HELD_MAX 6              // copies of what devices say, waiting for the one over Zigbee
#define ROUTER 0xFCA0           // ZigRouter's own cluster
#define PERMIT_TRIES 5
#define LISTEN_MAX 16
#define EPOCH_2000 946684800
#define DAY_S 86400

typedef enum { M_FREE, M_WAITING, M_FLYING, M_RELAYED } msg_state_t; // the last: another router is asked to send it
enum { BY_ZIGBEE = 1, BY_RELAY = 2 };                               // the ways it has been tried

typedef struct {
    msg_state_t state;
    zb_prio_t prio;
    zb_to_t to;
    uint16_t dst, profile, cluster;
    uint8_t src_ep, dst_ep, len, tries;
    bool slow;                  // to a device that didn't get the last one
    bool answered;              // while the radio still waited for its delivery
    uint8_t probe;              // a question to one that may sleep (zb_reads.c), which says nothing of it when it gets lost
    uint8_t ways;               // it was tried by, for a device that has more than one
    uint8_t look, look_seq;     // whether that is as wanted already, LOOK_…
    uint16_t tag;
    uint32_t order, born_ms, due_ms, sent_ms;
    uint8_t *data;
} msg_t;

// A value to be read back after a command changed it.
typedef struct {
    bool used;
    uint16_t node, group;       // node 0xFFFF: the group
    uint8_t ep;
    uint16_t cluster;
    uint32_t due_ms;
} check_t;

// What a device said to the router beside it, from its frame control on.
typedef struct {
    uint8_t ieee[8], ep, len;
    uint16_t cluster;
    uint32_t at_ms, due_ms;
    uint8_t *data;
} copy_t;

static struct {
    const zb_radio_t *radio;
    const zb_port_t *port;
    zb_host_t host;
    zb_radio_state_t state;
    char version[32];
    uint8_t ieee[8];
    zb_network_t net;
    bool have_net;
    uint32_t net_ms;            // when it was read

    zb_dev_t *devs;
    int n_devs;
    const zb_driver_t *drivers, *own_drivers;

    msg_t q[Q_MAX];
    uint32_t order, paced_ms;   // when the last one went out
    uint16_t tag;
    uint8_t zdo_seq, zcl_seq, probe;
    struct {
        uint16_t node;
        uint8_t ep, seq;
    } groups;                   // asked which it is in; ep 0: nobody
    uint32_t bcast_ms[BCAST_MAX];
    uint8_t bcast_at;
    bool bcast_full;            // all of bcast_ms is set
    struct {
        uint32_t place, ms;     // place_of(), 0: empty
    } eased[EASED_MAX];         // brightnesses and the like, when they went out
    uint8_t eased_at;

    check_t check[CHECKS];
    struct {
        uint16_t node;
        uint8_t ep, seq, key;
        bool used;
        uint32_t ms;
    } press[PRESSES];
    uint8_t press_at;
    struct {
        uint16_t node;
        uint32_t ms;
    } who[8];                   // strangers asked for their IEEE address
    uint8_t who_at;
    uint8_t gone[8][8];         // removed devices, not to be taken back
    uint8_t gone_at;
    uint32_t gone_ms;

#ifdef USE_WIFI_BACKUP
    copy_t copy[HELD_MAX];
    int n_copy;
    struct {
        uint16_t node;
        uint8_t seq;
    } key, about;               // routers whose answers are awaited
#endif

    // Work for the task that has to happen with the lock released.
    bool do_form_new, do_form, form_restore, do_leave, do_permit, do_restart;
    volatile bool hold, held;   // the UART is lent, see zb_net_hold()
    void (*before)(void);
    zb_network_t form;
    bool permit_open;
    uint32_t permit_ms;
    uint8_t permit_fails;       // in a row; the radio is asked again
    uint32_t permit_retry_ms;
    uint16_t listen[LISTEN_MAX];
    uint8_t n_listen, listening;
} s;

static void check_later(uint16_t node, uint16_t group, uint8_t ep, uint16_t cluster, uint32_t extra_ms);
static void cancel_checks(uint16_t node);

// ---- Helpers --------------------------------------------------------------

uint32_t zn_now(void)
{
    return s.port->now_ms(s.port->ctx);
}

bool zn_after(uint32_t now, uint32_t due)
{
    return (int32_t)(now - due) >= 0;
}

uint32_t zn_since(uint32_t then)
{
    return zn_now() - then;
}

void zn_log(char level, const char *fmt, ...)
{
    char line[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    zb_logf(s.port, level, TAG, "%s", line);
}

static void lock(void)
{
    if (s.host.lock) {
        s.host.lock(s.host.ctx);
    }
}

static void unlock(void)
{
    if (s.host.unlock) {
        s.host.unlock(s.host.ctx);
    }
}

int64_t zn_utc(void)
{
    return s.host.utc ? s.host.utc(s.host.ctx) : 0;
}

zb_dev_t *zn_other(const char *what, uint8_t *ep)
{
    return s.host.find ? s.host.find(s.host.ctx, what, ep) : NULL;
}

void zn_event(zb_event_t ev, zb_dev_t *d)
{
    if (s.host.event) {
        s.host.event(s.host.ctx, ev, d);
    }
}

const uint8_t *zn_my_ieee(void)
{
    return s.ieee;
}

// ---- The send queue ---------------------------------------------------------

static void drop(msg_t *m)
{
    const uint8_t probe = m->probe;
    free(m->data);
    memset(m, 0, sizeof(*m));
    if (probe) {
        rd_sent(probe, false);
    }
}

// The radio is there, or about to be back after a hiccup.
static bool usable(void)
{
    return s.have_net && (s.state == ZB_RADIO_ONLINE || s.state == ZB_RADIO_STARTING || s.state == ZB_RADIO_RESUMING);
}

static bool on_or_off(uint16_t cluster, const uint8_t *data, uint8_t len)
{
    return cluster == 0x0006 && len == 3 && data[2] < 2;
}

// What a command sets, whatever it was before, so that a newer one makes it
// needless: a brightness, a colour, how far a cover is open. SET_POWER is on
// or off, which nothing else may pass. 0: it has to happen in its turn.
enum { SET_POWER = 1, SET_COLOR = 0x30, SET_WHOLE_COLOR = 0x36 };

static uint8_t sets(uint16_t cluster, const uint8_t *data, uint8_t len)
{
    if (on_or_off(cluster, data, len)) {
        return SET_POWER;
    }
    if (len < 4 || (data[0] & 0x0F) != 0x01) { // a cluster's command, no maker's
        return 0;
    }
    const uint8_t cmd = data[2];
    switch (cluster) {
    case 0x0008:
        return (cmd == 0x00 || cmd == 0x04) && data[3] ? 0x10 + cmd : 0; // no brightness is off
    case 0x0102:
        return cmd == 0x05 || cmd == 0x08 ? 0x20 + cmd : 0;
    case 0x0300: // hue, saturation; both, x and y, warmth
        return cmd == 0x00 || cmd == 0x03 || cmd == 0x06 || cmd == 0x07 || cmd == 0x0A ? SET_COLOR + cmd : 0;
    }
    return 0;
}

static uint8_t kind_of(const msg_t *m)
{
    return sets(m->cluster, m->data, m->len);
}

static bool instead(uint8_t newer, uint8_t older)
{
    return older && (newer == older || (newer >= SET_WHOLE_COLOR && older >= SET_COLOR));
}

// Goes through the commands that wait: the next one to m's device or group
// that is newer than m, or, with `kind`, any newer one m mustn't come after.
// That is one to the same place that does something else, or, for a group,
// one to any device, and the other way round.
static msg_t *newer_than(const msg_t *m, uint8_t kind)
{
    msg_t *n = NULL;
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *o = &s.q[i];
        if (o->state != M_WAITING || o->prio != Q_USER || (int32_t)(o->order - m->order) <= 0 || (n && (int32_t)(o->order - n->order) > 0)) {
            continue;
        }
        const bool same = o->to == m->to && o->dst == m->dst;
        if (kind ? o->to != m->to || (same && o->dst_ep == m->dst_ep && (kind == SET_POWER || kind_of(o) <= SET_POWER)) : same) {
            n = o;
        }
    }
    return n;
}

static uint32_t place_of(const msg_t *m, uint8_t kind)
{
    return (uint32_t)m->to << 30 | (uint32_t)kind << 24 | (uint32_t)m->dst_ep << 16 | m->dst;
}

// The same was set there a moment ago, and nothing waits behind it.
static bool too_soon(const msg_t *m)
{
    const uint8_t kind = kind_of(m);
    for (int i = 0; kind > SET_POWER && i < EASED_MAX; i++) {
        if (s.eased[i].place == place_of(m, kind) && zn_since(s.eased[i].ms) < (m->to == ZB_TO_NODE ? EASE_MS : EASE_GROUP_MS)) {
            return !newer_than(m, kind);
        }
    }
    return false;
}

static void eased(const msg_t *m)
{
    const uint8_t kind = kind_of(m);
    const uint32_t place = place_of(m, kind);
    if (kind > SET_POWER) {
        s.eased[s.eased_at].place = place;
        s.eased[s.eased_at].ms = m->sent_ms;
        s.eased_at = (uint8_t)((s.eased_at + 1) % EASED_MAX);
        // Read back once it is there, not once it was asked for.
        const bool node = m->to == ZB_TO_NODE;
        check_later(node ? m->dst : 0xFFFF, node ? 0 : m->dst, m->dst_ep, m->cluster, 0);
        return;
    }
    for (int i = 0; i < EASED_MAX; i++) { // it may be off now, and what comes next begins anew
        const uint32_t other = s.eased[i].place ^ place;
        if (other >> 30 || !(uint16_t)other) {
            s.eased[i].place = 0;
        }
    }
}

// Only how it ends counts: takes the place of a command that still waits.
static bool replaces(const msg_t *a, const uint8_t *data)
{
    const uint8_t kind = sets(a->cluster, data, a->len);
    msg_t *m = NULL;
    for (int i = 0; kind && i < Q_MAX; i++) {
        msg_t *o = &s.q[i];
        if (o->state == M_WAITING && o->prio == Q_USER && o->to == a->to && o->dst == a->dst && o->dst_ep == a->dst_ep &&
            instead(kind, kind_of(o)) && (!m || (int32_t)(o->order - m->order) > 0)) {
            m = o;
        }
    }
    uint8_t *b = m && !newer_than(m, kind) ? realloc(m->data, a->len) : NULL;
    if (!b) {
        return false;
    }
    m->data = memcpy(b, data, a->len);
    m->len = a->len;
    m->born_ms = zn_now();
    m->ways = m->look = 0;
    // A lamp that is off takes no colour, so that comes after a brightness
    // that waits as well, which turns it on.
    for (msg_t *n; kind >= SET_COLOR && (n = newer_than(m, 0)) != NULL;) {
        const uint32_t order = m->order;
        m->order = n->order;
        n->order = order;
    }
    return true;
}

// The same question, waiting for its turn: all but its number.
static msg_t *asked_already(zb_to_t to, uint16_t dst, uint16_t cluster, uint8_t dst_ep, const uint8_t *data, uint8_t len)
{
    const int seq = data[0] & 0x04 ? 3 : 1; // after a maker's code
    for (int i = 0; i < Q_MAX && len > seq; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_WAITING && m->prio == Q_ASK && !m->probe && m->to == to && m->dst == dst && m->dst_ep == dst_ep &&
            m->cluster == cluster && m->len == len && !memcmp(m->data, data, (size_t)seq) &&
            !memcmp(m->data + seq + 1, data + seq + 1, (size_t)(len - seq - 1))) {
            return m;
        }
    }
    return NULL;
}

// The place of the newest question that waits, for what matters more.
static msg_t *instead_of_asking(void)
{
    msg_t *last = NULL;
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_WAITING && m->prio == Q_ASK && (!last || (int32_t)(m->order - last->order) > 0)) {
            last = m;
        }
    }
    if (last) {
        drop(last);
    }
    return last;
}

bool zn_send(zb_prio_t prio, zb_to_t to, uint16_t dst, uint16_t profile, uint16_t cluster, uint8_t src_ep,
             uint8_t dst_ep, const uint8_t *data, uint8_t len)
{
    msg_t *m = NULL;
    int used = 0;
    for (int i = 0; i < Q_MAX; i++) {
        if (s.q[i].state != M_FREE) {
            used += s.q[i].prio != Q_ASK;
        } else if (!m) {
            m = &s.q[i];
        }
    }
    msg_t *twin = prio == Q_ASK && !s.probe ? asked_already(to, dst, cluster, dst_ep, data, len) : NULL;
    if (twin) {
        twin->born_ms = twin->due_ms = zn_now();
        return true;
    }
    if (prio == Q_USER && replaces(&(msg_t){.to = to, .dst = dst, .cluster = cluster, .dst_ep = dst_ep, .len = len}, data)) {
        return true;
    }
    if (!m && (prio == Q_USER || prio == Q_REPLY) && usable()) {
        m = instead_of_asking();
    }
    if (!m || len > ZB_APS_MAX || !usable() || (prio == Q_BACKGROUND && used >= Q_BACKGROUND_MAX) ||
        !(m->data = malloc(len ? len : 1))) {
        return false;
    }
    memcpy(m->data, data, len);
    m->state = M_WAITING;
    m->prio = prio;
    m->to = to;
    m->dst = dst;
    m->profile = profile;
    m->cluster = cluster;
    m->src_ep = src_ep;
    m->dst_ep = dst_ep;
    m->len = len;
    m->tries = 0;
    const zb_dev_t *d = to == ZB_TO_NODE ? zb_net_by_node(dst) : NULL;
    m->slow = d && d->failed;
    m->probe = s.probe;
    m->order = s.order++;
    m->born_ms = m->due_ms = zn_now();
    return true;
}

bool zn_zdo(uint16_t node, uint16_t cluster, zb_wr_t *w)
{
    if (w->bad || !w->len) {
        return false;
    }
    w->p[0] = ++s.zdo_seq;
    return zn_send(Q_BACKGROUND, node >= 0xFFF8 ? ZB_TO_ALL : ZB_TO_NODE, node, 0, cluster, 0, 0, w->p,
                   (uint8_t)w->len);
}

// ---- Which way a message goes ---------------------------------------------------
//
// Over Zigbee, as long as that works. What it didn't deliver to a device with
// another router beside it goes there over Wi-Fi, and so does what follows,
// until the device is heard over Zigbee again. Each way is tried once, and what
// may not be done twice only by one of them.

#ifdef USE_WIFI_BACKUP

enum { LOOK_NOT, LOOK_ASKED, LOOK_THERE, LOOK_DONE }; // not needed or not yet; under way; it has the question; go on

bool zn_relay_there(const zb_dev_t *d, const uint8_t by[8])
{
    return d->ready && !d->sleepy && s.host.relayed && s.host.relayed(s.host.ctx, by);
}

bool zn_carried(uint16_t cluster)
{
    switch (cluster) {
    case 0x0015: // keys, firmware and codes aren't for others to carry
    case 0x0019:
    case 0x0021:
    case 0x0101:
    case 0x0501: // the codes of a keypad, and what it arms and disarms
    case 0x0800:
    case 0x1000:
        return false;
    }
    return true;
}

// The router that would take it, or NULL. That is the one chosen for the device,
// but bindings (zb_ties.c) go by the router they are about: with the way over
// Zigbee closed, nobody else can undo one to a router that isn't chosen any more.
static const uint8_t *carrier(const msg_t *m, const zb_dev_t *d)
{
    if (m->to != ZB_TO_NODE || m->len > ZB_RELAY_MAX || m->prio == Q_REPLY || !d) {
        return NULL;
    }
    if (m->profile) {
        return d->way && m->profile == ZCL_HA && zn_carried(m->cluster) ? d->way->by : NULL;
    }
    if ((m->cluster != ZDO_BIND && m->cluster != ZDO_UNBIND) || m->len != 22) {
        return NULL;
    }
    const uint8_t *to = m->data + 13;
    const zb_tie_t *t = zb_dev_tied(d, to);
    return d->way && !memcmp(d->way->by, to, 8) ? d->way->by : t && m->cluster == ZDO_UNBIND ? t->by : NULL;
}

static zb_tie_t *tie_of(const msg_t *m, const zb_dev_t *d)
{
    const uint8_t *by = m->profile ? NULL : carrier(m, d);
    return by ? zb_dev_tied(d, by) : NULL;
}

// Its own router, or one it had before.
static bool chosen(const zb_dev_t *d, const uint8_t *by)
{
    return d->way && by && !memcmp(d->way->by, by, 8);
}

// What may have arrived without a word: whether it does no harm a second time.
static bool may_repeat(const msg_t *m)
{
    return !m->profile || (m->data[0] & 0x03) == 0 || kind_of(m) || // reads and settings; how something is to be
           (m->cluster == 0x0102 && m->len == 3 && m->data[2] <= 2); // up, down, stop
}

// The one place that decides. Not by how strong the signal is: that is only
// known of the last hop to us, and stays what it was when the way is closed.
static bool by_relay(const msg_t *m)
{
    if (m->ways & BY_RELAY) {
        return false;
    }
    const zb_dev_t *d = m->to == ZB_TO_NODE ? zb_net_by_node(m->dst) : NULL;
    const uint8_t *by = carrier(m, d);
    if (!by || !zn_relay_there(d, by)) {
        return false;
    }
    if (m->ways & BY_ZIGBEE) {
        return may_repeat(m);
    }
#ifdef USE_WIFI_BACKUP_FIRST
    if (d->way && d->way->first) {
        return true;
    }
#endif
    const zb_tie_t *t = tie_of(m, d);
    if (t && (t->lost || d->failed)) {
        return true;
    }
    // When the other router doesn't reach the device either, it may have been
    // carried away, and Zigbee is given another chance now and then.
    return d->way && d->way->lost && (d->way->reached || zn_since(d->way->lost_ms) < WAY_AGAIN_MS);
}

static void way_lost(zb_dev_t *d)
{
    d->way->lost = true;
    d->way->lost_ms = zn_now();
}

// It wasn't delivered. Whether that was its one try on the way it went. While
// the other router isn't there Zigbee tries again, but for what may not be done
// twice.
static bool only_once(msg_t *m, zb_dev_t *d)
{
    const uint8_t *by = carrier(m, d);
    if (!by) {
        return false;
    }
    const bool once = (m->ways & BY_RELAY) || zn_relay_there(d, by) || !may_repeat(m);
    zb_tie_t *t = tie_of(m, d);
    if (m->state == M_FLYING) {
        if (d->way) {
            way_lost(d);
        }
        if (t) {
            t->lost = true;
        }
        m->ways |= once ? BY_ZIGBEE : 0;
    }
    if (m->ways & BY_RELAY) { // that one didn't reach it either
        if (chosen(d, by)) {
            d->way->reached = false;
        }
        if (t) {
            t->lost = false;
        }
    }
    return once;
}

// Toggled twice, a lamp is as it was. So one that has said how it is since the
// last command is told how to be instead, before Zigbee has its try.
static void settle_toggle(msg_t *m)
{
    zb_dev_t *d = m->cluster == 0x0006 && m->to == ZB_TO_NODE && m->len == 3 && (m->data[0] & 0x0F) == 0x01 && m->data[2] == 0x02
                      ? zb_net_by_node(m->dst) : NULL;
    if (!d || !d->way) {
        return;
    }
    const cJSON *is = zb_dev_value(d, m->dst_ep, "Power");
    for (int i = 0; i < d->n_ep; i++) {
        if (d->ep[i].id == m->dst_ep && (d->way->sure >> i & 1) && cJSON_IsNumber(is)) {
            m->data[2] = is->valuedouble == 0;
        }
    }
}

static void way_told(zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    for (int i = 0; d->way && i < d->n_ep; i++) {
        if (d->ep[i].id == ep && cJSON_GetObjectItemCaseSensitive(values, "Power")) {
            d->way->sure |= (uint8_t)(1 << i);
        }
    }
}

static void way_unsure(const msg_t *m)
{
    for (zb_dev_t *d = m->cluster == 0x0006 || m->cluster == 0x0008 ? s.devs : NULL; d; d = d->next) {
        if (d->way && (m->to != ZB_TO_NODE || d->node == m->dst)) {
            d->way->sure = 0;
        }
    }
}

static void way_heard(zb_dev_t *d)
{
    if (d->way) {
        d->way->lost = d->way->reached = false;
    }
    for (zb_tie_t *t = d->tie; t; t = t->next) {
        t->lost = false;
    }
}

// Zigbee doesn't deliver, and somebody else does: that is no device that
// doesn't answer.
static bool way_reaches(zb_dev_t *d)
{
    if (d->way && !d->way->lost) {
        way_lost(d);
    }
    return d->way && d->way->reached && zn_relay_there(d, d->way->by);
}

// What came of a command to it isn't known yet.
static bool way_open(uint16_t node)
{
    const zb_dev_t *d = zb_net_by_node(node);
    if (!d || !d->way) {
        return false;
    }
    for (int i = 0; i < Q_MAX; i++) {
        if (s.q[i].state != M_FREE && s.q[i].prio == Q_USER && s.q[i].to == ZB_TO_NODE && s.q[i].dst == node) {
            return true;
        }
    }
    return false;
}

#else

static inline bool by_relay(const msg_t *m)
{
    (void)m;
    return false;
}
static inline bool only_once(const msg_t *m, const zb_dev_t *d)
{
    (void)m, (void)d;
    return false;
}
static inline void settle_toggle(const msg_t *m)
{
    (void)m;
}
static inline void way_told(const zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    (void)d, (void)ep, (void)values;
}
static inline void way_unsure(const msg_t *m)
{
    (void)m;
}
static inline void way_heard(const zb_dev_t *d)
{
    (void)d;
}
static inline bool way_reaches(const zb_dev_t *d)
{
    (void)d;
    return false;
}
static inline bool way_open(uint16_t node)
{
    (void)node;
    return false;
}

#endif // USE_WIFI_BACKUP

static bool put_zcl(zb_prio_t prio, zb_to_t to, uint16_t dst, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h,
                    const uint8_t *payload, uint8_t len)
{
    uint8_t b[ZB_APS_MAX];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zcl_put_header(&w, h);
    zb_wn(&w, payload, len);
    uint8_t mine = ep == 242 ? 242 : 1;
    return !w.bad && zn_send(prio, to, dst, ep == 242 ? 0xA1E0 : ZCL_HA, cluster, mine, ep, b, (uint8_t)w.len);
}

bool zn_zcl(zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, bool specific, uint8_t cmd,
            const uint8_t *payload, uint8_t len)
{
    return zn_zcl_as(0, prio, d, ep, cluster, specific, cmd, payload, len);
}

bool zn_zcl_as(uint16_t manuf, zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, bool specific,
               uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    if (d->node == 0xFFFF || !ep) {
        return false;
    }
    zcl_hdr_t h = {.cluster_specific = specific, .manuf_specific = manuf != 0, .manuf = manuf, .seq = ++s.zcl_seq,
                   .cmd = cmd};
    return put_zcl(prio, ZB_TO_NODE, d->node, ep, cluster, &h, payload, len);
}

uint8_t zn_seq(void)
{
    return s.zcl_seq;
}

void zn_probe(uint8_t flight)
{
    s.probe = flight;
}

#ifdef USE_DEVICE_UPDATES
bool zn_put(zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, zcl_hdr_t *h, const uint8_t *payload, uint8_t len)
{
    h->seq = ++s.zcl_seq;
    return d->node != 0xFFFF && put_zcl(prio, ZB_TO_NODE, d->node, ep, cluster, h, payload, len);
}
#endif

static uint32_t expires(const msg_t *m)
{
    return m->probe ? PROBE_EXPIRES_MS : m->prio == Q_BACKGROUND ? OTHER_EXPIRES_MS : m->prio == Q_ASK ? ASK_EXPIRES_MS : USER_EXPIRES_MS;
}

static bool under_way(const msg_t *m)
{
    return m->state == M_FLYING || m->state == M_RELAYED;
}

static bool may_broadcast(uint32_t t)
{
    return !s.bcast_full || t - s.bcast_ms[s.bcast_at] >= BCAST_MS;
}

// The next message that may go now, over Zigbee or by way of another router, or
// NULL.
static msg_t *pick(bool relay)
{
    uint32_t t = zn_now();
    if (s.state != ZB_RADIO_ONLINE || (!relay && t - s.paced_ms < PACE_MS)) {
        return NULL;
    }
    int flying = 0, late = 0, slow = 0, asking = 0, asked = 0, slow_asked = 0;
    for (int i = 0; i < Q_MAX; i++) {
        const msg_t *m = &s.q[i];
        if (m->state != M_FLYING || m->to != ZB_TO_NODE) {
            continue;
        }
        if (m->prio == Q_ASK) {
            asking += !zn_after(t, m->sent_ms + ASKING_LATE_MS);
            asked++;
            slow_asked += m->slow;
        } else {
            *(zn_after(t, m->sent_ms + LATE_MS) ? &late : &flying) += 1;
            slow += m->slow;
        }
    }
    flying += late > LATE_MAX ? late - LATE_MAX : 0;
    msg_t *best = NULL;
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state != M_WAITING || !zn_after(t, m->due_ms) || t - m->born_ms >= expires(m) || // that ends in queue_tick()
            (best && (m->prio > best->prio || (m->prio == best->prio && (int32_t)(m->order - best->order) > 0)))) {
            continue;
        }
        const bool ask = m->prio == Q_ASK;
        bool wait = m->prio == Q_USER && too_soon(m);
        if (m->to != ZB_TO_NODE) {
            wait |= !may_broadcast(t);
        } else if (m->prio != Q_REPLY && !relay) {
            // Some slots stay free for commands and answers. Commands to one
            // device keep their order; an answer must not wait at all, the
            // device sleeps again in a moment. A device without power takes
            // seconds to give up on, so those wait for each other only.
            // Questions hold up no command, not even one to the same device,
            // and wait for those.
            wait |= m->prio == Q_USER ? flying >= FLYING_MAX || (m->slow && slow)
                                      : flying + asking >= FLYING_MAX - 1 || (m->slow && slow + slow_asked);
            wait |= ask && (asking >= ASKING_MAX || asked >= ASKING_ALL);
        }
        // A colour may pass a brightness that waits for its moment: another
        // went out just before, so the lamp is on.
        for (int k = 0; k < Q_MAX && !wait && m->prio != Q_REPLY; k++) {
            const msg_t *o = &s.q[k];
            wait = o != m && o->to == m->to && o->dst == m->dst &&
                   (relay && o->state == M_RELAYED ? true // a packet that got lost would come after the next
                    : ask ? under_way(o) || (o->state == M_WAITING && o->prio == Q_USER)
                        : o->prio == m->prio &&
                          (under_way(o) || (o->state == M_WAITING && (int32_t)(o->order - m->order) < 0 &&
                                                    !(m->cluster == 0x0300 && o->cluster == 0x0008 && too_soon(o)))));
        }
        if (wait || by_relay(m) != relay) {
            continue;
        }
        best = m;
    }
    return best;
}

static void send_next(void)
{
    uint8_t data[ZB_APS_MAX];
    zb_aps_out_t o;
    lock();
    msg_t *m = pick(false);
    if (m) {
        settle_toggle(m);
        o = (zb_aps_out_t){.to = m->to, .dst = m->dst, .profile = m->profile, .cluster = m->cluster,
                           .src_ep = m->src_ep, .dst_ep = m->dst_ep, .data = data, .len = m->len};
        memcpy(data, m->data, m->len);
        if (!++s.tag) {
            s.tag = 1;
        }
        o.tag = m->tag = s.tag;
        m->state = M_FLYING;
        m->answered = false;
        m->tries++;
        m->sent_ms = zn_now();
        s.paced_ms = m->sent_ms;
        if (m->prio == Q_USER) {
            eased(m);
            way_unsure(m);
        }
        if (m->to != ZB_TO_NODE) {
            s.bcast_ms[s.bcast_at] = m->sent_ms;
            s.bcast_at = (uint8_t)((s.bcast_at + 1) % BCAST_MAX);
            s.bcast_full |= !s.bcast_at;
        }
    }
    unlock();
    if (!m) {
        return;
    }
    bool taken = s.radio->send(&o);
    lock();
    // The slot is still this message's: only this task empties it, by its tag.
    if (m->state == M_FLYING && m->tag == o.tag) {
        if (!taken) {
            m->state = M_WAITING; // no buffers, or the radio is restarting
            m->tries--;
            m->due_ms = zn_now() + 200;
        } else if (m->to != ZB_TO_NODE) {
            drop(m);
        }
    }
    unlock();
}

static void find_again(zb_dev_t *d)
{
    uint8_t b[12];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w8(&w, 0);
    zb_wn(&w, d->ieee, 8);
    zb_w8(&w, 0); // just itself
    zb_w8(&w, 0);
    zn_zdo(0xFFFD, ZDO_NWK_REQ, &w);
}

// Its answer tells no more than that it, and the radio, can be heard.
void zb_net_ping(const zb_dev_t *d)
{
    uint8_t b[5];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w8(&w, 0);
    zb_w16(&w, d->node);
    zb_w16(&w, 0);
    zn_zdo(d->node, ZDO_IEEE_REQ, &w);
}

static void failed(msg_t *m)
{
    if (m->probe) {
        drop(m);
        return;
    }
    zb_dev_t *d = zb_net_by_node(m->dst);
    const bool once = only_once(m, d);
    if (once && by_relay(m) && zn_since(m->born_ms) < expires(m)) {
        m->state = M_WAITING; // for relay_tick()
        m->due_ms = zn_now();
        return;
    }
    if (once && !(m->ways & BY_RELAY) && m->prio == Q_USER) {
        // It may have arrived, and twice would be wrong: the other way tells.
        zn_log('W', "0x%04X may not have got a command (cluster 0x%04X)", m->dst, m->cluster);
        check_later(m->dst, 0, m->dst_ep, m->cluster, 0);
        drop(m);
        return;
    }
    if (m->prio == Q_USER && m->tries < 2 && !once) {
        msg_t *n = newer_than(m, 0);
        const uint8_t kind = kind_of(m);
        const bool old = n && kind > SET_POWER && n->dst_ep == m->dst_ep && instead(kind_of(n), kind);
        n = old ? n : m; // a newer one is tried again instead
        n->state = M_WAITING;
        n->slow = true;
        n->tries = m->tries;
        n->due_ms = zn_now() + 100;
        if (old) {
            drop(m);
        }
        return;
    }
    // Once more, for a way that has to be found first. Not to one that didn't
    // answer before either.
    const bool again = !once && m->prio == Q_ASK && m->tries < (m->slow ? 2 : ASK_TRIES);
    if (again) {
        m->state = M_WAITING;
        m->due_ms = zn_now() + (m->tries < 2 ? 2000 : 8000);
    }
    if (again && m->tries < 2) {
        return;
    }
    if (d && m->prio == Q_ASK && d->heard && (int32_t)(d->heard_ms - m->born_ms) >= 0) {
        zn_log('D', "0x%04X missed a question (cluster 0x%04X)", m->dst, m->cluster); // it was heard since
    } else if (d && m->prio != Q_USER && m->prio != Q_ASK && d->heard && !d->failed && zn_now() - d->heard_ms < JUST_HEARD_MS) {
        // Over a weak link one gets lost now and then, often our answer to
        // what the device just said. It is there.
        zn_log('D', "0x%04X missed a message (cluster 0x%04X)", m->dst, m->cluster);
    } else if (d && way_reaches(d)) {
        zn_log('D', "0x%04X is out of Zigbee's reach (cluster 0x%04X)", m->dst, m->cluster);
    } else if (d) {
        bool first = !d->failed;
        d->failed = true;
        zn_log(first ? 'W' : 'D', "0x%04X didn't get a message (cluster 0x%04X)", m->dst, m->cluster);
        if (first) {
            zn_event(ZB_EV_HEARD, d);
            for (int i = 0; i < Q_MAX; i++) { // what else somebody asks it doesn't hold up the others
                s.q[i].slow |= s.q[i].prio == Q_ASK && s.q[i].to == ZB_TO_NODE && s.q[i].dst == m->dst && &s.q[i] != m;
            }
        }
        if (first && !d->sleepy) {
            find_again(d); // it may have a new address
        }
    }
    if (!again) {
        drop(m);
    }
    if (once && !way_open(d->node)) {
        cancel_checks(d->node); // nor would it answer
    }
}

// It answered this very message over Zigbee, so it has it. Only the word for
// that may still get lost: some lamps answer at once, and a second later the
// radio says that nothing was delivered.
static void got_it(const zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h)
{
    if (h->cluster_specific || (h->cmd != ZCL_READ_RSP && h->cmd != ZCL_WRITE_RSP && h->cmd != ZCL_CONFIG_REPORT_RSP &&
                                h->cmd != ZCL_DEFAULT_RSP)) {
        return; // those have a number of the device's own
    }
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_FLYING && m->to == ZB_TO_NODE && m->dst == d->node && m->dst_ep == in->src_ep && m->cluster == in->cluster) {
            const int seq = m->len && m->data[0] & 0x04 ? 3 : 1; // after a maker's code
            m->answered |= m->len > seq && m->data[seq] == h->seq;
        }
    }
}

static void on_sent(void *ctx, uint16_t tag, bool ok)
{
    (void)ctx;
    lock();
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_FLYING && m->tag == tag && m->to == ZB_TO_NODE) {
            if (ok || m->answered) {
                // Endpoint 0 is ZDO, which ZNP never confirms: that such a
                // question left the radio says nothing about the device. Its
                // answer does (heard()).
                zb_dev_t *d = m->dst_ep ? zb_net_by_node(m->dst) : NULL;
                if (d && d->failed) {
                    d->failed = false;
                    zn_event(ZB_EV_HEARD, d);
                }
                if (d) {
                    way_heard(d);
                }
                if (m->probe) {
                    rd_sent(m->probe, true);
                    m->probe = 0;
                }
                drop(m);
            } else {
                failed(m);
            }
            break;
        }
    }
    unlock();
}

static void queue_tick(uint32_t t)
{
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_FLYING && zn_after(t, m->sent_ms + SENT_TIMEOUT_MS)) {
            failed(m);
        } else if (m->state == M_WAITING &&
                   zn_after(t, m->born_ms + expires(m))) {
            if (m->probe || ((m->tries || m->ways) && m->prio != Q_ASK)) { // that one's turn just didn't come
                m->tries = 2; // it had its chance
                failed(m);
            } else {
                zn_log('W', "Dropped a message to 0x%04X that waited too long", m->dst);
                drop(m);
            }
        }
    }
}

static void queue_clear(void)
{
    for (int i = 0; i < Q_MAX; i++) {
        drop(&s.q[i]);
    }
}

// ---- Devices ------------------------------------------------------------------

zb_dev_t *zb_net_devices(void)
{
    return s.devs;
}

int zb_net_count(void)
{
    return s.n_devs;
}

zb_dev_t *zb_net_by_node(uint16_t node)
{
    for (zb_dev_t *d = node < 0xFFF8 ? s.devs : NULL; d; d = d->next) {
        if (d->node == node) {
            return d;
        }
    }
    return NULL;
}

zb_dev_t *zb_net_by_ieee(const uint8_t ieee[8])
{
    for (zb_dev_t *d = s.devs; d; d = d->next) {
        if (!memcmp(d->ieee, ieee, 8)) {
            return d;
        }
    }
    return NULL;
}

bool zb_net_add(zb_dev_t *d)
{
    if (s.n_devs >= ZB_DEV_MAX || zb_net_by_ieee(d->ieee)) {
        return false;
    }
    zb_dev_t **p = &s.devs; // in the order they came
    while (*p) {
        p = &(*p)->next;
    }
    *p = d;
    d->next = NULL;
    s.n_devs++;
    if (d->ready) {
        ts_shape(d); // it may be from before this firmware knew it
        zb_dev_shape_keys(d);
    }
    return true;
}

static bool same(const char *a, const char *b, bool exact)
{
    return a && !(exact ? strcmp(a, b) : strcasecmp(a, b));
}

zb_dev_t *zb_net_find(const char *what, uint8_t *ep)
{
    uint8_t none, ieee[8];
    if (!ep) {
        ep = &none;
    }
    *ep = 0;
    if (!what || !*what) {
        return NULL;
    }
    for (int exact = 1; exact >= 0; exact--) {
        for (zb_dev_t *d = s.devs; d; d = d->next) {
            if (same(d->name, what, exact)) {
                return d;
            }
            for (int i = 0; i < d->n_ep; i++) {
                if (same(d->ep[i].name, what, exact)) {
                    *ep = d->ep[i].id;
                    return d;
                }
            }
        }
    }
    if (zb_ieee_parse(ieee, what)) {
        return zb_net_by_ieee(ieee);
    }
    if (what[0] == '0' && (what[1] == 'x' || what[1] == 'X')) {
        char *end;
        unsigned long v = strtoul(what + 2, &end, 16);
        return *end || end == what + 2 || v > 0xFFFF ? NULL : zb_net_by_node((uint16_t)v);
    }
    return NULL;
}

uint8_t zb_net_ep_for(zb_dev_t *d, uint16_t cluster)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (zb_ep_has(&d->ep[i], cluster, false)) {
            return d->ep[i].id;
        }
    }
    return d->n_ep ? d->ep[0].id : 1; // until its endpoints are known
}

static void cancel_checks(uint16_t node)
{
    for (int i = 0; i < CHECKS; i++) {
        if (s.check[i].used && s.check[i].node == node && node != 0xFFFF) {
            s.check[i].used = false;
        }
    }
}

void zb_net_remove(zb_dev_t *d)
{
    if (d->node != 0xFFFF) {
        uint8_t b[10];
        zb_wr_t w = zb_wr(b, sizeof(b));
        zb_w8(&w, 0);
        zb_wn(&w, d->ieee, 8);
        zb_w8(&w, 0); // with its children, and not to come back
        zn_zdo(d->node, ZDO_MGMT_LEAVE, &w);
        cancel_checks(d->node);
    }
    memcpy(s.gone[s.gone_at], d->ieee, 8);
    s.gone_at = (uint8_t)((s.gone_at + 1) % 8);
    s.gone_ms = zn_now() - GONE_MS; // it may be told again at once
    for (zb_dev_t **p = &s.devs; *p; p = &(*p)->next) {
        if (*p == d) {
            *p = d->next;
            s.n_devs--;
            break;
        }
    }
    zn_event(ZB_EV_REMOVED, d);
    zb_dev_free(d);
}

static int gone_index(const uint8_t ieee[8])
{
    static const uint8_t NONE[8];
    for (int i = 0; i < 8 && memcmp(ieee, NONE, 8); i++) {
        if (!memcmp(s.gone[i], ieee, 8)) {
            return i;
        }
    }
    return -1;
}

void zb_net_interview(zb_dev_t *d)
{
    iv_begin(d, 0);
}

void zb_net_drivers(const zb_driver_t *list, const zb_driver_t *own)
{
    s.drivers = list;
    s.own_drivers = own;
}

// A device is at this address. NULL when it isn't ours to take.
static zb_dev_t *is_here(uint16_t node, const uint8_t ieee[8], bool joining)
{
    if (!node || node >= 0xFFF8 || !memcmp(ieee, s.ieee, 8)) {
        return NULL;
    }
    int gone = gone_index(ieee);
    if (gone >= 0) {
        if (!joining) {
            // It missed the message to leave.
            uint32_t t = zn_now();
            if (t - s.gone_ms >= GONE_MS) {
                s.gone_ms = t;
                uint8_t b[10];
                zb_wr_t w = zb_wr(b, sizeof(b));
                zb_w8(&w, 0);
                zb_wn(&w, ieee, 8);
                zb_w8(&w, 0);
                zn_zdo(node, ZDO_MGMT_LEAVE, &w);
            }
            return NULL;
        }
        memset(s.gone[gone], 0, 8);
    }
    zb_dev_t *d = zb_net_by_ieee(ieee);
    for (zb_dev_t *o = s.devs; o; o = o->next) {
        if (o != d && o->node == node) {
            zn_event(ZB_EV_NAMING, o);
            o->node = 0xFFFF; // its address has a new owner
            zn_event(ZB_EV_CHANGED, o);
            // What was for it isn't for the new one. One that was here already
            // keeps what is for itself.
            const bool moves = !d || d->node != node;
            for (int i = 0; moves && i < Q_MAX; i++) {
                msg_t *m = &s.q[i];
                if (m->state != M_FREE && m->profile && m->to == ZB_TO_NODE && m->dst == node) {
                    drop(m);
                }
            }
            for (int i = 0; moves && i < CHECKS; i++) {
                s.check[i].used &= s.check[i].node != node;
            }
        }
    }
    if (!d) {
        d = zb_dev_new(ieee);
        if (!d || !zb_net_add(d)) {
            zn_log('E', "No room for another device");
            zb_dev_free(d);
            return NULL;
        }
        d->node = node;
        zn_log('I', "New device at 0x%04X", node);
        iv_begin(d, 4000); // or when it announces itself
        zn_event(ZB_EV_JOINED, d);
    } else if (d->node != node) {
        // What is on its way to it goes to the new address, or a key pressed
        // while it moved would do nothing.
        for (int i = 0; d->node != 0xFFFF && i < Q_MAX; i++) {
            msg_t *m = &s.q[i];
            if (m->state != M_FREE && m->profile && m->to == ZB_TO_NODE && m->dst == d->node) {
                m->dst = node;
            }
        }
        for (int i = 0; d->node != 0xFFFF && i < CHECKS; i++) {
            if (s.check[i].used && s.check[i].node == d->node) {
                s.check[i].node = node;
            }
        }
        zn_event(ZB_EV_NAMING, d);
        d->node = node;
        zn_event(ZB_EV_CHANGED, d);
    }
    return d;
}

static void heard(zb_dev_t *d, uint8_t lqi, int8_t rssi)
{
    d->heard = true;
    d->heard_ms = zn_now();
    int64_t t = zn_utc();
    // The page counts in minutes, and a busy device talks all the time.
    bool tell = d->failed || (t && t / 60 != d->seen / 60);
    if (t) {
        d->seen = t;
    }
    if (lqi) {
        d->lqi = lqi;
        d->rssi = rssi;
    }
    d->failed = false;
    way_heard(d);
    if (tell) {
        zn_event(ZB_EV_HEARD, d);
    }
}

static void ask_who(uint16_t node)
{
    uint32_t t = zn_now();
    if (!node || node >= 0xFFF8) {
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (s.who[i].node == node && t - s.who[i].ms < 10000) {
            return;
        }
    }
    s.who[s.who_at].node = node;
    s.who[s.who_at].ms = t;
    s.who_at = (uint8_t)((s.who_at + 1) % 8);
    uint8_t b[5];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w8(&w, 0);
    zb_w16(&w, node);
    zb_w8(&w, 0);
    zb_w8(&w, 0);
    zn_zdo(node, ZDO_IEEE_REQ, &w);
}

static void on_join(void *ctx, zb_join_t how, uint16_t node, const uint8_t ieee[8], uint16_t parent)
{
    (void)ctx;
    (void)parent;
    lock();
    if (how == ZB_JOIN_LEFT) {
        zb_dev_t *d = zb_net_by_ieee(ieee);
        if (d) {
            zn_log('I', "0x%04X left the network", node);
            d->failed = true;
            zn_event(ZB_EV_LEFT, d);
        }
    } else {
        bool known = zb_net_by_ieee(ieee) != NULL;
        zb_dev_t *d = is_here(node, ieee, how == ZB_JOIN_NEW);
        if (d && known && how == ZB_JOIN_NEW) {
            // Paired again: its bindings are gone. Its names stay.
            iv_begin(d, 4000);
            d->paired_again++;
            zn_event(ZB_EV_JOINED, d);
        }
    }
    unlock();
}

// ---- What devices say -----------------------------------------------------------

static void message(zb_dev_t *d, zb_report_t *r)
{
    if (!r->values) {
        return;
    }
    char *text = zb_report_text(r, d->node, zb_dev_ep_name(d, r->ep), d->battery);
    if (text && s.host.message) {
        s.host.message(s.host.ctx, d, r->ep, text);
    }
    cJSON_free(text);
    zb_report_clear(r);
}

// Takes values.
static void tell(zb_dev_t *d, uint8_t ep, uint16_t group, uint8_t lqi, cJSON *values, bool merge, bool command)
{
    if (!command) {
        if (!group) {
            rd_values(d, ep, values);
        }
        zb_dev_keep(d, ep, values);
        way_told(d, ep, values);
    }
    if (s.host.values) {
        s.host.values(s.host.ctx, d, ep, group, values, command);
    }
    if (!merge || zb_report_conflicts(&d->report, values, ep, group)) {
        message(d, &d->report);
    }
    zb_report_add(&d->report, values, ep, group, lqi, zn_now());
    if (!merge) {
        message(d, &d->report);
    }
}

void zb_net_say(zb_dev_t *d, uint8_t ep, cJSON *values, bool keep)
{
    zb_report_t r = {0};
    if (keep) {
        zb_dev_keep(d, ep, values);
    }
    zb_report_add(&r, values, ep, 0, d->lqi, zn_now());
    message(d, &r);
}

static zcl_hdr_t answer_to(const zcl_hdr_t *h, bool specific, uint8_t cmd)
{
    return (zcl_hdr_t){.cluster_specific = specific, .manuf_specific = h->manuf_specific, .manuf = h->manuf,
                       .from_server = !h->from_server, .no_default_rsp = true, .seq = h->seq, .cmd = cmd};
}

static void answer(const zb_aps_in_t *in, const zcl_hdr_t *h, const zb_wr_t *w)
{
    if (!w->bad) {
        put_zcl(Q_REPLY, ZB_TO_NODE, in->src, in->src_ep, in->cluster, h, w->p, (uint8_t)w->len);
    }
}

// A device reads an attribute of ours: the time, mostly.
static void answer_read(const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    uint8_t b[ZB_APS_MAX - 8];
    zb_wr_t w = zb_wr(b, sizeof(b));
    int64_t t = zn_utc();
    int32_t zone = s.host.utc_offset ? s.host.utc_offset(s.host.ctx) : 0;
    while (zb_left(&r) >= 2) {
        uint16_t attr = zb_u16(&r);
        const char *text = NULL;
        uint8_t type = 0;
        double v = 0;
        switch ((uint32_t)in->cluster << 16 | attr) {
        case 0x00000004:
            text = "NamiBridge";
            break;
        case 0x00000005:
            text = "NamiBridge32";
            break;
        case 0x000A0000:
            type = ZT_UTC;
            v = t ? (double)(t - EPOCH_2000) : 0;
            break;
        case 0x000A0001:
            type = ZT_MAP8;
            v = t ? 2 : 0;
            break;
        case 0x000A0002:
            type = ZT_S32;
            v = zone;
            break;
        case 0x000A0007:
            type = ZT_U32;
            v = t ? (double)(t - EPOCH_2000 + zone) : 0;
            break;
        case 0x000AFF00:
            type = ZT_U32;
            v = (double)t;
            break;
        default:
            break;
        }
        if (w.cap - w.len < 24) {
            break; // the rest is asked for again
        }
        zb_w16(&w, attr);
        if (text) {
            zb_w8(&w, 0);
            zb_w8(&w, ZT_STRING);
            zb_w8(&w, (uint8_t)strlen(text));
            zb_wn(&w, (const uint8_t *)text, strlen(text));
        } else if (type) {
            zb_w8(&w, 0);
            zb_w8(&w, type);
            zcl_put_number(&w, type, v);
        } else {
            zb_w8(&w, 0x86); // unsupported attribute
        }
    }
    zcl_hdr_t a = answer_to(h, false, ZCL_READ_RSP);
    answer(in, &a, &w);
}

static void put_be32(zb_wr_t *w, uint32_t v)
{
    zb_w8(w, (uint8_t)(v >> 24));
    zb_w8(w, (uint8_t)(v >> 16));
    zb_w8(w, (uint8_t)(v >> 8));
    zb_w8(w, (uint8_t)v);
}

// A Tuya data point to be set. One byte or four, high byte first.
static void put_point(zb_wr_t *w, uint8_t dp, uint8_t type, uint32_t v)
{
    zb_w8(w, 0);
    zb_w8(w, (uint8_t)(s.zcl_seq + 1));
    zb_w8(w, dp);
    zb_w8(w, type);
    zb_w8(w, 0);
    zb_w8(w, type == 0x02 ? 4 : 1);
    if (type == 0x02) {
        put_be32(w, v);
    } else {
        zb_w8(w, (uint8_t)v);
    }
}

#ifdef USE_TUYA_DEVICES
bool zn_point(zb_dev_t *d, uint8_t dp, uint8_t type, uint32_t v)
{
    uint8_t b[12];
    zb_wr_t w = zb_wr(b, sizeof(b));
    put_point(&w, dp, type, v);
    return zn_zcl(Q_USER, d, zb_net_ep_for(d, 0xEF00), 0xEF00, true, 0x00, b, (uint8_t)w.len);
}
#endif

#ifdef USE_DEVICE_UPDATES
void zn_answer(const zb_aps_in_t *in, const zcl_hdr_t *h, const zb_wr_t *w)
{
    answer(in, h, w);
}
#endif

static void answer_tuya_time(const zb_aps_in_t *in, const zcl_hdr_t *h)
{
    uint8_t b[10];
    zb_wr_t w = zb_wr(b, sizeof(b));
    int64_t t = zn_utc();
    int32_t zone = s.host.utc_offset ? s.host.utc_offset(s.host.ctx) : 0;
    zb_w8(&w, 0);
    zb_w8(&w, 8);
    put_be32(&w, (uint32_t)t);
    put_be32(&w, t ? (uint32_t)(t + zone) : 0);
    zcl_hdr_t a = answer_to(h, true, 0x24);
    answer(in, &a, &w);
}

static zb_from_t about(const zb_dev_t *d)
{
    zb_from_t f = {.zone_type = 0xFFFF, .drivers = s.drivers, .own = s.own_drivers};
    if (d) {
        f.model = d->model[0] ? d->model : NULL;
        f.manuf = d->manuf[0] ? d->manuf : NULL;
        f.zone_type = d->zone_type;
        memcpy(f.ac, d->ac, sizeof(f.ac));
    }
    return f;
}

void zn_about(const zb_dev_t *d, zb_from_t *out)
{
    *out = about(d);
}

static void learn(zb_dev_t *d, const zb_learned_t *l)
{
    bool changed = false;
    if (l->model[0] && strcmp(l->model, d->model)) {
        memcpy(d->model, l->model, sizeof(d->model));
        changed = true;
    }
    if (l->manuf[0] && strcmp(l->manuf, d->manuf)) {
        memcpy(d->manuf, l->manuf, sizeof(d->manuf));
        changed = true;
    }
    if (l->zone_type != 0xFFFF && l->zone_type != d->zone_type) {
        d->zone_type = l->zone_type;
        changed = true;
    }
    if (l->ac_index >= 0 && l->ac_index < 6 && d->ac[l->ac_index] != l->ac_value) {
        d->ac[l->ac_index] = l->ac_value;
        changed = true;
    }
    if (l->battery >= 0) {
        changed |= d->battery != l->battery;
        d->battery = l->battery;
        d->battery_at = zn_utc();
    }
    if (changed) {
        if (d->ready && ts_knows(d)) {
            ts_shape(d); // its maker was slow to be told
        } else if (d->ready) {
            zb_dev_shape_keys(d);
        }
        zn_event(ZB_EV_CHANGED, d);
    }
}

// Reads a value back a moment after a command that changes it, so that what
// is published is what the device did.
static void check_later(uint16_t node, uint16_t group, uint8_t ep, uint16_t cluster, uint32_t extra_ms)
{
    uint32_t wait = cluster == 0x0006 ? 200 : cluster == 0x0008 || cluster == 0x0300 ? 1050
                  : cluster == 0x0102 ? 10000 : 0;
    if (!wait) {
        return;
    }
    check_t *c = NULL;
    for (int i = 0; i < CHECKS; i++) {
        check_t *k = &s.check[i];
        if (k->used && k->node == node && k->group == group && k->ep == ep && k->cluster == cluster) {
            c = k;
            break;
        }
        if (!k->used && !c) {
            c = k;
        }
    }
    if (c) {
        *c = (check_t){true, node, group, ep, cluster, zn_now() + wait + extra_ms};
    }
}

static void check_tick(uint32_t t)
{
    for (int i = 0; i < CHECKS; i++) {
        check_t *c = &s.check[i];
        if (!c->used || !zn_after(t, c->due_ms)) {
            continue;
        }
        if (c->node != 0xFFFF && way_open(c->node)) {
            c->due_ms = t + DEBOUNCE_MS; // the other way brings its own answer
            continue;
        }
        static const uint16_t first[] = {0x0000}, lift[] = {0x0008};
        static const uint16_t color[] = {0x0000, 0x0001, 0x0003, 0x0004, 0x0007, 0x0008};
        const uint16_t *a = c->cluster == 0x0300 ? color : c->cluster == 0x0102 ? lift : first;
        uint8_t b[12];
        zb_wr_t w = zb_wr(b, sizeof(b));
        for (int n = c->cluster == 0x0300 ? 6 : 1; n; n--) {
            zb_w16(&w, *a++);
        }
        zcl_hdr_t h = {.seq = ++s.zcl_seq, .cmd = ZCL_READ};
        bool node = c->node != 0xFFFF;
        c->used = !put_zcl(Q_BACKGROUND, node ? ZB_TO_NODE : ZB_TO_GROUP, node ? c->node : c->group,
                           node ? c->ep : 0xFF, c->cluster, &h, b, (uint8_t)w.len) && usable();
        c->due_ms = t + 500; // if there was no room among all the commands
    }
}

// Lumi's motion sensors say that somebody is there and never that nobody is.
// The others say both, and one that keeps still about a person who stays must
// not have an end made up for it.
static void occupancy(zb_dev_t *d, uint8_t ep, uint16_t cluster, const cJSON *values)
{
    const cJSON *v = cluster == 0x0406 ? cJSON_GetObjectItemCaseSensitive(values, "Occupancy") : NULL;
    if (cJSON_IsNumber(v) && !strncmp(d->model, "lumi.", 5)) {
        d->vacant_ep = v->valuedouble > 0 ? ep : 0;
        d->vacant_ms = zn_now() + OCCUPANCY_MS;
    }
}

static bool groups_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    if (!s.groups.ep || in->cluster != 0x0004 || !h->cluster_specific || !h->from_server || h->cmd != 0x02 ||
        h->seq != s.groups.seq || in->src_ep != s.groups.ep || d->node != s.groups.node) {
        return false;
    }
    s.groups.ep = 0;
    uint16_t ids[ZB_APS_MAX / 2];
    int n = 0;
    zb_u8(&r); // room for more
    zb_u8(&r); // how many follow
    while (zb_left(&r) >= 2 && n < (int)(sizeof(ids) / sizeof(ids[0]))) {
        ids[n++] = zb_u16(&r);
    }
    if (s.host.groups) {
        s.host.groups(s.host.ctx, d, in->src_ep, ids, n);
    }
    return true;
}

#ifdef USE_WIFI_BACKUP

// What somebody can switch at the device itself.
void zn_read_state(const zb_dev_t *d)
{
    static const uint16_t WHAT[] = {0x0006, 0x0008, 0x0300, 0x0102};
    for (int i = 0; i < d->n_ep; i++) {
        for (int k = 0; k < 4; k++) {
            if (zb_ep_has(&d->ep[i], WHAT[k], false)) {
                check_later(d->node, 0, d->ep[i].id, WHAT[k], 0);
            }
        }
    }
}

// ---- What another router carries for us, and tells of itself ------------------------

static void on_zcl(zb_dev_t *d, const zb_aps_in_t *in, bool relayed, uint32_t ago_ms);
static void let_go(int i);

enum { ROUTER_HOST = 0x0008, ROUTER_IP = 0x0009, ROUTER_VERSION = 0x000A, ROUTER_KEY = 0x00 };

// It told us so by way of the other router, or got something there. Not heard():
// that is Zigbee's, and how well the router hears it is none of ours.
static void reached(zb_dev_t *d)
{
    if (!d->way) {
        return;
    }
    const int64_t t = zn_utc();
    const bool news = d->failed || d->way->reached != d->way->lost || (t && t / 60 != d->seen / 60);
    d->way->said_ms = zn_now();
    d->way->reached = d->way->lost;
    d->failed = false;
    d->seen = t ? t : d->seen;
    if (news) {
        zn_event(ZB_EV_HEARD, d);
    }
}

// "On" or "off" that may have arrived over Zigbee: once more only if the
// device says that it didn't.
static bool looks_first(const msg_t *m)
{
    return (m->ways & BY_ZIGBEE) && m->look == LOOK_NOT && on_or_off(m->cluster, m->data, m->len);
}

static bool hand_over(msg_t *m, uint32_t t)
{
    uint8_t b[8];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const bool look = looks_first(m);
    zb_dev_t *d = zb_net_by_node(m->dst);
    zb_relay_ask_t a = {.dev = d, .by = carrier(m, d), .profile = m->profile, .cluster = m->cluster, .ep = m->dst_ep, .data = m->data,
                        .len = m->len, .left_ms = m->born_ms + expires(m) - t, .tried = m->ways & BY_ZIGBEE};
    if (look) {
        const zcl_hdr_t h = {.seq = ++s.zcl_seq, .cmd = ZCL_READ};
        zcl_put_header(&w, &h);
        zb_w16(&w, 0x0000);
        a.data = b;
        a.len = (uint8_t)w.len;
    }
    if (!++s.tag) {
        s.tag = 1;
    }
    a.id = s.tag;
    if (!s.host.relay(s.host.ctx, &a)) {
        return false;
    }
    m->tag = s.tag;
    m->state = M_RELAYED;
    m->sent_ms = t;
    if (look) {
        m->look = LOOK_ASKED;
        m->look_seq = b[1];
    } else if (m->prio == Q_USER) {
        eased(m);
        way_unsure(m);
    }
    return true;
}

static void go_on(msg_t *m, uint8_t look, uint32_t wait_ms)
{
    m->state = M_WAITING;
    m->look = look;
    m->due_ms = zn_now() + wait_ms;
}

void zb_net_relayed(uint16_t id, zb_relay_came_t came)
{
    msg_t *m = NULL;
    for (int i = 0; i < Q_MAX && !m; i++) {
        m = s.q[i].state == M_RELAYED && s.q[i].tag == id ? &s.q[i] : NULL;
    }
    if (!m || m->look == LOOK_THERE) {
        return;
    }
    zb_dev_t *d = zb_net_by_node(m->dst);
    const bool look = m->look == LOOK_ASKED;
    if (came == ZB_RELAY_LATER) {
        go_on(m, look ? LOOK_NOT : m->look, RELAY_LATER_MS);
    } else if (came == ZB_RELAY_DELIVERED) {
        if (d && chosen(d, carrier(m, d))) {
            reached(d);
        }
        if (look) {
            m->look = LOOK_THERE;
            m->sent_ms = zn_now();
        } else {
            drop(m);
        }
    } else if (came == ZB_RELAY_UNSENT || (came == ZB_RELAY_NOT_NEAR && !(m->ways & BY_ZIGBEE) && d && d->way && !d->way->lost)) {
        m->ways |= BY_RELAY; // nothing went out there: that leaves Zigbee
        go_on(m, LOOK_NOT, 0);
    } else {
        m->ways |= BY_RELAY;
        m->tries = 2;
        failed(m);
    }
}

static void relay_tick(uint32_t t)
{
    bool any = false;
    for (const zb_dev_t *d = s.devs; d && !any; d = d->next) {
        any = d->way || d->tie;
    }
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state == M_RELAYED && m->look == LOOK_THERE && t - m->sent_ms >= LOOK_MS) {
            go_on(m, LOOK_DONE, 0); // it has the question and doesn't say
        } else if (m->state == M_RELAYED && t - m->sent_ms >= ZB_RELAY_END_MS) {
            zb_net_relayed(m->tag, ZB_RELAY_LOST);
        }
    }
    for (msg_t *m; any && s.host.relay && (m = pick(true)) != NULL && hand_over(m, t);) {
    }
    for (int i = 0; i < s.n_copy;) {
        const zb_dev_t *d = zb_net_by_ieee(s.copy[i].ieee);
        if (zn_after(t, s.copy[i].due_ms) || !d || (d->way && d->way->lost)) {
            let_go(i);
        } else {
            i++;
        }
    }
    tw_tick(t);
    tie_tick(s.devs);
}

// The answer to looks_first(). True: nobody else has to know, since what is
// wanted follows at once.
static bool looked(const zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r)
{
    if (cluster != 0x0006 || h->cluster_specific || h->cmd != ZCL_READ_RSP) {
        return false;
    }
    for (int i = 0; i < Q_MAX; i++) {
        msg_t *m = &s.q[i];
        if (m->state != M_RELAYED || (m->look != LOOK_ASKED && m->look != LOOK_THERE) || m->dst != d->node || m->dst_ep != ep ||
            m->look_seq != h->seq) {
            continue;
        }
        zv_t v;
        const bool told = zb_u16(&r) == 0x0000 && !zb_u8(&r) && zcl_value(&r, zb_u8(&r), &v) && v.kind == ZV_NUM;
        if (told && (v.num != 0) == (m->data[2] != 0)) {
            zn_log('D', "0x%04X had got it", d->node);
            drop(m);
            return false;
        }
        go_on(m, LOOK_DONE, 0);
        return true;
    }
    return false;
}

// What it said, from its frame control on, at at_ms.
static void relay_use(zb_dev_t *d, uint8_t ep, uint16_t cluster, const uint8_t *data, uint8_t len, uint32_t at_ms)
{
    tw_said_t w = {.ep = ep, .cluster = cluster, .zcl = data, .len = len, .at_ms = at_ms};
    memcpy(w.ieee, d->ieee, 8);
    if (tw_news(&w, true, true)) {
        const zb_aps_in_t in = {.src = d->node, .profile = ZCL_HA, .cluster = cluster, .src_ep = ep, .dst_ep = 1, .lqi = d->lqi,
                                .data = data, .len = len};
        on_zcl(d, &in, true, zn_since(at_ms));
    }
}

// The oldest is the first in s.copy, and nothing newer of a device goes before
// what it said earlier.
static void let_go(int i)
{
    const copy_t c = s.copy[i];
    memmove(&s.copy[i], &s.copy[i + 1], (size_t)(--s.n_copy - i) * sizeof(c));
    zb_dev_t *d = zb_net_by_ieee(c.ieee);
    if (d) {
        relay_use(d, c.ep, c.cluster, c.data, c.len, c.at_ms);
    }
    free(c.data);
}

static void let_go_of(const zb_dev_t *d)
{
    for (int i = 0; i < s.n_copy;) {
        if (memcmp(s.copy[i].ieee, d->ieee, 8)) {
            i++;
        } else {
            let_go(i);
        }
    }
}

static bool hold(const zb_dev_t *d, const zb_relay_heard_t *h, uint32_t at_ms)
{
    copy_t c = {.ep = h->ep, .cluster = h->cluster, .len = h->len, .at_ms = at_ms, .due_ms = zn_now() + TW_HOLD_MS,
                .data = malloc(h->len)};
    if (!c.data) {
        return false;
    }
    memcpy(c.ieee, d->ieee, 8);
    memcpy(c.data, h->data, h->len);
    if (s.n_copy == HELD_MAX) {
        let_go(0);
    }
    s.copy[s.n_copy++] = c;
    return true;
}

void zb_net_relay_heard(const zb_relay_heard_t *h)
{
    if (h->profile && !zn_carried(h->cluster)) {
        return; // not by this way, whatever the router thinks
    }
    zb_dev_t *d = zb_ieee_set(h->ieee) ? zb_net_by_ieee(h->ieee) : zb_net_by_node(h->node);
    const bool itself = d && !memcmp(d->ieee, h->by, 8);
    // From one that isn't chosen any more only what it was asked about a binding:
    // reports come by the one that is, and would count twice.
    if (!d || !h->len || (!itself && !chosen(d, h->by) && (h->profile || !zb_dev_tied(d, h->by)))) {
        return;
    }
    if (h->ago_ms < TW_HOLD_MS && chosen(d, h->by)) {
        reached(d);
    }
    if (!h->profile) {
        tie_told(d, h->cluster, h->data[0], h->len > 1 ? h->data[1] : 0);
        return;
    }
    zb_rd_t r = zb_rd(h->data, h->len);
    zcl_hdr_t z;
    if (h->profile != ZCL_HA || !h->ep || !zcl_header(&r, &z) || looked(d, h->ep, h->cluster, &z, r)) {
        return;
    }
    // Where that router is, it may have said over Zigbee since.
    if (itself && d->heard && zn_since(d->heard_ms) < h->ago_ms) {
        return;
    }
    const uint32_t at_ms = zn_now() - h->ago_ms;
    tw_said_t w = {.ep = h->ep, .cluster = h->cluster, .zcl = h->data, .len = h->len, .at_ms = at_ms};
    memcpy(w.ieee, d->ieee, 8);
    if (!tw_news(&w, true, false)) {
        return;
    }
    // What it says by itself it says over Zigbee, too, which may be on its way.
    const bool twice = d->way && !d->way->lost && (z.cluster_specific || z.cmd == ZCL_REPORT);
    if (!twice || !hold(d, h, at_ms)) {
        let_go_of(d);
        relay_use(d, h->ep, h->cluster, h->data, h->len, at_ms);
    }
}

bool zb_net_router_is(const zb_dev_t *d)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (zb_ep_has(&d->ep[i], ROUTER, false)) {
            return true;
        }
    }
    return false;
}

bool zb_net_router_ask(zb_dev_t *d)
{
    static const uint8_t WHAT[] = {ROUTER_HOST, 0, ROUTER_IP, 0, ROUTER_VERSION, 0};
    if (!usable() || !zn_zcl(Q_BACKGROUND, d, zb_net_ep_for(d, ROUTER), ROUTER, false, ZCL_READ, WHAT, sizeof(WHAT))) {
        return false;
    }
    s.about.node = d->node;
    s.about.seq = s.zcl_seq;
    return true;
}

bool zb_net_router_key(zb_dev_t *d, const uint8_t key[16])
{
    if (!usable() || !zn_zcl(Q_BACKGROUND, d, zb_net_ep_for(d, ROUTER), ROUTER, true, ROUTER_KEY, key, key ? 16 : 0)) {
        return false;
    }
    s.key.node = d->node;
    s.key.seq = s.zcl_seq;
    return true;
}

// Whether the other router has handed this over already.
static bool way_said(const zb_dev_t *d, const zb_aps_in_t *in)
{
    if (!d->way || in->group || in->broadcast || in->len > 0xFF) {
        return false;
    }
    tw_said_t w = {.ep = in->src_ep, .cluster = in->cluster, .zcl = in->data, .len = (uint8_t)in->len, .at_ms = zn_now()};
    memcpy(w.ieee, d->ieee, 8);
    return !tw_news(&w, false, true);
}

static void way_reset(void)
{
    while (s.n_copy) {
        free(s.copy[--s.n_copy].data);
    }
    tw_reset();
    tie_reset();
}

// Where to ask it is nobody's business but ours.
static void router_hide(cJSON *values)
{
    cJSON_DeleteItemFromObjectCaseSensitive(values, "FCA0/0009");
    cJSON_DeleteItemFromObjectCaseSensitive(values, "FCA0/000A");
}

// True: it was an answer to us.
static bool router_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    if (in->cluster != ROUTER || !s.host.router || h->cluster_specific || h->manuf_specific || !h->from_server) {
        return false;
    }
    zb_router_told_t t = {0};
    char host[33];
    if (h->cmd == ZCL_DEFAULT_RSP) {
        const uint8_t cmd = zb_u8(&r);
        t.key = zb_u8(&r);
        t.has_key = cmd == ROUTER_KEY && !r.bad && s.key.node == d->node && s.key.seq == h->seq;
        s.key.node = t.has_key ? 0 : s.key.node;
    }
    while ((h->cmd == ZCL_READ_RSP || h->cmd == ZCL_REPORT) && zb_left(&r) >= 3) {
        const uint16_t attr = zb_u16(&r);
        zv_t v;
        if (h->cmd == ZCL_READ_RSP && zb_u8(&r)) {
            if (attr == ROUTER_VERSION) {
                t.has_version = t.old = true;
            }
            continue;
        }
        if (!zcl_value(&r, zb_u8(&r), &v)) {
            break;
        }
        if (attr == ROUTER_HOST && v.kind == ZV_TEXT) {
            snprintf(host, sizeof(host), "%.*s", v.len < sizeof(host) ? (int)v.len : 0, (const char *)v.p);
            t.host = host;
        } else if (attr == ROUTER_IP && v.kind == ZV_NUM) {
            t.has_ip = true;
            t.ip = (uint32_t)v.num;
        } else if (attr == ROUTER_VERSION && v.kind == ZV_NUM) {
            t.has_version = true;
            t.version = (uint8_t)v.num;
        }
    }
    if (t.host || t.has_ip || t.has_version || t.has_key) {
        s.host.router(s.host.ctx, d, &t);
    }
    return t.has_key || (h->cmd == ZCL_READ_RSP && s.about.node == d->node && s.about.seq == h->seq);
}

#else

static inline void relay_tick(uint32_t t)
{
    (void)t;
}
static inline bool way_said(const zb_dev_t *d, const zb_aps_in_t *in)
{
    (void)d, (void)in;
    return false;
}
static inline void way_reset(void)
{
}
static inline void router_hide(cJSON *values)
{
    (void)values;
}
static inline bool router_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    (void)d, (void)in, (void)h, (void)r;
    return false;
}

#endif // USE_WIFI_BACKUP

// A key that was pressed, a cube that was turned, or a command: something is done
// because of it, unlike a value.
static bool is_press(const cJSON *values, const zb_learned_t *l)
{
    return l->command || cJSON_HasObjectItem(values, "Click") || cJSON_HasObjectItem(values, "AqaraCube") ||
           cJSON_HasObjectItem(values, "AqaraRotate");
}

// Tuya's remotes give each press a number, and send it once more with the same
// one when nobody confirmed it, which is a second or two later. Told twice it
// would switch a lamp on and off again.
static bool pressed_already(const zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h)
{
    if (in->cluster != 0x0006 || !h->cluster_specific || h->cmd != 0xFD) {
        return false;
    }
    const uint8_t key = in->data[in->len - 1];
    for (int i = 0; i < PRESSES; i++) {
        if (s.press[i].used && s.press[i].node == d->node && s.press[i].ep == in->src_ep && s.press[i].seq == h->seq && s.press[i].key == key &&
            zn_since(s.press[i].ms) < PRESS_AGAIN_MS) {
            return true;
        }
    }
    s.press[s.press_at].node = d->node;
    s.press[s.press_at].ep = in->src_ep;
    s.press[s.press_at].seq = h->seq;
    s.press[s.press_at].key = key;
    s.press[s.press_at].used = true;
    s.press[s.press_at].ms = zn_now();
    s.press_at = (uint8_t)((s.press_at + 1) % PRESSES);
    return false;
}

// relayed: another router got it, ago_ms ago, and hands it over. It has answered, too.
static void on_zcl(zb_dev_t *d, const zb_aps_in_t *in, bool relayed, uint32_t ago_ms)
{
    zb_rd_t r = zb_rd(in->data, in->len);
    zcl_hdr_t h;
    if (!zcl_header(&r, &h) || !in->src_ep) {
        return;
    }
    const bool cast = in->group || in->broadcast;
    bool answered = cast;
    if (!relayed && !cast) {
        got_it(d, in, &h);
    }
    bool repeat = h.cluster_specific && !relayed && d->last_any && d->last_ep == in->src_ep && d->last_seq == h.seq &&
                  zn_since(d->last_ms) < DEBOUNCE_MS;
    if (h.cluster_specific && !relayed) {
        d->last_any = true;
        d->last_ep = in->src_ep;
        d->last_seq = h.seq;
        d->last_ms = zn_now();
    }
    if (!relayed && ot_told(d, in, &h, r)) {
        return;
    }
    repeat |= !relayed && way_said(d, in);
    repeat |= !relayed && pressed_already(d, in, &h);
    if (!repeat && !cast) {
        rd_zcl(d, in->src_ep, in->cluster, &h, r);
    }
    if (!repeat && !groups_told(d, in, &h, r) && !ty_told(d, in, &h, r) && !router_told(d, in, &h, r)) {
        zb_from_t from = about(d);
        // One message of a Tuya device may be of several keys, told one by one.
        uint16_t keys = 1 << 1;
        for (from.key = 1; from.key <= ZB_EP_MAX; from.key++) {
            if (!(keys >> from.key & 1)) {
                continue;
            }
            zb_learned_t l;
            bool merge = false;
            zb_rd_t body = r;
            cJSON *values = zb_attr_decode(&from, in->cluster, &h, &body, &l, &merge);
            keys |= l.keys;
            learn(d, &l);
            if (l.tuya_time && !relayed) {
                answer_tuya_time(in, &h);
                answered = true;
            }
            const uint8_t ep = from.key == 1 ? in->src_ep : from.key;
            if (in->cluster == ROUTER) {
                router_hide(values);
            }
            if (relayed && ago_ms > ZB_RELAY_LATE_MS && values && is_press(values, &l)) {
                // Nobody expects a light to go on for it any more.
                zn_log('W', "0x%04X was pressed %u s ago, which came too late", d->node, (unsigned)(ago_ms / 1000));
                cJSON_Delete(values);
            } else if (values && values->child) {
                occupancy(d, ep, in->cluster, values);
                tell(d, ep, in->group, in->lqi, values, merge, l.command);
            } else {
                cJSON_Delete(values);
            }
        }
        if (cast && h.cluster_specific && !h.from_server) {
            // A remote switched a group: its members tell how they are now.
            if (in->group) {
                check_later(0xFFFF, in->group, 0xFF, in->cluster, 0);
            }
        }
        if (!relayed) {
            iv_zcl(d, in->src_ep, in->cluster, &h, r);
        }
    }
    if (relayed) {
        return;
    }
    if (!h.cluster_specific && h.cmd == ZCL_READ && !cast) {
        answer_read(in, &h, r);
        answered = true;
    } else if (h.cluster_specific && h.from_server && in->cluster == 0x0500 && h.cmd == 0x01) {
        uint8_t b[2] = {0, 1}; // enrolled, as zone 1
        zb_wr_t w = {.p = b, .cap = 2, .len = 2};
        zcl_hdr_t a = answer_to(&h, true, 0x00);
        answer(in, &a, &w);
        answered = true;
    }
    bool response = !h.cluster_specific && (h.cmd == ZCL_DEFAULT_RSP || h.cmd == ZCL_READ_RSP ||
                                            h.cmd == ZCL_WRITE_RSP || h.cmd == ZCL_CONFIG_REPORT_RSP);
    if (!answered && !h.no_default_rsp && !response) {
        uint8_t b[2] = {h.cmd, 0};
        zb_wr_t w = {.p = b, .cap = 2, .len = 2};
        zcl_hdr_t a = answer_to(&h, false, ZCL_DEFAULT_RSP);
        answer(in, &a, &w);
    }
}

static void on_zdo(zb_dev_t *d, const zb_aps_in_t *in)
{
    zb_rd_t r = zb_rd(in->data, in->len);
    const uint8_t seq = zb_u8(&r);
    uint8_t ieee[8];
    if (in->cluster == ZDO_ANNOUNCE) {
        uint16_t node = zb_u16(&r);
        zb_bytes(&r, ieee, 8);
        uint8_t mac = zb_u8(&r);
        if (r.bad || !(d = is_here(node, ieee, false))) {
            return;
        }
        d->sleepy = !(mac & 0x08);
        d->type = mac & 0x02 ? ZB_TYPE_ROUTER : ZB_TYPE_END;
        heard(d, in->lqi, in->rssi);
        iv_announced(d);
        if (d->ready && ts_knows(d)) {
            ts_ask(d);
        } else if (d->ready && !d->sleepy) {
            // Back from a power cut: is it on?
            for (int i = 0; i < d->n_ep; i++) {
                if (zb_ep_has(&d->ep[i], 0x0006, false)) {
                    check_later(d->node, 0, d->ep[i].id, 0x0006, 800);
                }
                if (zb_ep_has(&d->ep[i], 0x0008, false)) {
                    check_later(d->node, 0, d->ep[i].id, 0x0008, 200);
                }
            }
        }
    } else if (in->cluster == (ZDO_RSP | ZDO_IEEE_REQ) || in->cluster == (ZDO_RSP | ZDO_NWK_REQ)) {
        uint8_t status = zb_u8(&r);
        zb_bytes(&r, ieee, 8);
        uint16_t node = zb_u16(&r);
        // A sleeping device's parent answers for it: that is no word of its own.
        if (!status && !r.bad && (d = is_here(node, ieee, false)) && node == in->src) {
            heard(d, in->lqi, in->rssi);
        }
    } else if (in->cluster & ZDO_RSP) {
        zb_rd_t r2 = r;
        map_zdo(in->src, in->cluster, &r2);
        if (d && !tie_told(d, in->cluster, seq, zb_left(&r) ? r.p[r.pos] : 0)) {
            iv_zdo(d, in->cluster, &r);
        }
    }
}

static void on_aps(void *ctx, const zb_aps_in_t *in)
{
    (void)ctx;
    lock();
    zb_dev_t *d = zb_net_by_node(in->src);
    if (d) {
        heard(d, in->lqi, in->rssi);
        iv_heard(d);
    }
    if (!in->profile) {
        on_zdo(d, in);
    } else if (d) {
        on_zcl(d, in, false, 0);
    } else {
        ask_who(in->src);
    }
    unlock();
}

static void on_state(void *ctx, zb_radio_state_t st)
{
    (void)ctx;
    lock();
    s.state = st;
    if (st == ZB_RADIO_ONLINE || st == ZB_RADIO_NO_NETWORK) {
        memcpy(s.ieee, s.radio->ieee(), 8);
    }
    if (st == ZB_RADIO_ONLINE || st == ZB_RADIO_NO_NETWORK || st == ZB_RADIO_OLD_FIRMWARE) {
        snprintf(s.version, sizeof(s.version), "%s", s.radio->version());
    }
    if (st == ZB_RADIO_ONLINE) {
        // What was under way when the radio went away is sent again.
        for (int i = 0; i < Q_MAX; i++) {
            if (s.q[i].state == M_FLYING) {
                s.q[i].state = M_WAITING;
            }
        }
        s.net_ms = zn_now(); // the task reads which network it is, see requests()
    } else if (st != ZB_RADIO_STARTING && st != ZB_RADIO_RESUMING) {
        s.have_net = false;
        queue_clear();
        map_reset();
    }
    zn_event(ZB_EV_STATE, NULL);
    unlock();
}

static const zb_radio_events_t EVENTS = {.state = on_state, .aps = on_aps, .sent = on_sent, .join = on_join};

// ---- Commands -----------------------------------------------------------------

static const char *target(const zb_target_t *t, uint16_t cluster, zb_to_t *to, uint16_t *dst, uint8_t *ep)
{
    if (!usable()) {
        return "offline";
    }
    *to = t->dev ? ZB_TO_NODE : ZB_TO_GROUP;
    *dst = t->dev ? t->dev->node : t->group;
    *ep = !t->dev ? 0xFF : t->ep ? t->ep : zb_net_ep_for(t->dev, cluster);
    return t->dev && *dst == 0xFFFF ? "offline" : NULL;
}

static const char *zcl_out(const zb_target_t *t, uint16_t cluster, zcl_hdr_t *h, const uint8_t *payload, uint8_t len)
{
    const bool ask = !h->cluster_specific && !h->from_server && h->cmd == ZCL_READ;
    zb_to_t to;
    uint16_t dst;
    uint8_t ep;
    const char *why = target(t, cluster, &to, &dst, &ep);
    if (why) {
        return why;
    }
    if (t->dev && ts_out(t->dev, ep, cluster, h, payload, len, &why)) {
        return why;
    }
    if (t->dev && cluster == 0xEF00) {
        ep = zb_net_ep_for(t->dev, cluster); // whichever of its keys was named
    }
    h->manuf_specific = h->manuf != 0;
    h->seq = ++s.zcl_seq;
    if (len > ZB_APS_MAX - 5) {
        return "value";
    }
    if (!put_zcl(ask ? Q_ASK : Q_USER, to, dst, ep, cluster, h, payload, len)) {
        return "busy";
    }
    if (h->cluster_specific && !h->from_server) {
        check_later(t->dev ? dst : 0xFFFF, t->dev ? 0 : dst, ep, cluster, 0);
    }
    return NULL;
}

// Whether a question would only go into the dark. The bridge's own (put_zcl())
// aren't asked here.
static bool unheard(const zb_target_t *t, bool power)
{
    return t->dev && s.host.unheard && (t->dev->ble || usable()) && s.host.unheard(s.host.ctx, t->dev, power);
}

const char *zb_net_frame(const zb_target_t *t, uint16_t cluster, uint16_t manuf, bool cluster_specific,
                         bool from_server, uint8_t cmd, const uint8_t *payload, uint8_t len)
{
    if (!cluster_specific && !from_server && cmd == ZCL_READ) {
        bool power = false;
        for (int i = 0; cluster == 0x0006 && !manuf && i + 1 < len; i += 2) {
            power |= !payload[i] && !payload[i + 1];
        }
        if (unheard(t, power)) {
            return NULL;
        }
    }
    zcl_hdr_t h = {.cluster_specific = cluster_specific, .from_server = from_server, .manuf = manuf, .cmd = cmd};
    return zcl_out(t, cluster, &h, payload, len);
}

bool zb_net_routed(const zb_target_t *t)
{
    const char *why;
    return s.host.route && s.host.route(s.host.ctx, t, NULL, NULL, 0, &why);
}

const char *zb_net_command(const zb_target_t *t, const char *name, const uint32_t v[3], int n)
{
    const char *why = NULL;
    if (s.host.route && usable() && s.host.route(s.host.ctx, t, name, v, n, &why)) {
        return why;
    }
    if (t->dev && t->dev->ble) {
        return s.host.command ? s.host.command(s.host.ctx, t->dev, name, v, n) : "receive_only";
    }
    uint8_t b[32];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zcl_hdr_t h = {.cluster_specific = true};
    uint16_t cluster;
    if (!zb_command_build(name, v, n, &cluster, &h.cmd, &w)) {
        return w.bad ? "value" : "unknown_command";
    }
    return zcl_out(t, cluster, &h, b, (uint8_t)w.len);
}

const char *zb_net_read(const zb_target_t *t, const char *const *names, int n)
{
    zb_from_t from = about(t->dev);
    zb_attr_ref_t ref[16];
    bool power = false;
    if (n < 1 || n > 16) {
        return "unknown_attribute";
    }
    for (int i = 0; i < n; i++) {
        if (!zb_attr_find(&from, names[i], &ref[i])) {
            return "unknown_attribute";
        }
        power |= ref[i].cluster == 0x0006 && !ref[i].attr && !ref[i].manuf;
    }
    if (unheard(t, power)) {
        return NULL;
    }
    // One message per cluster.
    for (int i = 0; i < n; i++) {
        bool done = false;
        for (int k = 0; k < i; k++) {
            done |= ref[k].cluster == ref[i].cluster && ref[k].manuf == ref[i].manuf;
        }
        if (done) {
            continue;
        }
        uint8_t b[32];
        zb_wr_t w = zb_wr(b, sizeof(b));
        for (int k = i; k < n; k++) {
            if (ref[k].cluster == ref[i].cluster && ref[k].manuf == ref[i].manuf) {
                zb_w16(&w, ref[k].attr);
            }
        }
        zcl_hdr_t h = {.manuf = ref[i].manuf, .cmd = ZCL_READ};
        const char *why = zcl_out(t, ref[i].cluster, &h, b, (uint8_t)w.len);
        if (why) {
            return why;
        }
    }
    return NULL;
}

const char *zb_net_write(const zb_target_t *t, const char *name, double value)
{
    zb_from_t from = about(t->dev);
    zb_attr_ref_t ref;
    if (!zb_attr_find(&from, name, &ref) || ref.scale == 0) {
        return "unknown_attribute";
    }
    double raw = (value - ref.add) / ref.scale;
    raw = raw < 0 ? raw - 0.5 : raw + 0.5;
    if (raw < -2147483648.0 || raw > 4294967295.0) {
        return "value";
    }
    int64_t v = (int64_t)raw; // rounded
    uint8_t b[16];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zcl_hdr_t h = {.manuf = ref.manuf, .cmd = ZCL_WRITE};
    if (ref.cluster == 0xEF00) {
        // Tuya's data points are set by a command: its type is the high byte.
        const uint8_t type = (uint8_t)(ref.attr >> 8);
        if (type != 0x01 && type != 0x02 && type != 0x04 && type != 0x05) {
            return "unknown_attribute";
        }
        h.cluster_specific = true;
        h.cmd = 0x00;
        put_point(&w, (uint8_t)ref.attr, type, (uint32_t)v);
    } else {
        zb_w16(&w, ref.attr);
        zb_w8(&w, ref.type);
        if (!zcl_put_number(&w, ref.type, (double)v)) {
            return "unknown_attribute";
        }
    }
    return w.bad ? "value" : zcl_out(t, ref.cluster, &h, b, (uint8_t)w.len);
}

const char *zb_net_group_member(zb_dev_t *d, uint8_t ep, uint16_t group, bool add)
{
    uint8_t b[3];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w16(&w, group);
    if (add) {
        zb_w8(&w, 0); // without a name
    }
    zcl_hdr_t h = {.cluster_specific = true, .cmd = add ? 0x00 : 0x03};
    zb_target_t t = {.dev = d, .ep = ep};
    return zcl_out(&t, 0x0004, &h, b, (uint8_t)w.len);
}

bool zb_net_groups_ask(zb_dev_t *d, uint8_t ep)
{
    const uint8_t all = 0; // of its groups, not only some that are listed here
    if (!zn_zcl(Q_BACKGROUND, d, ep, 0x0004, true, 0x02, &all, 1)) {
        return false;
    }
    s.groups.node = d->node;
    s.groups.ep = ep;
    s.groups.seq = s.zcl_seq;
    return true;
}

void zb_net_listen(uint16_t group)
{
    for (int i = 0; i < s.n_listen; i++) {
        if (s.listen[i] == group) {
            return;
        }
    }
    if (s.n_listen < LISTEN_MAX) {
        s.listen[s.n_listen++] = group;
    }
}

// ---- The network ----------------------------------------------------------------

zb_radio_state_t zb_net_state(void)
{
    return s.state;
}

const uint8_t *zb_net_ieee(void)
{
    return s.ieee;
}

const char *zb_net_version(void)
{
    return s.version;
}

bool zb_net_network(zb_network_t *out)
{
    if (s.have_net) {
        *out = s.net;
    }
    return s.have_net;
}

bool zb_net_fill(zb_network_t *n, const zb_network_t *was)
{
    static const uint8_t NONE[ZB_KEY_LEN];
    if (!memcmp(n->key, was->key, ZB_KEY_LEN) && !memcmp(n->ext_pan, was->ext_pan, 8)) {
        if (!memcmp(n->tc_key, NONE, ZB_KEY_LEN)) {
            memcpy(n->tc_key, was->tc_key, ZB_KEY_LEN);
        }
        if (!n->frame_counter) {
            n->key_seq = was->key_seq; // they come together
        }
        if (n->frame_counter < was->frame_counter) {
            n->frame_counter = was->frame_counter;
        }
    }
    return n->frame_counter && memcmp(n->tc_key, NONE, ZB_KEY_LEN);
}

bool zb_net_key_public(const uint8_t key[ZB_KEY_LEN])
{
    static const uint8_t KNOWN[][ZB_KEY_LEN + 1] = {
        {1, 3, 5, 7, 9, 11, 13, 15, 0, 2, 4, 6, 8, 10, 12, 13}, // Zigbee2MQTT's old default
        "ZigBeeAlliance09",
    };
    for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
        if (!memcmp(key, KNOWN[i], ZB_KEY_LEN)) {
            return true;
        }
    }
    return !memcmp(key, key + 1, ZB_KEY_LEN - 1); // the same byte throughout
}

void zb_net_form_new(void)
{
    s.do_form_new = true;
}

void zb_net_form(const zb_network_t *n, bool restore)
{
    s.form = *n;
    s.form_restore = restore;
    s.do_form = true;
}

void zb_net_leave(void)
{
    s.do_leave = true;
}

void zb_net_restart_radio(void)
{
    s.do_restart = true;
}

static void permit_routers(uint8_t seconds)
{
    uint8_t b[3] = {0, seconds, 1};
    zb_wr_t w = {.p = b, .cap = 3, .len = 3};
    zn_zdo(0xFFFC, ZDO_MGMT_PERMIT, &w);
}

void zb_net_permit(uint8_t seconds)
{
    if (!usable() && s.state != ZB_RADIO_ONLINE) {
        return;
    }
    if (seconds > 254) {
        seconds = 254; // 255 means forever to some
    }
    s.permit_open = seconds != 0;
    s.permit_ms = zn_now() + seconds * 1000u;
    s.do_permit = true;
    s.permit_fails = 0;
    permit_routers(seconds);
    zn_event(ZB_EV_PERMIT, NULL);
}

int zb_net_permit_left(void)
{
    int32_t left = s.permit_open ? (int32_t)(s.permit_ms - zn_now()) : 0;
    return left > 0 ? (int)((left + 999) / 1000) : 0;
}

static void form_new(void)
{
    // Channels that miss the usual Wi-Fi ones; the quietest, and the first
    // of those that are about equal.
    static const uint8_t CH[] = {15, 20, 25, 11};
    int8_t dbm[16];
    zb_network_t n = {.channel = 15};
    if (s.radio->energy(dbm)) {
        for (size_t i = 1; i < sizeof(CH); i++) {
            if (dbm[CH[i] - 11] < dbm[n.channel - 11] - 3) {
                n.channel = CH[i];
            }
        }
    }
    void *ctx = s.port->ctx;
    do {
        s.port->random(ctx, (uint8_t *)&n.pan, sizeof(n.pan));
    } while (!n.pan || n.pan >= 0xFFF0);
    s.port->random(ctx, n.ext_pan, sizeof(n.ext_pan));
    s.port->random(ctx, n.key, sizeof(n.key));
    s.port->random(ctx, n.tc_key, sizeof(n.tc_key));
    zb_logf(s.port, 'I', TAG, "Forming a new network on channel %u", n.channel);
    s.radio->form(&n, false);
}

// What the task does for the others, with the lock released: all of it talks
// to the radio and waits for its answer.
static void requests(void)
{
    lock();
    bool again = s.do_restart;
    s.do_restart = false;
    bool make = s.do_form_new && s.state == ZB_RADIO_NO_NETWORK, form = s.do_form && s.state == ZB_RADIO_NO_NETWORK;
    bool leave = s.do_leave && s.state == ZB_RADIO_ONLINE, permit = s.do_permit && s.state == ZB_RADIO_ONLINE &&
                (!s.permit_fails || zn_after(zn_now(), s.permit_retry_ms));
    bool look = s.state == ZB_RADIO_ONLINE && zn_after(zn_now(), s.net_ms);
    bool mine = s.state == ZB_RADIO_ONLINE && map_wants_mine();
    int hear = s.state == ZB_RADIO_ONLINE && s.listening < s.n_listen ? s.listen[s.listening] : -1;
    zb_network_t n = s.form;
    bool restore = s.form_restore;
    uint8_t seconds = (uint8_t)zb_net_permit_left();
    s.do_form_new &= !make;
    s.do_form &= !form;
    // Meant for the network that is gone, not for the one to come.
    s.do_leave &= !leave && !make && !form;
    s.do_permit &= !permit;
    unlock();

    if (again) {
        s.listening = 0; // it starts without the groups it was told of
        s.radio->start(s.port, &EVENTS);
        return;
    }
    if (form) {
        s.radio->form(&n, restore);
        memset(&n, 0, sizeof(n));
    } else if (make) {
        form_new();
    }
    if (leave) {
        s.radio->leave();
        return;
    }
    if (permit && !s.radio->permit(seconds)) {
        lock();
        if (!s.do_permit && ++s.permit_fails < PERMIT_TRIES) {
            s.do_permit = true;
            s.permit_retry_ms = zn_now() + 1000;
        } else if (!s.do_permit && s.permit_open) {
            zn_log('E', "The radio doesn't open the network for new devices");
            s.permit_open = false;
            zn_event(ZB_EV_PERMIT, NULL);
        }
        unlock();
    }
    if (hear >= 0) {
        if (!s.radio->listen((uint16_t)hear)) {
            zn_log('W', "The radio has no room to hear group %d", hear);
        }
        s.listening++;
    }
    if (look) {
        bool ok = s.radio->network(&n);
        lock();
        static const zb_network_t NOTHING;
        const bool all = ok && zb_net_fill(&n, s.have_net ? &s.net : &NOTHING);
        if (ok) {
            s.net = n;
        }
        bool first = ok && !s.have_net;
        s.have_net |= ok;
        // Again every hour, for the frame counter in the backup.
        s.net_ms = zn_now() + (all ? 3600000u : ok ? 60000u : 2000u);
        if (first) {
            if (s.permit_open) { // asked for before anything could be sent
                permit_routers((uint8_t)zb_net_permit_left());
            }
            zn_event(ZB_EV_STATE, NULL);
        }
        unlock();
    }
    if (mine) {
        static zb_neighbor_t nb[64];
        int count = s.radio->neighbors(nb, 64);
        lock();
        map_mine(nb, count);
        uint16_t nodes[ZB_DEV_MAX];
        int nn = 0;
        for (zb_dev_t *d = s.devs; d; d = d->next) {
            if (d->node != 0xFFFF) {
                nodes[nn++] = d->node;
            }
        }
        unlock();
        for (int i = 0; i < nn; i++) {
            uint16_t via = s.radio->next_hop(nodes[i]);
            if (via != 0xFFFF) {
                lock();
                map_route(nodes[i], via);
                unlock();
            }
        }
    }
}

// ---- The task -------------------------------------------------------------------

static void battery_tick(zb_dev_t *d, uint32_t t, int64_t now)
{
    // Few devices report their battery; ask once a day while they are awake.
    if (!d->ready || !d->sleepy || !now || t - d->heard_ms > 500 || !d->heard ||
        d->battery_at + DAY_S > now || (d->battery_asked && t - d->battery_asked_ms < 3600000u) || ts_knows(d)) {
        return;
    }
    uint8_t ep = zb_net_ep_for(d, 0x0001);
    const zb_ep_t *e = zb_dev_ep(d, ep);
    if (e && zb_ep_has(e, 0x0001, false)) {
        uint8_t b[4] = {0x21, 0x00, 0x20, 0x00};
        zn_zcl(Q_REPLY, d, ep, 0x0001, false, ZCL_READ, b, 4);
        d->battery_asked = true;
        d->battery_asked_ms = t;
    }
}

static void tick(void)
{
    uint32_t t = zn_now();
    int64_t now = zn_utc();
    for (zb_dev_t *d = s.devs; d; d = d->next) {
        if (d->report.values && zn_after(t, d->report.due_ms)) {
            message(d, &d->report);
        }
        if (d->vacant_ep && zn_after(t, d->vacant_ms)) {
            cJSON *v = cJSON_CreateObject();
            cJSON_AddNumberToObject(v, "Occupancy", 0);
            uint8_t ep = d->vacant_ep;
            d->vacant_ep = 0;
            tell(d, ep, 0, d->lqi, v, false, false);
        }
        battery_tick(d, t, now);
    }
    if (s.permit_open && zn_after(t, s.permit_ms)) {
        s.permit_open = false;
        s.do_permit = true;
        s.permit_fails = 0;
        zn_event(ZB_EV_PERMIT, NULL);
    }
    queue_tick(t);
    if (s.state == ZB_RADIO_ONLINE && s.have_net) {
        relay_tick(t);
        check_tick(t);
        iv_tick(s.devs);
        ty_tick();
        ot_tick();
        rd_tick();
        map_tick();
    }
}

void zb_net_start(const zb_radio_t *radio, const zb_port_t *port, const zb_host_t *host)
{
    s.radio = radio;
    s.port = port;
    s.host = *host;
    s.paced_ms = zn_now() - PACE_MS;
    radio->start(port, &EVENTS);
}

void zb_net_stop(void)
{
    if (s.radio) {
        s.radio->stop();
    }
    queue_clear();
    map_reset();
    way_reset();
    rd_reset();
    while (s.devs) {
        zb_dev_t *d = s.devs;
        s.devs = d->next;
        zb_dev_free(d);
    }
    memset(&s, 0, sizeof(s));
}

void zb_net_hold(bool on, void (*before)(void))
{
    s.before = before;
    s.hold = on;
}

bool zb_net_held(void)
{
    return s.held;
}

int zb_net_links(zb_link_key_t *out, int max)
{
    return s.state == ZB_RADIO_ONLINE && s.radio->links ? s.radio->links(out, max) : -1;
}

void zb_net_poll(uint32_t wait_ms)
{
    if (s.hold && !s.held) {
        if (s.before) {
            s.before();
        }
        s.radio->stop();
        on_state(NULL, ZB_RADIO_UPDATING);
        s.held = true;
    } else if (!s.hold && s.held) {
        s.held = false;
        s.do_restart = true;
    }
    if (s.held) {
        return;
    }
    s.radio->poll(wait_ms);
    requests();
    lock();
    tick();
    unlock();
    send_next();
}
