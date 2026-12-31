// SPDX-License-Identifier: GPL-3.0-or-later
//
// Reading a device that sleeps. Its parent keeps a message for some 7 seconds,
// and it asks for one only when it wakes, so whoever reads it right now often
// gets nothing. What is to be read is asked once here, then waits, and goes out
// in the moment in which the device says something. For finding faults it can also be
// asked again and again for a few minutes, while somebody presses its button.
//
// A question of this kind says nothing of the device when it gets lost: nobody
// marks it as one that doesn't answer (failed() in zb_net.c). All of this is in
// memory only.
//
// It works before a device was asked what it can do (zb_interview.c), too: some
// never answer all of that, and they are the ones somebody wants to look into.

#include "zb_net_i.h"
#ifdef USE_READ_LATER

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zb_ts0601.h"

#define DEVICES 4               // that are waited for
#define ITEMS ZB_LATER_MAX
#define LOG 20
#define AWAKE_MS 500            // after it said something it still listens
#define GAP_MS 1000             // between two questions for the same
#define AT_ONCE 2               // its parent keeps only a few for it
#define ANSWER_MS 5000          // it has the question: the answer comes within that, or not at all
#define PARENT_MS 7000          // its parent keeps a question no longer, though the radio may say so much later
#define LOST_MS 25000           // the radio never said what became of one
#define EVERY_MS 6000           // so that its parent always has one for it
#define OFTEN_MS 300000
#define SILENT_MAX 3            // times it had the question and didn't answer
#define WAIT_MS 86400000u
#define KEPT_MS 3600000         // what came of it, for the page

typedef enum { RD_WAITING, RD_VALUE, RD_NONE, RD_SILENT } state_t; // RD_NONE: it says that it doesn't have this
typedef enum { L_ASKED, L_GOT, L_LOST, L_WOKE, L_VALUE, L_NONE, L_SILENT } what_t;

typedef struct {
    char name[40];
    uint8_t ep;
    zb_attr_ref_t ref;
    bool tuya;                  // one of its data points: they are asked for all at once
    state_t state;
    uint8_t status;             // why it refused
    cJSON *value;
    uint32_t at_ms;             // of the answer
    uint8_t flight, seq;        // of the question that is out, 0: none
    bool asked, landed, fresh;  // fresh: its value came a moment ago, without its name so far
    uint32_t asked_ms, landed_ms;
    uint8_t silent;
} item_t;

typedef struct later {
    struct later *next;
    uint8_t ieee[8];
    item_t item[ITEMS];
    int n, turn;                // whose turn it is while it is asked often
    bool often, over, expired, now;
    uint32_t begun_ms, often_ms, over_ms;
    bool heard_any, answered;   // it said something since; the log has what it said just now
    uint32_t heard_ms, last_ms; // of the device, as far as looked at; when the last question went out
    uint16_t asked, landed, woke;
    struct {
        uint32_t ms;
        uint8_t what, item;
    } log[LOG];
    uint16_t logged;
} later_t;

static later_t *list;
static uint8_t flights;

static void note(later_t *l, what_t what, int item)
{
    l->log[l->logged++ % LOG].ms = zn_now();
    l->log[(l->logged - 1) % LOG].what = (uint8_t)what;
    l->log[(l->logged - 1) % LOG].item = (uint8_t)item;
    if (l->logged >= 2 * LOG) {
        l->logged -= LOG; // so that it never goes round
    }
}

static later_t *of(const zb_dev_t *d)
{
    for (later_t *l = list; l; l = l->next) {
        if (!memcmp(l->ieee, d->ieee, 8)) {
            return l;
        }
    }
    return NULL;
}

static void forget(later_t *l)
{
    for (later_t **p = &list; *p; p = &(*p)->next) {
        if (*p == l) {
            *p = l->next;
            break;
        }
    }
    for (int i = 0; i < l->n; i++) {
        cJSON_Delete(l->item[i].value);
    }
    free(l);
}

void rd_reset(void)
{
    while (list) {
        forget(list);
    }
}

static bool wanted(const later_t *l, const item_t *it)
{
    return it->state == RD_WAITING || (it->state == RD_SILENT && (l->often || it->silent < SILENT_MAX));
}

static void woke(later_t *l)
{
    l->woke += l->woke < UINT16_MAX;
    note(l, L_WOKE, 0);
}

static void settle(later_t *l, item_t *it, state_t state, bool answer)
{
    if (it->flight && !it->landed && answer) {
        rd_sent(it->flight, true); // it answers, so it has it
    }
    it->state = state;
    it->at_ms = zn_now();
    it->flight = 0;
    note(l, state == RD_VALUE ? L_VALUE : state == RD_NONE ? L_NONE : L_SILENT, (int)(it - l->item));
}

// ---- Asking ---------------------------------------------------------------------------

// All that is wanted of one cluster is one message.
static bool ask(later_t *l, zb_dev_t *d, int first, zb_prio_t prio)
{
    item_t *a = &l->item[first];
    bool with[ITEMS] = {false};
    uint8_t b[2 * ITEMS];
    zb_wr_t w = zb_wr(b, sizeof(b));
    for (int i = 0; i < l->n; i++) {
        item_t *it = &l->item[i];
        with[i] = wanted(l, it) && !it->flight && it->tuya == a->tuya &&
                  (a->tuya || (it->ep == a->ep && it->ref.cluster == a->ref.cluster && it->ref.manuf == a->ref.manuf));
        if (with[i] && !a->tuya) {
            zb_w16(&w, it->ref.attr);
        }
    }
    flights += flights == 255 ? 2 : 1;
    zn_probe(flights);
    const bool ok = a->tuya ? zn_zcl(prio, d, zb_net_ep_for(d, 0xEF00), 0xEF00, true, 0x03, NULL, 0)
                            : zn_zcl_as(a->ref.manuf, prio, d, a->ep, a->ref.cluster, false, ZCL_READ, b, (uint8_t)w.len);
    zn_probe(0);
    if (!ok) {
        return false;
    }
    l->last_ms = zn_now();
    l->asked += l->asked < UINT16_MAX;
    note(l, L_ASKED, first);
    for (int i = 0; i < l->n; i++) {
        item_t *it = &l->item[i];
        if (with[i]) {
            it->flight = flights;
            it->seq = zn_seq();
            it->asked = true;
            it->landed = false;
            it->asked_ms = l->last_ms;
        }
    }
    return true;
}

static int out_there(const later_t *l)
{
    int n = 0;
    for (int i = 0; i < l->n; i++) {
        bool first = l->item[i].flight != 0;
        for (int k = 0; first && k < i; k++) {
            first = l->item[k].flight != l->item[i].flight;
        }
        n += first;
    }
    return n;
}

static void ask_all(later_t *l, zb_dev_t *d, zb_prio_t prio)
{
    for (int i = 0; i < l->n && out_there(l) < AT_ONCE; i++) {
        const item_t *it = &l->item[i];
        if (wanted(l, it) && !it->flight && (!it->asked || zn_since(it->asked_ms) >= GAP_MS) && !ask(l, d, i, prio)) {
            return;
        }
    }
}

// The radio is done with one: the device has it, or it didn't fetch it in time.
void rd_sent(uint8_t flight, bool landed)
{
    for (later_t *l = list; l; l = l->next) {
        bool mine = false;
        for (int i = 0; i < l->n; i++) {
            item_t *it = &l->item[i];
            if (it->flight != flight || it->landed) {
                continue; // its answer was quicker than the radio's word
            }
            if (!mine) {
                mine = true;
                l->landed += landed && l->landed < UINT16_MAX;
                note(l, landed ? L_GOT : L_LOST, i);
                // It said something while this one was on its way, so it wasn't
                // asked then: it may still listen.
                l->now |= !landed && l->heard_any && (int32_t)(l->heard_ms - it->asked_ms) > 0;
            }
            it->landed = landed;
            it->landed_ms = zn_now();
            it->flight = landed ? flight : 0;
        }
    }
}

static void work(later_t *l, zb_dev_t *d)
{
    if (d->heard && (!l->heard_any || d->heard_ms != l->heard_ms)) {
        l->heard_any = true;
        l->heard_ms = d->heard_ms;
        if (!l->answered) {
            woke(l);
        }
        for (int i = 0; i < l->n; i++) {
            const item_t *it = &l->item[i];
            if (it->flight && !it->landed && zn_since(it->asked_ms) >= PARENT_MS) {
                rd_sent(it->flight, false); // there is nothing left for it to fetch
            }
        }
    }
    l->answered = false;
    bool out = false, left = false;
    for (int i = 0; i < l->n; i++) {
        item_t *it = &l->item[i];
        it->fresh = false;
        if (it->flight && it->landed && zn_since(it->landed_ms) >= ANSWER_MS) {
            it->silent += it->silent < 255;
            settle(l, it, RD_SILENT, false);
        } else if (it->flight && !it->landed && zn_since(it->asked_ms) >= LOST_MS) {
            it->flight = 0;
        }
        out |= it->flight != 0;
        left |= wanted(l, it);
    }
    if (l->often && zn_since(l->often_ms) >= OFTEN_MS) {
        l->often = false;
        return; // what is left is seen anew
    }
    l->expired = left && zn_since(l->begun_ms) >= WAIT_MS;
    if (!left || l->expired) {
        l->over = true;
        l->often = false;
        l->over_ms = zn_now();
        zn_event(ZB_EV_HEARD, d); // the page has it in the list
        return;
    }
    if (d->heard && zn_since(d->heard_ms) < AWAKE_MS) {
        ask_all(l, d, Q_REPLY);
    } else if (l->now) {
        ask_all(l, d, Q_ASK);
    } else if (l->often && !out && zn_since(l->last_ms) >= EVERY_MS) {
        for (int k = 0; k < l->n; k++) {
            const int i = (l->turn + k) % l->n;
            if (wanted(l, &l->item[i])) {
                l->turn = i + 1;
                ask(l, d, i, Q_ASK);
                break;
            }
        }
    }
    l->now = false;
}

void rd_tick(void)
{
    for (later_t *l = list, *next; l; l = next) {
        next = l->next;
        zb_dev_t *d = zb_net_by_ieee(l->ieee);
        if (!d || (l->over && zn_since(l->over_ms) >= KEPT_MS)) {
            forget(l);
        } else if (!l->over) {
            work(l, d);
        }
    }
}

// ---- What it says ----------------------------------------------------------------------

static cJSON *plain(const zv_t *v)
{
    if (v->kind == ZV_NUM) {
        return cJSON_CreateNumber(v->num);
    }
    char t[65] = "";
    for (int i = 0, n = 0; i < v->len && n < 64; i++) {
        const uint8_t c = v->p[i];
        if (v->kind == ZV_RAW) {
            n += snprintf(t + n, sizeof(t) - (size_t)n, "%02X", c);
        } else {
            t[n++] = c >= 0x20 && c < 0x7F ? (char)c : '?';
            t[n] = 0;
        }
    }
    return cJSON_CreateString(t);
}

// Before its values are worked out: what it refuses, and what has no name.
void rd_zcl(const zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r)
{
    later_t *l = of(d);
    if (!l || l->over || h->cluster_specific || (h->cmd != ZCL_READ_RSP && h->cmd != ZCL_DEFAULT_RSP)) {
        return;
    }
    const uint8_t about = h->cmd == ZCL_DEFAULT_RSP ? zb_u8(&r) : ZCL_READ, why = h->cmd == ZCL_DEFAULT_RSP ? zb_u8(&r) : 0;
    for (int i = 0; i < l->n; i++) {
        item_t *it = &l->item[i];
        const bool asked = it->flight && it->seq == h->seq && it->ep == ep && it->ref.cluster == cluster && !it->tuya;
        l->answered |= asked;
        if (asked && h->cmd == ZCL_DEFAULT_RSP && !r.bad && about == ZCL_READ && why) {
            it->status = why;
            settle(l, it, RD_NONE, true);
        }
    }
    while (h->cmd == ZCL_READ_RSP && zb_left(&r) >= 3) {
        const uint16_t attr = zb_u16(&r);
        const uint8_t status = zb_u8(&r);
        zv_t v = {0};
        const bool got = !status && zcl_value(&r, zb_u8(&r), &v);
        if (!status && !got) {
            return;
        }
        for (int i = 0; i < l->n; i++) {
            item_t *it = &l->item[i];
            if (!wanted(l, it) || it->tuya || it->ep != ep || it->ref.cluster != cluster || it->ref.attr != attr ||
                it->ref.manuf != (h->manuf_specific ? h->manuf : 0)) {
                continue;
            }
            l->answered = true;
            it->status = status;
            if (got) {
                cJSON_Delete(it->value);
                it->value = plain(&v); // until its name says more (rd_values())
                it->fresh = true;
            }
            settle(l, it, got ? RD_VALUE : RD_NONE, true);
        }
    }
}

// With their names, whether it was asked for them or not.
void rd_values(const zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    later_t *l = of(d);
    for (int i = 0; l && !l->over && i < l->n; i++) {
        item_t *it = &l->item[i];
        const cJSON *v = it->ep == ep ? cJSON_GetObjectItem(values, it->name) : NULL;
        const bool now = it->fresh;
        if (!v || (!now && !wanted(l, it))) {
            continue;
        }
        it->fresh = false;
        cJSON_Delete(it->value);
        it->value = cJSON_Duplicate(v, true);
        if (!now) { // it told this by itself, which says nothing of the question
            if (!l->answered) {
                woke(l);
            }
            l->answered = true;
            settle(l, it, RD_VALUE, false);
        }
    }
}

// ---- For the page ------------------------------------------------------------------------

static bool somebody_often(const later_t *but)
{
    for (const later_t *l = list; l; l = l->next) {
        if (l != but && l->often) {
            return true;
        }
    }
    return false;
}

const char *zb_net_later_begin(zb_dev_t *d, const zb_later_t *what, int n, bool often)
{
    if (d->ble) {
        return "not_supported";
    }
    if (zb_net_ota_busy()) {
        return "busy";
    }
    if (n < 1 || n > ITEMS) {
        return "bad_request";
    }
    later_t *was = of(d);
    if (often && somebody_often(was)) {
        return "busy";
    }
    later_t *l = calloc(1, sizeof(*l));
    if (!l) {
        return "memory";
    }
    zb_from_t from;
    zn_about(d, &from);
    for (int i = 0; i < n; i++) {
        item_t *it = &l->item[i];
        if (strlen(what[i].name) >= sizeof(it->name) || !zb_attr_find(&from, what[i].name, &it->ref) || it->ref.cluster == 0xFCA0) {
            free(l); // the last has a router's key
            return "unknown_attribute";
        }
        strcpy(it->name, what[i].name);
        it->ep = what[i].ep ? what[i].ep : zb_net_ep_for(d, it->ref.cluster);
#ifdef USE_TUYA_DEVICES
        it->tuya = !it->ref.manuf && ts_has(d, it->ref.cluster);
#endif
    }
    l->n = n;
    memcpy(l->ieee, d->ieee, 8);
    if (was) {
        forget(was);
    }
    int others = 0;
    later_t *old = NULL; // that is over, the longest ago
    for (later_t *o = list; o; o = o->next) {
        others++;
        old = o->over && (!old || zn_since(o->over_ms) > zn_since(old->over_ms)) ? o : old;
    }
    if (others >= DEVICES && !old) {
        free(l);
        return "too_many";
    }
    if (others >= DEVICES) {
        forget(old);
    }
    l->often = often;
    l->begun_ms = l->often_ms = zn_now();
    l->last_ms = l->begun_ms - EVERY_MS;
    l->heard_any = d->heard;
    l->heard_ms = d->heard_ms;
    l->now = true; // many fetch what waits for them every few seconds without a word
    l->next = list;
    list = l;
    return NULL;
}

const char *zb_net_later_often(const zb_dev_t *d, bool on)
{
    later_t *l = of(d);
    if (!l || l->over) {
        return "not_running";
    }
    if (on && somebody_often(l)) {
        return "busy";
    }
    if (on && !l->often) {
        l->often_ms = zn_now();
        l->last_ms = l->often_ms - EVERY_MS;
    }
    l->often = on;
    return NULL;
}

void zb_net_later_end(const zb_dev_t *d)
{
    later_t *l = of(d);
    if (l) {
        forget(l);
    }
}

const char *zb_net_later_state(const zb_dev_t *d)
{
    const later_t *l = of(d);
    return !l ? NULL : !l->over ? "waiting" : l->expired ? "expired" : "done";
}

cJSON *zb_net_later_json(const zb_dev_t *d)
{
    static const char *const IS[] = {"waiting", "value", "none", "silent"};
    static const char *const WHAT[] = {"asked", "got", "lost", "woke", "value", "none", "silent"};
    cJSON *o = cJSON_CreateObject();
    const later_t *l = of(d);
    cJSON_AddStringToObject(o, "state", l ? zb_net_later_state(d) : "none");
    if (!l) {
        return o;
    }
    cJSON_AddNumberToObject(o, "since", zn_since(l->begun_ms) / 1000);
    if (l->often) {
        const uint32_t gone = zn_since(l->often_ms);
        cJSON_AddNumberToObject(o, "often", gone < OFTEN_MS ? (OFTEN_MS - gone + 999) / 1000 : 0);
    }
    cJSON_AddNumberToObject(o, "asked", l->asked);
    cJSON_AddNumberToObject(o, "got", l->landed);
    cJSON_AddNumberToObject(o, "woke", l->woke);
    cJSON *a = cJSON_AddArrayToObject(o, "items");
    for (int i = 0; i < l->n; i++) {
        const item_t *it = &l->item[i];
        cJSON *j = cJSON_CreateObject();
        cJSON_AddStringToObject(j, "name", it->name);
        cJSON_AddNumberToObject(j, "ep", it->ep);
        cJSON_AddStringToObject(j, "state", IS[it->state]);
        if (it->state == RD_VALUE && it->value) {
            cJSON_AddItemToObject(j, "value", cJSON_Duplicate(it->value, true));
        }
        if (it->state == RD_NONE) {
            cJSON_AddNumberToObject(j, "status", it->status);
        }
        cJSON_AddItemToArray(a, j);
    }
    a = cJSON_AddArrayToObject(o, "log"); // the newest first
    for (int k = 1; k <= LOG && k <= l->logged; k++) {
        const int i = (l->logged - k) % LOG;
        const uint8_t what = l->log[i].what;
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "ago", zn_since(l->log[i].ms) / 1000);
        cJSON_AddStringToObject(j, "what", WHAT[what]);
        if (what == L_VALUE || what == L_NONE || what == L_SILENT) {
            cJSON_AddStringToObject(j, "name", l->item[l->log[i].item].name);
        }
        cJSON_AddItemToArray(a, j);
    }
    return o;
}

#endif
