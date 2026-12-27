// SPDX-License-Identifier: GPL-3.0-or-later
//
// What can be set on Tuya's devices, by their "Zigbee Connectivity" documents:
// the light behind the keys and beside them, what happens when the power comes
// back, what a key is for, whether they are locked, which way a curtain runs.
// And how strong Sonoff's USB adapter sends.
//
// Which of these a device has depends on its firmware, not on its model, so it
// is asked for one after the other, and what it doesn't know isn't offered.
// What it has said is worth keeping for the next of the same maker, model and
// version: the host does, and gives it back with the question. Then only the
// values are asked for, and what is there is known at once.
//
// Our own questions are matched by sequence, and their answers go nowhere
// else: MQTT stays as it was, and 0x0006/0x8000 is the lock here, while
// Tasmota's table calls it Power.
//
// One device at a time, since somebody has its page open. After a change it is
// asked again, so what is shown is what the device says.

#include "nb_features.h"
#include "zb_net_i.h"

#ifdef USE_TUYA_SETTINGS

#include <stdio.h>
#include <string.h>

#define ITEMS 16
#define ANSWER_MS 2500
#define TRIES 2
#define AGAIN_MS 600        // some need a moment until they say the new value

#define HASNT 0xFF          // instead of a type: it said that it doesn't know it

enum { EACH_KEY = 1, NOT_CURTAIN = 2, NOT_LAMP = 4, BY_LEVEL = 8, BY_MODE = 16, ADAPTER = 32 };

// Sonoff's ZBMicro isn't one of Tuya's: how strong it sends is an int16, asked
// for with the maker's code. The numbers are zigbee-herdsman-converters'.
#define COOLKIT 0x1286
#define USUAL 9
#define TURBO 20

typedef struct {
    const char *key;
    uint16_t cluster, attr;
    uint8_t max, flags;
    uint8_t cmd;            // set by a command with one byte instead; 0: written
} opt_t;

static const opt_t OPT[] = {
    {"backlight", 0x0006, 0x5000, 1, NOT_LAMP, 0},
    {"led", 0x0006, 0x8001, 3, NOT_LAMP | NOT_CURTAIN | BY_MODE, 0}, // off, while on, while off, always
    {"level", 0x0006, 0x8001, 2, NOT_LAMP | NOT_CURTAIN | BY_LEVEL, 0}, // low, medium, high
    {"start", 0x0006, 0x8002, 2, NOT_LAMP | NOT_CURTAIN, 0}, // off, on, as before
    {"start", 0xE001, 0xD010, 2, NOT_LAMP | NOT_CURTAIN | EACH_KEY, 0},
    {"mode", 0xE001, 0xD020, 1, NOT_LAMP | NOT_CURTAIN | EACH_KEY, 0}, // a scene switch's key: a switch, or it only tells
    {"lock", 0x0006, 0x8000, 1, NOT_LAMP | NOT_CURTAIN, 0},
    {"reverse", 0x0102, 0xF002, 1, EACH_KEY, 0},
    {"stay_off", 0x0300, 0xF00D, 1, 0, 0xFA}, // "Do Not Disturb": dark after a power cut
    {"turbo", 0xFC11, 0x0012, 1, ADAPTER, 0},
};

typedef enum { S_ASK, S_WRITE, S_CHECK, S_KNOWN, S_NONE } step_t;

typedef struct {
    uint8_t opt, ep, value, want;
    uint8_t type;               // 0: nobody has said yet whether there is such a thing
    step_t step;
    bool told;                  // the value
    bool refused;
} item_t;

// What was asked, for answers that come late: decoded like any other, the
// lock would pass for the switch.
#define PAST 8
#define PAST_MS 30000
static struct {
    uint16_t node, cluster;
    uint8_t seq, ep;
    uint32_t ms;
} past[PAST];
static uint8_t past_at;

static struct {
    uint8_t ieee[8];
    uint8_t n, at, tries, seq, quiet;
    uint8_t sure;               // so many it has for certain
    bool known;                 // from another of its kind
    bool news;                  // it said something that wasn't
    bool waiting, answered;
    bool unsent;                // there was no room for it in the queue: that counts as asked
    uint32_t due_ms;
    item_t item[ITEMS];
} t;

static bool has(const zb_dev_t *d, uint16_t cluster)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (zb_ep_has(&d->ep[i], cluster, false)) {
            return true;
        }
    }
    return false;
}

// Those that take 0x8001 for how bright and not for when, as
// zigbee-herdsman-converters knows them; Tuya's documents don't have it.
static bool by_level(const zb_dev_t *d)
{
    static const char SOCKETS[] = "iy2c3n6p 46vasa5h qlmnxmac sgb0xhwn ph1joc22 "
                                  "3zofvcaa pvlvoxvt lqb7lcq9 urjf5u18 8n4dn1ne";
    const char *id = strrchr(d->manuf, '_');
    return !strcmp(d->model, "TS0014") ||
           (!strcmp(d->model, "TS011F") && id && strlen(id + 1) == 8 && strstr(SOCKETS, id + 1));
}

static int list(const zb_dev_t *d, item_t *out)
{
    int n = 0;
    // A TS0601 has its settings among its data points, not here.
    if (d->ble || d->sleepy || !d->ready || d->node == 0xFFFF || !strcmp(d->model, "TS0601")) {
        return 0;
    }
    const bool adapter = !strcmp(d->model, "ZBMicro");
    if (!adapter && strncmp(d->manuf, "_T", 2)) {
        return 0;
    }
    const uint8_t not = (has(d, 0x0300) ? NOT_LAMP : 0) | (has(d, 0x0102) ? NOT_CURTAIN : 0) |
                        (by_level(d) ? BY_MODE : BY_LEVEL);
    for (int o = 0; o < (int)(sizeof(OPT) / sizeof(OPT[0])); o++) {
        if (adapter == !(OPT[o].flags & ADAPTER)) {
            continue;
        }
        for (int i = 0; i < d->n_ep && !(OPT[o].flags & not) && n < ITEMS; i++) {
            if (zb_ep_has(&d->ep[i], OPT[o].cluster, false)) {
                if (out) {
                    out[n] = (item_t){.opt = (uint8_t)o, .ep = d->ep[i].id, .step = S_ASK};
                }
                n++;
                if (!(OPT[o].flags & EACH_KEY)) {
                    break;
                }
            }
        }
    }
    return n;
}

static bool is_it(const zb_dev_t *d)
{
    return t.n && !memcmp(t.ieee, d->ieee, 8);
}

static bool busy(void)
{
    for (int i = 0; i < t.n; i++) {
        if (t.item[i].step < S_KNOWN) {
            return true;
        }
    }
    return false;
}

bool zb_net_settings_can(const zb_dev_t *d)
{
    return list(d, NULL) > 0;
}

void zb_net_settings_kind(zb_dev_t *d, char *out, size_t len)
{
    const cJSON *v = d->n_ep ? zb_dev_value(d, d->ep[0].id, "AppVersion") : NULL;
    snprintf(out, len, "%s/%s/%d", d->manuf, d->model, cJSON_IsNumber(v) ? v->valueint : -1);
}

// Each is 12 digits: cluster, attribute, endpoint, type. What isn't in there
// was never answered, or this firmware asks for more than the one that wrote it.
static void take(const char *known)
{
    unsigned cluster, attr, ep, type;
    for (; known && strlen(known) >= 12 && sscanf(known, "%4x%4x%2x%2x", &cluster, &attr, &ep, &type) == 4; known += 12) {
        for (int i = 0; i < t.n; i++) {
            item_t *it = &t.item[i];
            if (OPT[it->opt].cluster == cluster && OPT[it->opt].attr == attr && it->ep == ep && !it->type) {
                it->type = (uint8_t)type;
                it->step = type == HASNT ? S_NONE : S_ASK;
                t.sure += type != HASNT;
                t.known = true;
            }
        }
    }
}

cJSON *zb_net_settings_learned(void)
{
    zb_dev_t *d = t.n && t.news ? zb_net_by_ieee(t.ieee) : NULL;
    for (int i = 0; i < t.n; i++) {
        if (t.item[i].step == S_ASK) {
            return NULL;
        }
    }
    if (!d) {
        return NULL;
    }
    t.news = false;
    char kind[80], has[ITEMS * 12 + 1] = "";
    zb_net_settings_kind(d, kind, sizeof(kind));
    for (int i = 0, n = 0; i < t.n; i++) {
        const item_t *it = &t.item[i];
        if (it->type) {
            n += snprintf(has + n, sizeof(has) - (size_t)n, "%04X%04X%02X%02X", OPT[it->opt].cluster, OPT[it->opt].attr,
                          it->ep, it->type);
        }
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, kind, has);
    return o;
}

const char *zb_net_settings_ask(zb_dev_t *d, const char *known)
{
    if (!zb_net_settings_can(d)) {
        return "not_supported";
    }
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        return "offline";
    }
    if (is_it(d) && busy()) {
        return NULL; // its answers are on their way
    }
    memset(&t, 0, sizeof(t));
    memcpy(t.ieee, d->ieee, 8);
    t.n = (uint8_t)list(d, t.item);
    take(known);
    return NULL;
}

const char *zb_net_settings_set(zb_dev_t *d, const char *key, uint8_t ep, uint32_t value)
{
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        return "offline";
    }
    for (int i = 0; is_it(d) && i < t.n; i++) {
        item_t *it = &t.item[i];
        const opt_t *o = &OPT[it->opt];
        if (strcmp(o->key, key) || (o->flags & EACH_KEY ? it->ep : 0) != ep || it->step == S_NONE ||
            it->step == S_ASK) {
            continue;
        }
        if (value > o->max) {
            return "value";
        }
        it->want = (uint8_t)value;
        it->step = S_WRITE;
        it->refused = false;
        if (t.waiting && (t.at == i || !t.item[t.at].type)) {
            // What is said to the last one doesn't count any more, and nobody
            // waits until it is sure that there is no such thing.
            t.waiting = false;
            t.tries = 0;
        }
        return NULL;
    }
    return "no_setting";
}

cJSON *zb_net_settings_json(const zb_dev_t *d)
{
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "items");
    bool asking = false, keys = false;
    for (int i = 0; is_it(d) && i < t.n; i++) {
        asking |= t.item[i].step == S_ASK;
        keys |= OPT[t.item[i].opt].attr == 0xD010 && t.item[i].step < S_NONE && t.item[i].type;
    }
    const bool silent = !asking && !t.answered && (!t.known || t.sure);
    asking = asking && !t.known;
    cJSON_AddStringToObject(o, "state", !is_it(d) ? "none" : asking ? "asking" : silent ? "silent" : "ready");
    for (int i = 0; is_it(d) && !asking && !silent && i < t.n; i++) {
        const item_t *it = &t.item[i];
        const opt_t *p = &OPT[it->opt];
        if (it->step == S_NONE || !it->type || (keys && p->attr == 0x8002)) { // each key says it for itself
            continue;
        }
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "key", p->key);
        if (p->flags & EACH_KEY) {
            cJSON_AddNumberToObject(x, "ep", it->ep);
        }
        if (it->step == S_KNOWN ? it->told : it->step != S_ASK) {
            cJSON_AddNumberToObject(x, "value", it->step == S_KNOWN ? it->value : it->want);
        }
        if (it->step != S_KNOWN) {
            cJSON_AddTrueToObject(x, "busy");
        }
        if (it->refused) {
            cJSON_AddTrueToObject(x, "refused");
        }
        cJSON_AddItemToArray(a, x);
    }
    return o;
}

static void on(item_t *it, step_t step)
{
    it->step = step;
    t.waiting = false;
    t.tries = 0;
    t.due_ms = zn_now();
}

// It has been asked often enough.
static void no_answer(item_t *it)
{
    t.quiet++;
    if (it->step == S_ASK) {
        on(it, it->type ? S_KNOWN : S_NONE);
        for (int i = 0; i < t.n && t.quiet > 1 && !t.answered; i++) {
            t.item[i].step = S_NONE; // not one that keeps quiet about a thing or two
        }
    } else if (it->step == S_WRITE) {
        on(it, S_CHECK);
    } else {
        it->refused = true;
        on(it, S_KNOWN);
    }
}

bool ty_told(const zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    item_t *it = &t.item[t.at];
    const opt_t *o = &OPT[it->opt];
    if (h->cluster_specific || (h->cmd != ZCL_READ_RSP && h->cmd != ZCL_WRITE_RSP && h->cmd != ZCL_DEFAULT_RSP)) {
        return false;
    }
    if (!t.waiting || t.unsent || h->seq != t.seq || in->src_ep != it->ep || in->cluster != o->cluster || !is_it(d)) {
        for (int i = 0; i < PAST; i++) {
            if (past[i].node == in->src && past[i].seq == h->seq && past[i].ms && past[i].ep == in->src_ep &&
                past[i].cluster == in->cluster &&
                zn_since(past[i].ms) < PAST_MS) {
                return true;
            }
        }
        return false;
    }
    past[(past_at + PAST - 1) % PAST].ms = 0; // it has answered
    t.answered = true;
    t.quiet = 0;
    if (it->step == S_WRITE) {
        on(it, S_CHECK);
        return true;
    }
    uint8_t type = 0, v = 0, status = 1;
    if (h->cmd != ZCL_READ_RSP) {
        zb_u8(&r);              // the command it refuses, and why
        status = zb_u8(&r);
    } else if (zb_u16(&r) == o->attr) {
        status = zb_u8(&r);
    }
    const bool has = h->cmd == ZCL_READ_RSP && !status;
    bool ok = has;
    if (has) {
        type = zb_u8(&r);
        if (o->flags & ADAPTER) {
            v = (int16_t)zb_u16(&r) > USUAL;
            ok = !r.bad && type == ZT_S16;
        } else {
            v = zb_u8(&r);
            ok = !r.bad && v <= o->max &&
                 (type == ZT_BOOL || type == ZT_MAP8 || type == ZT_U8 || type == ZT_ENUM8 || type == ZT_DATA8);
        }
    }
    if (it->step == S_ASK) {
        // Only what it says for good is kept, not that it is busy right now.
        const bool never = has || (status >= 0x81 && status <= 0x84) || status == 0x86 || status == 0xC3;
        const uint8_t is = ok ? type : never && !r.bad ? HASNT : 0;
        if (it->type && is == HASNT) { // it isn't like the other of its kind
            zn_log('I', "0x%04X has other settings than its kind", d->node);
            for (int i = 0; i < t.n; i++) {
                t.item[i] = (item_t){.opt = t.item[i].opt, .ep = t.item[i].ep, .step = S_ASK};
            }
            t.known = false;
            t.sure = 0;
        }
        t.news |= is && is != it->type;
        it->type = is ? is : it->type;
        it->value = v;
        it->told = ok;
        on(it, ok || (it->type && it->type != HASNT) ? S_KNOWN : S_NONE);
        return true;
    }
    if ((!ok || v != it->want) && t.tries < TRIES) {
        t.waiting = false;
        t.due_ms = zn_now() + AGAIN_MS;
        return true;
    }
    it->value = ok ? v : it->value;
    it->told |= ok;
    it->refused = it->value != it->want;
    on(it, S_KNOWN);
    return true;
}

// The one at hand, unless something else is waited for while it is only asked
// whether it is there; -1: none.
static int next(void)
{
    const bool more = t.item[t.at].step < S_KNOWN;
    int any = more ? t.at : -1;
    for (int i = more && t.item[t.at].type ? t.n : 0; i < t.n; i++) {
        if (t.item[i].step < S_KNOWN && t.item[i].type) {
            return i;
        }
        any = any < 0 && t.item[i].step < S_KNOWN ? i : any;
    }
    return any;
}

void ty_tick(void)
{
    if (!t.n) {
        return;
    }
    const zb_dev_t *d = zb_net_by_ieee(t.ieee);
    if (!d) {
        t.n = 0;
        t.waiting = false;
        return;
    }
    if (!zn_after(zn_now(), t.due_ms) && (t.waiting || t.tries)) {
        return;
    }
    if (t.waiting) {
        t.waiting = false;
        if (t.tries >= TRIES) {
            no_answer(&t.item[t.at]);
        }
    }
    int i = next();
    if (i < 0) {
        return;
    }
    if (i != t.at) {
        t.at = (uint8_t)i;
        t.tries = 0;
    }
    const item_t *it = &t.item[i];
    const opt_t *o = &OPT[it->opt];
    uint8_t b[5];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const bool write = it->step == S_WRITE, command = write && o->cmd;
    if (!command) {
        zb_w16(&w, o->attr);
    }
    if (write && !command) {
        zb_w8(&w, it->type);
    }
    if (write && o->flags & ADAPTER) {
        zb_w16(&w, it->want ? TURBO : USUAL);
    } else if (write) {
        zb_w8(&w, it->want);
    }
    t.unsent = !zn_zcl_as(o->flags & ADAPTER ? COOLKIT : 0, Q_USER, d, it->ep, o->cluster, command,
                          command ? o->cmd : write ? ZCL_WRITE : ZCL_READ, b, (uint8_t)w.len);
    if (!t.unsent) {
        t.seq = zn_seq();
        past[past_at].node = d->node;
        past[past_at].cluster = o->cluster;
        past[past_at].ep = it->ep;
        past[past_at].seq = t.seq;
        past[past_at].ms = zn_now() | 1;
        past_at = (uint8_t)((past_at + 1) % PAST);
    }
    t.waiting = true;
    t.tries++;
    t.due_ms = zn_now() + ANSWER_MS;
}

#endif
