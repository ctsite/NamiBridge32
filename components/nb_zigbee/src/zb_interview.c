// SPDX-License-Identifier: GPL-3.0-or-later
//
// Getting to know a device: what it is, which endpoints it has, its model,
// and then telling it to report. One question at a time per device; a
// sleepy one that stops answering is asked on when it next speaks. Bindings
// and report intervals are the ones Tasmota sets.

#include <string.h>

#include "zb_net_i.h"
#include "zb_ts0601.h"

enum { IV_IDLE, IV_NODE, IV_EPS, IV_SIMPLE, IV_BASIC, IV_TUYA, IV_SETUP, IV_DONE };

#define ANSWER_MS 8000          // a sleepy child polls within 7.68 s
#define TRIES 3
#define ROUNDS 5                // of tries, before a question is skipped
#define AT_ONCE 3               // devices questioned at the same time

static const uint16_t BIND[] = {0x0001, 0x0006, 0x0008, 0x0102, 0x0201, 0x0300, 0x0400,
                                0x0402, 0x0403, 0x0405, 0x0406, 0x040D, 0x0500, 0x0B04};
#define N_BIND (sizeof(BIND) / sizeof(BIND[0]))

static const struct {
    uint16_t cluster, attr;
    uint8_t type;
    uint16_t min_s, max_s;
    uint16_t change;            // raw; 0 for types that have none
} REPORTS[] = {
    {0x0001, 0x0020, ZT_U8, 3600, 28800, 1},     {0x0001, 0x0021, ZT_U8, 3600, 28800, 10},
    {0x0006, 0x0000, ZT_BOOL, 1, 3600, 0},       {0x0102, 0x0008, ZT_U8, 1, 3600, 5},
    {0x0201, 0x0000, ZT_S16, 60, 3600, 50},      {0x0201, 0x0008, ZT_U8, 60, 3600, 5},
    {0x0201, 0x0012, ZT_S16, 60, 3600, 50},      {0x0008, 0x0000, ZT_U8, 1, 3600, 5},
    {0x0300, 0x0000, ZT_U8, 1, 3600, 5},         {0x0300, 0x0001, ZT_U8, 1, 3600, 5},
    {0x0300, 0x0003, ZT_U16, 1, 3600, 100},      {0x0300, 0x0004, ZT_U16, 1, 3600, 100},
    {0x0300, 0x0007, ZT_U16, 1, 3600, 5},        {0x0300, 0x0008, ZT_ENUM8, 1, 3600, 0},
    {0x0400, 0x0000, ZT_U16, 10, 3600, 500},     {0x0402, 0x0000, ZT_S16, 30, 3600, 50},
    {0x0403, 0x0000, ZT_S16, 30, 3600, 1},       {0x0405, 0x0000, ZT_U16, 30, 3600, 100},
    {0x0406, 0x0000, ZT_MAP8, 10, 3600, 0},      {0x0500, 0x0002, ZT_MAP16, 1, 3600, 0},
};

// The steps of IV_SETUP for one endpoint.
enum {
    ST_CIE,                     // the alarm zone's owner is us
    ST_ENROLL,
    ST_ZONE,                    // what kind of zone
    ST_AC,                      // a meter's multipliers
    ST_BIND,                    // N_BIND of these
    ST_REPORT = ST_BIND + N_BIND,
    ST_STATE = ST_REPORT + N_BIND, // how it is right now: on/off, level, colour
    ST_COUNT = ST_STATE + 3,
};

static bool absent(const zb_dev_t *d, int i)
{
    return d->iv.absent >> i & 1;
}

static uint8_t basic_ep(zb_dev_t *d)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (!absent(d, i) && zb_ep_has(&d->ep[i], 0x0000, false)) {
            return d->ep[i].id;
        }
    }
    for (int i = 0; i < d->n_ep; i++) {
        if (!absent(d, i)) {
            return d->ep[i].id;
        }
    }
    return 1;
}

static bool ask_zcl(zb_dev_t *d, uint8_t ep, uint16_t cluster, bool specific, uint8_t cmd, const zb_wr_t *w)
{
    return !w->bad && zn_zcl(Q_BACKGROUND, d, ep, cluster, specific, cmd, w->p, (uint8_t)w->len);
}

static bool ask_read(zb_dev_t *d, uint8_t ep, uint16_t cluster, const uint16_t *attrs, int n)
{
    uint8_t b[24];
    zb_wr_t w = zb_wr(b, sizeof(b));
    for (int i = 0; i < n; i++) {
        zb_w16(&w, attrs[i]);
    }
    return ask_zcl(d, ep, cluster, false, ZCL_READ, &w);
}

// Sends the question of one setup step. 0: it doesn't apply, 1: sent, an
// answer follows, 2: sent, nothing follows, -1: the queue is full.
static int setup_step(zb_dev_t *d, zb_ep_t *e, uint8_t step)
{
    uint8_t b[80];
    zb_wr_t w = zb_wr(b, sizeof(b));
    if (e->id == 242 || (e->profile != 0x0104 && e->profile != 0xC05E)) {
        return 0;
    }
    bool zone = zb_ep_has(e, 0x0500, false);
    if (step == ST_CIE) {
        if (!zone) {
            return 0;
        }
        zb_w16(&w, 0x0010);
        zb_w8(&w, ZT_EUI64);
        zb_wn(&w, zn_my_ieee(), 8);
        return ask_zcl(d, e->id, 0x0500, false, ZCL_WRITE, &w) ? 1 : -1;
    }
    if (step == ST_ENROLL) {
        if (!zone) {
            return 0;
        }
        zb_w8(&w, 0); // accepted
        zb_w8(&w, 1); // as zone 1
        return ask_zcl(d, e->id, 0x0500, true, 0x00, &w) ? 2 : -1;
    }
    if (step == ST_ZONE) {
        static const uint16_t type[] = {0x0001, 0x0002};
        return !zone || d->zone_type != 0xFFFF ? 0 : ask_read(d, e->id, 0x0500, type, 2) ? 1 : -1;
    }
    if (step == ST_AC) {
        static const uint16_t ac[] = {0x0600, 0x0601, 0x0602, 0x0603, 0x0604, 0x0605};
        return !zb_ep_has(e, 0x0B04, false) ? 0 : ask_read(d, e->id, 0x0B04, ac, 6) ? 1 : -1;
    }
    if (step < ST_REPORT) {
        uint16_t c = BIND[step - ST_BIND];
        if (!zb_ep_has(e, c, false) && !zb_ep_has(e, c, true)) {
            return 0;
        }
        zb_w8(&w, 0); // sequence number
        zb_wn(&w, d->ieee, 8);
        zb_w8(&w, e->id);
        zb_w16(&w, c);
        zb_w8(&w, 3); // to an IEEE address
        zb_wn(&w, zn_my_ieee(), 8);
        zb_w8(&w, 1);
        return zn_zdo(d->node, ZDO_BIND, &w) ? 1 : -1;
    }
    if (step < ST_STATE) {
        uint16_t c = BIND[step - ST_REPORT];
        if (!zb_ep_has(e, c, false)) {
            return 0;
        }
        for (size_t i = 0; i < sizeof(REPORTS) / sizeof(REPORTS[0]); i++) {
            if (REPORTS[i].cluster == c) {
                zb_w8(&w, 0); // it reports to us
                zb_w16(&w, REPORTS[i].attr);
                zb_w8(&w, REPORTS[i].type);
                zb_w16(&w, REPORTS[i].min_s);
                zb_w16(&w, REPORTS[i].max_s);
                if (REPORTS[i].change) {
                    zcl_put_number(&w, REPORTS[i].type, REPORTS[i].change);
                }
            }
        }
        return !w.len ? 0 : ask_zcl(d, e->id, c, false, ZCL_CONFIG_REPORT, &w) ? 1 : -1;
    }
    static const uint16_t STATE[3] = {0x0006, 0x0008, 0x0300};
    static const uint16_t onoff[] = {0x0000}, color[] = {0x0000, 0x0001, 0x0003, 0x0004, 0x0007, 0x0008};
    uint16_t c = STATE[step - ST_STATE];
    if (!zb_ep_has(e, c, false)) {
        return 0;
    }
    return ask_read(d, e->id, c, c == 0x0300 ? color : onoff, c == 0x0300 ? 6 : 1) ? 1 : -1;
}

static void finish(zb_dev_t *d)
{
    uint8_t gone[ZB_EP_MAX], n_gone = 0;
    for (int i = 0; i < d->n_ep; i++) {
        if (absent(d, i)) {
            gone[n_gone++] = d->ep[i].id;
            zb_ep_set_clusters(&d->ep[i], NULL, 0, NULL, 0);
        }
    }
    memset(&d->iv, 0, sizeof(d->iv));
    d->iv.stage = IV_DONE;
    d->ready = d->known = true;
    zb_dev_shape_keys(d);
    if (ts_knows(d)) {
        ts_shape(d);
        ts_ask(d);
    }
    // Not before now: the ones it was just given by us it never speaks of.
    for (int i = d->n_ep - 1; i >= 0; i--) {
        if (memchr(gone, d->ep[i].id, n_gone) && !d->ep[i].n_in && !d->ep[i].n_out) {
            zb_dev_forget_ep(d, i);
        }
    }
    zn_log('I', "0x%04X is ready: %s %s, %d endpoints", d->node, d->manuf[0] ? d->manuf : "?",
           d->model[0] ? d->model : "?", d->n_ep);
    zn_event(ZB_EV_READY, d);
}

static void next(zb_dev_t *d);

// Sends the current question, passing over what doesn't apply.
static void ask(zb_dev_t *d)
{
    zb_iv_t *iv = &d->iv;
    uint8_t b[16];
    zb_wr_t w = zb_wr(b, sizeof(b));
    bool sent = false;
    iv->due_ms = zn_now() + ANSWER_MS;
    switch (iv->stage) {
    case IV_NODE:
        zb_w8(&w, 0);
        zb_w16(&w, d->node);
        sent = zn_zdo(d->node, ZDO_NODE_DESC, &w);
        break;
    case IV_EPS:
        zb_w8(&w, 0);
        zb_w16(&w, d->node);
        sent = zn_zdo(d->node, ZDO_ACTIVE_EP, &w);
        break;
    case IV_SIMPLE:
        if (absent(d, iv->ep)) {
            next(d);
            return;
        }
        zb_w8(&w, 0);
        zb_w16(&w, d->node);
        zb_w8(&w, d->ep[iv->ep].id);
        sent = zn_zdo(d->node, ZDO_SIMPLE_DESC, &w);
        break;
    case IV_BASIC: {
        static const uint16_t who[] = {0x0004, 0x0005};
        sent = ask_read(d, basic_ep(d), 0x0000, who, 2);
        break;
    }
    case IV_TUYA: {
        // Tuya's devices only behave fully once their own gateway's first
        // question has been asked.
        static const uint16_t magic[] = {0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE};
        sent = ask_read(d, basic_ep(d), 0x0000, magic, 6);
        break;
    }
    case IV_SETUP:
        while (iv->ep < d->n_ep) {
            int r = 0;
            while (!absent(d, iv->ep) && iv->step < ST_COUNT && !(r = setup_step(d, &d->ep[iv->ep], iv->step))) {
                iv->step++;
            }
            if (r == 2) {
                iv->step++;
                continue;
            }
            if (r) {
                sent = r == 1;
                break;
            }
            iv->ep++;
            iv->step = 0;
        }
        if (iv->ep >= d->n_ep) {
            finish(d);
            return;
        }
        break;
    default:
        return;
    }
    iv->waiting = sent;
    if (!sent) {
        iv->due_ms = zn_now() + 500; // the queue was full
    } else {
        iv->tries++;
    }
}

static void next(zb_dev_t *d)
{
    zb_iv_t *iv = &d->iv;
    iv->tries = iv->rounds = 0;
    iv->waiting = false;
    switch (iv->stage) {
    case IV_SIMPLE:
        if (iv->ep + 1 < d->n_ep) {
            iv->ep++;
        } else {
            iv->stage = IV_BASIC;
        }
        break;
    case IV_BASIC:
        iv->stage = !strncmp(d->manuf, "_T", 2) ? IV_TUYA : IV_SETUP;
        iv->ep = iv->step = 0;
        break;
    case IV_TUYA:
        iv->stage = IV_SETUP;
        iv->ep = iv->step = 0;
        break;
    case IV_SETUP:
        iv->step++;
        break;
    default:
        iv->stage++;
        iv->ep = 0;
        break;
    }
    ask(d);
}

uint16_t iv_bound(int i)
{
    return i < (int)N_BIND ? BIND[i] : 0;
}

void iv_begin(zb_dev_t *d, uint32_t delay_ms)
{
    tie_anew(d);
    memset(&d->iv, 0, sizeof(d->iv));
    d->ready = false;
    d->iv.stage = IV_NODE;
    d->iv.due_ms = zn_now() + delay_ms;
}

void iv_announced(zb_dev_t *d)
{
    if (d->iv.stage == IV_NODE && !d->iv.waiting && !d->iv.tries) {
        d->iv.due_ms = zn_now() + 200;
    }
}

void iv_heard(zb_dev_t *d)
{
    if (d->iv.stalled) {
        d->iv.stalled = false;
        d->iv.tries = 0;
        d->iv.waiting = false;
        d->iv.due_ms = zn_now();
    }
}

void iv_tick(zb_dev_t *list)
{
    uint32_t t = zn_now();
    int busy = 0;
    for (zb_dev_t *d = list; d; d = d->next) {
        busy += d->iv.stage != IV_IDLE && d->iv.stage != IV_DONE && !d->iv.stalled;
    }
    for (zb_dev_t *d = list; d; d = d->next) {
        zb_iv_t *iv = &d->iv;
        if (d->ready || d->node == 0xFFFF || iv->stage == IV_DONE || iv->stalled) {
            continue;
        }
        if (iv->stage == IV_IDLE) {
            // One that came from another bridge, or was silent before a
            // restart. Those that sleep are asked once they are heard.
            if ((d->heard || !d->sleepy) && busy < AT_ONCE) {
                busy++;
                iv->stage = IV_NODE;
                ask(d);
            }
        } else if (zn_after(t, iv->due_ms)) {
            if (iv->tries < TRIES) {
                ask(d);
            } else if (iv->stage >= IV_BASIC && (++iv->rounds >= ROUNDS || !d->sleepy)) {
                zn_log('W', "0x%04X doesn't answer question %u.%u.%u; going on without", d->node, iv->stage, iv->ep,
                       iv->step);
                next(d);
            } else {
                iv->stalled = true;
            }
        }
    }
}

// How many endpoints there are with these.
static int added(zb_dev_t *d, const uint8_t *id, int n)
{
    int all = d->n_ep;
    for (int i = 0; i < n; i++) {
        all += !zb_dev_ep(d, id[i]);
    }
    return all;
}

void iv_zdo(zb_dev_t *d, uint16_t cluster, zb_rd_t *r)
{
    zb_iv_t *iv = &d->iv;
    uint8_t status = zb_u8(r);
    if (cluster == (ZDO_RSP | ZDO_BIND)) {
        if (iv->stage == IV_SETUP && iv->waiting && iv->step >= ST_BIND && iv->step < ST_REPORT) {
            if (status) {
                zn_log('D', "0x%04X refused binding 0x%04X: 0x%02X", d->node, BIND[iv->step - ST_BIND], status);
            }
            next(d);
        }
        return;
    }
    if (!iv->waiting) {
        return;
    }
    if (zb_u16(r) != d->node) {
        return;
    }
    if (cluster == (ZDO_RSP | ZDO_NODE_DESC) && iv->stage == IV_NODE) {
        uint8_t kind = zb_u8(r);
        zb_u8(r);
        uint8_t mac = zb_u8(r);
        uint16_t code = zb_u16(r);
        if (!status && !r->bad) {
            d->type = (kind & 7) == 2 ? ZB_TYPE_END : ZB_TYPE_ROUTER;
            d->sleepy = !(mac & 0x08);
            d->manuf_code = code;
        }
        next(d);
    } else if (cluster == (ZDO_RSP | ZDO_ACTIVE_EP) && iv->stage == IV_EPS) {
        uint8_t id[32], n = zb_u8(r), has = 0;
        for (int i = 0; i < n && has < sizeof(id); i++) {
            const uint8_t ep = zb_u8(r);
            if (!r->bad && ep) {
                id[has++] = ep;
            }
        }
        // What it had until now stays until all of it was read again, which one that
        // sleeps may take days for: only where there is no room for the new ones it goes.
        for (int i = d->n_ep - 1; i >= 0 && has && added(d, id, has) > ZB_EP_MAX; i--) {
            if (!memchr(id, d->ep[i].id, has)) {
                zb_dev_forget_ep(d, i);
            }
        }
        for (int i = 0; i < has; i++) {
            zb_dev_add_ep(d, id[i]);
        }
        iv->absent = 0;
        for (int i = 0; i < d->n_ep && has; i++) {
            iv->absent |= (uint8_t)(!memchr(id, d->ep[i].id, has) << i);
        }
        if (has) {
            next(d);
        } else {
            iv->waiting = false;
            iv->due_ms = zn_now() + 2000; // asked again, a few times
        }
    } else if (cluster == (ZDO_RSP | ZDO_SIMPLE_DESC) && iv->stage == IV_SIMPLE) {
        zb_u8(r); // length
        uint8_t id = zb_u8(r);
        if (!status && id != d->ep[iv->ep].id) {
            return; // the answer to an earlier try
        }
        zb_ep_t *e = &d->ep[iv->ep];
        uint16_t profile = zb_u16(r), device = zb_u16(r);
        zb_u8(r); // version
        uint16_t c[64];
        uint8_t n_in = zb_u8(r), kept_in = 0, kept_out = 0;
        for (uint8_t i = 0; i < n_in; i++) {
            uint16_t v = zb_u16(r);
            if (kept_in < 32) {
                c[kept_in++] = v;
            }
        }
        uint8_t n_out = zb_u8(r);
        for (uint8_t i = 0; i < n_out; i++) {
            uint16_t v = zb_u16(r);
            if (kept_out < 32) {
                c[kept_in + kept_out++] = v;
            }
        }
        if (!status && !r->bad) {
            e->profile = profile;
            e->device = device;
            zb_ep_set_clusters(e, c, kept_in, c + kept_in, kept_out);
        }
        next(d);
    }
}

void iv_zcl(zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r)
{
    zb_iv_t *iv = &d->iv;
    if (!iv->waiting || h->cluster_specific) {
        return;
    }
    if (iv->stage == IV_BASIC || iv->stage == IV_TUYA) {
        if (cluster == 0x0000 && ep == basic_ep(d) && (h->cmd == ZCL_READ_RSP || h->cmd == ZCL_DEFAULT_RSP)) {
            next(d);
        }
        return;
    }
    if (iv->stage != IV_SETUP || iv->ep >= d->n_ep || ep != d->ep[iv->ep].id) {
        return;
    }
    uint8_t s = iv->step;
    uint8_t asked = s == ST_CIE ? ZCL_WRITE : s >= ST_REPORT && s < ST_STATE ? ZCL_CONFIG_REPORT : ZCL_READ;
    uint16_t about = s <= ST_ZONE ? 0x0500 : s == ST_AC ? 0x0B04 : s >= ST_STATE ? (uint16_t[]){6, 8, 0x300}[s - ST_STATE]
                   : s >= ST_REPORT ? BIND[s - ST_REPORT] : 0xFFFF;
    if (cluster == about && (h->cmd == asked + 1 + (asked == ZCL_WRITE) ||
                             (h->cmd == ZCL_DEFAULT_RSP && zb_u8(&r) == asked))) {
        next(d);
    }
}
