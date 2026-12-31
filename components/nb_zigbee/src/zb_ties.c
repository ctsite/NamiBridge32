// SPDX-License-Identifier: GPL-3.0-or-later
//
// The second binding of a device with a router beside it (docs/wifi-backup.md).
// A router doesn't see what it passes on, so the device reports to it as well,
// and the router hands that over by Wi-Fi.
//
// Such a binding is in the device and outlives everything: this firmware, the
// router, the choice. So which were made is kept with the device, from before the
// first is asked for until the last is undone.

#include "zb_net_i.h"
#ifdef USE_WIFI_BACKUP

#include <string.h>

#include "zb_ts0601.h"

#define ANSWER_MS 10000
#define TRIES 3
#define REST_MS 600000          // after those, then twice as long, and so on,
#define REST_MAX_MS 86400000    // and no longer than this
#define FIRST_MS 5000           // before the first question

static struct {
    bool asked;                 // one at a time, in the whole home
    uint8_t dev[8], by[8], seq;
    uint32_t ms;
} s;

static const uint8_t *wanted(const zb_dev_t *d)
{
    return d->way && !d->way->no_reports && !d->sleepy ? d->way->by : NULL;
}

// The one that is chosen now has its bindings made, any other has them undone.
// So whoever changes the choice, however often, leaves nothing else to do.
static bool undoes(const zb_dev_t *d, const zb_tie_t *t)
{
    const uint8_t *by = wanted(d);
    return !by || memcmp(by, t->by, 8);
}

// What it is about at this step: lamps and keys first, in case its table is small.
static bool about(const zb_dev_t *d, uint16_t step, uint8_t *ep, uint16_t *cluster)
{
    static const uint16_t FIRST[] = {0x0006, 0x0008, 0x0300, 0x0102};
    const int n = sizeof(FIRST) / sizeof(FIRST[0]), k = step / d->n_ep;
    const uint16_t c = k < n ? FIRST[k] : iv_bound(k - n);
    bool twice = false;
    for (int i = 0; i < n; i++) {
        twice |= k >= n && c == FIRST[i];
    }
    const zb_ep_t *e = &d->ep[step % d->n_ep];
    *ep = e->id;
    *cluster = c;
    return !twice && zn_carried(c) && zb_ep_has(e, c, false);
}

// The next step that is about something, from this one on. False: that was all.
static bool next(const zb_dev_t *d, zb_tie_t *t, uint8_t *ep, uint16_t *cluster)
{
    while (d->n_ep && !ts_knows(d) && (t->step / d->n_ep < 4 || iv_bound(t->step / d->n_ep - 4))) {
        if (about(d, t->step, ep, cluster)) {
            return true;
        }
        t->step++;
    }
    return false;
}

static void begin(zb_tie_t *t)
{
    t->done = t->rests = false;
    t->step = t->tries = t->refused = t->rested = 0;
}

void tie_anew(zb_dev_t *d)
{
    for (zb_tie_t *t = d->tie; t; t = t->next) {
        begin(t);
    }
}

bool tie_told(zb_dev_t *d, uint16_t cluster, uint8_t seq, uint8_t status)
{
    if (!s.asked || (cluster != (ZDO_RSP | ZDO_BIND) && cluster != (ZDO_RSP | ZDO_UNBIND)) || !d || memcmp(s.dev, d->ieee, 8) ||
        seq != s.seq) {
        return false;
    }
    s.asked = false;
    zb_tie_t *t = zb_dev_tied(d, s.by);
    if (t) {
        if (status) {
            zn_log('D', "0x%04X refused %sbinding to its router: 0x%02X", d->node, cluster & 1 ? "" : "un", status);
        }
        t->refused += status && cluster == (ZDO_RSP | ZDO_BIND);
        t->tries = t->rested = 0;
        t->step++;
    }
    return true;
}

static bool ask(const zb_dev_t *d, const zb_tie_t *t, uint8_t ep, uint16_t cluster)
{
    uint8_t b[22];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_w8(&w, 0); // sequence number
    zb_wn(&w, d->ieee, 8);
    zb_w8(&w, ep);
    zb_w16(&w, cluster);
    zb_w8(&w, 3); // to an IEEE address
    zb_wn(&w, t->by, 8);
    zb_w8(&w, 1);
    if (!zn_zdo(d->node, t->undoing ? ZDO_UNBIND : ZDO_BIND, &w)) {
        return false;
    }
    s.asked = true;
    s.seq = b[0];
    s.ms = zn_now();
    memcpy(s.dev, d->ieee, 8);
    memcpy(s.by, t->by, 8);
    return true;
}

static void rest(const zb_dev_t *d, zb_tie_t *t)
{
    t->tries = 0;
    t->rests = true;
    t->there = zn_relay_there(d, t->by);
    t->rested += t->rested < 9;
    t->ms = zn_now();
}

// A device that is gone costs ever less. It gets its next question soon when it
// was heard since, or when that router is back, which may reach it.
static bool resting(const zb_dev_t *d, const zb_tie_t *t)
{
    const uint32_t ms = zn_since(t->ms), all = (uint32_t)REST_MS << (t->rested ? t->rested - 1 : 0);
    const bool heard = d->heard && (int32_t)(d->heard_ms - t->ms) > 0;
    return t->rests && ms < (heard ? REST_MS : all < REST_MAX_MS ? all : REST_MAX_MS) && (t->there || !zn_relay_there(d, t->by));
}

// The next question about this one. False: there is none now, and the next has
// its turn, since one router that is gone may not hold up another.
static bool go_on(zb_dev_t *d, zb_tie_t *t)
{
    const bool undo = undoes(d, t);
    if (undo != t->undoing) {
        begin(t);
        t->undoing = undo;
    }
    // A device that isn't there costs nothing until it is back, or until that
    // router can be asked, which may reach it.
    if (t->done || resting(d, t) || (d->failed && !zn_relay_there(d, t->by) && !(undo && t->unasked))) {
        return false;
    }
    t->rests = false;
    uint8_t ep;
    uint16_t cluster;
    if (!(undo && t->unasked) && next(d, t, &ep, &cluster)) {
        const bool asked = ask(d, t, ep, cluster);
        t->unasked &= !asked;
        return asked;
    }
    if (undo) {
        zb_dev_untie(d, t->by);
        for (t = d->tie; t; t = t->next) {
            if (t->refused) { // its table has room again
                begin(t);
            }
        }
    } else if (t->refused && d->tie->next) {
        return false; // most likely it is full of what is still to be undone
    } else {
        t->done = true;
        if (d->way->lost) { // what it said while it was bound to nobody
            zn_read_state(d);
        }
    }
    zn_event(ZB_EV_CHANGED, d);
    return true; // the list may be another now
}

static bool one(zb_dev_t *d)
{
    const uint8_t *by = wanted(d);
    if (by && !zb_dev_tied(d, by)) { // kept first, then asked for
        zb_tie_t *t = zb_dev_tie(d, by);
        if (t) {
            t->unasked = t->rests = t->there = true;
            t->ms = zn_now() - REST_MS + FIRST_MS;
            zn_event(ZB_EV_CHANGED, d);
        }
        return t;
    }
    // Its table may be small, so what is undone goes first.
    for (int undo = 1; undo >= 0; undo--) {
        for (zb_tie_t *t = d->tie; t; t = t->next) {
            if (undoes(d, t) == undo && go_on(d, t)) {
                return true;
            }
        }
    }
    return false;
}

void tie_tick(zb_dev_t *list)
{
    if (s.asked && zn_since(s.ms) < ANSWER_MS) {
        return;
    }
    for (zb_dev_t *d = s.asked ? list : NULL; d; d = d->next) {
        zb_tie_t *t = !memcmp(d->ieee, s.dev, 8) ? zb_dev_tied(d, s.by) : NULL;
        if (t && ++t->tries >= TRIES) {
            rest(d, t);
        }
    }
    s.asked = false;
    for (zb_dev_t *d = list; d; d = d->next) {
        if (!d->ble && d->ready && d->node != 0xFFFF && one(d) && s.asked) {
            return;
        }
    }
}

void tie_reset(void)
{
    s.asked = false;
}

#endif
