// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bluetooth lamps of the LampSmart Pro family. A lamp is a device with the
// clusters of a Zigbee lamp, kept among the sensors, so names, triggers,
// links, MQTT and the page treat it as one. It never answers: its values are
// what was last sent to it, or heard from an app or remote it is told to
// follow.
//
// One advertisement is on the air at a time. The bridge's task starts and
// ends it from its tick, so nothing waits.

#include "nb_bridge_i.h"
#ifdef USE_BLUETOOTH_LAMPS

#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "nb_ble.h"

#define LAMPS_MAX 16
#define FOLLOW_MAX 4
// As LampSmartBridge32 does it, tried on a lamp: a command stays on the air
// for AIR_MS, and the lamp then needs a while before the next.
#define AIR_MS 400
#define REST_MS 750
#define PAIR_MS 40000
#define PAIR_AIR_MS 250
#define PAIR_REST_MS 100
#define DARK_MS 1500            // between off and on, to be seen
#define HEAR_MS 30000
#define HEAR_RSSI (-75)         // not the neighbours' phone
#define COPY_MS 2500            // the same command, sent many times
#define DIM_MIN 3
#define STEP 25                 // a tenth, as Tasmota's DimmerUp

static const char *TAG = "lamps";

typedef struct {
    zb_dev_t *d;
    lamp_sender_t me, follow[FOLLOW_MAX];
    uint8_t n_follow;
    bool power, levels;         // to be sent
    bool tell;                  // it changed
    uint32_t rest_ms;
} lamp_t;

typedef struct {
    lamp_sender_t from;
    lamp_light_t light;
    int8_t rssi;
} said_t;

static struct {
    lamp_t lamp[LAMPS_MAX];
    int n, next;
    QueueHandle_t q;
    bool air;
    uint32_t air_ms, rest_ms;   // when it ends, when the next may go
    // Adding one: who the bridge is to it, and what is going on.
    lamp_sender_t me;
    enum { IDLE, PAIRING, DARK, LIT } step;
    uint32_t step_ms;
    zb_dev_t *hear;             // learns whom to follow until hear_ms
    uint32_t hear_ms;
} s;

// A time is looked at while it is to come, by lamps_tick() below. Left alone
// for 24.9 days after that, it would seem to be to come again.
static bool past(uint32_t t)
{
    return (int32_t)(bridge_ms() - t) >= 0;
}

static lamp_t *lamp_of(const zb_dev_t *d)
{
    for (int i = 0; i < s.n; i++) {
        if (s.lamp[i].d == d) {
            return &s.lamp[i];
        }
    }
    return NULL;
}

// ---- What is stored: {"by":[kind,index,id],"follow":[[…],…]} ---------------------------

static cJSON *sender_json(const lamp_sender_t *f)
{
    const double v[3] = {f->kind, f->index, f->id};
    return cJSON_CreateDoubleArray(v, 3);
}

static bool sender_get(const cJSON *a, lamp_sender_t *f)
{
    const cJSON *k = cJSON_GetArrayItem(a, 0), *i = cJSON_GetArrayItem(a, 1), *id = cJSON_GetArrayItem(a, 2);
    if (!cJSON_IsNumber(k) || !cJSON_IsNumber(i) || !cJSON_IsNumber(id) || k->valueint < 0 || k->valueint >= LAMP_KINDS) {
        return false;
    }
    *f = (lamp_sender_t){.kind = (uint8_t)k->valueint, .index = (uint8_t)i->valueint, .id = (uint32_t)id->valuedouble};
    return true;
}

static void keep(lamp_t *l)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddItemToObject(o, "by", sender_json(&l->me));
    cJSON *a = cJSON_AddArrayToObject(o, "follow");
    for (int i = 0; i < l->n_follow; i++) {
        cJSON_AddItemToArray(a, sender_json(&l->follow[i]));
    }
    cJSON_Delete(l->d->lamp);
    l->d->lamp = o;
}

bool lamps_add(zb_dev_t *d)
{
    lamp_t *l = &s.lamp[s.n];
    const cJSON *f;
    if (s.n == LAMPS_MAX) {
        return false;
    }
    *l = (lamp_t){.d = d, .rest_ms = bridge_ms()};
    if (!sender_get(cJSON_GetObjectItemCaseSensitive(d->lamp, "by"), &l->me)) {
        return false;
    }
    cJSON_ArrayForEach(f, cJSON_GetObjectItemCaseSensitive(d->lamp, "follow"))
    {
        l->n_follow += l->n_follow < FOLLOW_MAX && sender_get(f, &l->follow[l->n_follow]);
    }
    l->me.tx = (uint8_t)(esp_random() % 125);
    s.n++;
    return true;
}

void lamps_remove(const zb_dev_t *d)
{
    lamp_t *l = lamp_of(d);
    if (l) {
        *l = s.lamp[--s.n];
        s.hear = s.hear == d ? NULL : s.hear;
    }
}

// ---- Its state ----------------------------------------------------------------------------

static int now(const lamp_t *l, const char *name, int none)
{
    const cJSON *v = zb_dev_value(l->d, 1, name);
    return cJSON_IsNumber(v) ? v->valueint : none;
}

static void set(lamp_t *l, int power, int dimmer, int ct)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "Power", power);
    cJSON_AddNumberToObject(o, "Dimmer", dimmer);
    cJSON_AddNumberToObject(o, "CT", ct);
    zb_dev_keep(l->d, 1, o);
    cJSON_Delete(o);
    l->tell = true;
}

// What a Zigbee lamp does with it: brightness turns it on, warmth and steps
// don't.
const char *lamps_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n)
{
    lamp_t *l = lamp_of(d);
    if (!l) {
        return "receive_only";
    }
    if (!nb_ble_ready()) {
        return "bluetooth_off"; // and its state stays what it was
    }
    const int was = now(l, "Power", 0), x = n > 0 ? (int)(v[0] & 0xFFFF) : 0;
    int on = was, dim = now(l, "Dimmer", 254), ct = now(l, "CT", 217), step = 0;
    if (!strcasecmp(cmd, "Power")) {
        if (x > 2) {
            return "value";
        }
        on = x == 2 ? !was : x;
        l->power = true;
    } else if (!strcasecmp(cmd, "Dimmer")) {
        on = x > 0;
        dim = x ? x : dim;
        l->levels |= on;
    } else if (!strcasecmp(cmd, "CT")) {
        ct = x;
        l->levels = true; // of one that is off, once it is on
    } else if (!strcasecmp(cmd, "DimmerUp")) {
        on = 1;
        step = STEP;
    } else if (!strcasecmp(cmd, "DimmerDown")) {
        step = -STEP;
    } else if (!strcasecmp(cmd, "DimmerStep")) {
        step = x ? -STEP : STEP;
    } else if (!strcasecmp(cmd, "DimmerStepUp")) {
        step = x;
    } else if (!strcasecmp(cmd, "DimmerStepDown")) {
        step = -x;
    } else {
        return "unknown_command";
    }
    if (step && on) {
        dim += step;
        l->levels = true;
    }
    dim = dim < DIM_MIN ? DIM_MIN : dim > 254 ? 254 : dim;
    ct = ct < LAMP_CT_MIN ? LAMP_CT_MIN : ct > LAMP_CT_MAX ? LAMP_CT_MAX : ct;
    l->power |= on != was;
    set(l, on, dim, ct);
    return NULL;
}

void lamps_cut(const zb_dev_t *d)
{
    lamp_t *l = lamp_of(d);
    if (l) {
        l->power = l->levels = l->tell = false;
    }
}

void lamps_again(const zb_dev_t *d)
{
    lamp_t *l = lamp_of(d);
    if (l) {
        l->power = l->levels = true;
    }
}

// tele/<bridge>/<lamp>/SENSOR, as the sensors have it.
static void tell(lamp_t *l)
{
    l->tell = false;
    zb_dev_t *d = l->d;
    cJSON *v = cJSON_Duplicate(d->ep[0].values, true);
    bridge_values(d, 1, v, false);
    sensors_message(d, 1, v);
    cJSON_Delete(v);
}

// ---- What an app or a remote says ------------------------------------------------------------

// On Bluetooth's task.
void lamps_on_heard(const lamp_sender_t *from, const lamp_light_t *light, int8_t rssi)
{
    static said_t last;
    static uint32_t at;
    const bool copy = lamp_same(from, &last.from) && from->tx == last.from.tx && light->op == last.light.op &&
                      bridge_ms() - at < COPY_MS;
    if (!copy && light->op != LAMP_NONE && light->op != LAMP_PAIR) {
        last = (said_t){*from, *light, rssi};
        xQueueSend(s.q, &last, 0);
    }
    at = bridge_ms();
}

// What the bridge sends is passed on by somebody, most likely the lamp, and
// comes back up to a second later. It is no news, and by then something newer
// may be waiting to be sent.
static bool ours(const lamp_sender_t *from)
{
    for (int i = 0; i < s.n; i++) {
        if (lamp_same(from, &s.lamp[i].me)) {
            return true;
        }
    }
    return false;
}

static void heard(const said_t *a)
{
    bool known = false;
    if (ours(&a->from)) {
        return;
    }
    for (int i = 0; i < s.n; i++) {
        lamp_t *l = &s.lamp[i];
        bool for_it = false;
        for (int k = 0; k < l->n_follow; k++) {
            for_it |= lamp_same(&a->from, &l->follow[k]);
        }
        if (l->d == s.hear && !for_it && a->rssi >= HEAR_RSSI && l->n_follow < FOLLOW_MAX) {
            l->follow[l->n_follow++] = a->from;
            keep(l);
            bridge_touch(l->d);
            ESP_LOGI(TAG, "%s follows one more sender", l->d->name);
            for_it = true;
        }
        if (for_it) {
            known = true;
            if (!circuits_hears(l->d)) {
                continue;
            }
            uint8_t dim = (uint8_t)now(l, "Dimmer", 254);
            uint16_t ct = (uint16_t)now(l, "CT", 217);
            const bool on = a->light.op != LAMP_OFF && (a->light.op != LAMP_LEVELS || a->light.cold || a->light.warm);
            if (a->light.op == LAMP_LEVELS && on) {
                lamp_from_levels(&a->light, &dim, &ct);
            } else if (a->light.op == LAMP_NIGHT) {
                dim = 25;
            }
            // It overtook what was still waiting here.
            l->power = l->levels = false;
            set(l, on, dim, ct);
        }
    }
    s.hear = known ? NULL : s.hear;
}

// ---- Sending ---------------------------------------------------------------------------------

static void put(lamp_sender_t *from, const lamp_light_t *light, uint32_t air, uint32_t rest)
{
    uint8_t adv[LAMP_ADV_MAX];
    from->tx = (uint8_t)((from->tx + 1) % 125);
    const size_t n = lamp_encode(adv, from, light);
    if (!n || !nb_ble_send(adv, n)) {
        ESP_LOGW(TAG, "A command wasn't sent");
        air = 0;
    }
    s.air = air > 0;
    s.air_ms = bridge_ms() + air;
    s.rest_ms = s.air_ms + rest;
}

// One step of adding a lamp; true while that has the air.
static bool adding(void)
{
    if (s.step == IDLE || !past(s.rest_ms)) {
        return s.step != IDLE;
    }
    if (s.step == PAIRING) {
        if (past(s.step_ms)) {
            s.step = IDLE;
            return false;
        }
        s.me.kind = (uint8_t)((s.me.kind + 1) % LAMP_KINDS);
        put(&s.me, &(lamp_light_t){.op = LAMP_PAIR}, PAIR_AIR_MS, PAIR_REST_MS);
    } else {
        put(&s.me, &(lamp_light_t){.op = s.step == DARK ? LAMP_OFF : LAMP_ON}, AIR_MS, s.step == DARK ? DARK_MS : REST_MS);
        s.step = s.step == DARK ? LIT : IDLE;
    }
    return true;
}

void lamps_tick(void)
{
    said_t a;
    while (s.q && xQueueReceive(s.q, &a, 0) == pdTRUE) {
        heard(&a);
    }
    if (s.hear && past(s.hear_ms)) {
        s.hear = NULL;
    }
    for (int i = 0; i < s.n; i++) {
        if (s.lamp[i].tell) {
            tell(&s.lamp[i]);
        }
    }
    if (s.air && past(s.air_ms)) {
        nb_ble_quiet();
        s.air = false;
    }
    if (past(s.rest_ms)) {
        s.rest_ms = bridge_ms();
    }
    for (int i = 0; i < s.n; i++) {
        if (past(s.lamp[i].rest_ms)) {
            s.lamp[i].rest_ms = bridge_ms();
        }
    }
    if (s.air || !nb_ble_ready() || adding()) {
        return;
    }
    for (int k = 0; k < s.n; k++) {
        lamp_t *l = &s.lamp[(s.next + k) % s.n];
        const bool on = now(l, "Power", 0);
        if ((!l->power && !(l->levels && on)) || !past(l->rest_ms)) {
            continue;
        }
        lamp_light_t light = {.op = on ? LAMP_ON : LAMP_OFF};
        if (!l->power) {
            lamp_levels(&light, (uint8_t)now(l, "Dimmer", 254), (uint16_t)now(l, "CT", 217));
            l->levels = false;
        }
        l->power = false;
        put(&l->me, &light, AIR_MS, 0);
        l->rest_ms = s.air_ms + REST_MS;
        s.next = (s.next + k + 1) % s.n;
        break;
    }
}

bool lamps_start(void)
{
    s.q = xQueueCreate(6, sizeof(said_t));
    return s.q;
}

// ---- For the page --------------------------------------------------------------------------------

int lamps_follows(const zb_dev_t *d)
{
    const lamp_t *l = lamp_of(d);
    return l ? l->n_follow : 0;
}

// Seconds left of pairing or of listening for a sender.
int lamps_left(void)
{
    const uint32_t end = s.hear ? s.hear_ms : s.step == PAIRING ? s.step_ms : bridge_ms();
    return past(end) ? 0 : (int)((end - bridge_ms() + 999) / 1000);
}

static const char *add(int way, char id[17])
{
    static const uint16_t IN[] = {0x0006, 0x0008, 0x0300};
    uint8_t ieee[8];
    esp_fill_random(ieee, 6);
    ieee[6] = 1; // no Bluetooth address looks like this
    ieee[7] = 0;
    zb_dev_t *d = zb_dev_new(ieee);
    zb_ep_t *e = d ? zb_dev_add_ep(d, 1) : NULL;
    if (!e) {
        zb_dev_free(d);
        return "memory";
    }
    lamp_t l = {.d = d, .me = s.me};
    l.me.kind = (uint8_t)way;
    zb_ep_set_clusters(e, IN, 3, NULL, 0);
    e->profile = 0x0104;
    e->device = 0x010C; // white, warm to cold
    d->type = ZB_TYPE_END;
    strcpy(d->model, "LampSmart Pro");
    keep(&l);
    if (!sensors_add(d)) {
        zb_dev_free(d);
        return "too_many_lamps";
    }
    sensors_name(d, NULL);
    set(lamp_of(d), 1, 254, 217); // as pairing left it
    zb_ieee_text(id, ieee);
    s.me.id = 0;
    bridge_touch(d);
    ESP_LOGI(TAG, "Added %s", d->name);
    return NULL;
}

// {"do":"pair"}, {"do":"blink","way":0…3}, {"do":"keep","way":n}, {"do":"stop"},
// {"do":"follow","id":…}, {"do":"unfollow","id":…}
const char *nb_bridge_lamp(const cJSON *body, char id[17])
{
    const cJSON *what = cJSON_GetObjectItemCaseSensitive(body, "do"), *way = cJSON_GetObjectItemCaseSensitive(body, "way");
    const cJSON *dev = cJSON_GetObjectItemCaseSensitive(body, "id");
    const char *a = cJSON_IsString(what) ? what->valuestring : "", *why = NULL;
    const int w = cJSON_IsNumber(way) && way->valueint >= 0 && way->valueint < LAMP_KINDS ? way->valueint : -1;
    uint8_t ieee[8];
    id[0] = 0;
    bridge_lock();
    if (!nb_ble_ready()) {
        why = "bluetooth_off";
    } else if (!strcmp(a, "pair")) {
        // An id that all four encodings can carry.
        s.me = (lamp_sender_t){.kind = LAMP_KINDS - 1, .index = 1, .tx = (uint8_t)(esp_random() % 125), .id = 0x100 + esp_random() % 0xFEF0};
        s.step = PAIRING;
        s.step_ms = bridge_ms() + PAIR_MS;
    } else if (!strcmp(a, "stop")) {
        s.step = IDLE;
        s.hear = NULL;
    } else if (!strcmp(a, "blink") || !strcmp(a, "keep")) {
        if (w < 0) {
            why = "bad_request";
        } else if (!s.me.id) {
            why = "no_pairing";
        } else if (a[0] == 'k') {
            s.step = IDLE;
            why = add(w, id);
        } else {
            s.me.kind = (uint8_t)w;
            s.step = DARK;
        }
    } else if (!strcmp(a, "follow") || !strcmp(a, "unfollow")) {
        zb_dev_t *d = cJSON_IsString(dev) && zb_ieee_parse(ieee, dev->valuestring) ? sensors_by_ieee(ieee) : NULL;
        lamp_t *l = lamp_of(d);
        if (!l) {
            why = "no_device";
        } else if (a[0] == 'u') {
            l->n_follow = 0;
            keep(l);
            bridge_touch(d);
        } else {
            s.hear = d;
            s.hear_ms = bridge_ms() + HEAR_MS;
        }
    } else {
        why = "bad_request";
    }
    bridge_unlock();
    return why;
}

#else // no USE_BLUETOOTH_LAMPS

bool lamps_start(void)
{
    return true;
}

void lamps_tick(void)
{
}

bool lamps_add(zb_dev_t *d)
{
    (void)d;
    return true; // it is kept for a firmware that has them
}

void lamps_remove(const zb_dev_t *d)
{
    (void)d;
}

int lamps_left(void)
{
    return 0;
}

int lamps_follows(const zb_dev_t *d)
{
    (void)d;
    return 0;
}

const char *lamps_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n)
{
    (void)d;
    (void)cmd;
    (void)v;
    (void)n;
    return d->lamp ? "not_supported" : "receive_only";
}

void lamps_cut(const zb_dev_t *d)
{
    (void)d;
}

void lamps_again(const zb_dev_t *d)
{
    (void)d;
}

void lamps_on_heard(const lamp_sender_t *from, const lamp_light_t *light, int8_t rssi)
{
    (void)from;
    (void)light;
    (void)rssi;
}

const char *nb_bridge_lamp(const cJSON *body, char id[17])
{
    (void)body;
    (void)id;
    return "not_supported";
}

#endif
