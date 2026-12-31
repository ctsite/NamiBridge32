// SPDX-License-Identifier: GPL-3.0-or-later
//
// Lamps behind a wall switch (nb_circuits.c), with the network core, the
// triggers and simulated devices whose power really goes with the key. The
// Bluetooth lamps are nb_lamps.c's own, and a simulated one hears what that
// sends only while it has power.

#include <stdlib.h>

#include "check.h"
#include "nb_ble.h"
#include "nb_bridge_i.h"
#include "nb_rules.h"
#include "sim.h"
#include "zb_cmnd.h"

// ---- The bridge around it -------------------------------------------------------------

static int64_t clock_utc;
static char told[24][400];      // what went to MQTT, "topic json"
static int n_told, alone, shown, rules_ran;

uint32_t bridge_ms(void) { return ncp.clock; }
void bridge_touch(zb_dev_t *d) { (void)d; }
void bridge_shown(zb_dev_t *d) { (void)d; shown++; }
void topics_alone(const zb_dev_t *d, const cJSON *values) { (void)d; (void)values; alone++; }

static struct {
    uint16_t id;
    const zb_dev_t *dev;
    uint8_t ep;
} member[8];
static int n_member;

bool groups_has(uint16_t id, const uint8_t ieee[8], uint8_t ep)
{
    for (int i = 0; i < n_member; i++) {
        if (member[i].id == id && member[i].ep == ep && !memcmp(member[i].dev->ieee, ieee, 8)) {
            return true;
        }
    }
    return false;
}

static void h_lock(void *c) { (void)c; }
static int64_t h_utc(void *c) { (void)c; return clock_utc; }
static int32_t h_zone(void *c) { (void)c; return 0; }
static void h_event(void *c, zb_event_t ev, zb_dev_t *d) { (void)c; (void)ev; (void)d; }

static void h_values(void *c, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *v, bool command)
{
    (void)c;
    (void)group;
    char ieee[17];
    zb_ieee_text(ieee, d->ieee);
    topics_alone(d, v);
    const uint8_t hops = command ? 0 : nb_rules_answers(ieee, ep, v);
    if (!command) {
        circuits_values(d, ep, v, hops);
    }
    nb_rules_values(ieee, ep, v, command, hops);
}

static void h_message(void *c, zb_dev_t *d, uint8_t ep, const char *json)
{
    (void)c;
    char topic[80];
    zb_topic_level(topic, sizeof(topic), zb_dev_ep_name(d, ep), d->node);
    memmove(told[1], told[0], sizeof(told) - sizeof(told[0])); // the newest first
    snprintf(told[0], sizeof(told[0]), "%s %s", topic, json);
    n_told++;
}

// ---- Bluetooth ----------------------------------------------------------------------

// A lamp that knows no more than what it hears.
typedef struct {
    zb_dev_t *d;                // the bridge's side of it
    lamp_sender_t me;           // whom it obeys
    uint8_t key;                // the endpoint that feeds it, 0: always
    bool power, on, was_off;
    uint8_t cold, warm;
    uint32_t start_ms, up_ms;   // how long it takes to hear, since when it does
    int heard;
} bulb_t;
static bulb_t bulb[2];
static int n_bulb, sent;
static zb_dev_t *kept_dev[3];
static bool ble_off;

void bridge_lock(void) { }
void bridge_unlock(void) { }
void bridge_values(zb_dev_t *d, uint8_t ep, const cJSON *v, bool command) { h_values(NULL, d, ep, 0, v, command); }
zb_dev_t *sensors_at(int i) { return i >= 0 && i < 3 ? kept_dev[i] : NULL; }
void sensors_name(zb_dev_t *d, const char *name) { zb_name_set(&d->name, name ? name : "Lamp"); }

zb_dev_t *sensors_by_ieee(const uint8_t ieee[8])
{
    for (int i = 0; sensors_at(i); i++) {
        if (!memcmp(kept_dev[i]->ieee, ieee, 8)) {
            return kept_dev[i];
        }
    }
    return NULL;
}

bool sensors_add(zb_dev_t *d)
{
    int i = 0;
    while (sensors_at(i)) {
        i++;
    }
    if (i == 3 || !lamps_add(d)) {
        return false;
    }
    d->ble = d->ready = true;
    kept_dev[i] = d;
    return true;
}

void sensors_message(zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    char *text = cJSON_PrintUnformatted(values);
    h_message(NULL, d, ep, text);
    cJSON_free(text);
}

static const char *h_command(void *c, zb_dev_t *d, const char *name, const uint32_t v[3], int n)
{
    (void)c;
    return lamps_command(d, name, v, n);
}

static zb_dev_t *h_find(void *c, const char *name, uint8_t *ep)
{
    (void)c;
    *ep = 0;
    for (int i = 0; sensors_at(i); i++) {
        if (sensors_at(i)->name && !strcasecmp(sensors_at(i)->name, name)) {
            return sensors_at(i);
        }
    }
    return NULL;
}

bool nb_ble_ready(void) { return !ble_off; }
void nb_ble_quiet(void) { }

bool nb_ble_send(const uint8_t *adv, size_t n)
{
    lamp_sender_t from;
    lamp_light_t l;
    CHECK(!ble_off && lamp_decode(adv, n, &from, &l));
    sent++;
    for (int i = 0; i < n_bulb; i++) {
        bulb_t *b = &bulb[i];
        if (l.op == LAMP_PAIR && !b->d && from.kind == (i ? LAMP_V2 : LAMP_V3)) {
            b->me = from;
        }
        if (!b->power || (int32_t)(ncp.clock - b->up_ms) < 0 || !lamp_same(&from, &b->me)) {
            continue;
        }
        b->heard++;
        if (l.op == LAMP_LEVELS) {
            b->cold = l.cold;
            b->warm = l.warm;
        } else if (l.op != LAMP_PAIR) {
            b->on = l.op == LAMP_ON;
        }
    }
    return true;
}

// Without power it forgets, and comes back as bright and cold as it can.
static void bulbs_power(const sim_t *plate)
{
    for (int i = 0; i < n_bulb; i++) {
        bulb_t *b = &bulb[i];
        const bool is = !b->key || plate->ep[b->key - 1].power;
        if (is && !b->power) {
            b->on = !b->was_off;
            b->cold = 255;
            b->warm = 0;
            b->up_ms = ncp.clock + b->start_ms;
        }
        b->power = is;
    }
}

// Whether it shines as the bridge says.
static bool shines(const bulb_t *b)
{
    uint8_t dim = 0;
    uint16_t ct = 0;
    const cJSON *p = zb_dev_value(b->d, 1, "Power"), *d = zb_dev_value(b->d, 1, "Dimmer"), *t = zb_dev_value(b->d, 1, "CT");
    lamp_from_levels(&(lamp_light_t){.op = LAMP_LEVELS, .cold = b->cold, .warm = b->warm}, &dim, &ct);
    if (p->valueint != (b->power && b->on)) {
        return false;
    }
    return !p->valueint || (abs(dim - d->valueint) <= 2 && abs(ct - t->valueint) <= 3);
}

static void bulbs_gone(void)
{
    for (int i = 0; i < 3; i++) {
        if (kept_dev[i]) {
            lamps_remove(kept_dev[i]);
            zb_dev_free(kept_dev[i]);
            kept_dev[i] = NULL;
        }
    }
    memset(bulb, 0, sizeof(bulb));
    n_bulb = 0;
    ble_off = false;
    // The next home's clock begins anew.
    ncp.clock = 0x70000000;
    lamps_tick();
    ncp.clock = 0xE0000000;
    lamps_tick();
}

static zb_dev_t *by_text(const char *dev)
{
    uint8_t ieee[8];
    zb_dev_t *d = zb_ieee_parse(ieee, dev) ? zb_net_by_ieee(ieee) : NULL;
    return d ? d : sensors_by_ieee(ieee);
}

static bool r_command(void *c, const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n)
{
    (void)c;
    const zb_target_t t = {.dev = dev ? by_text(dev) : NULL, .ep = ep, .group = group};
    return !zb_net_command(&t, cmd, v, n);
}
static void r_web(void *c, const char *url, bool any) { (void)c; (void)url; (void)any; }
static void r_mqtt(void *c, const char *t, const char *p, bool r) { (void)c; (void)t; (void)p; (void)r; }
static void r_yeelight(void *c, const char *h, const char *w, int b) { (void)c; (void)h; (void)w; (void)b; }
static const cJSON *r_value(void *c, const char *dev, uint8_t ep, const char *attr)
{
    (void)c;
    zb_dev_t *d = by_text(dev);
    return d ? zb_dev_value(d, ep, attr) : NULL;
}
static uint32_t r_now(void *c) { (void)c; return ncp.clock; }
static void r_ran(void *c, const char *id, const char *name) { (void)c; (void)id; (void)name; rules_ran++; }

static sim_t *S; // the switch on the wall

static void turn(void)
{
    const uint32_t before = ncp.clock;
    zb_net_poll(20);
    sim_tick();
    if (n_bulb) {
        bulbs_power(S);
        lamps_tick();
    }
    nb_rules_tick();
    circuits_tick();
    if (ncp.clock == before) {
        ncp.clock++;
    }
}

static void run(uint32_t ms)
{
    for (const uint32_t t = ncp.clock; ncp.clock - t < ms;) {
        turn();
    }
}

static bool no_power(uint16_t node)
{
    for (int i = 0; i < n_sim; i++) {
        if (sim[i].node == node) {
            return sim[i].silent;
        }
    }
    return false;
}

// ---- The home: a switch with two keys; two lamps on the first, one on the other ---------

// An address comes from the lower byte alone (add_sim).
enum { KEYS = 0xB001, LAMP1 = 0xC011, LAMP2 = 0xC012, LAMP3 = 0xC013, OTHER_SWITCH = 0xB002 };
static sim_t *A, *B, *C, *S2;
static zb_dev_t *s, *a, *b, *c, *s2;
static char is[17], ia[17], ib[17], i2[17]; // their addresses as text

static void body(zb_dev_t *d, const char *json, const char *want)
{
    cJSON *o = cJSON_Parse(json);
    const cJSON *fed = cJSON_GetObjectItem(o, "fed"), *others = cJSON_GetObjectItem(o, "others");
    const char *why = circuits_check(d, fed, others);
    CHECK_STR(why ? why : "", want);
    if (!why) {
        circuits_set(d, fed, others);
    }
    cJSON_Delete(o);
}

static void hang(zb_dev_t *l, const zb_dev_t *k, int ep)
{
    char t[17], json[80];
    zb_ieee_text(t, k->ieee);
    snprintf(json, sizeof(json), "{\"fed\":{\"dev\":\"%s\",\"ep\":%d}}", t, ep);
    body(l, json, "");
}

static sim_t *a_lamp(uint16_t node, uint8_t key)
{
    static const uint16_t in[] = {0x0000, 0x0004, 0x0006, 0x0008, 0x0300};
    sim_t *d = add_sim(node, true, "Maker", "Lamp");
    add_ep(d, 1, in, 5, NULL, 0);
    d->ep[0].level = 200;
    d->ep[0].ct = 250;
    d->ep[0].power = 1;
    d->tells = d->own_groups = true;
    d->fed_node = KEYS;
    d->fed_ep = key;
    d->wakes = 1500;
    return d;
}

static zb_dev_t *join(sim_t *d, const char *name)
{
    zb_net_permit(60);
    run(200);
    sim_join(d);
    run(9000);
    zb_dev_t *x = zb_net_by_ieee(d->ieee);
    CHECK(x && x->ready);
    zb_name_set(&x->name, name);
    return x;
}

static void values_now(void)
{
    sim_report(S, 0, 0x0006, 0);
    sim_report(S, 1, 0x0006, 0);
    sim_report(S2, 0, 0x0006, 0);
    for (int i = 0; i < n_sim; i++) {
        if (sim[i].fed_node && !sim[i].silent) {
            sim_report(&sim[i], 0, 0x0006, 0);
            sim_report(&sim[i], 0, 0x0008, 0);
            sim_report(&sim[i], 0, 0x0300, 7);
        }
    }
    run(1000);
}

static void rules(const char *json)
{
    char where[40] = "";
    cJSON *doc = cJSON_Parse(json);
    const char *why = nb_rules_set(doc, where, sizeof(where));
    if (why) {
        printf("%s at %s\n", why, where);
    }
    CHECK(!why);
    if (why) {
        cJSON_Delete(doc);
    }
}

static void home(void)
{
    static const zb_host_t HOST = {.lock = h_lock, .unlock = h_lock, .utc = h_utc, .utc_offset = h_zone,
                                   .values = h_values, .message = h_message, .event = h_event};
    static const nb_rules_host_t RULES = {.command = r_command, .web = r_web, .mqtt = r_mqtt, .yeelight = r_yeelight,
                                          .value = r_value, .utc = h_utc, .utc_offset = h_zone, .now_ms = r_now, .ran = r_ran};
    zb_host_t h = HOST;
    h.route = circuits_route;
    h.unheard = circuits_unheard;
    h.command = h_command;
    h.find = h_find;
    static zb_host_t kept;
    kept = h;
    ncp_new();
    sim_clear();
    ncp.away = no_power;
    clock_utc = 1800000000;
    n_member = 0;
    nb_rules_stop();
    nb_rules_start(&RULES);
    rules("{\"rules\":[],\"links\":[]}");
    zb_net_start(&zb_radio_ezsp, ncp_port(), &kept);
    run(3000);
    zb_net_form_new();
    run(5000);
    S = a_switch(KEYS);
    S2 = a_switch(OTHER_SWITCH);
    S->tells = S2->tells = S->own_groups = S2->own_groups = true;
    S->ep[0].power = S->ep[1].power = 1;
    A = a_lamp(LAMP1, 1);
    B = a_lamp(LAMP2, 1);
    C = a_lamp(LAMP3, 2);
    s = join(S, "Plate");
    s2 = join(S2, "Far plate");
    a = join(A, "One");
    b = join(B, "Two");
    c = join(C, "Three");
    zb_name_set(&zb_dev_ep(s, 1)->name, "Corner");
    zb_ieee_text(is, s->ieee);
    zb_ieee_text(ia, a->ieee);
    zb_ieee_text(ib, b->ieee);
    zb_ieee_text(i2, s2->ieee);
    values_now();
    hang(a, s, 1);
    hang(b, s, 1);
    hang(c, s, 2);
    run(4000); // the keys were asked
    CHECK(a->fed->key == 1 && b->fed->key == 1 && c->fed->key == 1 && a->fed->state == CI_LIVE);
    n_told = alone = shown = rules_ran = 0;
    memset(told, 0, sizeof(told));
}

static void end(void)
{
    nb_rules_stop();
    zb_net_stop();
    bulbs_gone();
}

static const char *cmd(zb_dev_t *d, uint8_t ep, const char *name, uint32_t v)
{
    const zb_target_t t = {.dev = d, .ep = ep};
    const uint32_t x[3] = {v};
    return zb_net_command(&t, name, x, 1);
}

static const char *cmd_group(uint16_t group, const char *name, uint32_t v)
{
    const zb_target_t t = {.group = group};
    const uint32_t x[3] = {v};
    return zb_net_command(&t, name, x, 1);
}

static int power_of(zb_dev_t *d, uint8_t ep)
{
    const cJSON *v = zb_dev_value(d, ep, "Power");
    return cJSON_IsNumber(v) ? (int)v->valuedouble : -1;
}

static int number_of(zb_dev_t *d, const char *name)
{
    const cJSON *v = zb_dev_value(d, 1, name);
    return cJSON_IsNumber(v) ? (int)v->valuedouble : -1;
}

// How many of the last messages have both in them; at: where the newest is.
static int said(const char *topic, const char *part, int *at)
{
    int n = 0;
    for (int i = 23; i >= 0; i--) {
        if (!strncmp(told[i], topic, strlen(topic)) && told[i][strlen(topic)] == ' ' && strstr(told[i], part)) {
            n++;
            if (at) {
                *at = i;
            }
        }
    }
    return n;
}

static void quiet(void)
{
    memset(told, 0, sizeof(told));
    n_told = 0;
}

static void press(int key, bool on)
{
    sim_press(S, key, on);
}

// Pairs one over Bluetooth and hangs it on a key.
static zb_dev_t *a_bulb(uint8_t key, const char *name)
{
    char id[17] = "";
    bulb_t *b = &bulb[n_bulb++];
    cJSON *o = cJSON_Parse("{\"do\":\"pair\"}");
    CHECK(!nb_bridge_lamp(o, id));
    cJSON_Delete(o);
    b->start_ms = 700;
    run(2500);
    o = cJSON_Parse(b == bulb ? "{\"do\":\"keep\",\"way\":0}" : "{\"do\":\"keep\",\"way\":1}");
    CHECK(!nb_bridge_lamp(o, id));
    cJSON_Delete(o);
    b->d = by_text(id);
    CHECK(b->d && b->d->lamp);
    zb_name_set(&b->d->name, name);
    run(1500);
    lamp_light_t is;
    lamp_levels(&is, 254, 217); // as pairing leaves one
    b->cold = is.cold;
    b->warm = is.warm;
    b->key = key;
    hang(b->d, s, key);
    run(4000);
    CHECK(b->d->fed->key == 1 && b->d->fed->state == CI_LIVE && shines(b));
    return b->d;
}

// ---- What it does ------------------------------------------------------------------------

static void the_wall(void)
{
    home();
    // Off: both lamps are off with it, after the key itself, and without a trigger.
    char doc[600];
    snprintf(doc, sizeof(doc), "{\"rules\":[{\"id\":\"r1\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"changes\"}],\"do\":[{\"a\":\"event\",\"name\":\"x\"}]}],\"links\":[]}", ia);
    rules(doc);
    sim_report(A, 0, 0x0006, 0); // so that the trigger knows how it is
    run(500);
    const uint32_t seen = a->heard_ms;
    press(0, false);
    run(2000);
    int key = -1, lamp = -1;
    CHECK(said("Corner", "\"Power\":0", &key) == 1 && said("One", "\"Power\":0", &lamp) == 1 && said("Two", "\"Power\":0", NULL) == 1);
    CHECK(key > lamp && said("Three", "", NULL) == 0);
    CHECK(power_of(a, 1) == 0 && power_of(b, 1) == 0 && power_of(c, 1) == 1);
    CHECK(a->fed->state == CI_DARK && b->fed->state == CI_DARK && c->fed->state == CI_LIVE);
    CHECK(!rules_ran && a->heard_ms == seen);
    CHECK(circuits_dark(a) && !circuits_dark(c) && !circuits_dark(s)); // so nobody asks it for its groups
    cJSON *o = cJSON_CreateObject();
    circuits_json(a, o);
    CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItem(o, "power")), "off");
    cJSON_Delete(o);
    // Said again by the switch: nothing.
    quiet();
    sim_report(S, 0, 0x0006, 0);
    run(2000);
    CHECK(n_told == 1);
    // On: nothing is made up; the lamps say it when they are there.
    quiet();
    press(0, true);
    run(1000);
    CHECK(a->fed->state == CI_WAKING && circuits_dark(a) && !said("One", "", NULL) && said("Corner", "\"Power\":1", NULL) == 1);
    run(6000);
    CHECK(a->fed->state == CI_LIVE && !circuits_dark(a) && power_of(a, 1) == 1 && power_of(b, 1) == 1 && !a->failed && !b->failed);
    CHECK(said("One", "\"Power\":1", NULL) >= 1);
    // Nor does the trigger for the lamp go off now: for it nothing happened.
    CHECK(!rules_ran);
    // It does when the lamp itself is switched.
    CHECK(!cmd(a, 1, "Power", 0));
    run(2000);
    CHECK(rules_ran == 1);
    end();
}

static void one_lamp_alone(void)
{
    home();
    // One of them is switched off by itself: the key stays, the other one, too.
    CHECK(!cmd(a, 1, "Power", 0));
    run(2000);
    CHECK(power_of(a, 1) == 0 && power_of(b, 1) == 1 && S->ep[0].power == 1 && !A->ep[0].power && B->ep[0].power);
    // The key is told to be on, and is: that means all of them.
    CHECK(!cmd(s, 1, "Power", 1));
    run(3000);
    CHECK(A->ep[0].power && power_of(a, 1) == 1);
    // Also over ZbSwitch, which knows that the key is on.
    CHECK(!cmd(a, 1, "Power", 0));
    run(2000);
    cJSON *r = zb_cmnd("ZbSwitch", "{\"Corner\":1}");
    char *t = cJSON_PrintUnformatted(r);
    CHECK(t && !strstr(t, "already"));
    cJSON_free(t);
    cJSON_Delete(r);
    run(3000);
    CHECK(A->ep[0].power);
    // The other key's lamp has nothing to do with it, and is in step.
    r = zb_cmnd("ZbSwitch", "{\"Three\":1}");
    t = cJSON_PrintUnformatted(r);
    CHECK(t && strstr(t, "already"));
    cJSON_free(t);
    cJSON_Delete(r);

    // Off by itself, and in the morning it lights with the others, whatever
    // it does on its own when its power comes back.
    A->stays_off = true;
    CHECK(!cmd(a, 1, "Power", 0));
    run(2000);
    press(0, false);
    run(20000);
    press(0, true);
    run(6000);
    CHECK(A->ep[0].power && B->ep[0].power && power_of(a, 1) == 1);
    end();
}

static void commands_in_the_dark(void)
{
    home();
    press(0, false);
    run(20000);
    // Brightness and white wait, and light nothing.
    CHECK(!cmd(a, 0, "Dimmer", 90) && !cmd(a, 0, "CT", 400) && !cmd(a, 0, "Dimmer", 100));
    run(5000);
    CHECK(!S->ep[0].power && a->fed->held[0] == 100 && a->fed->held[1] == 400 && a->fed->state == CI_DARK);
    cJSON *o = cJSON_CreateObject();
    circuits_json(a, o);
    char *t = cJSON_PrintUnformatted(o);
    CHECK_STR(t, "{\"power\":\"off\",\"held\":{\"Dimmer\":100,\"CT\":400}}");
    cJSON_free(t);
    cJSON_Delete(o);
    // A knob does nothing at all; what doesn't exist says so.
    CHECK(!cmd(a, 0, "DimmerUp", 0) && !cmd(a, 0, "DimmerStop", 0));
    CHECK_STR(cmd(a, 0, "Nonsense", 0), "unknown_command");
    // Off: it is, and says so again for who waits.
    quiet();
    CHECK(!cmd(a, 0, "Power", 0));
    CHECK(said("One", "\"Power\":0", NULL) == 1 && n_told == 1);
    // On: the key goes on, and what waited arrives.
    CHECK(!cmd(a, 0, "Power", 1));
    run(7000);
    CHECK(S->ep[0].power && A->ep[0].power && A->ep[0].level == 100 && A->ep[0].ct == 400 && B->ep[0].level == 200);
    CHECK(a->fed->held[0] < 0 && a->fed->held[1] < 0 && !a->failed);

    // On and off again before it is there: off, and not the next day as well.
    press(0, false);
    run(20000);
    CHECK(!cmd(a, 0, "Power", 1) && !cmd(a, 0, "Power", 0));
    run(8000);
    CHECK(S->ep[0].power && !A->ep[0].power && B->ep[0].power && power_of(a, 1) == 0);
    press(0, false);
    run(20000);
    press(0, true);
    run(8000);
    CHECK(A->ep[0].power && B->ep[0].power);
    // Told to be off while it wakes, but then its power went.
    press(0, false);
    run(20000);
    press(0, true);
    run(500);
    CHECK(!cmd(a, 0, "Power", 0));
    press(0, false);
    run(20000);
    press(0, true);
    run(8000);
    CHECK(A->ep[0].power);
    end();
}

static void ask_it(const char *what, const char *answer)
{
    char payload[120];
    snprintf(payload, sizeof(payload), "{%s}", what);
    cJSON *r = zb_cmnd("ZbSend", payload);
    CHECK_STR(cJSON_GetStringValue(cJSON_GetObjectItem(r, "ZbSend")), answer);
    cJSON_Delete(r);
}

// The Home app and its like ask every lamp how it is when they start.
static void asked_in_the_dark(void)
{
    home();
    zb_dev_t *l = a_bulb(1, "Dining");
    const zb_target_t t = {.dev = a}, k = {.dev = s, .ep = 1};
    static const char *const BOTH[] = {"Dimmer", "Power"}, *const LEVEL[] = {"Dimmer"}, *const NONE[] = {"Power", "Nonsense"};
    // With power it answers itself.
    int asked = A->questions;
    quiet();
    ask_it("\"device\":\"One\",\"cluster\":6,\"read\":0", "Done");
    CHECK(!n_told);
    run(2000);
    CHECK(A->questions == asked + 1 && said("One", "\"Power\":1", NULL) == 1);

    press(0, false);
    run(20000);
    CHECK(a->fed->state == CI_DARK && l->fed->state == CI_DARK && !a->failed);
    // Without: at once, however it is asked, and nothing leaves for it.
    asked = A->questions;
    static const char *const WAYS[] = {
        "\"device\":\"One\",\"cluster\":6,\"read\":0", "\"Device\":\"One\",\"Cluster\":\"0x0006\",\"Read\":[16385,0]",
        "\"Device\":\"One\",\"Read\":{\"Power\":true}", "\"Device\":\"One\",\"Send\":\"0006_00/0000\"",
        "\"Device\":\"Dining\",\"Cluster\":6,\"Read\":0",
    };
    for (size_t i = 0; i < sizeof(WAYS) / sizeof(WAYS[0]); i++) {
        quiet();
        ask_it(WAYS[i], "Done");
        CHECK(n_told == 1 && said(strstr(WAYS[i], "One") ? "One" : "Dining", "\"Power\":0", NULL) == 1);
    }
    quiet();
    CHECK(!zb_net_read(&t, BOTH, 2) && n_told == 1);
    // Nobody knows anything else of it, and what is wrong is said as ever.
    CHECK(!zb_net_read(&t, LEVEL, 1) && n_told == 1);
    ask_it("\"device\":\"One\",\"cluster\":8,\"read\":0", "Done");
    CHECK(n_told == 1);
    CHECK_STR(zb_net_read(&t, NONE, 2), "unknown_attribute");
    run(20000);
    CHECK(n_told == 1 && A->questions == asked && !a->failed && a->fed->state == CI_DARK && !S->ep[0].power && !rules_ran);
    // The key is asked as ever, once for both.
    asked = S->questions;
    CHECK(!zb_net_read(&k, &BOTH[1], 1));
    ask_it("\"device\":\"Corner\",\"cluster\":6,\"read\":0", "Done");
    run(2000);
    CHECK(S->questions == asked + 1 && said("Corner", "\"Power\":0", NULL) >= 1);
    // It wakes: that is for the lamp to answer again.
    press(0, true);
    run(8000);
    asked = A->questions;
    quiet();
    ask_it(WAYS[0], "Done");
    run(2000);
    CHECK(A->questions == asked + 1 && said("One", "\"Power\":1", NULL) == 1);
    // One that wakes and is broken still is at fault.
    press(0, false);
    run(20000);
    A->fed_node = 0;
    A->silent = true;
    press(0, true);
    run(800);
    quiet();
    ask_it(WAYS[0], "Done");
    CHECK(a->fed->state == CI_WAKING && !said("One", "\"Power\":0", NULL));
    run(25000);
    CHECK(a->failed);
    // A switch the bridge doesn't know says nothing of its power, and neither
    // does a key that hasn't spoken since the start.
    A->silent = false;
    cJSON *plain = cJSON_Parse("{\"plain\":true}");
    circuits_set(a, plain, NULL);
    cJSON_Delete(plain);
    run(20000); // what was asked in vain is over
    asked = A->questions;
    ask_it(WAYS[0], "Done");
    run(2000);
    CHECK(A->questions == asked + 1);
    zb_net_restart_radio();
    S->silent = true;
    run(8000);
    CHECK(b->fed->key < 0);
    asked = B->questions;
    ask_it("\"device\":\"Two\",\"cluster\":6,\"read\":0", "Done");
    run(2000);
    CHECK(B->questions == asked + 1);
    end();
}

static void the_key_as_a_lamp(void)
{
    home();
    // Brightness for the key goes to its lamps, and is told under its name
    // once, by whichever is first.
    B->silent = true; // broken
    CHECK(!cmd(s, 1, "Dimmer", 120));
    run(4000);
    CHECK(A->ep[0].level == 120 && C->ep[0].level == 200);
    CHECK(said("Corner", "\"Dimmer\":120", NULL) == 1 && !said("Three", "\"Dimmer\"", NULL));
    run(15000);
    CHECK(b->failed && !a->failed && b->fed->state == CI_LIVE); // a real fault
    B->silent = false;
    sim_report(B, 0, 0x0006, 0);
    run(25000);
    // The same again is told again, for who waits for it.
    quiet();
    CHECK(!cmd(s, 1, "Dimmer", 120));
    run(4000);
    CHECK(said("Corner", "\"Dimmer\":120", NULL) == 1 && B->ep[0].level == 120);
    run(20000);
    // One that is dimmed by itself says nothing about the two.
    quiet();
    CHECK(!cmd(a, 0, "Dimmer", 30));
    run(4000);
    CHECK(!said("Corner", "Dimmer", NULL) && said("One", "\"Dimmer\":30", NULL) >= 1);
    // But when the other one follows, they agree. It rounds a little.
    CHECK(!cmd(b, 0, "Dimmer", 32));
    run(4000);
    CHECK(said("Corner", "\"Dimmer\":32", NULL) == 1);
    // A circuit of one lamp tells whatever that does.
    quiet();
    zb_name_set(&zb_dev_ep(s, 2)->name, "Desk");
    CHECK(!cmd(c, 0, "CT", 333));
    run(4000);
    CHECK(said("Desk", "\"CT\":333", NULL) == 1);
    CHECK(!cmd(s, 2, "CT", 160));
    run(1000);
    CHECK(!cmd(c, 0, "CT", 200)); // and at once, too
    run(4000);
    CHECK(said("Desk", "\"CT\":200", NULL) == 1);
    // On with brightness, from the dark: that comes when the lamp does, and
    // what it lit up with isn't told as the circuit's.
    press(1, false);
    run(20000);
    quiet();
    C->ep[0].level = 254;
    CHECK(!cmd(s, 2, "Power", 1) && !cmd(s, 2, "Dimmer", 60));
    run(8000);
    CHECK(C->ep[0].power && C->ep[0].level == 60 && said("Desk", "\"Power\":1", NULL) >= 1);
    CHECK(said("Desk", "\"Dimmer\"", NULL) == 1 && said("Desk", "\"Dimmer\":60", NULL) == 1);
    end();
}

static void groups(void)
{
    home();
    member[0].id = member[1].id = member[2].id = 7;
    member[0].dev = a;
    member[1].dev = c;
    member[2].dev = s2;
    member[0].ep = member[1].ep = member[2].ep = 1;
    n_member = 3;
    A->ep[0].groups[0] = C->ep[0].groups[0] = S2->ep[0].groups[0] = 7;
    press(0, false);
    run(20000);
    // Brightness waits for the one, and goes to the other.
    sent_groups = 0;
    CHECK(!cmd_group(7, "Dimmer", 77));
    run(3000);
    CHECK(sent_groups && C->ep[0].level == 77 && a->fed->held[0] == 77 && b->fed->held[0] < 0 && !S->ep[0].power);
    // A toggle while another one is on: that goes off, and this stays off.
    CHECK(!cmd_group(7, "Power", 2));
    run(5000);
    CHECK(!S->ep[0].power && a->fed->state == CI_DARK);
    CHECK(!cmd_group(7, "Power", 0));
    run(5000);
    CHECK(!S->ep[0].power);
    // On: its key goes on, and with it everything on the circuit.
    CHECK(!cmd_group(7, "Power", 1));
    run(8000);
    CHECK(S->ep[0].power && A->ep[0].power && A->ep[0].level == 77 && B->ep[0].power);
    end();
}

static void slow_and_broken(void)
{
    home();
    // One that doesn't say that it is there is asked after five seconds.
    A->wakes = 0;
    A->stays_off = true;
    press(0, false);
    run(20000);
    press(0, true);
    run(4000);
    CHECK(a->fed->state == CI_WAKING && b->fed->state == CI_LIVE);
    run(5000);
    CHECK(a->fed->state == CI_LIVE && A->ep[0].power);
    // One that is broken is said to be, and what waits for it stays.
    press(0, false);
    run(20000);
    CHECK(!cmd(a, 0, "Dimmer", 55));
    A->fed_node = 0;
    A->silent = true;
    press(0, true);
    run(4500);
    CHECK(!a->failed); // nobody can know yet
    run(20000);
    CHECK(a->failed && a->fed->state == CI_WAKING && a->fed->held[0] == 55 && !b->failed);
    A->silent = false;
    A->ep[0].power = 1;
    sim_report(A, 0, 0x0006, 0);
    run(4000);
    CHECK(!a->failed && a->fed->state == CI_LIVE && A->ep[0].level == 55);
    // Off while it wakes, and on again at once: nothing is told of the one,
    // and it lights after the other.
    A->fed_node = KEYS;
    A->wakes = 1500;
    press(0, false);
    run(20000);
    quiet();
    press(0, true);
    run(800);
    press(0, false);
    run(300);
    press(0, true);
    run(9000);
    CHECK(A->ep[0].power && B->ep[0].power && a->fed->state == CI_LIVE && b->fed->state == CI_LIVE);
    CHECK(!said("One", "\"Power\":0", NULL));
    end();
}

static void who_speaks_has_power(void)
{
    home();
    // It was put on another key, and nobody told the bridge.
    A->fed_node = 0;
    press(0, false);
    run(2000);
    CHECK(a->fed->state == CI_DARK);
    run(10000);
    const int asked = S->questions;
    sim_report(A, 0, 0x0006, 0);
    run(3000);
    CHECK(a->fed->state == CI_LIVE && S->questions == asked + 1 && power_of(a, 1) == 1 && b->fed->state == CI_DARK);
    // It doesn't go back and forth.
    for (int i = 0; i < 5; i++) {
        sim_report(A, 0, 0x0006, 0);
        run(10000);
        CHECK(a->fed->state == CI_LIVE && power_of(a, 1) == 1);
    }
    CHECK(S->questions == asked + 1 && !cmd(a, 0, "Power", 0));
    run(2000);
    CHECK(!A->ep[0].power && !S->ep[0].power);

    // The key's "on" got lost: the lamp's word brings it out.
    B->fed_node = KEYS;
    S->ep[0].power = 1; // without saying so
    B->silent = false;
    B->ep[0].power = 1;
    sim_report(B, 0, 0x0006, 0);
    run(10000);
    CHECK(b->fed->state == CI_LIVE && b->fed->key == 1 && power_of(s, 1) == 1 && B->ep[0].power);
    end();
}

// Its light is behind a door that Zigbee doesn't pass, and its router says what
// it says: that is a sign of power like any other.
static void heard_by_the_router(void)
{
    static const uint8_t BY[8] = {9, 8, 7, 6, 5, 4, 3, 2}, ON[] = {0x18, 77, 0x0A, 0x00, 0x00, 0x10, 0x01};
    home();
    CHECK(zb_dev_way(a, BY));
    a->way->lost = true;
    A->fed_node = 0;
    A->silent = true;
    press(0, false);
    run(12000);
    CHECK(a->fed->state == CI_DARK && power_of(a, 1) == 0);
    zb_relay_heard_t h = {.by = BY, .node = a->node, .profile = 0x0104, .cluster = 0x0006, .ep = 1, .len = sizeof(ON), .data = ON};
    memcpy(h.ieee, a->ieee, 8);
    // From a router nobody chose it is nothing.
    const uint8_t other[8] = {1};
    h.by = other;
    zb_net_relay_heard(&h);
    run(3000);
    CHECK(a->fed->state == CI_DARK && power_of(a, 1) == 0);
    h.by = BY;
    zb_net_relay_heard(&h);
    CHECK(power_of(a, 1) == 1);
    run(3000);
    CHECK(a->fed->state != CI_DARK && b->fed->state == CI_DARK);
    CHECK(zb_dev_way(a, NULL));
    end();
}

// What is stored may be from before the bridge was off.
static void after_a_start(void)
{
    home();
    press(0, false);
    run(20000);
    // Somebody switches it on while the radio starts anew, and it was asked
    // to be off alone.
    zb_net_restart_radio();
    run(100);
    CHECK(a->fed->key < 0 && a->fed->state == CI_LIVE);
    S->ep[0].power = 1;
    A->silent = B->silent = false;
    A->ep[0].power = B->ep[0].power = 1;
    S->silent = true; // and the first questions get lost
    run(8000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && a->fed->key < 0);
    CHECK(!cmd(a, 0, "Power", 0)); // as a trigger for a start does
    run(3000);
    CHECK(!A->ep[0].power && B->ep[0].power);
    S->silent = false;
    run(40000);
    // Its first word sets the state and lights nothing.
    CHECK(a->fed->key == 1 && a->fed->state == CI_LIVE && !A->ep[0].power && power_of(a, 1) == 0);
    // The other way round: it went off meanwhile.
    zb_net_restart_radio();
    run(100);
    S->ep[0].power = 0;
    A->silent = B->silent = true;
    run(30000);
    CHECK(a->fed->state == CI_DARK && power_of(b, 1) == 0);
    end();
}

static void links(void)
{
    home();
    char doc[600];
    snprintf(doc, sizeof(doc), "{\"rules\":[],\"links\":[{\"id\":\"l1\",\"members\":[{\"dev\":\"%s\",\"ep\":1},{\"dev\":\"%s\",\"ep\":1}]}]}", ia, i2);
    S2->ep[0].power = 1;
    values_now();
    rules(doc);
    // The wall cuts the lamp off: the other switch goes off with it.
    press(0, false);
    run(3000);
    CHECK(!S2->ep[0].power);
    // One press there brings the light back, through the lamp's own key.
    run(20000);
    sim_press(S2, 0, true);
    run(8000);
    CHECK(S->ep[0].power && A->ep[0].power && S2->ep[0].power);
    // Whenever the wall is switched off after that, it stays off.
    static const uint32_t WHEN[] = {100, 700, 1500, 2100, 2600, 5000, 12000, 19000};
    for (size_t i = 0; i < sizeof(WHEN) / sizeof(WHEN[0]); i++) {
        press(0, false);
        run(30000);
        CHECK(!S->ep[0].power && !S2->ep[0].power);
        sim_press(S2, 0, true);
        run(WHEN[i]);
        press(0, false);
        run(45000);
        CHECK(!S->ep[0].power && !S2->ep[0].power && a->fed->state == CI_DARK);
    }
    end();
}

// A trigger for the key that does something to a lamp on it meets the lamp as it
// is from then on.
static void because_of_the_key(void)
{
    home();
    char doc[900];
    snprintf(doc, sizeof(doc),
             "{\"rules\":["
             "{\"id\":\"r1\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"=\",\"v\":1}],\"do\":["
             "{\"a\":\"set\",\"dev\":\"%s\",\"ep\":1,\"cmd\":\"Power\",\"v\":[0]},"
             "{\"a\":\"set\",\"dev\":\"%s\",\"ep\":1,\"cmd\":\"Dimmer\",\"v\":[42]}]}"
             "],\"links\":[]}", is, ia, ib);
    rules(doc);
    press(0, false);
    run(20000);
    press(0, true);
    run(9000);
    CHECK(rules_ran == 1 && S->ep[0].power && !A->ep[0].power && B->ep[0].power && B->ep[0].level == 42);
    // "Stays on": switched off at the wall, it lights again.
    snprintf(doc, sizeof(doc),
             "{\"rules\":["
             "{\"id\":\"r1\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"=\",\"v\":0}],\"do\":["
             "{\"a\":\"set\",\"dev\":\"%s\",\"ep\":1,\"cmd\":\"Power\",\"v\":[1]}]}"
             "],\"links\":[]}", is, ia);
    rules(doc);
    press(0, false);
    run(9000);
    CHECK(S->ep[0].power && A->ep[0].power && a->fed->state == CI_LIVE);
    end();
}

// Two triggers that undo each other through a circuit come to rest.
static void round_and_round(void)
{
    home();
    char doc[1200];
    snprintf(doc, sizeof(doc),
             "{\"rules\":["
             "{\"id\":\"r1\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"=\",\"v\":1,\"each\":true}],\"do\":[{\"a\":\"set\",\"dev\":\"%s\",\"ep\":1,\"cmd\":\"Power\",\"v\":[0]}]},"
             "{\"id\":\"r2\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"=\",\"v\":0}],\"do\":[{\"a\":\"set\",\"dev\":\"%s\",\"ep\":1,\"cmd\":\"Power\",\"v\":[1]}]}"
             "],\"links\":[]}", ia, is, is, ia);
    rules(doc);
    press(0, false);
    run(120000);
    const int ran = rules_ran;
    CHECK(ran > 2 && ran < 40);
    run(50000);
    CHECK(rules_ran == ran);
    end();
}

static void the_switch_is_gone(void)
{
    home();
    // Asked anew it forgets its endpoints for a while; its lamps stay its own.
    press(0, false);
    run(20000);
    zb_net_interview(s);
    run(12000);
    CHECK(s->ready && a->fed && !memcmp(a->fed->dev, s->ieee, 8));
    run(15000);
    CHECK(a->fed->key == 0 && a->fed->state == CI_DARK);
    press(0, true);
    run(6000);
    CHECK(a->fed->state == CI_LIVE && !a->failed);
    // Removed: the lamps are as any other, and when it is paired again they
    // hang on it as before.
    press(0, false);
    run(20000);
    zb_net_remove(s);
    run(500);
    CHECK(a->fed && a->fed->state == CI_LIVE && a->fed->key < 0);
    CHECK(!cmd(a, 0, "Power", 1));
    run(15000);
    CHECK(a->failed);
    s = join(S, "Plate");
    run(5000);
    CHECK(a->fed->state == CI_DARK && a->fed->key == 0);
    end();
}

static void setting_it(void)
{
    home();
    char json[80];
    body(a, "{\"fed\":null}", "");
    CHECK(!a->fed);
    CHECK(power_of(a, 1) == 1);
    snprintf(json, sizeof(json), "{\"fed\":{\"dev\":\"%s\",\"ep\":1}}", ia);
    body(a, json, "fed");       // itself
    body(b, json, "");          // another lamp, for all it knows
    body(a, "{\"fed\":{\"plain\":true}}", "fed"); // which feeds something now
    body(b, "{\"fed\":{\"plain\":true}}", "");
    CHECK(b->fed && !b->fed->ep);
    body(a, "{\"fed\":{\"plain\":true}}", "");
    snprintf(json, sizeof(json), "{\"fed\":{\"dev\":\"%s\",\"ep\":3}}", is);
    body(a, json, "fed");       // no such key
    snprintf(json, sizeof(json), "{\"fed\":{\"dev\":\"%s\",\"ep\":1}}", ib);
    body(a, json, "fed");       // hangs somewhere itself
    body(s, "{\"fed\":{\"plain\":true}}", "fed"); // the switch of the third lamp
    body(a, "{\"fed\":{\"dev\":\"0011223344556677\",\"ep\":1}}", "fed");
    body(a, "{\"fed\":7}", "fed");
    body(a, "{\"fed\":{}}", "fed");
    body(s, "{\"others\":[1,1,2,999,-4,\"x\"]}", "");
    CHECK(s->others[0] == 1 && s->others[1] == 2 && !s->others[2]);
    body(s, "{\"others\":1}", "fed");
    // Through the file and back.
    cJSON *o = zb_dev_json(c, false);
    zb_dev_t *d = zb_dev_from_json(o);
    CHECK(d && d->fed && d->fed->ep == 2 && !memcmp(d->fed->dev, s->ieee, 8) && d->fed->key < 0 && d->fed->state == CI_LIVE);
    zb_dev_free(d);
    cJSON_Delete(o);
    o = zb_dev_json(b, false);
    d = zb_dev_from_json(o);
    CHECK(d && d->fed && !d->fed->ep);
    zb_dev_free(d);
    cJSON_Delete(o);
    o = zb_dev_json(s, false);
    d = zb_dev_from_json(o);
    CHECK(d && !d->fed && d->others[0] == 1 && d->others[1] == 2);
    zb_dev_free(d);
    cJSON_Delete(o);
    // Behind a switch the bridge doesn't know it is as any other.
    B->silent = true;
    CHECK(!cmd(b, 0, "Power", 0));
    run(15000);
    CHECK(b->failed);
    end();
}

// Lamps that only listen. They hang on the first key beside two of Zigbee's.
static void bluetooth(void)
{
    home();
    zb_dev_t *l = a_bulb(1, "Dining");
    bulb_t *L = &bulb[0];
    char id[17], doc[500];
    zb_ieee_text(id, l->ieee);
    CHECK(lamps_start());
    snprintf(doc, sizeof(doc), "{\"rules\":[{\"id\":\"r\",\"when\":[{\"t\":\"value\",\"dev\":\"%s\",\"ep\":1,\"attr\":\"Power\",\"op\":\"=\",\"v\":0}],\"do\":[{\"a\":\"wait\",\"s\":1}]}],\"links\":[]}", id);
    rules(doc);

    // Off at the wall: told after the key, once, and nobody switched it.
    CHECK(!cmd(l, 0, "Dimmer", 120) && !cmd(l, 0, "CT", 300));
    run(3000);
    CHECK(shines(L));
    quiet();
    sent = 0;
    press(0, false);
    run(10000);
    int key = -1, lamp = -1;
    CHECK(l->fed->state == CI_DARK && power_of(l, 1) == 0 && !sent && !rules_ran);
    CHECK(said("Dining", "\"Power\":0", &lamp) == 1 && said("Corner", "\"Power\":0", &key) == 1 && lamp < key);

    // In the dark: what it is told waits, and so does the air.
    CHECK(!cmd(l, 0, "Dimmer", 80) && !cmd(l, 0, "CT", 200) && !cmd(l, 0, "DimmerUp", 0) && !cmd(l, 0, "Power", 0));
    run(3000);
    CHECK(!sent && l->fed->held[0] == 80 && l->fed->held[1] == 200 && !S->ep[0].power && power_of(l, 1) == 0);
    CHECK(!strcmp(cmd(l, 0, "Hue", 1) ? "" : "none", "none"));

    // Switched on, its key goes on, and then it is as it was to be.
    CHECK(!cmd(l, 0, "Power", 1));
    run(1000);
    CHECK(S->ep[0].power && l->fed->state == CI_WAKING && !sent);
    run(4000);
    CHECK(l->fed->state == CI_LIVE && power_of(l, 1) == 1 && shines(L) && l->fed->held[0] < 0 && number_of(l, "Dimmer") == 80 && number_of(l, "CT") == 200);
    CHECK(said("Dining", "\"Power\":1", NULL) >= 1);
    run(6000);
    CHECK(sent == 4 && shines(L)); // on and its levels, twice
    run(20000);
    CHECK(sent == 4 && !l->failed && !rules_ran);

    // At the wall, with nothing that waits: it has forgotten, the bridge hasn't.
    press(0, false);
    run(9000);
    press(0, true);
    run(6000);
    CHECK(shines(L) && number_of(l, "Dimmer") == 80);
    // One that takes long gets it the second time.
    L->start_ms = 5000;
    press(0, false);
    run(9000);
    press(0, true);
    run(4500);
    CHECK(!shines(L));
    run(4000);
    CHECK(shines(L));
    L->start_ms = 700;

    // Off and on again at once: nothing waits from the time between.
    press(0, false);
    run(300);
    press(0, true);
    run(200);
    press(0, false);
    run(300);
    press(0, true);
    run(9000);
    CHECK(shines(L) && power_of(l, 1) == 1 && a->fed->state == CI_LIVE);

    // What was on its way when the power went isn't sent into the dark, nor
    // told after it.
    press(0, false);
    for (int i = 0; i < 2000 && l->fed->state != CI_DARK; i++) {
        CHECK(!cmd(l, 0, "Power", 1));
        quiet();
        turn();
    }
    sent = 0;
    run(9000);
    CHECK(!sent && power_of(l, 1) == 0 && !said("Dining", "\"Power\":1", NULL));
    CHECK(!cmd(l, 0, "Dimmer", 80));
    press(0, true);
    run(9000);
    CHECK(shines(L));

    // To be off when it wakes; and off alone, while the key stays on.
    press(0, false);
    run(9000);
    CHECK(!cmd(l, 0, "Dimmer", 33));
    press(0, true);
    run(500);
    CHECK(l->fed->state == CI_WAKING && !cmd(l, 0, "Power", 0));
    run(9000);
    CHECK(!L->on && power_of(l, 1) == 0 && S->ep[0].power && l->fed->held[0] < 0 && A->ep[0].power && number_of(l, "Dimmer") == 80);
    rules_ran = 0;
    CHECK(!cmd(s, 1, "Power", 1)); // the key again: all of it
    run(4000);
    CHECK(shines(L) && L->on);
    CHECK(!cmd(l, 0, "Power", 0));
    run(3000);
    CHECK(!L->on && S->ep[0].power && A->ep[0].power && rules_ran == 1);
    CHECK(!cmd(l, 0, "Power", 1));
    run(3000);

    // The circuit's brightness and white, as far as this lamp goes.
    quiet();
    CHECK(!cmd(s, 1, "Dimmer", 150) && !cmd(s, 1, "CT", 450));
    run(6000);
    CHECK(shines(L) && number_of(l, "Dimmer") == 150 && number_of(l, "CT") == LAMP_CT_MAX && A->ep[0].level == 150);
    CHECK(said("Corner", "\"Dimmer\":150", NULL) == 1 && said("Corner", "\"CT\":", NULL) >= 1);

    // Its app: heard in the dark by the bridge, but not by the lamp.
    lamp_sender_t app = L->me;
    app.id ^= 0x2340;
    cJSON *follow = cJSON_CreateObject();
    char none[17];
    cJSON_AddStringToObject(follow, "do", "follow");
    cJSON_AddStringToObject(follow, "id", id);
    CHECK(!nb_bridge_lamp(follow, none));
    cJSON_Delete(follow);
    // What the bridge sends comes back a while later, when something newer
    // waits. It is neither news nor somebody to follow.
    lamp_light_t old = {.op = LAMP_LEVELS};
    lamp_levels(&old, 200, 300);
    CHECK(!cmd(l, 0, "Dimmer", 200));
    run(200);
    CHECK(!cmd(l, 0, "Dimmer", 60));
    lamp_sender_t self = L->me;
    lamps_on_heard(&self, &old, -40);
    run(3000);
    CHECK(shines(L) && number_of(l, "Dimmer") == 60 && !lamps_follows(l));
    lamps_on_heard(&app, &(lamp_light_t){.op = LAMP_ON}, -40);
    run(1000);
    CHECK(lamps_follows(l) == 1);
    press(0, false);
    run(9000);
    quiet();
    sent = 0;
    lamps_on_heard(&app, &(lamp_light_t){.op = LAMP_ON}, -40);
    run(3000);
    CHECK(power_of(l, 1) == 0 && l->fed->state == CI_DARK && !said("Dining", "Power", NULL) && !sent);
    // While it starts that person knows better.
    press(0, true);
    run(500);
    app.tx++;
    lamps_on_heard(&app, &(lamp_light_t){.op = LAMP_OFF}, -40);
    run(9000);
    CHECK(power_of(l, 1) == 0 && l->fed->state == CI_LIVE && !sent);
    CHECK(!cmd(l, 0, "Power", 1));
    run(2000);

    // Bluetooth is switched off: it goes with its key all the same.
    ble_off = true;
    press(0, false);
    run(9000);
    CHECK(power_of(l, 1) == 0);
    sent = 0;
    CHECK(!cmd(l, 0, "Power", 1));
    run(9000);
    CHECK(S->ep[0].power && power_of(l, 1) == 1 && l->fed->state == CI_LIVE && !sent);
    CHECK_STR(cmd(l, 0, "Power", 0), "bluetooth_off");
    ble_off = false;
    run(3000);
    CHECK(!sent);

    // The radio is away: as a lamp without a circuit, also one that was dark.
    press(0, false);
    run(9000);
    ncp.silent = true;
    zb_net_restart_radio();
    run(2000);
    CHECK(l->fed->state == CI_LIVE && l->fed->key < 0);
    end();

    // A lamp with a source goes through the file; what isn't a lamp has none.
    home();
    l = a_bulb(2, "Dining");
    cJSON *o = zb_dev_json(l, true);
    zb_dev_t *d = zb_dev_from_json(o);
    CHECK(d && d->ble && d->lamp && d->fed && d->fed->ep == 2 && d->fed->key < 0);
    snprintf(doc, sizeof(doc), "{\"fed\":{\"dev\":\"%s\",\"ep\":1}}", is);
    body(d, doc, "");
    cJSON_Delete(d->lamp);
    d->lamp = NULL;
    body(d, doc, "fed"); // a sensor, or a lamp on the network
    zb_dev_free(d);
    cJSON_Delete(o);
    zb_ieee_text(id, l->ieee);
    snprintf(doc, sizeof(doc), "{\"fed\":{\"dev\":\"%s\",\"ep\":1}}", id);
    body(a, doc, "fed"); // nothing hangs on a lamp of Bluetooth's
    body(l, "{\"others\":[1]}", "fed");
    // In a link with another switch: that goes off with it, and stays off.
    snprintf(doc, sizeof(doc), "{\"rules\":[],\"links\":[{\"id\":\"l\",\"on\":true,\"members\":[{\"dev\":\"%s\",\"ep\":1},{\"dev\":\"%s\",\"ep\":1}]}]}", id, i2);
    rules(doc);
    CHECK(!cmd(l, 0, "Power", 0));
    run(3000);
    CHECK(!cmd(l, 0, "Power", 1));
    run(3000);
    CHECK(S2->ep[0].power && shines(&bulb[0]));
    press(1, false);
    run(9000);
    CHECK(!S2->ep[0].power && !S->ep[1].power);
    sim_press(S2, 0, true);
    run(15000);
    CHECK(S2->ep[0].power && S->ep[1].power && shines(&bulb[0]) && bulb[0].on);
    // Beside a lamp of Zigbee's that is dark by itself, a white it can't do is
    // told as what it made of it.
    CHECK(!cmd(c, 0, "Power", 0));
    run(3000);
    c->failed = true; // and says nothing
    C->silent = true;
    CHECK(!cmd(s, 2, "CT", 230));
    run(25000);
    quiet();
    CHECK(!cmd(s, 2, "CT", 480));
    run(3000);
    CHECK(said("Plate", "\"CT\":370", NULL) == 1);
    body(l, "{\"fed\":null}", "");
    CHECK(!l->fed);
    end();
}

// Presses and commands of all kinds, close together. Afterwards the bridge
// knows how it is, and nothing is lit that hangs on a key that is off.
static void whatever(unsigned seed)
{
    srand(seed);
    home();
    member[0].id = member[1].id = 7;
    member[0].dev = a;
    member[1].dev = c;
    member[0].ep = member[1].ep = 1;
    n_member = 2;
    A->ep[0].groups[0] = C->ep[0].groups[0] = 7;
    if (seed % 2) {
        a_bulb(1, "Dining");
        a_bulb(2, "Desk");
    }
    static const char *const NAMES[] = {"Power", "Power", "Power", "Dimmer", "CT", "DimmerUp"};
    for (int round = 0; round < 12; round++) {
        A->stays_off = rand() % 2;
        A->wakes = (uint16_t)(rand() % 4 * 900);
        B->wakes = (uint16_t)(200 + rand() % 3000);
        bulb[0].start_ms = (uint32_t)rand() % 5500;
        bulb[1].was_off = rand() % 2;
        for (int i = rand() % 12; i >= 0; i--) {
            zb_dev_t *const to[] = {a, b, c, s, s, bulb[0].d, bulb[1].d};
            const int k = rand() % (n_bulb ? 7 : 5), w = rand() % 6;
            const uint32_t v = w < 3 ? (uint32_t)rand() % 3 : 153 + (uint32_t)rand() % 100;
            switch (rand() % 4) {
            case 0:
                press(rand() % 2, rand() % 2);
                break;
            case 1:
                cmd_group(7, NAMES[w], v);
                break;
            default:
                cmd(to[k], k == 3 || k == 4 ? (uint8_t)(k - 2) : 0, NAMES[w], v);
                break;
            }
            run((uint32_t)rand() % 4 ? (uint32_t)rand() % 700 : (uint32_t)rand() % 9000);
        }
        run(30000);
        for (int i = 0; i < n_bulb; i++) {
            const zb_fed_t *f = bulb[i].d->fed;
            CHECK(shines(&bulb[i]) && f->state == (S->ep[i].power ? CI_LIVE : CI_DARK) && !bulb[i].d->failed);
            CHECK(f->state == CI_DARK || (f->held[0] < 0 && f->held[1] < 0));
        }
        for (int i = 0; i < 3; i++) {
            zb_dev_t *const l = (zb_dev_t *[]){a, b, c}[i];
            const sim_t *const L = (sim_t *[]){A, B, C}[i];
            const int e = i == 2;
            CHECK(l->fed->key == S->ep[e].power && l->fed->state == (S->ep[e].power ? CI_LIVE : CI_DARK));
            CHECK(L->silent == !S->ep[e].power);
            CHECK(power_of(l, 1) == (L->silent ? 0 : L->ep[0].power));
            CHECK(L->silent || !l->failed);
            CHECK(L->silent || (l->fed->held[0] < 0 && l->fed->held[1] < 0));
        }
        if (failed) {
            printf("seed %u, round %d\n", seed, round);
            break;
        }
    }
    end();
}

int main(int argc, char **argv)
{
    bulbs_gone(); // sets their clock
    if (argc > 1) {
        ncp_verbose = argc > 2;
        whatever((unsigned)atoi(argv[1]));
        return report("test_circuits");
    }
    the_wall();
    one_lamp_alone();
    commands_in_the_dark();
    asked_in_the_dark();
    the_key_as_a_lamp();
    groups();
    slow_and_broken();
    who_speaks_has_power();
    heard_by_the_router();
    after_a_start();
    links();
    because_of_the_key();
    round_and_round();
    the_switch_is_gone();
    setting_it();
    bluetooth();
    for (unsigned i = 1; i <= 60 && !failed; i++) {
        whatever(i);
    }
    return report("test_circuits");
}
