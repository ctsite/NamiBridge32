// SPDX-License-Identifier: GPL-3.0-or-later
//
// One message announces a device with everything it has (Home Assistant's
// "device discovery", since its 2024.11), one per endpoint says how that is.
// Both are kept by the server, so Home Assistant knows all of it right after
// a start. Nothing here goes by a device's name or short address: both change,
// and Home Assistant would lose what somebody has set there.

#include "zb_ha.h"

#ifdef USE_HA_DISCOVERY

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ITEMS_MAX 48
#define STALE (1 << 12)         // in cJSON's type, above all bits of its own; copies keep it

// What it can measure or tell, as the page shows it. A cluster or a kind of zone
// promises a value before the first one comes; the rest is announced once it was
// told. Without a name Home Assistant calls it by its class, in its own language.
typedef struct {
    const char *attr;
    uint16_t cluster, zone;     // 0: neither promises it
    bool on_off;                // 1 and 0
    const char *cla, *unit, *name;
} row_t;
static const row_t ROWS[] = {
    {"Contact", 0, 21, true, "door", NULL, NULL},
    {"Occupancy", 0x0406, 13, true, "occupancy", NULL, NULL},
    {"Water", 0, 42, true, "moisture", NULL, NULL},
    {"Splash", 0, 0, true, "moisture", NULL, "Splashes"},
    {"Fire", 0, 40, true, "smoke", NULL, NULL},
    {"CO", 0, 43, true, "gas", NULL, NULL},
    {"Movement", 0, 45, true, "vibration", NULL, NULL},
    {"LockState", 0x0101, 0, true, "lock", NULL, NULL},
    {"Brushing", 0, 0, true, "running", NULL, "Brushing"},
    {"Active", 0, 0, true, "running", NULL, NULL},
    {"Light", 0, 0, true, "light", NULL, NULL},
    {"Temperature", 0x0402, 0, false, "temperature", "°C", NULL},
    {"LocalTemperature", 0x0201, 0, false, "temperature", "°C", NULL},
    {"TempTarget", 0, 0, false, "temperature", "°C", "Target temperature"},
    {"OccupiedHeatingSetpoint", 0, 0, false, "temperature", "°C", "Target temperature"},
    {"ThSetpoint", 0, 0, false, NULL, "%", "Valve"},
    {"PIHeatingDemand", 0, 0, false, NULL, "%", "Valve"},
    {"Humidity", 0x0405, 0, false, "humidity", "%", NULL},
    {"Pressure", 0x0403, 0, false, "atmospheric_pressure", "hPa", NULL},
    // Zigbee's own scale by the book, lux from some makers: a number is all it is.
    {"Illuminance", 0x0400, 0, false, NULL, NULL, "Light level"},
    {"Lux", 0, 0, false, "illuminance", "lx", NULL},
    {"SoilMoisture", 0, 0, false, "moisture", "%", NULL},
    {"SoilConductivity", 0, 0, false, "conductivity", "µS/cm", NULL},
    {"CO2", 0, 0, false, "carbon_dioxide", "ppm", NULL},
    {"PM25", 0, 0, false, "pm25", "µg/m³", NULL},
    {"PM10", 0, 0, false, "pm10", "µg/m³", NULL},
    {"Formaldehyde", 0, 0, false, NULL, "mg/m³", "Formaldehyde"},
    {"Weight", 0, 0, false, "weight", "kg", NULL},
    {"Impedance", 0, 0, false, NULL, "Ω", "Body impedance"},
    {"Score", 0, 0, false, NULL, NULL, "Brushing score"},
    {"Consumable", 0, 0, false, NULL, "%", "Consumable left"},
    {"ActivePower", 0, 0, false, "power", "W", NULL},
    {"RMSVoltage", 0, 0, false, "voltage", "V", NULL},
    {"RMSCurrent", 0, 0, false, "current", "A", NULL},
    {"EnergyTotal", 0, 0, false, "energy", "kWh", NULL},
};
#define N_ROWS ((int)(sizeof(ROWS) / sizeof(ROWS[0])))
// Of the device, told with its first endpoint.
static const row_t BATTERY = {"Battery", 0, 0, false, "battery", "%", NULL};

// Every way a key can be used (nb_rules_press(), and what remotes call it).
static const char PRESSES[] =
    "[\"single\",\"double\",\"triple\",\"quadruple\",\"hold\",\"release\",\"shake\",\"on\",\"off\",\"toggle\",\"turn_up\",\"turn_down\","
    "\"press_turn_up\",\"press_turn_down\",\"hold_up\",\"hold_down\",\"scene\"]";

typedef enum { LAMP = 1, SWITCH, OUTLET, COVER, KEY, READING } what_t;
typedef struct {
    what_t what;
    const zb_ep_t *e;
    const row_t *row;           // of a reading
} item_t;

static const cJSON *value(const zb_ep_t *e, const char *attr)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(e->values, attr);
    return cJSON_IsNumber(v) || cJSON_IsBool(v) ? v : NULL;
}

// -1 while unknown.
static double number(const zb_ep_t *e, const char *attr)
{
    const cJSON *v = value(e, attr);
    return !v ? -1 : cJSON_IsBool(v) ? cJSON_IsTrue(v) : v->valuedouble;
}

static bool stale(const zb_ep_t *e, const char *attr)
{
    const cJSON *v = value(e, attr);
    return v && (v->type & STALE);
}

// The same for what is told, and so also -1 while it is only from the file.
static double now(const zb_ep_t *e, const char *attr)
{
    return stale(e, attr) ? -1 : number(e, attr);
}

void zb_ha_stale(zb_dev_t *d)
{
    for (int i = 0; i < d->n_ep; i++) {
        for (cJSON *v = d->ep[i].values ? d->ep[i].values->child : NULL; v; v = v->next) {
            v->type |= STALE;
        }
    }
}

// Whether its lamp has colours, as hueable() in web/src/devices.js: one for
// white only may claim the same cluster.
static bool colours(const zb_ep_t *e)
{
    return zb_ep_has(e, 0x0300, false) && e->device != 268 && e->device != 544 &&
           !(value(e, "CT") && !value(e, "Sat") && number(e, "X") <= 0);
}

// The endpoints a person would call a key, a socket or a channel, as keysOf()
// in web/src/devices.js; 0: none.
static what_t key_of(const char *kind, const zb_ep_t *e)
{
    const bool on_off = zb_ep_has(e, 6, false);
    if (e->id > 240) {
        return 0;
    }
    if (!strcmp(kind, "remote")) {
        return on_off || zb_ep_has(e, 6, true) || zb_ep_has(e, 5, true) || zb_ep_has(e, 18, false) || zb_ep_has(e, 1, false) ? KEY : 0;
    }
    if (!strcmp(kind, "curtain")) {
        return zb_ep_has(e, 0x0102, false) ? COVER : 0;
    }
    return !on_off ? 0
         : zb_ep_has(e, 8, false) || zb_ep_has(e, 0x0300, false) ? LAMP
         : !strcmp(kind, "plug") ? OUTLET : SWITCH;
}

static int items(const zb_dev_t *d, item_t out[ITEMS_MAX])
{
    const char *kind = zb_dev_kind(d);
    bool battery = d->battery >= 0;
    int n = 0;
    for (int i = 0; i < d->n_ep; i++) {
        const zb_ep_t *e = &d->ep[i];
        const what_t key = key_of(kind, e);
        battery |= d->sleepy && zb_ep_has(e, 1, false);
        if (key && n < ITEMS_MAX) {
            out[n++] = (item_t){.what = key, .e = e};
        }
        for (int k = 0; k < N_ROWS; k++) {
            const row_t *r = &ROWS[k];
            const bool promised = (r->cluster && zb_ep_has(e, r->cluster, false)) ||
                                  (r->zone && r->zone == d->zone_type && zb_ep_has(e, 0x0500, false));
            if ((promised || value(e, r->attr)) && n < ITEMS_MAX) {
                out[n++] = (item_t){.what = READING, .e = e, .row = r};
            }
        }
    }
    if (battery && d->n_ep && n < ITEMS_MAX) {
        out[n++] = (item_t){.what = READING, .e = &d->ep[0], .row = &BATTERY};
    }
    return n;
}

// Aqara's with two keys tell of both pressed at once as of a third one, as both()
// in web/src/devices.js.
static bool both(const zb_dev_t *d, uint8_t ep)
{
    static const char *const TWO[] = {"lumi.remote.b286", "lumi.remote.b28ac", "lumi.remote.acn004", "lumi.sensor_86sw2"};
    for (size_t i = 0; ep == 3 && i < sizeof(TWO) / sizeof(TWO[0]); i++) {
        if (!strncmp(d->model, TWO[i], strlen(TWO[i]))) {
            return true;
        }
    }
    return false;
}

// Its place among those of its kind, from 1; 0 when it is the only one.
static int place(const item_t *list, int n, const item_t *it)
{
    int at = 0, all = 0;
    for (int i = 0; i < n; i++) {
        const bool alike = it->what == READING ? list[i].row == it->row : list[i].what != READING;
        all += alike;
        at = alike && &list[i] <= it ? at + 1 : at;
    }
    return all > 1 ? at : 0;
}

// ---- What it is ----------------------------------------------------------------

void zb_ha_topic(char out[ZB_HA_TOPIC], const char *bridge, const zb_dev_t *d, const char *leaf)
{
    char ieee[17] = "";
    if (d) {
        zb_ieee_text(ieee, d->ieee);
    }
    snprintf(out, ZB_HA_TOPIC, "homeassistant/device/nami_%s%s%s/%s", bridge, d ? "_" : "", ieee, leaf);
}

static uint32_t mix(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) {
        h = (h ^ *b++) * 16777619u;
    }
    return h;
}

static uint32_t mix_text(uint32_t h, const char *t)
{
    return mix(h, t ? t : "", t ? strlen(t) + 1 : 1);
}

uint32_t zb_ha_shape(const zb_dev_t *d)
{
    item_t list[ITEMS_MAX];
    const int n = items(d, list);
    uint32_t h = 2166136261u;
    if (!n) {
        return 0;
    }
    h = mix_text(mix_text(mix_text(h, d->name), d->model), d->manuf);
    h = d->name ? h : mix(h, &d->node, sizeof(d->node));
    for (int i = 0; i < n; i++) {
        const uint8_t at[] = {(uint8_t)list[i].what, list[i].e->id, list[i].row ? (uint8_t)(list[i].row - ROWS) : 0,
                              list[i].what == LAMP && zb_ep_has(list[i].e, 0x0300, false), list[i].what == LAMP && colours(list[i].e)};
        h = mix_text(mix(h, at, sizeof(at)), list[i].e->name);
    }
    return h ? h : 1;
}

int zb_ha_parts(const zb_dev_t *d)
{
    item_t list[ITEMS_MAX];
    return d ? items(d, list) : 1;
}

static void put(cJSON *o, const char *key, const char *text)
{
    if (text) {
        cJSON_AddStringToObject(o, key, text);
    }
}

static void available(cJSON *list, const char *topic, const char *yes, const char *no)
{
    cJSON *a = cJSON_CreateObject();
    put(a, "t", topic);
    put(a, "pl_avail", yes);
    put(a, "pl_not_avail", no);
    if (!cJSON_AddItemToArray(list, a)) {
        cJSON_Delete(a);
    }
}

// What every message begins with: who it is about, who says so, and what has to
// be there for it to be there.
static cJSON *begin(const zb_dev_t *d, const zb_ha_bridge_t *b, cJSON **dev)
{
    char t[ZB_HA_TOPIC];
    cJSON *o = cJSON_CreateObject();
    *dev = cJSON_AddObjectToObject(o, "dev");
    char ieee[17] = "";
    if (d) {
        zb_ieee_text(ieee, d->ieee);
    }
    snprintf(t, sizeof(t), "nami_%s%s%s", b->id, d ? "_" : "", ieee);
    put(*dev, "ids", t);
    cJSON *from = cJSON_AddObjectToObject(o, "o");
    put(from, "name", "NamiBridge32");
    put(from, "sw", b->version);
    cJSON *list = cJSON_AddArrayToObject(o, "avty");
    snprintf(t, sizeof(t), "tele/%s/LWT", b->topic);
    available(list, t, "Online", "Offline");
    if (d) {
        // Zigbee's devices need Zigbee; Bluetooth's and lamps on the network don't.
        if (!d->ble) {
            zb_ha_topic(t, b->id, NULL, "availability");
            available(list, t, NULL, NULL);
        }
        zb_ha_topic(t, b->id, d, "availability");
        available(list, t, NULL, NULL);
        put(o, "avty_mode", "all");
    }
    return o;
}

static cJSON *bridge(const zb_ha_bridge_t *b)
{
    cJSON *dev, *o = begin(NULL, b, &dev);
    char t[ZB_HA_TOPIC];
    put(dev, "name", b->name);
    put(dev, "mf", "NamiBridge32");
    put(dev, "mdl", b->model);
    put(dev, "sw", b->version);
    put(dev, "cu", b->url);
    cJSON *c = cJSON_AddObjectToObject(cJSON_AddObjectToObject(o, "cmps"), "zigbee");
    put(c, "p", "binary_sensor");
    snprintf(t, sizeof(t), "nami_%s_zigbee", b->id);
    put(c, "uniq_id", t);
    put(c, "name", "Zigbee");
    put(c, "dev_cla", "connectivity");
    put(c, "ent_cat", "diagnostic");
    zb_ha_topic(t, b->id, NULL, "availability");
    put(c, "stat_t", t);
    put(c, "pl_on", "online");
    put(c, "pl_off", "offline");
    return o;
}

static void lamp(cJSON *c, const zb_ep_t *e)
{
    put(c, "schema", "json");
    cJSON *modes = cJSON_AddArrayToObject(c, "sup_clrm");
    if (!zb_ep_has(e, 0x0300, false)) {
        cJSON_AddItemToArray(modes, cJSON_CreateString("brightness"));
    } else {
        cJSON_AddItemToArray(modes, cJSON_CreateString("color_temp"));
        if (colours(e)) {
            cJSON_AddItemToArray(modes, cJSON_CreateString("hs"));
            cJSON_AddItemToArray(modes, cJSON_CreateString("xy"));
        }
        cJSON_AddNumberToObject(c, "min_mirs", 153);
        cJSON_AddNumberToObject(c, "max_mirs", 500);
    }
    cJSON_AddTrueToObject(c, "brightness");
    cJSON_AddNumberToObject(c, "bri_scl", 254);
}

static void reading(cJSON *c, const row_t *r)
{
    char t[64];
    put(c, "dev_cla", r->cla);
    if (r->on_off) {
        put(c, "pl_on", "1");
        put(c, "pl_off", "0");
    } else {
        put(c, "unit_of_meas", r->unit);
        put(c, "stat_cla", !strcmp(r->attr, "EnergyTotal") ? "total_increasing" : "measurement");
    }
    // What it hasn't said yet is nothing, which changes nothing there.
    snprintf(t, sizeof(t), "{{ value_json.%s | default('') }}", r->attr);
    put(c, "val_tpl", t);
}

cJSON *zb_ha_config(const zb_dev_t *d, const zb_ha_bridge_t *b)
{
    if (!d) {
        return bridge(b);
    }
    item_t list[ITEMS_MAX];
    const int n = items(d, list);
    if (!n) {
        return NULL;
    }
    char ieee[17], t[ZB_HA_TOPIC + 40], topic[ZB_HA_TOPIC], leaf[24];
    zb_ieee_text(ieee, d->ieee);
    cJSON *dev, *o = begin(d, b, &dev);
    if (d->name) {
        put(dev, "name", d->name);
    } else {
        snprintf(t, sizeof(t), "%s %s", d->model[0] ? d->model : "Zigbee", d->node != 0xFFFF ? "" : ieee);
        if (d->node != 0xFFFF) {
            snprintf(t + strlen(t), sizeof(t) - strlen(t), "%04X", d->node);
        }
        put(dev, "name", t);
    }
    put(dev, "mf", d->manuf[0] ? d->manuf : NULL);
    put(dev, "mdl", d->model[0] ? d->model : NULL);
    snprintf(t, sizeof(t), "nami_%s", b->id);
    put(dev, "via_device", t);
    cJSON *all = cJSON_AddObjectToObject(o, "cmps");
    for (int i = 0; i < n; i++) {
        static const char *const PLATFORM[] = {[LAMP] = "light", [SWITCH] = "switch", [OUTLET] = "switch", [COVER] = "cover", [KEY] = "event"};
        const item_t *it = &list[i];
        const row_t *r = it->row;
        const int at = place(list, n, it);
        char id[40];
        snprintf(id, sizeof(id), "%u%s%s", it->e->id, r ? "_" : "", r ? r->attr : "");
        cJSON *c = cJSON_AddObjectToObject(all, id);
        put(c, "p", r ? r->on_off ? "binary_sensor" : "sensor" : PLATFORM[it->what]);
        snprintf(t, sizeof(t), "nami_%s_%s_%s", b->id, ieee, id);
        put(c, "uniq_id", t);

        // One key is the device itself; of several each has its own name or number.
        if (!r && (at || it->e->name)) {
            snprintf(t, sizeof(t), "Key %d", at);
            put(c, "name", it->e->name ? it->e->name : both(d, it->e->id) ? "Both keys" : t);
        } else if (!r) {
            cJSON_AddNullToObject(c, "name");
        } else if (at) {
            snprintf(t, sizeof(t), "%u", it->e->id);
            const char *of = it->e->name ? it->e->name : t, *label = r->name ? r->name : r->attr;
            char full[sizeof(t)];
            snprintf(full, sizeof(full), "%.40s %.64s", label, of);
            put(c, "name", full);
        } else {
            put(c, "name", r->name);
        }

        snprintf(leaf, sizeof(leaf), it->what == KEY ? "%u/event" : "%u", it->e->id);
        zb_ha_topic(topic, b->id, d, leaf);
        put(c, it->what == COVER ? "pos_t" : "stat_t", topic);
        snprintf(t, sizeof(t), "cmnd/%s/%s_%u", b->topic, ieee, it->e->id);
        switch (it->what) {
        case LAMP:
            put(c, "cmd_t", t);
            lamp(c, it->e);
            break;
        case SWITCH:
        case OUTLET:
            put(c, "cmd_t", t);
            put(c, "val_tpl", "{{ value_json.state }}");
            put(c, "dev_cla", it->what == OUTLET ? "outlet" : NULL);
            break;
        case COVER:
            put(c, "cmd_t", t);
            put(c, "set_pos_t", t);
            put(c, "pos_tpl", "{{ value_json.position | default('') }}");
            break;
        case KEY:
            cJSON_AddRawToObject(c, "evt_typ", PRESSES);
            put(c, "dev_cla", "button");
            break;
        default:
            reading(c, r);
            if (r == &BATTERY) {
                put(c, "ent_cat", "diagnostic");
            }
        }
    }
    return o;
}

// ---- How it is -----------------------------------------------------------------

static double rounded(double v, double steps)
{
    return round(v * steps) / steps;
}

static void light(cJSON *o, const zb_ep_t *e)
{
    const double dim = now(e, "Dimmer"), mode = now(e, "ColorMode"), ct = now(e, "CT");
    const double hue = now(e, "Hue"), sat = now(e, "Sat"), x = now(e, "X"), y = now(e, "Y");
    if (dim > 0) {
        cJSON_AddNumberToObject(o, "brightness", dim);
    }
    if (!zb_ep_has(e, 0x0300, false)) {
        return;
    }
    const bool can = colours(e);
    if (can && mode == 0 && hue >= 0 && sat >= 0) {
        put(o, "color_mode", "hs");
        cJSON *c = cJSON_AddObjectToObject(o, "color");
        cJSON_AddNumberToObject(c, "h", rounded(hue * 360 / 254, 10));
        cJSON_AddNumberToObject(c, "s", rounded(sat * 100 / 254, 10));
    } else if (can && mode == 1 && x > 0 && y > 0) {
        put(o, "color_mode", "xy");
        cJSON *c = cJSON_AddObjectToObject(o, "color");
        cJSON_AddNumberToObject(c, "x", rounded(x / 65536, 10000));
        cJSON_AddNumberToObject(c, "y", rounded(y / 65536, 10000));
    } else if (ct > 0) {
        put(o, "color_mode", "color_temp");
        cJSON_AddNumberToObject(o, "color_temp", ct);
    }
}

cJSON *zb_ha_state(const zb_dev_t *d, const zb_ep_t *e, bool dark)
{
    item_t list[ITEMS_MAX];
    const int n = items(d, list);
    cJSON *o = NULL;
    bool old = false, some = false;
    for (int i = 0; i < n; i++) {
        const item_t *it = &list[i];
        if (it->e != e || it->what == KEY) {
            continue;
        }
        o = o ? o : cJSON_CreateObject();
        const double power = dark ? 0 : now(e, "Power"), lift = now(e, "CurrentPositionLiftPercentage");
        switch (it->what) {
        case LAMP:
        case SWITCH:
        case OUTLET:
            if (!dark && stale(e, "Power")) {
                old = true;
                // Every message about a lamp has to say this one.
                if (it->what == LAMP) {
                    cJSON_Delete(o);
                    return NULL;
                }
                break;
            }
            some = true;
            cJSON *is_on = power < 0 ? cJSON_CreateNull() : cJSON_CreateString(power > 0 ? "ON" : "OFF");
            if (!cJSON_AddItemToObject(o, "state", is_on)) { // null is "unknown"
                cJSON_Delete(is_on);
            }
            if (it->what == LAMP) {
                light(o, e);
            }
            break;
        case COVER:
            old |= stale(e, "CurrentPositionLiftPercentage");
            // Zigbee counts how far it is closed.
            if (lift >= 0 && lift <= 100) {
                cJSON_AddNumberToObject(o, "position", 100 - lift);
                some = true;
            }
            break;
        default:
            if (it->row == &BATTERY) {
                if (d->battery >= 0) {
                    cJSON_AddNumberToObject(o, "Battery", d->battery);
                }
            } else if (stale(e, it->row->attr)) {
                old = true;
            } else if (value(e, it->row->attr)) {
                double is = number(e, it->row->attr);
                // Not fully locked isn't locked, either.
                is = !strcmp(it->row->attr, "LockState") ? is != 1 : it->row->on_off ? is != 0 : is;
                cJSON_AddNumberToObject(o, it->row->attr, is);
                some = true;
            }
        }
    }
    // The server has something newer of it than the file had.
    if (old && !some) {
        cJSON_Delete(o);
        return NULL;
    }
    return o;
}

cJSON *zb_ha_event(const zb_dev_t *d, uint8_t ep, const char *press, double amount)
{
    const char *kind = zb_dev_kind(d);
    const zb_ep_t *e = NULL;
    char quoted[24];
    for (int i = 0; i < d->n_ep; i++) {
        e = d->ep[i].id == ep ? &d->ep[i] : e;
    }
    snprintf(quoted, sizeof(quoted), "\"%s\"", press);
    if (!e || key_of(kind, e) != KEY || !strstr(PRESSES, quoted)) {
        return NULL;
    }
    cJSON *o = cJSON_CreateObject();
    put(o, "event_type", press);
    if (amount >= 0) {
        cJSON_AddNumberToObject(o, "amount", amount);
    }
    return o;
}

// ---- What it is told -----------------------------------------------------------

bool zb_ha_target(const char *command, uint8_t ieee[8], uint8_t *ep)
{
    char t[17];
    if (strlen(command) < 18 || strlen(command) > 20 || command[16] != '_' ||
        strspn(command + 17, "0123456789") != strlen(command + 17)) {
        return false;
    }
    memcpy(t, command, 16);
    t[16] = 0;
    const int n = atoi(command + 17);
    *ep = (uint8_t)n;
    return n >= 1 && n <= 240 && strspn(t, "0123456789ABCDEFabcdef") == 16 && zb_ieee_parse(ieee, t);
}

// The nearest of 0 to max; -1 for what is no number.
static int32_t within(const cJSON *v, double scale, int32_t min, int32_t max)
{
    if (!cJSON_IsNumber(v)) {
        return -1;
    }
    const double n = round(v->valuedouble * scale);
    return n >= max ? max : n > min ? (int32_t)n : min; // also of what isn't a number at all
}

static const char *send(const zb_target_t *t, const char *cmd, int32_t a, int32_t b, int n)
{
    const uint32_t v[3] = {(uint32_t)a, (uint32_t)b};
    return zb_net_command(t, cmd, v, n);
}

// {"state":"ON","brightness":120,"color_temp":300} or "color" with h and s, or x
// and y. One Zigbee command each; a lamp that is off takes no colour, so it is
// switched on first, by its brightness if there is one.
static const char *tell_lamp(const zb_target_t *t, const cJSON *in)
{
#define GET(o, key) cJSON_GetObjectItemCaseSensitive(o, key)
    const cJSON *state = GET(in, "state"), *color = GET(in, "color");
    const int32_t dim = within(GET(in, "brightness"), 1, 1, 254), ct = within(GET(in, "color_temp"), 1, 50, 1000);
    const int32_t h = within(GET(color, "h"), 254.0 / 360, 0, 254), s = within(GET(color, "s"), 2.54, 0, 254);
    const int32_t x = within(GET(color, "x"), 65536, 0, 0xFEFF), y = within(GET(color, "y"), 65536, 0, 0xFEFF);
#undef GET
    const char *why = NULL;
    if (cJSON_IsString(state) && !strcmp(state->valuestring, "OFF")) {
        return send(t, "Power", 0, 0, 1);
    }
    if (!cJSON_IsString(state) || strcmp(state->valuestring, "ON")) {
        return "value";
    }
    const bool tint = ct >= 0 || (h >= 0 && s >= 0) || (x >= 0 && y >= 0);
    const cJSON *on = zb_dev_value(t->dev, t->ep, "Power");
    // Cut off by a wall switch it gets its power first: of the rest the bridge
    // only makes a note.
    const bool cut = zb_net_routed(t);
    if (cut || (dim < 0 && (!tint || !cJSON_IsNumber(on) || on->valuedouble != 1))) {
        why = send(t, "Power", 1, 0, 1);
    }
    if (!why && dim >= 0) {
        why = send(t, "Dimmer", dim, 0, 1);
    }
    if (why || !tint) {
        return why;
    }
    return ct >= 0 ? send(t, "CT", ct, 0, 1) : h >= 0 && s >= 0 ? send(t, "HueSat", h, s, 2) : send(t, "Color", x, y, 2);
}

const char *zb_ha_command(zb_dev_t *d, uint8_t ep, const char *payload)
{
    static const struct {
        const char *word, *cmd;
        int8_t v;               // -1: none
    } WORDS[] = {{"ON", "Power", 1}, {"OFF", "Power", 0}, {"OPEN", "ShutterOpen", -1}, {"CLOSE", "ShutterClose", -1}, {"STOP", "ShutterStop", -1}};
    const zb_target_t t = {.dev = d, .ep = ep};
    if (!zb_dev_ep(d, ep)) {
        return "no_endpoint";
    }
    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++) {
        if (!strcmp(payload, WORDS[i].word)) {
            return send(&t, WORDS[i].cmd, WORDS[i].v, 0, WORDS[i].v >= 0);
        }
    }
    cJSON *in = cJSON_Parse(payload);
    const int32_t open = within(in, 1, 0, 100);
    const char *why = cJSON_IsObject(in) ? tell_lamp(&t, in) : open >= 0 ? send(&t, "ShutterLift", 100 - open, 0, 1) : "value";
    cJSON_Delete(in);
    return why;
}

#endif
