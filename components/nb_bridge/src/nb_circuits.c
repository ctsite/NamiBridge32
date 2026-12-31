// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamps that a wall switch cuts off from power (docs/circuits.md). Somebody
// says on the page which key feeds a lamp. From then on the key tells whether
// the lamp has power, a command to a lamp without it switches the key or waits,
// and the key answers for all of its lamps.
//
// Everything runs with the bridge's lock held, most of it inside the handling
// of some device's message: nothing here waits.

#include <string.h>
#include <strings.h>

#include "nb_bridge_i.h"
#include "nb_rules.h"
#include "zb_zcl.h"

#ifdef USE_CIRCUITS

#define WORD_MS 5000        // a lamp has said something by then, once it has power
#define TELL_MS 500         // the key's own message has left by then (ZB_MERGE_MS)
#define RISE_MS 20000       // how long a key may take to do as told
#define CIRCUIT_MS 20000    // how long an answer counts as the whole circuit's
#define ASK_AGAIN_MS 10000  // a key that hasn't said how it is
#define ASK_RARELY_MS 60000
#define NEAR 3              // a lamp rounds what it is told
// A Bluetooth lamp says nothing. It is told this long after its key went on,
// and once more, for one that takes longer to start. Guessed, not measured.
#define LISTENS_MS 2000
#define AGAIN_MS 6000

enum { DIMMER, CT, N_HELD };
static const char *const HELD[N_HELD] = {"Dimmer", "CT"};
static const uint16_t CLUSTER[N_HELD] = {0x0008, 0x0300};

typedef enum { OTHER, OFF, ON, TOGGLE, HOLD } what_t;

static struct {
    bool online;
    uint32_t online_ms, ask_ms;
} s;

// ---- Who hangs where --------------------------------------------------------------

static bool of_key(const zb_dev_t *l, const zb_dev_t *key, uint8_t ep)
{
    return l->fed && l->fed->ep && l->fed->ep == ep && !memcmp(l->fed->dev, key->ieee, 8);
}

// Every device with a `fed` after `after`: Zigbee's, then Bluetooth's.
static zb_dev_t *fed_after(const zb_dev_t *after)
{
    zb_dev_t *d;
    int i = 0;
    if (after && after->ble) {
        while ((d = sensors_at(i)) && d != after) {
            i++;
        }
        i++;
    } else {
        for (d = after ? after->next : zb_net_devices(); d; d = d->next) {
            if (d->fed) {
                return d;
            }
        }
    }
    while ((d = sensors_at(i)) && !d->fed) {
        i++;
    }
    return d;
}

// The first lamp of a key after `after`, or NULL.
static zb_dev_t *lamp_of(const zb_dev_t *key, uint8_t ep, zb_dev_t *after)
{
    for (zb_dev_t *l = fed_after(after); l; l = fed_after(l)) {
        if (of_key(l, key, ep)) {
            return l;
        }
    }
    return NULL;
}

// An endpoint that is switched. One from another bridge may not have been asked
// yet what it can do.
static bool switched(const zb_dev_t *d, int i)
{
    const zb_ep_t *e = &d->ep[i];
    return zb_ep_has(e, 0x0006, false) || (!d->ready && !e->clusters);
}

static bool takes(const zb_dev_t *d, uint8_t ep, uint16_t cluster)
{
    for (int i = 0; i < d->n_ep; i++) {
        if ((!ep || d->ep[i].id == ep) && zb_ep_has(&d->ep[i], cluster, false)) {
            return true;
        }
    }
    return false;
}

// What feeds it, if that is here and has the key.
static zb_dev_t *key_of(const zb_dev_t *l)
{
    zb_dev_t *k = l->fed && l->fed->ep ? zb_net_by_ieee(l->fed->dev) : NULL;
    return k && zb_dev_ep(k, l->fed->ep) ? k : NULL;
}

static int number(zb_dev_t *d, uint8_t ep, const char *name)
{
    const cJSON *v = zb_dev_value(d, ep, name);
    return cJSON_IsNumber(v) && v->valuedouble >= 0 && v->valuedouble <= 65535 ? (int)v->valuedouble : -1;
}

// ---- Telling and asking ---------------------------------------------------------------

static const char *power(zb_dev_t *d, uint8_t ep, uint32_t on, uint8_t hops)
{
    char ieee[17];
    zb_ieee_text(ieee, d->ieee);
    nb_rules_told(ieee, ep, (int)on, hops);
    const zb_target_t t = {.dev = d, .ep = ep};
    const uint32_t v[3] = {on};
    return zb_net_command(&t, "Power", v, 1);
}

static const char *switch_on(zb_dev_t *l)
{
    zb_fed_t *f = l->fed;
    const uint32_t now = bridge_ms();
    zb_dev_t *k = key_of(l);
    if (!k) {
        return NULL;
    }
    // Several lamps of one circuit are told at once: a group, a link.
    const bool told = f->rising && now - f->rise_ms < 1000;
    for (zb_dev_t *o = NULL; (o = lamp_of(k, f->ep, o));) {
        o->fed->rising = true;
        o->fed->rise_ms = now;
    }
    return told ? NULL : power(k, f->ep, 1, nb_rules_hops());
}

// It can't say so itself. again: also when that is known.
static void say(zb_dev_t *l, int is, bool again)
{
    for (int i = 0; i < l->n_ep; i++) {
        const uint8_t ep = l->ep[i].id;
        if (switched(l, i) && (again || number(l, ep, "Power") != is)) {
            cJSON *o = cJSON_CreateObject();
            cJSON_AddNumberToObject(o, "Power", is);
            topics_alone(l, o);
            if (l->ble) {
                zb_dev_keep(l, ep, o);
                cJSON_Delete(o);
                sensors_message(l, ep, l->ep[i].values);
            } else {
                zb_net_say(l, ep, o, true);
            }
        }
    }
    bridge_touch(l);
}

static void ask(zb_dev_t *d, uint8_t ep)
{
    static const char *const POWER[] = {"Power"};
    zb_net_read(&(zb_target_t){.dev = d, .ep = ep}, POWER, 1);
}

// Told so as one of the circuit. A Bluetooth lamp has it at once, as far as it
// can do it, and says it that one time.
static void asked_for(zb_dev_t *l, int which, uint32_t v)
{
    const int is = l->ble && l->fed->state == CI_LIVE ? number(l, l->ep[0].id, HELD[which]) : -1;
    l->fed->asked_for[which] = (int16_t)(is < 0 ? (int)v : is);
    l->fed->asked_ms = bridge_ms();
}

static void send_held(zb_dev_t *l)
{
    zb_fed_t *f = l->fed;
    for (int i = 0; i < N_HELD; i++) {
        if (f->held[i] >= 0) {
            const zb_target_t t = {.dev = l, .ep = f->held_ep};
            const uint32_t v[3] = {(uint32_t)f->held[i]};
            zb_net_command(&t, HELD[i], v, 1);
            asked_for(l, i, v[0]);
            f->told[i] = f->held[i] = -1;
        }
    }
}

// ---- Commands ------------------------------------------------------------------------

static what_t what_is(const char *name, uint32_t v, int *held)
{
    if (!strcasecmp(name, "Power") && v <= 2) {
        return v == 2 ? TOGGLE : v ? ON : OFF;
    }
    for (int i = 0; i < N_HELD; i++) {
        if (!strcasecmp(name, HELD[i]) && v <= (i == DIMMER ? 255 : 1000)) {
            *held = i;
            return HOLD;
        }
    }
    return OTHER;
}

static void hold(zb_dev_t *l, uint8_t ep, int which, uint32_t v)
{
    if (takes(l, ep, CLUSTER[which])) {
        l->fed->held[which] = (int16_t)v;
        l->fed->held_ep = ep;
        bridge_shown(l);
    }
}

// To a lamp that has no power, or not yet.
static const char *to_lamp(zb_dev_t *l, uint8_t ep, what_t what, int which, uint32_t v)
{
    zb_fed_t *f = l->fed;
    const bool dark = f->state == CI_DARK;
    switch (what) {
    case ON:
    case TOGGLE:
        f->want = 1;
        return dark ? switch_on(l) : NULL;
    case OFF:
        f->want = 0; // counts if it wakes, or its key is about to go on
        if (dark) {
            say(l, 0, true);
        }
        return NULL;
    case HOLD:
        hold(l, ep, which, v);
        return NULL;
    default:
        return NULL; // a knob that is turned: as if it hadn't been heard
    }
}

// To a key that feeds lamps. False: it goes on to the switch.
static bool to_key(zb_dev_t *k, uint8_t ep, what_t what, int which, uint32_t v, const char **why)
{
    if (what == ON) {
        for (zb_dev_t *l = NULL; (l = lamp_of(k, ep, l));) {
            zb_fed_t *f = l->fed;
            f->want = 1;
            for (int i = 0; f->key == 1 && f->state == CI_LIVE && i < l->n_ep; i++) {
                if (switched(l, i) && !number(l, l->ep[i].id, "Power")) {
                    power(l, l->ep[i].id, 1, nb_rules_hops());
                }
            }
        }
        return false;
    }
    if (what != HOLD || takes(k, ep, CLUSTER[which])) {
        return false;
    }
    for (zb_dev_t *l = NULL; (l = lamp_of(k, ep, l));) {
        zb_fed_t *f = l->fed;
        if (f->state != CI_LIVE) {
            hold(l, 0, which, v);
        } else if (takes(l, 0, CLUSTER[which])) {
            const uint32_t to[3] = {v};
            const char *no = zb_net_command(&(zb_target_t){.dev = l}, HELD[which], to, 1);
            *why = *why ? *why : no;
        }
        f->told[which] = -1;
        asked_for(l, which, v);
    }
    return true;
}

static bool in_group(const zb_dev_t *d, uint16_t group, bool on)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (groups_has(group, d->ieee, d->ep[i].id) &&
            (!on || number((zb_dev_t *)d, d->ep[i].id, "Power") == 1)) {
            return true;
        }
    }
    return false;
}

// It is told something for itself: no longer what the circuit was asked for.
static void by_itself(zb_dev_t *l, what_t what, int which)
{
    for (int i = 0; i < N_HELD; i++) {
        if (what == OTHER || (what == HOLD && i == which)) {
            l->fed->asked_for[i] = l->fed->held[i] = -1;
        }
    }
}

// What is sent to a group nobody without power hears.
static void to_group(uint16_t group, what_t what, int which, uint32_t v)
{
    for (zb_dev_t *l = fed_after(NULL); l; l = fed_after(l)) {
        if (l->fed->state == CI_LIVE && in_group(l, group, false)) {
            by_itself(l, what, which);
        }
    }
    for (zb_dev_t *d = what == TOGGLE ? zb_net_devices() : NULL; d; d = d->next) {
        if (!(d->fed && d->fed->state != CI_LIVE) && in_group(d, group, true)) {
            return; // it goes off now, and so would the others
        }
    }
    for (zb_dev_t *l = fed_after(NULL); l; l = fed_after(l)) {
        if (l->fed->state != CI_LIVE && in_group(l, group, false)) {
            if (what == OFF) {
                l->fed->want = 0;
            } else {
                to_lamp(l, 0, what, which, v);
            }
        }
    }
}

bool circuits_route(void *ctx, const zb_target_t *t, const char *name, const uint32_t v[3], int n, const char **why)
{
    (void)ctx;
    *why = NULL;
    int which = 0;
    const uint32_t v0 = name && n ? v[0] : 0;
    const what_t what = name ? what_is(name, v0, &which) : OTHER;
    zb_dev_t *d = t->dev;
    if (!d) {
        if (name) {
            to_group(t->group, what, which, v0);
        }
        return false;
    }
    if (d->fed) {
        if (d->fed->state == CI_LIVE) {
            if (name) {
                by_itself(d, what, which);
            }
            return false;
        }
        if (name && what == OTHER) {
            // Whether there is such a one is told all the same.
            uint8_t b[32], cmd;
            uint16_t cluster;
            zb_wr_t w = zb_wr(b, sizeof(b));
            *why = zb_command_build(name, v, n, &cluster, &cmd, &w) ? NULL : w.bad ? "value" : "unknown_command";
        } else if (name) {
            *why = to_lamp(d, t->ep, what, which, v0);
        }
        return true;
    }
    const uint8_t ep = t->ep ? t->ep : zb_net_ep_for(d, 0x0006);
    if (!lamp_of(d, ep, NULL)) {
        return false;
    }
    return !name || to_key(d, ep, what, which, v0, why);
}

// Somebody reads a lamp. Without power it is off, which is said at once, as
// after a command; of anything else nothing is known. One that wakes is asked,
// by ask() too.
bool circuits_unheard(void *ctx, zb_dev_t *d, bool power)
{
    (void)ctx;
    if (!d->fed || d->fed->state != CI_DARK) {
        return false;
    }
    if (power) {
        say(d, 0, true);
    }
    return true;
}

// ---- What devices say --------------------------------------------------------------------

// Another number once it has said something, by whichever way.
static uint32_t spoke(const zb_dev_t *l)
{
#ifdef USE_WIFI_BACKUP
    return l->heard_ms + (l->way ? l->way->said_ms : 0);
#else
    return l->heard_ms;
#endif
}

static void key_is(zb_dev_t *l, int on, uint8_t hops)
{
    zb_fed_t *f = l->fed;
    const int was = f->key;
    const uint32_t now = bridge_ms();
    const bool meant = f->rising && now - f->rise_ms < RISE_MS;
    f->key = (int8_t)on;
    f->rising = false;
    if (on == was) {
        return; // said again
    }
    f->since_ms = now;
    f->mark_ms = spoke(l);
    f->hops = hops;
    f->asked = f->past = f->again = false;
    f->tell = !on;
    // What it was to be ends with the evening, unless that was said since the
    // key was told to go on.
    f->want = on && meant ? f->want : 1;
    f->state = !on ? CI_DARK : was < 0 ? CI_LIVE : CI_WAKING;
    char ieee[17];
    zb_ieee_text(ieee, l->ieee);
    for (int i = 0; i < l->n_ep; i++) {
        if (!switched(l, i)) {
            continue;
        }
        if (!on) {
            nb_rules_dark(ieee, l->ep[i].id, hops, was == 1);
        } else if (was == 0) {
            nb_rules_told(ieee, l->ep[i].id, 1, hops); // the first it says is no press
        }
    }
    if (!on && l->ble) {
        lamps_cut(l);
    }
    if (was == 0) {
        l->failed = false; // nobody can know yet
    } else if (on) {
        send_held(l);
    }
    bridge_shown(l);
}

// Whether all lamps of the circuit that answer and are on are like that, too.
static bool agreed(const zb_dev_t *k, uint8_t ep, const zb_dev_t *by, int which, int v)
{
    for (zb_dev_t *l = NULL; (l = lamp_of(k, ep, l));) {
        for (int i = 0; l != by && l->fed->state == CI_LIVE && !l->failed && i < l->n_ep; i++) {
            const uint8_t e = l->ep[i].id;
            const int is = number(l, e, HELD[which]);
            if (is >= 0 && number(l, e, "Power") == 1 && (is - v > NEAR || v - is > NEAR)) {
                return false;
            }
        }
    }
    return true;
}

// Brightness and white of a circuit are told under the key's name, too.
static void lamp_says(zb_dev_t *l, const cJSON *values)
{
    zb_fed_t *f = l->fed;
    zb_dev_t *k = key_of(l);
    cJSON *o = NULL;
    if (!k || f->state != CI_LIVE) {
        return;
    }
    for (int i = 0; i < N_HELD; i++) {
        const cJSON *x = cJSON_GetObjectItemCaseSensitive(values, HELD[i]);
        if (!cJSON_IsNumber(x) || x->valuedouble < 0 || x->valuedouble > 65535 || takes(k, f->ep, CLUSTER[i])) {
            continue;
        }
        const int v = (int)x->valuedouble, to = f->asked_for[i];
        const bool lately = to >= 0 && bridge_ms() - f->asked_ms < CIRCUIT_MS;
        if (f->told[i] >= 0 && v - f->told[i] <= NEAR && f->told[i] - v <= NEAR) {
            continue;
        }
        // While it is on its way to what it was asked for, only that counts.
        if (lately ? v - to > NEAR || to - v > NEAR : !agreed(k, f->ep, l, i, v)) {
            continue;
        }
        for (zb_dev_t *m = NULL; (m = lamp_of(k, f->ep, m));) {
            m->fed->told[i] = (int16_t)v;
        }
        o = o ? o : cJSON_CreateObject();
        cJSON_AddNumberToObject(o, HELD[i], v);
    }
    if (o) {
        topics_alone(k, o);
        zb_net_say(k, f->ep, o, false);
    }
}

void circuits_values(zb_dev_t *d, uint8_t ep, const cJSON *values, uint8_t hops)
{
    if (d->fed) {
        lamp_says(d, values);
        return;
    }
    const cJSON *p = cJSON_GetObjectItemCaseSensitive(values, "Power");
    if (!cJSON_IsNumber(p) || (p->valuedouble != 0 && p->valuedouble != 1)) {
        return;
    }
    for (zb_dev_t *l = NULL; (l = lamp_of(d, ep, l));) {
        key_is(l, (int)p->valuedouble, hops);
    }
}

// ---- Time ----------------------------------------------------------------------------------

static void wake(zb_dev_t *l)
{
    zb_fed_t *f = l->fed;
    const char *no = NULL;
    f->state = CI_LIVE;
    for (int i = 0; i < l->n_ep; i++) {
        if (switched(l, i)) {
            const zb_target_t t = {.dev = l, .ep = l->ep[i].id};
            const uint32_t v[3] = {(uint32_t)f->want};
            if (f->want) {
                no = zb_net_command(&t, "Power", v, 1);
            } else {
                no = power(l, l->ep[i].id, 0, f->hops);
            }
        }
    }
    if (l->ble && no) {
        say(l, 1, false); // Bluetooth is off: it lights all the same
    } else if (f->want) {
        send_held(l);
    } else {
        f->held[DIMMER] = f->held[CT] = -1; // a brightness would light it
    }
    if (l->ble && !no) {
        // With all that is known of it: nobody can tell what it remembers.
        f->again = true;
        lamps_again(l);
    }
    f->want = 1;
    bridge_shown(l);
}

// Until a key has said how it is, its lamps are as any other: what is stored may
// be from before somebody pressed it.
static void ask_key(zb_dev_t *l, zb_dev_t *k, uint32_t now)
{
    zb_fed_t *f = l->fed;
    if (now - s.online_ms < 2000 || now - s.ask_ms < 300 ||
        (f->tries && now - f->since_ms < (f->tries < 6 ? ASK_AGAIN_MS : ASK_RARELY_MS))) {
        return;
    }
    // Once for all that don't know it. Others may have hung there for long.
    zb_dev_t *first = lamp_of(k, f->ep, NULL);
    while (first != l && first->fed->key >= 0) {
        first = lamp_of(k, f->ep, first);
    }
    if (first != l) {
        return;
    }
    s.ask_ms = f->since_ms = now;
    f->tries += f->tries < 100;
    ask(k, f->ep);
}

void circuits_tick(void)
{
    const uint32_t now = bridge_ms();
    const bool online = zb_net_state() == ZB_RADIO_ONLINE;
    if (online != s.online) {
        s.online = online;
        s.online_ms = now;
    }
    for (zb_dev_t *l = fed_after(NULL); l; l = fed_after(l)) {
        zb_fed_t *f = l->fed;
        if (!f->ep) {
            continue;
        }
        zb_dev_t *k = key_of(l);
        if (!online || !k) {
            if (f->key >= 0 || f->state != CI_LIVE) {
                f->key = -1;
                f->state = CI_LIVE;
                f->tries = 0;
                f->rising = f->tell = f->again = false;
                bridge_shown(l);
            }
        } else if (f->key < 0) {
            ask_key(l, k, now);
        } else if (f->state == CI_DARK) {
            if (f->tell && now - f->since_ms >= TELL_MS) {
                f->tell = false;
                say(l, 0, false);
            }
            if (!f->past) {
                f->past = now - f->since_ms > WORD_MS;
                f->mark_ms = spoke(l);
            } else if (spoke(l) != f->mark_ms) {
                // It has power. The key's "on" may have been lost, or it hangs
                // somewhere else.
                f->state = CI_LIVE;
                send_held(l);
                ask(k, f->ep);
                bridge_shown(l);
            }
        } else if (f->state == CI_WAKING) {
            if (l->ble ? now - f->since_ms >= LISTENS_MS : spoke(l) != f->mark_ms) {
                wake(l);
            } else if (!l->ble && !f->asked && now - f->since_ms >= WORD_MS) {
                f->asked = true;
                ask(l, 0);
            }
        } else if (f->again && now - f->since_ms >= AGAIN_MS) {
            f->again = false;
            lamps_again(l);
        }
    }
}

// Somebody uses its app or remote. False: without power it can't have heard it.
bool circuits_hears(zb_dev_t *l)
{
    zb_fed_t *f = l->fed;
    if (f && f->state == CI_WAKING) {
        f->state = CI_LIVE; // that person knows better than what waits here
        f->held[DIMMER] = f->held[CT] = -1;
        bridge_shown(l);
    }
    return !f || f->state == CI_LIVE;
}

// ---- The page ------------------------------------------------------------------------------

bool circuits_dark(const zb_dev_t *d)
{
    return d->fed && d->fed->state != CI_LIVE;
}

void circuits_json(const zb_dev_t *d, cJSON *o)
{
    const zb_fed_t *f = d->fed;
    if (!f || !f->ep) {
        return;
    }
    if (f->state != CI_LIVE) {
        cJSON_AddStringToObject(o, "power", f->state == CI_DARK ? "off" : "waking");
    }
    cJSON *held = NULL;
    for (int i = 0; i < N_HELD; i++) {
        if (f->held[i] >= 0) {
            held = held ? held : cJSON_AddObjectToObject(o, "held");
            cJSON_AddNumberToObject(held, HELD[i], f->held[i]);
        }
    }
}

static bool a_lamp(const zb_dev_t *d)
{
    for (int i = 0; (!d->ble || d->lamp) && i < d->n_ep; i++) {
        if (switched(d, i)) {
            return true;
        }
    }
    return false;
}

static bool feeds(const zb_dev_t *d)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (lamp_of(d, d->ep[i].id, NULL)) {
            return true;
        }
    }
    return false;
}

static zb_dev_t *source(const cJSON *fed, uint8_t *ep)
{
    uint8_t ieee[8];
    const cJSON *dev = cJSON_GetObjectItemCaseSensitive(fed, "dev"), *e = cJSON_GetObjectItemCaseSensitive(fed, "ep");
    if (!cJSON_IsString(dev) || !zb_ieee_parse(ieee, dev->valuestring) || !cJSON_IsNumber(e) || e->valuedouble < 1 ||
        e->valuedouble > 240) {
        return NULL;
    }
    *ep = (uint8_t)e->valuedouble;
    return zb_net_by_ieee(ieee);
}

const char *circuits_check(const zb_dev_t *d, const cJSON *fed, const cJSON *others)
{
    if (others && (!cJSON_IsArray(others) || d->ble)) {
        return "fed";
    }
    if (!fed || cJSON_IsNull(fed)) {
        return NULL;
    }
    if (!cJSON_IsObject(fed) || !a_lamp(d) || d->sleepy || feeds(d)) {
        return "fed";
    }
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fed, "plain"))) {
        return NULL;
    }
    uint8_t ep = 0;
    const zb_dev_t *k = source(fed, &ep);
    if (!k || k == d || k->fed || k->sleepy) {
        return "fed";
    }
    for (int i = 0; i < k->n_ep; i++) {
        if (k->ep[i].id == ep && switched(k, i)) {
            return NULL;
        }
    }
    return "fed";
}

void circuits_set(zb_dev_t *d, const cJSON *fed, const cJSON *others)
{
    if (others) {
        zb_dev_others(d, others);
    }
    if (fed && cJSON_IsObject(fed)) {
        uint8_t ep = 0;
        const zb_dev_t *k = source(fed, &ep);
        zb_dev_feed(d, k ? k->ieee : NULL, ep);
    } else if (fed) {
        cJSON_free(d->fed);
        d->fed = NULL;
    }
}

#else // no USE_CIRCUITS

bool circuits_hears(zb_dev_t *l)
{
    (void)l;
    return true;
}

void circuits_values(zb_dev_t *d, uint8_t ep, const cJSON *values, uint8_t hops)
{
    (void)d, (void)ep, (void)values, (void)hops;
}

void circuits_tick(void)
{
}

bool circuits_dark(const zb_dev_t *d)
{
    (void)d;
    return false;
}

void circuits_json(const zb_dev_t *d, cJSON *o)
{
    (void)d, (void)o;
}

const char *circuits_check(const zb_dev_t *d, const cJSON *fed, const cJSON *others)
{
    (void)d;
    return fed || others ? "not_supported" : NULL;
}

void circuits_set(zb_dev_t *d, const cJSON *fed, const cJSON *others)
{
    (void)d, (void)fed, (void)others;
}

#endif
