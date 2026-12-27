// SPDX-License-Identifier: GPL-3.0-or-later
//
// The values that are also published alone, tele/<bridge>/<device>/<name>.
// Six of them always were, by a script of the bridge this one replaces
// (docs/mqtt.md). With USE_DEVICE_TOPICS each device says for itself which,
// under what name, and whether the server keeps the last one:
//
//   "mqtt":{"retain":true,                          the whole message, SENSOR
//           "alone":{"ZoneStatusChange":{"name":"State","retain":false},
//                    "Power":{}, "Humidity":false}}
//
// What isn't mentioned stays as it was.
//
// What the server keeps under a name that is given up would stay there for
// good, and whoever asks for it is told an old value. So a device's names are
// looked at before and after a change, and an empty message takes away what
// nobody uses any more (Tasmota leaves it).

#include <stdio.h>
#include <string.h>

#include "nb_bridge_i.h"
#include "nb_mqtt.h"

// In the order the script had, which matters where two share a name: the
// contact of a door is told after its whole status word, and stays. cluster:
// who has it may have told the bridge before this one, too.
static const struct {
    const char *attr, *name;
    uint16_t cluster;
} ALWAYS[] = {
    {"Temperature", "Temperature", 0x0402}, {"ZoneStatusChange", "Contact", 0x0500},
    {"Illuminance", "Illuminance", 0x0400}, {"Contact", "Contact", 0},
    {"BatteryPercentage", "BatteryPercentage", 0x0001}, {"Humidity", "Humidity", 0x0405},
};
#define N_ALWAYS ((int)(sizeof(ALWAYS) / sizeof(ALWAYS[0])))
#define ALONE_MAX 24
#define NAME_MAX_LEN 32
#define DUE_MAX 200         // topics that wait for the server

typedef struct {
    const char *name;           // NULL: not alone
    bool retain;
} way_t;

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static way_t way_of(const cJSON *mqtt, const char *attr)
{
    way_t w = {.retain = true};
    for (int i = 0; i < N_ALWAYS; i++) {
        if (!strcmp(attr, ALWAYS[i].attr)) {
            w.name = ALWAYS[i].name;
        }
    }
    const cJSON *own = get(get(mqtt, "alone"), attr);
    if (cJSON_IsFalse(own)) {
        w.name = NULL;
    } else if (own) {
        const cJSON *name = get(own, "name");
        w.name = cJSON_IsString(name) ? name->valuestring : w.name ? w.name : attr;
        w.retain = !cJSON_IsFalse(get(own, "retain"));
    }
    return w;
}

// The attributes there is something to say about: those of always, then the
// device's own.
static const char *attr_at(const cJSON *mqtt, int i)
{
    if (i < N_ALWAYS) {
        return ALWAYS[i].attr;
    }
    const cJSON *o;
    i -= N_ALWAYS;
    cJSON_ArrayForEach(o, get(mqtt, "alone"))
    {
        bool known = false;
        for (int k = 0; k < N_ALWAYS; k++) {
            known |= !strcmp(o->string, ALWAYS[k].attr);
        }
        if (!known && !i--) {
            return o->string;
        }
    }
    return NULL;
}

// What has to go to topics below tele/<bridge>/ once the server is there and
// there is memory, {"<topic>":"<value>"}; an empty one takes it away. In memory
// only: what still waits when the bridge restarts isn't told.
#define TRY_AGAIN_MS 1000
static cJSON *s_due;

static void due(const char *leaf, const char *text)
{
    s_due = s_due ? s_due : cJSON_CreateObject();
    cJSON_DeleteItemFromObjectCaseSensitive(s_due, leaf);
    if (cJSON_GetArraySize(s_due) < DUE_MAX) {
        cJSON_AddStringToObject(s_due, leaf, text);
    }
}

void topics_tick(void)
{
    static uint32_t tried_ms;
    if (!s_due || bridge_ms() - tried_ms < TRY_AGAIN_MS) {
        return;
    }
    while (s_due) {
        cJSON *t = s_due->child;
        if (t && !nb_mqtt_publish("tele", t->string, t->valuestring, true)) {
            tried_ms = bridge_ms();
            return;
        }
        cJSON_Delete(cJSON_DetachItemViaPointer(s_due, t));
        if (!s_due->child) {
            cJSON_Delete(s_due);
            s_due = NULL;
        }
    }
}

static void send(const char *leaf, const char *text, bool retain)
{
    if (nb_mqtt_publish("tele", leaf, text, retain) && retain && s_due) {
        cJSON_DeleteItemFromObjectCaseSensitive(s_due, leaf); // this is newer
    }
}

// The device's part of its topics; false while it has neither a name nor an
// address.
static bool level_of(char level[80], const zb_dev_t *d, const char *name)
{
    level[0] = 0;
    if ((name && *name) || d->node != 0xFFFF) {
        zb_topic_level(level, 80, name, d->node);
    }
    return level[0];
}

void topics_alone(const zb_dev_t *d, const cJSON *values)
{
    char level[80], leaf[128];
    const char *attr;
    level_of(level, d, d->name);
    for (int i = 0; (attr = attr_at(d->mqtt, i)); i++) {
        const cJSON *v = get(values, attr);
        const way_t w = way_of(d->mqtt, attr);
        char *text = v && !cJSON_IsNull(v) && w.name && *level ? zb_value_text(v) : NULL;
        if (text) {
            snprintf(leaf, sizeof(leaf), "%s/%s", level, w.name);
            send(leaf, text, w.retain);
        }
        cJSON_free(text);
    }
}

void topics_message(zb_dev_t *d, uint8_t ep, const char *json)
{
    char level[80], leaf[96];
    if (level_of(level, d, zb_dev_ep_name(d, ep))) {
        snprintf(leaf, sizeof(leaf), "%s/SENSOR", level);
        send(leaf, json, cJSON_IsTrue(get(d->mqtt, "retain")));
    }
}

// ---- When a device is renamed, moves or goes ---------------------------------------

static const cJSON *last_of(const zb_dev_t *d, const char *attr, cJSON *battery)
{
    const cJSON *v = NULL;
    for (int i = 0; i < d->n_ep && !v; i++) {
        v = get(d->ep[i].values, attr);
    }
    if (!v && !strcmp(attr, "BatteryPercentage") && d->battery >= 0) {
        cJSON_SetNumberValue(battery, d->battery);
        v = battery;
    }
    return cJSON_IsNull(v) ? NULL : v;
}

static bool same(way_t a, way_t b)
{
    return a.name && b.name ? !strcmp(a.name, b.name) && a.retain == b.retain : a.name == b.name;
}

// Whether something was told under it: by us, by the bridge before, or as its
// owner wished.
static bool told(const zb_dev_t *d, const char *attr, cJSON *battery)
{
    if (last_of(d, attr, battery) || cJSON_IsObject(get(get(d->mqtt, "alone"), attr))) {
        return true;
    }
    for (int k = 0; k < N_ALWAYS; k++) {
        for (int i = 0; ALWAYS[k].cluster && !strcmp(attr, ALWAYS[k].attr) && i < d->n_ep; i++) {
            if (zb_ep_has(&d->ep[i], ALWAYS[k].cluster, false)) {
                return true;
            }
        }
    }
    return false;
}

static bool listed(const cJSON *list, const char *topic)
{
    const cJSON *t;
    cJSON_ArrayForEach(t, list)
    {
        if (!strcmp(t->valuestring, topic)) {
            return true;
        }
    }
    return false;
}

static void add(cJSON *list, const char *level, const char *name)
{
    char leaf[128];
    snprintf(leaf, sizeof(leaf), "%s/%s", level, name);
    if (*level && !listed(list, leaf)) {
        cJSON_AddItemToArray(list, cJSON_CreateString(leaf));
    }
}

topics_was_t topics_was(zb_dev_t *d)
{
    topics_was_t w = {.topics = cJSON_CreateArray(), .mqtt = d->mqtt ? cJSON_Duplicate(d->mqtt, true) : NULL};
    cJSON *battery = cJSON_CreateNumber(0);
    const char *attr;
    level_of(w.level, d, d->name);
    for (int i = 0; (attr = attr_at(d->mqtt, i)); i++) {
        const way_t way = way_of(d->mqtt, attr);
        if (way.name && way.retain && told(d, attr, battery)) {
            add(w.topics, w.level, way.name);
        }
    }
    cJSON_Delete(battery);
    if (cJSON_IsTrue(get(d->mqtt, "retain"))) {
        // Its endpoints' messages go under their own names.
        add(w.topics, w.level, "SENSOR");
        for (int i = 0; i < d->n_ep; i++) {
            char level[80];
            level_of(level, d, zb_dev_ep_name(d, d->ep[i].id));
            add(w.topics, level, "SENSOR");
        }
    }
    return w;
}

void topics_drop(topics_was_t *was)
{
    cJSON_Delete(was->topics);
    cJSON_Delete(was->mqtt);
    *was = (topics_was_t){0};
}

// Whether the server keeps something of d there, too: two devices may have
// one name, or names that make one topic.
static bool uses(zb_dev_t *d, const char *topic)
{
    const size_t n = (size_t)(strrchr(topic, '/') - topic);
    bool may = false;
    for (int i = -1; i < d->n_ep && !may; i++) {
        char level[80];
        level_of(level, d, i < 0 ? d->name : zb_dev_ep_name(d, d->ep[i].id));
        may = strlen(level) == n && !memcmp(level, topic, n);
    }
    if (may) {
        topics_was_t w = topics_was(d);
        may = listed(w.topics, topic);
        topics_drop(&w);
    }
    return may;
}

static bool in_use(const char *topic)
{
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (uses(d, topic)) {
            return true;
        }
    }
    for (int i = 0; i < sensors_count(); i++) {
        if (uses(sensors_at(i), topic)) {
            return true;
        }
    }
    return false;
}

void topics_now(topics_was_t *was, zb_dev_t *d)
{
    const cJSON *t;
    cJSON_ArrayForEach(t, was->topics)
    {
        if (!in_use(t->valuestring)) {
            due(t->valuestring, "");
        }
    }
    // Under the new name there is something at once: a door may not say
    // anything for days.
    char level[80] = "", leaf[128];
    const bool moved = d && level_of(level, d, d->name) && strcmp(level, was->level);
    cJSON *battery = cJSON_CreateNumber(0);
    const char *attr;
    for (int i = 0; *level && (attr = attr_at(d->mqtt, i)); i++) {
        const way_t w = way_of(d->mqtt, attr);
        const cJSON *v = w.name && w.retain ? last_of(d, attr, battery) : NULL;
        char *text = v && (moved || !same(w, way_of(was->mqtt, attr))) ? zb_value_text(v) : NULL;
        if (text) {
            snprintf(leaf, sizeof(leaf), "%s/%s", level, w.name);
            due(leaf, text);
        }
        cJSON_free(text);
    }
    cJSON_Delete(battery);
    topics_drop(was);
    topics_tick();
}

#ifdef USE_DEVICE_TOPICS

const char *topics_check(const cJSON *mqtt)
{
    const cJSON *alone = get(mqtt, "alone"), *retain = get(mqtt, "retain"), *o;
    if (cJSON_IsNull(mqtt)) {
        return NULL;
    }
    if (!cJSON_IsObject(mqtt) || (alone && !cJSON_IsObject(alone)) || (retain && !cJSON_IsBool(retain))) {
        return "bad_request";
    }
    if (cJSON_GetArraySize(alone) > ALONE_MAX) {
        return "too_many";
    }
    cJSON_ArrayForEach(o, alone)
    {
        const cJSON *name = get(o, "name"), *keep = get(o, "retain");
        if (!*o->string || strlen(o->string) > NAME_MAX_LEN || !(cJSON_IsFalse(o) || cJSON_IsObject(o)) ||
            (keep && !cJSON_IsBool(keep))) {
            return "bad_request";
        }
        const char *t = cJSON_IsString(name) ? name->valuestring : name ? "" : o->string;
        // One level of a topic; SENSOR is the whole message's.
        if (cJSON_IsObject(o) && (!*t || strlen(t) > NAME_MAX_LEN || strpbrk(t, "+#/ \r\n\t") || !strcmp(t, "SENSOR"))) {
            return "topic";
        }
    }
    return NULL;
}

void topics_set(zb_dev_t *d, const cJSON *mqtt)
{
    cJSON_Delete(d->mqtt);
    d->mqtt = cJSON_IsObject(mqtt) && (cJSON_GetArraySize(get(mqtt, "alone")) || cJSON_IsTrue(get(mqtt, "retain")))
                  ? cJSON_Duplicate(mqtt, true) : NULL;
}

#else

const char *topics_check(const cJSON *mqtt)
{
    (void)mqtt;
    return "not_supported";
}

void topics_set(zb_dev_t *d, const cJSON *mqtt)
{
    (void)d;
    (void)mqtt;
}

#endif
