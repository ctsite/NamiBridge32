// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_dev.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

zb_dev_t *zb_dev_new(const uint8_t ieee[8])
{
    zb_dev_t *d = cJSON_malloc(sizeof(*d)); // where its values are: in the PSRAM, if there is one
    if (d) {
        memset(d, 0, sizeof(*d));
        memcpy(d->ieee, ieee, 8);
        d->node = 0xFFFF;
        d->zone_type = 0xFFFF;
        d->battery = -1;
    }
    return d;
}

static void free_ep(zb_ep_t *e)
{
    free(e->clusters);
    free(e->name);
    cJSON_Delete(e->values);
    memset(e, 0, sizeof(*e));
}

void zb_dev_free(zb_dev_t *d)
{
    if (!d) {
        return;
    }
    for (int i = 0; i < d->n_ep; i++) {
        free_ep(&d->ep[i]);
    }
    zb_report_clear(&d->report);
    cJSON_Delete(d->lamp);
    free(d->lan);
    cJSON_Delete(d->mqtt);
#ifdef USE_CIRCUITS
    cJSON_free(d->fed);
#endif
#ifdef USE_WIFI_BACKUP
    cJSON_free(d->way);
    while (d->tie) {
        zb_dev_untie(d, d->tie->by);
    }
#endif
    free(d->name);
    free(d);
}

#ifdef USE_WIFI_BACKUP
bool zb_dev_way(zb_dev_t *d, const uint8_t by[8])
{
    cJSON_free(d->way);
    d->way = by ? cJSON_malloc(sizeof(*d->way)) : NULL;
    if (d->way) {
        memset(d->way, 0, sizeof(*d->way));
        memcpy(d->way->by, by, 8);
    }
    return d->way || !by;
}

zb_tie_t *zb_dev_tied(const zb_dev_t *d, const uint8_t by[8])
{
    zb_tie_t *t = d->tie;
    while (t && memcmp(t->by, by, 8)) {
        t = t->next;
    }
    return t;
}

zb_tie_t *zb_dev_tie(zb_dev_t *d, const uint8_t by[8])
{
    zb_tie_t *t = zb_dev_tied(d, by);
    int n = 0;
    for (const zb_tie_t *o = d->tie; o; o = o->next) {
        n++;
    }
    if (!t && n < ZB_TIES_MAX && (t = cJSON_malloc(sizeof(*t))) != NULL) {
        memset(t, 0, sizeof(*t));
        memcpy(t->by, by, 8);
        t->next = d->tie;
        d->tie = t;
    }
    return t;
}

void zb_dev_untie(zb_dev_t *d, const uint8_t by[8])
{
    zb_tie_t *t = zb_dev_tied(d, by);
    for (zb_tie_t **p = &d->tie; t && *p; p = &(*p)->next) {
        if (*p == t) {
            *p = t->next;
            cJSON_free(t);
            return;
        }
    }
}

static void tie_from(zb_dev_t *d, const cJSON *o)
{
    uint8_t ieee[8];
    const cJSON *by = cJSON_GetObjectItemCaseSensitive(o, "by");
    zb_tie_t *t = cJSON_IsString(by) && zb_ieee_parse(ieee, by->valuestring) ? zb_dev_tie(d, ieee) : NULL;
    if (t) {
        t->done = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "done"));
    }
}
#endif

#ifdef USE_CIRCUITS

bool zb_dev_feed(zb_dev_t *d, const uint8_t dev[8], uint8_t ep)
{
    zb_fed_t *f = d->fed ? d->fed : cJSON_malloc(sizeof(*f));
    if (!f) {
        return false;
    }
    memset(f, 0, sizeof(*f));
    if (dev) {
        memcpy(f->dev, dev, 8);
        f->ep = ep;
    }
    f->key = -1;
    f->want = 1;
    for (int i = 0; i < 2; i++) {
        f->held[i] = f->asked_for[i] = f->told[i] = -1;
    }
    d->fed = f;
    return true;
}

void zb_dev_others(zb_dev_t *d, const cJSON *list)
{
    const cJSON *v;
    int n = 0;
    memset(d->others, 0, sizeof(d->others));
    cJSON_ArrayForEach(v, list)
    {
        if (n < ZB_EP_MAX && cJSON_IsNumber(v) && v->valuedouble >= 1 && v->valuedouble <= 240 &&
            !memchr(d->others, (int)v->valuedouble, sizeof(d->others))) {
            d->others[n++] = (uint8_t)v->valuedouble;
        }
    }
}

#endif

zb_ep_t *zb_dev_ep(zb_dev_t *d, uint8_t id)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (d->ep[i].id == id) {
            return &d->ep[i];
        }
    }
    return NULL;
}

zb_ep_t *zb_dev_add_ep(zb_dev_t *d, uint8_t id)
{
    zb_ep_t *e = zb_dev_ep(d, id);
    if (e || d->n_ep == ZB_EP_MAX || !id) {
        return e;
    }
    // In order, as they are shown.
    int at = d->n_ep;
    while (at && d->ep[at - 1].id > id) {
        d->ep[at] = d->ep[at - 1];
        at--;
    }
    d->n_ep++;
    memset(&d->ep[at], 0, sizeof(d->ep[at]));
    d->ep[at].id = id;
    return &d->ep[at];
}

bool zb_ep_has(const zb_ep_t *e, uint16_t cluster, bool out)
{
    int from = out ? e->n_in : 0, to = out ? e->n_in + e->n_out : e->n_in;
    for (int i = from; i < to; i++) {
        if (e->clusters[i] == cluster) {
            return true;
        }
    }
    return false;
}

void zb_ep_set_clusters(zb_ep_t *e, const uint16_t *in, uint8_t n_in, const uint16_t *out, uint8_t n_out)
{
    free(e->clusters);
    e->n_in = e->n_out = 0;
    size_t n = (size_t)n_in + n_out;
    e->clusters = n ? malloc(n * sizeof(uint16_t)) : NULL;
    if (e->clusters) {
        if (n_in) {
            memcpy(e->clusters, in, n_in * sizeof(uint16_t));
        }
        if (n_out) {
            memcpy(e->clusters + n_in, out, n_out * sizeof(uint16_t));
        }
        e->n_in = n_in;
        e->n_out = n_out;
    }
}

void zb_dev_shape_keys(zb_dev_t *d)
{
    static const uint16_t ON_OFF = 0x0006;
    const uint8_t n = zb_attr_keys(d->model, d->manuf);
    for (uint8_t id = 1; id <= n; id++) {
        zb_ep_t *e = zb_dev_add_ep(d, id);
        if (e && !e->n_in && !e->n_out) {
            zb_ep_set_clusters(e, NULL, 0, &ON_OFF, 1);
            e->profile = 0x0104;
            e->device = 0x0000; // a remote's key
        }
    }
}

void zb_dev_forget_ep(zb_dev_t *d, int i)
{
    zb_ep_t *e = &d->ep[i];
    if (e->name) {
        zb_ep_set_clusters(e, NULL, 0, NULL, 0);
        return;
    }
    free_ep(e);
    memmove(e, e + 1, sizeof(*e) * (size_t)(d->n_ep - i - 1));
    d->n_ep--;
    memset(&d->ep[d->n_ep], 0, sizeof(*e));
}

// ---- What it is ----------------------------------------------------------------

typedef enum { LAMP, SWITCH, PLUG, REMOTE, CURTAIN, LOCK, HEAT, MOTION, DOOR, WATER, ALARM, CLIMATE, LIGHT, PLANT, SCALE, BRUSH, RELAY, OTHER } kind_t;
static const char *const KINDS[] = {"lamp", "switch", "plug", "remote", "curtain", "lock", "heat", "motion", "door", "water", "alarm",
                                    "climate", "light", "plant", "scale", "brush", "relay", "other"};

static bool takes(const zb_dev_t *d, uint16_t cluster)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (zb_ep_has(&d->ep[i], cluster, false)) {
            return true;
        }
    }
    return false;
}

// Device types of the Zigbee profiles that are remotes, whatever clusters they
// claim to serve; or a key that runs on a battery.
static bool is_remote(const zb_dev_t *d)
{
    static const uint16_t TYPES[] = {0, 1, 4, 5, 6, 259, 260, 261, 2048, 2064, 2080, 2096};
    for (int i = 0; i < d->n_ep; i++) {
        const zb_ep_t *e = &d->ep[i];
        for (size_t k = 0; e->profile && k < sizeof(TYPES) / sizeof(TYPES[0]); k++) {
            if (e->device == TYPES[k]) {
                return true;
            }
        }
        if (d->sleepy && zb_ep_has(e, 6, true) && !zb_ep_has(e, 6, false)) {
            return true;
        }
    }
    return false;
}

static kind_t zone_kind(uint16_t zone)
{
    switch (zone) {
    case 13:
        return MOTION;
    case 21:
        return DOOR;
    case 42:
        return WATER;
    case 40:
    case 43:
    case 45:
    case 541:
        return ALARM;
    case 271:
    case 277:
        return REMOTE;
    case 0x8001: // the bridge's own, for Bluetooth
        return LOCK;
    case 0x8002:
        return BRUSH;
    default:
        return OTHER;
    }
}

// Taken over, or being asked anew, and it hasn't told yet what all its parts are.
static bool unread(const zb_dev_t *d)
{
    bool known = d->n_ep > 0;
    for (int i = 0; i < d->n_ep; i++) {
        known = known && d->ep[i].n_in + d->ep[i].n_out > 0;
    }
    return !d->ready && !known;
}

// The same order as kindOf() in web/src/devices.js; test/fixtures/kinds.json
// holds both to it. The page also guesses by the model what one is that was
// taken over and hasn't answered yet; here that is "other".
static kind_t kind_of(const zb_dev_t *d)
{
    if (unread(d)) {
        return OTHER;
    }
    if (!strncmp(d->model, "XMTZC0", 6)) {
        return SCALE;
    }
    if (is_remote(d)) {
        return REMOTE;
    }
    static const struct {
        uint16_t cluster;
        kind_t kind;
    } FIRST[] = {{258, CURTAIN}, {257, LOCK}, {513, HEAT}, {768, LAMP}, {8, LAMP}},
      THEN[] = {{1032, PLANT}, {1030, MOTION}, {1026, CLIMATE}, {1029, CLIMATE}, {1024, LIGHT}};
    for (size_t i = 0; i < sizeof(FIRST) / sizeof(FIRST[0]); i++) {
        if (takes(d, FIRST[i].cluster)) {
            return FIRST[i].kind;
        }
    }
    if (takes(d, 6)) {
        return takes(d, 2820) || takes(d, 1794) ? PLUG : SWITCH;
    }
    if (zone_kind(d->zone_type) != OTHER || d->zone_type == 0x8003) {
        return zone_kind(d->zone_type);
    }
    for (size_t i = 0; i < sizeof(THEN) / sizeof(THEN[0]); i++) {
        if (takes(d, THEN[i].cluster)) {
            return THEN[i].kind;
        }
    }
    return d->type == ZB_TYPE_ROUTER && !takes(d, 1280) ? RELAY : OTHER;
}

const char *zb_dev_kind(const zb_dev_t *d)
{
    return KINDS[kind_of(d)];
}

// Many a remote claims to take "on" and "off"; one that always listens may mean
// it. One that sleeps and is being read takes no command either, and that may
// last for hours.
bool zb_dev_only_tells(const zb_dev_t *d, uint8_t ep)
{
    for (int i = 0; i < d->n_ep; i++) {
        if (d->ep[i].id == ep) {
            return unread(d) ? d->sleepy : kind_of(d) == REMOTE && (d->sleepy || !zb_ep_has(&d->ep[i], 6, false));
        }
    }
    return false;
}

const char *zb_dev_ep_name(zb_dev_t *d, uint8_t ep)
{
    zb_ep_t *e = zb_dev_ep(d, ep);
    return e && e->name ? e->name : d->name;
}

bool zb_name_valid(const char *s)
{
    size_t n = strlen(s);
    if (n > ZB_NAME_MAX) {
        return false;
    }
    for (size_t i = 0; i < n;) {
        uint8_t c = (uint8_t)s[i];
        int more = c < 0x80 ? 0 : c >= 0xC2 && c < 0xE0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : c >= 0xF0 && c < 0xF5 ? 3 : -1;
        if (c < 0x20 || c == 0x7F || more < 0) {
            return false;
        }
        for (i++; more; more--, i++) {
            if (((uint8_t)s[i] & 0xC0) != 0x80) {
                return false;
            }
        }
    }
    return true;
}

bool zb_name_set(char **slot, const char *name)
{
    char *copy = NULL;
    if (name && *name) {
        if (!zb_name_valid(name) || !(copy = malloc(strlen(name) + 1))) {
            return false;
        }
        strcpy(copy, name);
    }
    free(*slot);
    *slot = copy;
    return true;
}

void zb_dev_keep(zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    zb_ep_t *e = ep <= 240 ? zb_dev_add_ep(d, ep) : NULL; // some speak from ones they didn't list
    if (!e) {
        return;
    }
    for (const cJSON *v = values->child; v; v = v->next) {
        // Not the raw form of commands, nor numbered attributes, except
        // Tuya's data points: a driver may be written from them.
        if (strpbrk(v->string, "!?") || (strchr(v->string, '/') && strncmp(v->string, "EF00", 4))) {
            continue;
        }
        cJSON *copy = cJSON_Duplicate(v, true);
        if (!e->values) {
            e->values = cJSON_CreateObject();
        }
        cJSON *old = cJSON_GetObjectItemCaseSensitive(e->values, v->string);
        if (!copy || !e->values) {
            cJSON_Delete(copy);
        } else if (old) {
            cJSON_ReplaceItemViaPointer(e->values, old, copy);
        } else {
            cJSON_AddItemToArray(e->values, copy); // the copy has the name
        }
    }
}

const cJSON *zb_dev_value(zb_dev_t *d, uint8_t ep, const char *name)
{
    zb_ep_t *e = zb_dev_ep(d, ep);
    return e ? cJSON_GetObjectItemCaseSensitive(e->values, name) : NULL;
}

void zb_ieee_text(char out[17], const uint8_t ieee[8])
{
    for (int i = 0; i < 8; i++) {
        snprintf(out + 2 * i, 3, "%02X", ieee[7 - i]);
    }
}

bool zb_ieee_parse(uint8_t out[8], const char *t)
{
    if (t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        t += 2;
    }
    if (strlen(t) != 16 || strspn(t, "0123456789abcdefABCDEF") != 16) {
        return false;
    }
    for (int i = 0; i < 8; i++) {
        unsigned v;
        sscanf(t + 2 * i, "%2x", &v);
        out[7 - i] = (uint8_t)v;
    }
    return true;
}

static void add_clusters(cJSON *o, const char *key, const uint16_t *c, uint8_t n)
{
    cJSON *a = cJSON_AddArrayToObject(o, key);
    for (uint8_t i = 0; i < n; i++) {
        cJSON_AddItemToArray(a, cJSON_CreateNumber(c[i]));
    }
}

cJSON *zb_dev_json(zb_dev_t *d, bool values)
{
    char t[20];
    cJSON *o = cJSON_CreateObject();
    zb_ieee_text(t, d->ieee);
    cJSON_AddStringToObject(o, "ieee", t);
    if (d->node != 0xFFFF) {
        cJSON_AddNumberToObject(o, "node", d->node);
    }
    if (d->name) {
        cJSON_AddStringToObject(o, "name", d->name);
    }
    if (d->model[0]) {
        cJSON_AddStringToObject(o, "model", d->model);
    }
    if (d->manuf[0]) {
        cJSON_AddStringToObject(o, "manuf", d->manuf);
    }
    if (d->type != ZB_TYPE_UNKNOWN) {
        cJSON_AddStringToObject(o, "type", d->type == ZB_TYPE_ROUTER ? "router" : "end");
    }
    cJSON_AddBoolToObject(o, "sleepy", d->sleepy);
    cJSON_AddBoolToObject(o, "ready", d->ready);
    if (d->known && !d->ready) {
        cJSON_AddTrueToObject(o, "known");
    }
    if (d->lan) {
        cJSON_AddStringToObject(o, "lan", d->lan);
    } else if (d->ble) {
        cJSON_AddBoolToObject(o, "ble", true);
        if (d->lamp) {
            cJSON_AddItemToObject(o, "lamp", cJSON_Duplicate(d->lamp, true));
        } else {
            cJSON_AddNumberToObject(o, "rssi", d->rssi);
        }
    }
    if (d->mqtt) {
        cJSON_AddItemToObject(o, "mqtt", cJSON_Duplicate(d->mqtt, true));
    }
#ifdef USE_CIRCUITS
    if (d->fed) {
        cJSON *f = cJSON_AddObjectToObject(o, "fed");
        if (d->fed->ep) {
            zb_ieee_text(t, d->fed->dev);
            cJSON_AddStringToObject(f, "dev", t);
            cJSON_AddNumberToObject(f, "ep", d->fed->ep);
        } else {
            cJSON_AddTrueToObject(f, "plain");
        }
    }
    if (d->others[0]) {
        cJSON *a = cJSON_AddArrayToObject(o, "others");
        for (int i = 0; i < ZB_EP_MAX && d->others[i]; i++) {
            cJSON_AddItemToArray(a, cJSON_CreateNumber(d->others[i]));
        }
    }
#endif
#ifdef USE_WIFI_BACKUP
    if (d->way) {
        zb_ieee_text(t, d->way->by);
        cJSON *way = cJSON_AddObjectToObject(o, "relay");
        cJSON_AddStringToObject(way, "by", t);
        if (d->way->no_reports) {
            cJSON_AddBoolToObject(way, "reports", false);
        }
    }
    cJSON *ties = d->tie ? cJSON_AddArrayToObject(o, "tied") : NULL;
    for (const zb_tie_t *is = d->tie; ties && is; is = is->next) {
        cJSON *tie = cJSON_CreateObject();
        zb_ieee_text(t, is->by);
        cJSON_AddStringToObject(tie, "by", t);
        cJSON_AddBoolToObject(tie, "done", is->done);
        cJSON_AddItemToArray(ties, tie);
    }
#endif
    if (d->manuf_code) {
        cJSON_AddNumberToObject(o, "code", d->manuf_code);
    }
    if (d->zone_type != 0xFFFF) {
        cJSON_AddNumberToObject(o, "zone", d->zone_type);
    }
    bool ac = false;
    for (int i = 0; i < 6; i++) {
        ac |= d->ac[i] != 0;
    }
    if (ac) {
        add_clusters(o, "ac", d->ac, 6);
    }
    if (d->battery >= 0) {
        cJSON_AddNumberToObject(o, "battery", d->battery);
        cJSON_AddNumberToObject(o, "battery_at", (double)d->battery_at);
    }
    if (d->seen) {
        cJSON_AddNumberToObject(o, "seen", (double)d->seen);
    }
    if (d->lqi) {
        cJSON_AddNumberToObject(o, "lqi", d->lqi);
    }
    cJSON *eps = cJSON_AddArrayToObject(o, "eps");
    for (int i = 0; i < d->n_ep; i++) {
        zb_ep_t *e = &d->ep[i];
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "id", e->id);
        if (e->name) {
            cJSON_AddStringToObject(j, "name", e->name);
        }
        if (e->profile) {
            cJSON_AddNumberToObject(j, "profile", e->profile);
            cJSON_AddNumberToObject(j, "device", e->device);
        }
        if (e->clusters) {
            add_clusters(j, "in", e->clusters, e->n_in);
            add_clusters(j, "out", e->clusters + e->n_in, e->n_out);
        }
        if (values && e->values) {
            cJSON_AddItemToObject(j, "values", cJSON_Duplicate(e->values, true));
        }
        cJSON_AddItemToArray(eps, j);
    }
    return o;
}

// A file may have any number in it.
static int64_t whole(const cJSON *v, int64_t none)
{
    return cJSON_IsNumber(v) && v->valuedouble > -1e15 && v->valuedouble < 1e15 ? (int64_t)v->valuedouble : none;
}

static int64_t number(const cJSON *o, const char *key, int64_t none)
{
    return whole(cJSON_GetObjectItemCaseSensitive(o, key), none);
}

static void text(const cJSON *o, const char *key, char *out, size_t len)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsString(v)) {
        snprintf(out, len, "%s", v->valuestring);
    }
}

static uint8_t numbers(const cJSON *o, const char *key, uint16_t *out, int max)
{
    int n = 0;
    const cJSON *v;
    cJSON_ArrayForEach(v, cJSON_GetObjectItemCaseSensitive(o, key))
    {
        if (n < max && cJSON_IsNumber(v)) {
            out[n++] = (uint16_t)whole(v, 0);
        }
    }
    return (uint8_t)n;
}

// Tuya's sensors say by their model what they sound the alarm for. That is
// for those taken over by a version before 0.8.2, which didn't bring it along.
static uint16_t zone_of(const zb_dev_t *d)
{
    static const struct {
        const char *model;
        uint16_t zone;
    } IS[] = {{"TS0202", 0x000D}, {"TS0203", 0x0015}, {"TS0205", 0x0028}, {"TS0207", 0x002A}};
    for (size_t i = 0; d->sleepy && i < sizeof(IS) / sizeof(IS[0]); i++) {
        if (!strcmp(d->model, IS[i].model)) {
            return IS[i].zone;
        }
    }
    return 0xFFFF; // a TS0207 on the mains is a repeater
}

zb_dev_t *zb_dev_from_json(const cJSON *o)
{
    uint8_t ieee[8];
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(o, "ieee");
    if (!cJSON_IsString(id) || !zb_ieee_parse(ieee, id->valuestring)) {
        return NULL;
    }
    zb_dev_t *d = zb_dev_new(ieee);
    if (!d) {
        return NULL;
    }
    d->node = (uint16_t)number(o, "node", 0xFFFF);
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(o, "name");
    if (cJSON_IsString(name)) {
        zb_name_set(&d->name, name->valuestring);
    }
    text(o, "model", d->model, sizeof(d->model));
    text(o, "manuf", d->manuf, sizeof(d->manuf));
    char type[8] = "";
    text(o, "type", type, sizeof(type));
    d->type = !strcmp(type, "router") ? ZB_TYPE_ROUTER : !strcmp(type, "end") ? ZB_TYPE_END : ZB_TYPE_UNKNOWN;
    d->sleepy = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "sleepy"));
    d->ready = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "ready"));
    d->known = d->ready || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "known"));
    const cJSON *lan = cJSON_GetObjectItemCaseSensitive(o, "lan");
    d->lan = cJSON_IsString(lan) ? strdup(lan->valuestring) : NULL;
    d->ble = d->lan || cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(o, "ble"));
    d->lamp = d->ble ? cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(o, "lamp"), true) : NULL;
    d->mqtt = cJSON_Duplicate(cJSON_GetObjectItemCaseSensitive(o, "mqtt"), true);
#ifdef USE_CIRCUITS
    const cJSON *fed = cJSON_GetObjectItemCaseSensitive(o, "fed"), *by = cJSON_GetObjectItemCaseSensitive(fed, "dev");
    const int64_t key = number(fed, "ep", 0);
    if (cJSON_IsString(by) && zb_ieee_parse(ieee, by->valuestring) && key >= 1 && key <= 240) {
        zb_dev_feed(d, ieee, (uint8_t)key);
    } else if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(fed, "plain"))) {
        zb_dev_feed(d, NULL, 0);
    }
    zb_dev_others(d, cJSON_GetObjectItemCaseSensitive(o, "others"));
#endif
#ifdef USE_WIFI_BACKUP
    const cJSON *way = cJSON_GetObjectItemCaseSensitive(o, "relay"), *relay = cJSON_GetObjectItemCaseSensitive(way, "by");
    if (cJSON_IsString(relay) && zb_ieee_parse(ieee, relay->valuestring) && zb_dev_way(d, ieee)) {
        d->way->no_reports = cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(way, "reports"));
    }
    const cJSON *tied = cJSON_GetObjectItemCaseSensitive(o, "tied"), *tie;
    tie_from(d, tied); // one alone, as the first builds that had this wrote it
    cJSON_ArrayForEach(tie, tied)
    {
        tie_from(d, tie);
    }
#endif
    d->manuf_code = (uint16_t)number(o, "code", 0);
    d->zone_type = (uint16_t)number(o, "zone", zone_of(d));
    numbers(o, "ac", d->ac, 6);
    d->battery = (int16_t)number(o, "battery", -1);
    d->battery_at = number(o, "battery_at", 0);
    d->seen = number(o, "seen", 0);
    d->lqi = (uint8_t)number(o, "lqi", 0);
    const cJSON *j;
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(o, "eps"))
    {
        zb_ep_t *e = zb_dev_add_ep(d, (uint8_t)number(j, "id", 0));
        if (!e) {
            continue;
        }
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(j, "name");
        if (cJSON_IsString(n)) {
            zb_name_set(&e->name, n->valuestring);
        }
        e->profile = (uint16_t)number(j, "profile", 0);
        e->device = (uint16_t)number(j, "device", 0);
        uint16_t in[64], out[64];
        uint8_t n_in = numbers(j, "in", in, 64), n_out = numbers(j, "out", out, 64);
        zb_ep_set_clusters(e, in, n_in, out, n_out);
        const cJSON *v = cJSON_GetObjectItemCaseSensitive(j, "values");
        if (cJSON_IsObject(v) && !e->values) {
            e->values = cJSON_Duplicate(v, true);
        }
    }
    return d;
}
