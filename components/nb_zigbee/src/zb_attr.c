// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_attr.h"
#include "zb_ts0601.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint16_t cluster, attr;
    uint8_t type;
    uint32_t mul;
    uint8_t div;
    const char *name;
} attr_row_t;

static const attr_row_t ATTRS[] = {
#include "zb_attr_table.inc"
};

typedef struct {
    uint16_t cluster;
    uint8_t cmd;
    uint8_t dir; // 1: to the device, 2: from it, 0x80: special
    const char *name, *payload;
} cmd_row_t;

static const cmd_row_t CMDS[] = {
#include "zb_cmd_table.inc"
};

static const attr_row_t *row_of(uint16_t cluster, uint16_t attr)
{
    int lo = 0, hi = (int)(sizeof(ATTRS) / sizeof(ATTRS[0])) - 1;
    uint32_t want = (uint32_t)cluster << 16 | attr;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint32_t k = (uint32_t)ATTRS[mid].cluster << 16 | ATTRS[mid].attr;
        if (k == want) {
            return &ATTRS[mid];
        }
        if (k < want) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return NULL;
}

const char *zb_attr_name(uint16_t cluster, uint16_t attr)
{
    const attr_row_t *r = row_of(cluster, attr);
    return r && r->name[0] ? r->name : NULL;
}

// ---- Values on their way to names ----

#define ITEMS_MAX 48

typedef struct {
    uint16_t cluster, attr;
    bool named;         // name is final; cluster and attr no longer count
    char name[40];
    cJSON *v;
    const uint8_t *raw; // octets, for the values packed in them
    uint16_t raw_len;
} item_t;

typedef struct {
    item_t it[ITEMS_MAX];
    int n;
} items_t;

// Tasmota prints two decimals at most.
static double round2(double v)
{
    return round(v * 100) / 100;
}

static cJSON *hex_value(const uint8_t *p, size_t n)
{
    if (n > 250) {
        n = 250;
    }
    char *s = malloc(2 * n + 1);
    if (!s) {
        return NULL;
    }
    for (size_t i = 0; i < n; i++) {
        snprintf(s + 2 * i, 3, "%02X", p[i]);
    }
    s[2 * n] = 0;
    cJSON *v = cJSON_CreateString(s);
    free(s);
    return v;
}

// Text from the air isn't always UTF-8; what isn't would break the JSON.
static bool utf8_ok(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        int more = p[i] < 0x80 ? 0 : p[i] >= 0xC2 && p[i] < 0xE0 ? 1 : (p[i] & 0xF0) == 0xE0 ? 2
                 : p[i] >= 0xF0 && p[i] < 0xF5 ? 3 : -1;
        if (more < 0 || i + (size_t)more >= n) {
            return false;
        }
        for (int k = 1; k <= more; k++) {
            if ((p[i + (size_t)k] & 0xC0) != 0x80) {
                return false;
            }
        }
        i += (size_t)more + 1;
    }
    return true;
}

static cJSON *text_value(const uint8_t *p, size_t n)
{
    size_t len = 0;
    while (len < n && p[len]) {
        len++;
    }
    if (!utf8_ok(p, len)) {
        return hex_value(p, n);
    }
    char *s = malloc(len + 1);
    if (!s) {
        return NULL;
    }
    memcpy(s, p, len);
    s[len] = 0;
    cJSON *v = cJSON_CreateString(s);
    free(s);
    return v;
}

static cJSON *json_of(uint8_t type, const zv_t *z)
{
    uint8_t size = zcl_type_size(type);
    if (size > 4 && size <= 8 && ((type >= 0x20 && type <= 0x2F))) {
        char hex[19] = "0x"; // integers over 32 bits are shown in hex
        for (int i = 0; i < size; i++) {
            snprintf(hex + 2 + 2 * i, 3, "%02X", z->p[size - 1 - i]);
        }
        return cJSON_CreateString(hex);
    }
    switch (z->kind) {
    case ZV_NUM:
        return cJSON_CreateNumber(z->num);
    case ZV_TEXT:
        return text_value(z->p, z->len);
    case ZV_RAW:
        return hex_value(z->p, z->len);
    default:
        return cJSON_CreateNull();
    }
}

// Takes v. NULL when full or out of memory.
static item_t *add(items_t *s, uint16_t cluster, uint16_t attr, cJSON *v)
{
    if (!v || s->n == ITEMS_MAX) {
        cJSON_Delete(v);
        return NULL;
    }
    item_t *it = &s->it[s->n++];
    *it = (item_t){.cluster = cluster, .attr = attr, .v = v};
    return it;
}

static item_t *add_named(items_t *s, const char *name, cJSON *v)
{
    item_t *it = add(s, 0, 0, v);
    if (it) {
        it->named = true;
        snprintf(it->name, sizeof(it->name), "%s", name);
    }
    return it;
}

static void add_num(items_t *s, const char *name, double v)
{
    add_named(s, name, cJSON_CreateNumber(v));
}

static void add_str(items_t *s, const char *name, const char *v)
{
    add_named(s, name, cJSON_CreateString(v));
}

static void drop(items_t *s, int i)
{
    cJSON_Delete(s->it[i].v);
    memmove(&s->it[i], &s->it[i + 1], sizeof(s->it[0]) * (size_t)(s->n - i - 1));
    s->n--;
}

static item_t *find(items_t *s, uint16_t cluster, uint16_t attr)
{
    for (int i = 0; i < s->n; i++) {
        if (!s->it[i].named && s->it[i].cluster == cluster && s->it[i].attr == attr) {
            return &s->it[i];
        }
    }
    return NULL;
}

static double num(const item_t *it)
{
    return cJSON_IsNumber(it->v) ? it->v->valuedouble : 0;
}

// A device may send any number where a small one belongs.
static int whole(double v)
{
    return v > -2e9 && v < 2e9 ? (int)v : 0;
}

static void set_num(item_t *it, double v)
{
    cJSON *n = cJSON_CreateNumber(v);
    if (n) {
        cJSON_Delete(it->v);
        it->v = n;
    }
}

static bool starts(const char *s, const char *with)
{
    return s && !strncmp(s, with, strlen(with));
}

// ---- Device specifics ----

// Percent left in a CR2032 at mv millivolts.
static int cr2032(int mv)
{
    return mv < 2100 ? 0
         : mv < 2440 ? 6 - (2440 - mv) * 6 / 340
         : mv < 2740 ? 18 - (2740 - mv) * 12 / 300
         : mv < 2900 ? 42 - (2900 - mv) * 24 / 160
         : mv < 3000 ? 100 - (3000 - mv) * 58 / 100
                     : 100;
}

static void battery_from_mv(items_t *s, double mv)
{
    add(s, 0x0001, 0x0020, cJSON_CreateNumber(mv / 100));
    add(s, 0x0001, 0x0021, cJSON_CreateNumber(cr2032((int)mv) * 2));
}

// Xiaomi and Aqara pack values into attribute FF01 of the Basic cluster.
static void lumi_ff01(items_t *s, const zb_from_t *from, const uint8_t *p, uint16_t n, uint16_t manuf)
{
    const char *m = from->model;
    zb_rd_t r = zb_rd(p, n);
    while (zb_left(&r) >= 2) {
        uint8_t id = zb_u8(&r), type = zb_u8(&r);
        zv_t z;
        if (!zcl_value(&r, type, &z)) {
            return;
        }
        uint32_t to = 0;
        double scale = 1;
        const char *name = NULL;
        if (id == 0x01) {
            battery_from_mv(s, z.num);
            continue;
        }
        if (id == 0x03) {
            name = "AqaraTemperature";
        } else if (m && (manuf == 0 || manuf == 0x115F)) {
            if (starts(m, "lumi.sensor_magnet")) {
                to = id == 0x64 ? 0x0500FFF2 : 0;
            } else if (starts(m, "lumi.sensor_smoke")) {
                name = id == 0x64 ? "SmokeDensity" : NULL;
            } else if (starts(m, "lumi.sensor_wleak")) {
                name = id == 0x64 ? "Water" : NULL;
            } else if (starts(m, "lumi.sensor_natgas")) {
                name = id == 0x64 ? "GasDensity" : NULL;
            } else if (starts(m, "lumi.sensor_ht") || !strcmp(m, "lumi.sens") || starts(m, "lumi.weather")) {
                to = id == 0x64 ? 0x04020000 : id == 0x65 ? 0x04050000 : id == 0x66 ? 0x04030000 : 0;
                scale = id == 0x66 ? 0.01 : 1;
            } else if (starts(m, "lumi.plug") || starts(m, "lumi.ctrl")) {
                to = id == 0x64 ? 0x00060000 : id == 0x98 ? 0x0B04050B : id == 0x95 ? 0x07020000 : 0;
            } else if (id >= 100) {
                char x[12];
                snprintf(x, sizeof(x), "Xiaomi_%02X", id);
                add_named(s, x, json_of(type, &z));
            }
        } else if (id >= 100) {
            char x[12];
            snprintf(x, sizeof(x), "Xiaomi_%02X", id);
            add_named(s, x, json_of(type, &z));
        }
        if (to) {
            cJSON *v = z.kind == ZV_NUM && scale != 1 ? cJSON_CreateNumber(round(z.num * scale)) : json_of(type, &z);
            add(s, (uint16_t)(to >> 16), (uint16_t)to, v);
        } else if (name) {
            add_named(s, name, json_of(type, &z));
        }
    }
}

// The older devices' FF02: a structure whose first uint16 is the battery.
static void lumi_ff02(items_t *s, const uint8_t *p, uint16_t n)
{
    zb_rd_t r = zb_rd(p, n);
    for (uint16_t count = zb_u16(&r); count && !r.bad; count--) {
        uint8_t type = zb_u8(&r);
        zv_t z;
        if (!zcl_value(&r, type, &z)) {
            return;
        }
        if (type == ZT_U16) {
            battery_from_mv(s, z.num);
            return;
        }
    }
}

static void lumi_button(items_t *s, int v)
{
    static const struct {
        int16_t v;
        const char *old_name, *what;
    } CLICKS[] = {
        {0, "action", "hold"}, {1, "click", "single"}, {2, "click", "double"}, {3, NULL, "triple"},
        {4, NULL, "quadruple"}, {16, "action", "hold"}, {17, "action", "release"}, {18, "action", "shake"},
        {255, "action", "release"},
    };
    for (size_t i = 0; i < sizeof(CLICKS) / sizeof(CLICKS[0]); i++) {
        if (CLICKS[i].v == v) {
            add_str(s, "Click", CLICKS[i].what);
            if (CLICKS[i].old_name) {
                add_str(s, CLICKS[i].old_name, CLICKS[i].what);
            }
            return;
        }
    }
    add_str(s, "Click", "release");
    add_num(s, "click", v);
}

static void lumi_cube(items_t *s, int v)
{
    const char *what = v == 0 ? "shake" : v == 2 ? "wakeup" : v == 3 ? "fall"
                     : v >= 64 && v < 128 ? "flip90" : v >= 128 && v <= 132 ? "flip180"
                     : v >= 256 && v <= 261 ? "slide" : v >= 512 && v <= 517 ? "tap" : NULL;
    if (!what) {
        return;
    }
    add_str(s, "AqaraCube", what);
    if (v >= 64) {
        add_num(s, "AqaraCubeSide", v < 128 ? v % 8 : v % 128);
    }
    if (v >= 64 && v < 128) {
        add_num(s, "AqaraCubeFromSide", (v - 64) / 8);
    }
}

static void lumi_vibration(items_t *s, int i, const uint8_t *p, uint16_t n)
{
    if (s->it[i].attr == 0x0055) {
        int v = whole(num(&s->it[i]));
        cJSON *t = cJSON_CreateString(v == 1 ? "vibrate" : v == 2 ? "tilt" : v == 3 ? "drop" : "unknown");
        if (t) {
            cJSON_Delete(s->it[i].v);
            s->it[i].v = t;
        }
        return;
    }
    if (n < 6) {
        return;
    }
    zb_rd_t r = zb_rd(p, n);
    double a[3];
    a[2] = (int16_t)zb_u16(&r);
    a[1] = (int16_t)zb_u16(&r);
    a[0] = (int16_t)zb_u16(&r);
    double deg[3];
    for (int k = 0; k < 3; k++) {
        double o1 = a[(k + 1) % 3], o2 = a[(k + 2) % 3];
        deg[k] = trunc(0.5 + atan2(a[k], sqrt(o1 * o1 + o2 * o2)) * 180 / 3.14159265358979);
    }
    cJSON *xyz = cJSON_CreateDoubleArray(a, 3);
    if (xyz) {
        cJSON_Delete(s->it[i].v);
        s->it[i].v = xyz;
    }
    add_named(s, "AqaraAngles", cJSON_CreateDoubleArray(deg, 3));
}

static void zone_status(items_t *s, uint16_t type, unsigned st)
{
    static const uint16_t KIND[][2] = {{0x000, 0}, {0x00D, 1}, {0x015, 2}, {0x028, 3}, {0x02A, 4}, {0x02B, 5},
                                       {0x02C, 6}, {0x02D, 7}, {0x10F, 8}, {0x115, 8}, {0x21D, 8}, {0x226, 9}};
    int kind = -1;
    for (size_t i = 0; i < sizeof(KIND) / sizeof(KIND[0]); i++) {
        kind = KIND[i][0] == type ? KIND[i][1] : kind;
    }
    if (kind < 0) {
        return;
    }
    uint32_t id = kind == 1 ? 0x04060000 : 0x0500FFF0 + (uint32_t)kind;
    add(s, (uint16_t)(id >> 16), (uint16_t)id, cJSON_CreateNumber(st & 1));
    if (st & 0x02) {
        char name[40];
        const char *base = zb_attr_name((uint16_t)(id >> 16), (uint16_t)id);
        snprintf(name, sizeof(name), "%s2", base ? base : "CIE");
        add_num(s, name, 1);
    }
    static const struct {
        uint8_t bit;
        const char *name;
    } FLAGS[] = {{0x04, "Tamper"}, {0x08, "BatteryLow"}, {0x40, "Failure"}, {0x80, "MainsFault"}};
    for (size_t i = 0; i < sizeof(FLAGS) / sizeof(FLAGS[0]); i++) {
        if (st & FLAGS[i].bit) {
            add_num(s, FLAGS[i].name, 1);
        }
    }
}

// ---- Commands ----

static int hex1(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Fits a payload to a pattern: fixed bytes in hex up to the first xx, yy or
// zz, which take what is there. Both may be longer than the other.
static bool fits(const char *pat, const uint8_t *p, uint16_t n, uint32_t v[3], uint8_t nv[3])
{
    memset(v, 0, 3 * sizeof(v[0]));
    memset(nv, 0, 3);
    bool fixed = true;
    for (uint16_t i = 0; i < n && pat[0] && pat[1]; i++, pat += 2) {
        if (pat[0] >= 'x' && pat[0] <= 'z') {
            int k = pat[0] - 'x';
            fixed = false;
            if (nv[k] < 4) {
                v[k] |= (uint32_t)p[i] << (8 * nv[k]);
            }
            nv[k]++;
        } else if (fixed && (hex1(pat[0]) << 4 | hex1(pat[1])) != p[i]) {
            return false;
        }
    }
    return true;
}

static const zb_driver_rule_t *synonym_for(const zb_from_t *from, uint16_t cluster, uint16_t attr);
static const zb_driver_rule_t *name_for(const zb_from_t *from, uint16_t cluster, uint16_t attr);

// What a data point of a known device stands for; 0 when it goes by its number,
// -1 when it is another key's.
static int known_point(const zb_from_t *from, uint8_t dp, uint8_t type, const uint8_t *p, uint16_t len,
                       zb_learned_t *learned, ts_value_t v[TS_VALUES])
{
    const uint8_t key = from->key ? from->key : 1;
    int n = 0;
#ifdef USE_TUYA_DEVICES
    if (!synonym_for(from, 0xEF00, (uint16_t)(type << 8 | dp))) {
        n = ts_values(from->model, from->manuf, dp, type, p, len, v);
    }
#else
    (void)dp, (void)type, (void)p, (void)len;
#endif
    const uint8_t of = n ? v[0].ep : 1;
    if (of != key) {
        learned->keys |= (uint16_t)(1 << of);
        return -1;
    }
    return n;
}

static void add_known(items_t *s, const ts_value_t *v, int n, const char *said, zb_learned_t *learned)
{
    for (int i = 0; i < n; i++) {
        const char *name = v[i].name ? v[i].name : zb_attr_name(v[i].cluster, v[i].attr);
        if (said && name && !strcmp(said, name)) {
            continue; // a driver's file has it under the same name
        }
        item_t *it = v[i].name ? NULL : find(s, v[i].cluster, v[i].attr);
        if (it) {
            set_num(it, v[i].v); // where a shade was told to go, and then where it is
        } else if (v[i].name) {
            add_num(s, name, v[i].v);
        } else {
            add(s, v[i].cluster, v[i].attr, cJSON_CreateNumber(v[i].v));
        }
        learned->command |= v[i].press;
    }
}

// Only makers whose remote is known: others with this model have on, off and
// dimming on that endpoint as well, or another number of scenes.
uint8_t zb_attr_keys(const char *model, const char *manuf)
{
    static const struct {
        const char *manuf;
        uint8_t keys;
    } ONE[] = {
        {"_TZ3000_jhqcsfp3", 8},
    };
    for (size_t i = 0; model && manuf && !strcmp(model, "TS1002") && i < sizeof(ONE) / sizeof(ONE[0]); i++) {
        if (!strcmp(manuf, ONE[i].manuf)) {
            return ONE[i].keys;
        }
    }
    return 0;
}

static void decode_command(items_t *s, const zb_from_t *from, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t *r,
                           zb_learned_t *learned)
{
    const uint8_t *p = r->p + r->pos;
    uint16_t n = zb_left(r);
    learned->command = true;
    if (cluster == 0xEF00) {
        if (h->cmd == 0x24) {
            learned->tuya_time = true;
            learned->command = false;
            return;
        }
        if (h->cmd == 1 || h->cmd == 2) {
            learned->command = false;
            zb_u16(r); // sequence number
            while (zb_left(r) >= 4) {
                uint8_t dp = zb_u8(r), type = zb_u8(r);
                uint16_t len = (uint16_t)(zb_u8(r) << 8);
                len |= zb_u8(r);
                const uint8_t *d = zb_take(r, len);
                if (!d) {
                    return;
                }
                ts_value_t known[TS_VALUES];
                const int n = known_point(from, dp, type, d, len, learned, known);
                const zb_driver_rule_t *said = n > 0 ? name_for(from, cluster, (uint16_t)(type << 8 | dp)) : NULL;
                if (n < 0 || (n && !said)) {
                    add_known(s, known, n, NULL, learned);
                    continue;
                }
                uint32_t be = 0;
                for (uint16_t i = 0; i < len && i < 4; i++) {
                    be = be << 8 | d[i];
                }
                cJSON *v = type == 0                             ? hex_value(d, len)
                         : type == 3                             ? text_value(d, len)
                         : type == 2 && len == 4                 ? cJSON_CreateNumber((int32_t)be)
                         : (type == 1 || type == 4) && len >= 1  ? cJSON_CreateNumber(d[0])
                         : type == 5 && len && len <= 4          ? cJSON_CreateNumber(be)
                                                                 : cJSON_CreateNull();
                add(s, cluster, (uint16_t)(type << 8 | dp), v);
                add_known(s, known, n, n ? said->name : NULL, learned);
            }
            return;
        }
    }
    // Which key it is comes last, after two bytes that were always 0.
    const uint8_t keys = cluster == 0x0006 && h->cmd == 0xFD && !h->from_server && n == 3 ? zb_attr_keys(from->model, from->manuf) : 0;
    const bool none = keys && (!p[2] || p[2] > keys);
    if (keys && !none && p[2] != (from->key ? from->key : 1)) {
        learned->keys |= (uint16_t)(1 << p[2]);
        return;
    }
    char raw[16];
    snprintf(raw, sizeof(raw), "%04X%c%02X", cluster, h->from_server ? '?' : '!', h->cmd);
    add_named(s, raw, hex_value(p, n));
    if (none) {
        return; // a key it doesn't have is no press of the first one
    }
    if (cluster == 0xEF00) {
        return;
    }
    uint32_t v[3];
    uint8_t nv[3];
    const cmd_row_t *c = NULL;
    for (size_t i = 0; i < sizeof(CMDS) / sizeof(CMDS[0]) && !c; i++) {
        const cmd_row_t *t = &CMDS[i];
        if (t->cluster == cluster && (t->cmd == 0xFF || t->cmd == h->cmd) && (t->dir & (h->from_server ? 2 : 1)) &&
            fits(t->payload, p, n, v, nv)) {
            c = t;
        }
    }
    if (!c) {
        return;
    }
    if (c->cmd == 0xFF) {
        v[0] = h->cmd; // "Power" and "Shutter": the command is the value
        nv[0] = 1;
        nv[1] = 0;
    }
    if (!(c->dir & 0x80)) {
        if (!nv[0]) {
            add_named(s, c->name, cJSON_CreateTrue());
        } else if (!nv[1]) {
            add_num(s, c->name, v[0]);
        } else {
            double a[3] = {v[0], v[1], v[2]};
            add_named(s, c->name, cJSON_CreateDoubleArray(a, nv[2] ? 3 : 2));
        }
        return;
    }
    char name[40];
    switch ((uint32_t)cluster << 16 | h->cmd) {
    case 0x05000000:
        learned->command = false;
        add_num(s, "ZoneStatusChange", v[0]);
        if (v[1]) {
            add_num(s, "ZoneStatusChangeExt", v[1]);
        }
        if (v[2] && v[2] != 0xFF) {
            add_num(s, "ZoneStatusChangeZone", v[2]);
        }
        zone_status(s, from->zone_type, v[0]);
        break;
    case 0x00060040:
        add_num(s, "Power", 0);
        add_num(s, "PowerEffect", v[0]);
        add_num(s, "PowerEffectVariant", v[1]);
        break;
    case 0x00060041:
        add_num(s, "Power", 1);
        add_named(s, "PowerRecallGlobalScene", cJSON_CreateTrue());
        break;
    case 0x00060042:
        add_num(s, "Power", 1);
        add_num(s, "PowerOnlyWhenOn", v[0]);
        add_num(s, "PowerOnTime", round2(v[1] / 10.0));
        add_num(s, "PowerOffWait", round2(v[2] / 10.0));
        break;
    case 0xFCCC0000:
        add_num(s, "TerncyPress", v[1]);
        add_num(s, "TerncyCount", v[0]);
        break;
    case 0x00040002: {
        learned->command = false;
        add_num(s, "GetGroupCapacity", v[0]);
        add_num(s, "GetGroupCount", v[1]);
        cJSON *a = cJSON_CreateArray();
        for (uint32_t i = 0; a && i < v[1] && 4 + 2 * i <= n; i++) {
            cJSON_AddItemToArray(a, cJSON_CreateNumber(p[2 + 2 * i] | p[3 + 2 * i] << 8));
        }
        add_named(s, c->name, a);
        break;
    }
    default: // answers about groups and scenes
        learned->command = false;
        if (cluster == 0x0004) {
            add_num(s, c->name, v[1]);
        }
        snprintf(name, sizeof(name), "%sStatus", c->name);
        add_num(s, name, v[0]);
        if (cluster == 0x0005) {
            bool members = h->cmd == 6;
            if (members) {
                add_num(s, "Capacity", v[1]);
            }
            add_num(s, "GroupId", members ? v[2] : v[1]);
            if (h->cmd != 3 && !members) {
                add_num(s, "SceneId", v[2]);
            }
        }
        break;
    }
}

// ---- Attributes ----

static void decode_attributes(items_t *s, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t *r)
{
    bool rsp = h->cmd == ZCL_READ_RSP;
    if (h->cmd == ZCL_WRITE) {
        add_str(s, "Command", "Write");
    }
    while (zb_left(r) >= (rsp ? 4 : 3)) {
        uint16_t id = zb_u16(r);
        if (rsp && zb_u8(r) != 0) {
            continue; // unsupported or refused: nothing follows
        }
        uint8_t type = zb_u8(r);
        // Xiaomi's packed values claim to be text.
        if (cluster == 0 && id == 0xFF01 && type == ZT_STRING) {
            type = ZT_OCTSTR;
        }
        zv_t z;
        if (!zcl_value(r, type, &z)) {
            return;
        }
        item_t *it = add(s, cluster, id, json_of(type, &z));
        if (it && z.kind == ZV_RAW) {
            it->raw = z.p;
            it->raw_len = z.len;
        } else if (it && cluster == 0x0101 && id == 0x0508) {
            it->raw = z.p; // 48 bits holding three axes
            it->raw_len = z.len;
        }
    }
}

static void copy_text(char *out, size_t len, const item_t *it)
{
    if (cJSON_IsString(it->v)) {
        snprintf(out, len, "%s", it->v->valuestring);
        // Some devices end their names with spaces.
        for (size_t n = strlen(out); n && out[n - 1] == ' '; n--) {
            out[n - 1] = 0;
        }
    }
}

static void specials(items_t *s, const zb_from_t *from, uint16_t manuf)
{
    for (int i = 0; i < s->n; i++) {
        item_t *it = &s->it[i];
        if (it->named) {
            continue;
        }
        switch ((uint32_t)it->cluster << 16 | it->attr) {
        case 0x0000FF01:
            if (it->raw) {
                lumi_ff01(s, from, it->raw, it->raw_len, manuf);
            }
            break;
        case 0x0000FF02:
            if (it->raw) {
                lumi_ff02(s, it->raw, it->raw_len);
            }
            drop(s, i--);
            break;
        case 0x00120055:
            if (starts(from->model, "lumi.sensor_cube")) {
                lumi_cube(s, whole(num(it)));
                drop(s, i--);
            } else if (starts(from->model, "lumi.remote") || starts(from->model, "lumi.sensor_swit")) {
                // 0xFFFF is "no value" for the type, and 255 means released.
                lumi_button(s, cJSON_IsNumber(it->v) ? whole(num(it)) : 255);
            }
            break;
        case 0x01010055:
        case 0x01010508:
            lumi_vibration(s, i, it->raw, it->raw_len);
            break;
        case 0x000C0055:
            if (starts(from->model, "lumi.sensor_cube")) {
                it->attr = 0xFF55;
            } else if (starts(from->model, "lumi.ctrl")) {
                it->cluster = 0x0B04;
                it->attr = 0x050B;
            }
            break;
        default:
            break;
        }
    }
}

// The two drivers every Tasmota has built in.
static void builtin_synonyms(item_t *it, const char *model)
{
    if (starts(model, "lumi.sensor_magnet") && it->cluster == 0x0006 && it->attr == 0) {
        it->cluster = 0x0500;
        it->attr = 0xFFF2;
    } else if ((starts(model, "TRADFRI") || starts(model, "SYMFONISK")) && it->cluster == 0x0001 &&
               it->attr == 0x0021) {
        set_num(it, num(it) * 2); // IKEA's remotes report half
    }
}

// An uploaded driver goes before our own, attribute by attribute: whatever it
// says about one, ours says nothing about that one.
static const zb_driver_rule_t *synonym_for(const zb_from_t *from, uint16_t cluster, uint16_t attr)
{
    const zb_driver_rule_t *r = zb_driver_synonym(from->drivers, from->model, from->manuf, cluster, attr);
    if (r || zb_driver_attr(from->drivers, from->model, from->manuf, cluster, attr)) {
        return r;
    }
    return zb_driver_synonym(from->own, from->model, from->manuf, cluster, attr);
}

static const zb_driver_rule_t *name_for(const zb_from_t *from, uint16_t cluster, uint16_t attr)
{
    const zb_driver_rule_t *r = zb_driver_attr(from->drivers, from->model, from->manuf, cluster, attr);
    return r ? r : zb_driver_attr(from->own, from->model, from->manuf, cluster, attr);
}

static void synonyms(items_t *s, const zb_from_t *from)
{
    for (int i = 0; i < s->n; i++) {
        item_t *it = &s->it[i];
        if (it->named) {
            continue;
        }
        const zb_driver_rule_t *r = synonym_for(from, it->cluster, it->attr);
        if (!r) {
            builtin_synonyms(it, from->model);
        } else if (r->to_attr == 0xFFFF) {
            drop(s, i--);
        } else {
            it->cluster = r->to_cluster;
            it->attr = r->to_attr;
            if (cJSON_IsNumber(it->v) && (r->mul != 1 || r->div != 1 || r->add)) {
                set_num(it, num(it) * r->mul / r->div + r->add);
            }
        }
    }
}

static void computed(items_t *s, const zb_from_t *from, zb_learned_t *learned)
{
    for (int i = 0; i < s->n; i++) {
        item_t *it = &s->it[i];
        if (it->named) {
            continue;
        }
        switch ((uint32_t)it->cluster << 16 | it->attr) {
        case 0x00010020:
            if (cJSON_IsNumber(it->v) && !find(s, 0x0001, 0x0021)) {
                add(s, 0x0001, 0x0021, cJSON_CreateNumber(cr2032(whole(num(it) * 100)) * 2));
            }
            break;
        case 0x05000001:
            learned->zone_type = cJSON_IsNumber(it->v) ? (uint16_t)whole(num(it)) : 0xFFFF;
            break;
        case 0x05000002:
            zone_status(s, from->zone_type, (unsigned)whole(num(it)));
            break;
        default:
            if (it->cluster == 0x0B04 && it->attr >= 0x0600 && it->attr <= 0x0605) {
                learned->ac_index = (int8_t)(it->attr - 0x0600);
                learned->ac_value = (uint16_t)whole(num(it));
            }
            break;
        }
    }
}

// A device reading our attributes: which ones it asked for, as Tasmota tells it.
static void decode_read(items_t *s, uint16_t cluster, zb_rd_t *r)
{
    cJSON *ids = cJSON_CreateArray();
    cJSON *names = cJSON_CreateObject();
    while (ids && names && zb_left(r) >= 2) {
        uint16_t id = zb_u16(r);
        cJSON_AddItemToArray(ids, cJSON_CreateNumber(id));
        const char *name = zb_attr_name(cluster, id);
        if (name) {
            cJSON_AddTrueToObject(names, name);
        }
    }
    add_num(s, "Cluster", cluster);
    add_named(s, "Read", ids);
    if (names && names->child) {
        add_named(s, "ReadNames", names);
    } else {
        cJSON_Delete(names);
    }
}

// Scales, names, and picks up what the frame says about the device.
static cJSON *finish(items_t *s, const zb_from_t *from, zb_learned_t *learned)
{
    cJSON *out = cJSON_CreateObject();
    for (int i = 0; i < s->n; i++) {
        item_t *it = &s->it[i];
        double mul = 1, plus = 0;
        const char *name = it->named ? it->name : NULL;
        char key[16];
        if (!it->named) {
            uint32_t id = (uint32_t)it->cluster << 16 | it->attr;
            const zb_driver_rule_t *d = name_for(from, it->cluster, it->attr);
            const attr_row_t *t = d ? NULL : row_of(it->cluster, it->attr);
            if (id == 0x00068000 && from->manuf && !strncmp(from->manuf, "_T", 2)) {
                t = NULL; // "Power" is for Xiaomi's buttons; here it is the lock
            }
            if (id == 0x00000004) {
                copy_text(learned->manuf, sizeof(learned->manuf), it);
            } else if (id == 0x00000005) {
                copy_text(learned->model, sizeof(learned->model), it);
            } else if (id == 0x00010021 && cJSON_IsNumber(it->v)) {
                // Both at zero is a device that doesn't know.
                const item_t *volt = find(s, 0x0001, 0x0020);
                if (num(it) > 0 || !volt || num(volt) > 0) {
                    learned->battery = (int16_t)whole(num(it) / 2);
                }
            } else if (id == 0x0B040505 || id == 0x0B040508 || id == 0x0B04050B) {
                int k = id == 0x0B040505 ? 0 : id == 0x0B040508 ? 2 : 4;
                mul = (from->ac[k] ? from->ac[k] : 1) / (double)(from->ac[k + 1] ? from->ac[k + 1] : 1);
            }
            if (d) {
                mul *= (double)d->mul / d->div;
                plus = d->add;
                name = d->name;
            } else if (t) {
                if (!t->mul) {
                    continue; // Tasmota hides it
                }
                mul *= (double)t->mul / t->div;
                name = t->name[0] ? t->name : NULL;
            }
            if (!name) {
                snprintf(key, sizeof(key), "%04X/%04X", it->cluster, it->attr);
                name = key;
            }
        }
        cJSON *v;
        if (cJSON_IsNumber(it->v)) {
            v = cJSON_CreateNumber(round2(it->v->valuedouble * mul + plus));
        } else {
            v = it->v;
            it->v = NULL;
        }
        if (v && !cJSON_AddItemToObject(out, name, v)) {
            cJSON_Delete(v);
        }
    }
    return out;
}

cJSON *zb_attr_decode(const zb_from_t *from, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t *payload,
                      zb_learned_t *learned, bool *merge)
{
    *learned = (zb_learned_t){.zone_type = 0xFFFF, .ac_index = -1, .battery = -1};
    *merge = false;
    items_t *s = calloc(1, sizeof(*s));
    if (!s) {
        return NULL;
    }
    if (h->cluster_specific) {
        decode_command(s, from, cluster, h, payload, learned);
    } else if (h->cmd == ZCL_REPORT || h->cmd == ZCL_WRITE || h->cmd == ZCL_READ_RSP) {
        decode_attributes(s, cluster, h, payload);
        *merge = cluster != 0 && h->cmd != ZCL_WRITE;
    } else if (h->cmd == ZCL_READ) {
        decode_read(s, cluster, payload);
    }
    specials(s, from, h->manuf);
    for (int i = 0; i < s->n; i++) {
        // -100 C is what lumi.weather sends when it doesn't know.
        if (!s->it[i].named && s->it[i].cluster == 0x0402 && s->it[i].attr == 0 && num(&s->it[i]) <= -10000) {
            drop(s, i--);
        }
    }
    synonyms(s, from);
    computed(s, from, learned);
    cJSON *out = finish(s, from, learned);
    for (int i = 0; i < s->n; i++) {
        cJSON_Delete(s->it[i].v);
    }
    free(s);
    if (out && !out->child) {
        cJSON_Delete(out);
        out = NULL;
    }
    return out;
}

static bool same_word(const char *a, const char *b)
{
    while (*a && (*a | 32) == (*b | 32)) {
        a++;
        b++;
    }
    return !*a && !*b;
}

bool zb_attr_find(const zb_from_t *from, const char *name, zb_attr_ref_t *out)
{
    *out = (zb_attr_ref_t){.type = ZT_UNKNOWN, .scale = 1};
    unsigned c, a, t;
    int n = 0;
    if (sscanf(name, "%4x/%4x%n", &c, &a, &n) == 2 && n == 9) {
        out->cluster = (uint16_t)c;
        out->attr = (uint16_t)a;
        const attr_row_t *r = row_of(out->cluster, out->attr);
        if (name[n] == '%' && sscanf(name + n + 1, "%2x", &t) == 1) {
            out->type = (uint8_t)t;
        } else if (name[n]) {
            return false;
        } else if (r) {
            out->type = r->type;
        }
        return true;
    }
    const zb_driver_rule_t *d = zb_driver_by_name(from->drivers, from->model, from->manuf, name);
    d = d ? d : zb_driver_by_name(from->own, from->model, from->manuf, name);
    if (d) {
        *out = (zb_attr_ref_t){.cluster = d->cluster, .attr = d->attr, .type = d->type, .manuf = d->manuf,
                               .scale = (double)d->mul / d->div, .add = d->add};
        return true;
    }
    for (size_t i = 0; i < sizeof(ATTRS) / sizeof(ATTRS[0]); i++) {
        const attr_row_t *r = &ATTRS[i];
        if (r->mul && same_word(r->name, name)) {
            *out = (zb_attr_ref_t){.cluster = r->cluster, .attr = r->attr, .type = r->type,
                                   .scale = (double)r->mul / r->div};
            return true;
        }
    }
    return false;
}

bool zb_command_build(const char *name, const uint32_t v[3], int n, uint16_t *cluster, uint8_t *cmd, zb_wr_t *payload)
{
    for (size_t i = 0; i < sizeof(CMDS) / sizeof(CMDS[0]); i++) {
        const cmd_row_t *c = &CMDS[i];
        if (!(c->dir & 1) || !c->name[0] || c->cluster == 0xF021 || !same_word(c->name, name) ||
            !strcmp(c->payload, "_")) {
            continue;
        }
        uint32_t x[3] = {n > 0 ? v[0] : 0, n > 1 ? v[1] : 0, n > 2 ? v[2] : 0};
        *cluster = c->cluster;
        *cmd = c->cmd;
        if (c->cmd == 0xFF) { // the first value is the command
            *cmd = (uint8_t)x[0];
            x[0] = x[1];
            x[1] = x[2];
        }
        for (const char *p = c->payload; p[0] && p[1]; p += 2) {
            if (p[0] >= 'x' && p[0] <= 'z') {
                int k = p[0] - 'x';
                zb_w8(payload, (uint8_t)x[k]);
                x[k] >>= 8;
            } else {
                zb_w8(payload, (uint8_t)(hex1(p[0]) << 4 | hex1(p[1])));
            }
        }
        return !payload->bad;
    }
    return false;
}

// ---- Messages ----

bool zb_report_conflicts(const zb_report_t *r, const cJSON *values, uint8_t ep, uint16_t group)
{
    if (!r->values) {
        return false;
    }
    if (r->ep != ep || (r->group && group && r->group != group)) {
        return true;
    }
    for (const cJSON *v = values->child; v; v = v->next) {
        const cJSON *old = cJSON_GetObjectItemCaseSensitive(r->values, v->string);
        if (old && !cJSON_Compare(old, v, true)) {
            return true;
        }
    }
    return false;
}

void zb_report_add(zb_report_t *r, cJSON *values, uint8_t ep, uint16_t group, uint8_t lqi, uint32_t now_ms)
{
    if (!r->values) {
        r->values = values;
    } else {
        while (values->child) {
            cJSON *v = cJSON_DetachItemViaPointer(values, values->child);
            cJSON *old = cJSON_GetObjectItemCaseSensitive(r->values, v->string);
            // Both keep v's name; the calls that take a name would copy it
            // after freeing it.
            if (old) {
                cJSON_ReplaceItemViaPointer(r->values, old, v);
            } else {
                cJSON_AddItemToArray(r->values, v);
            }
        }
        cJSON_Delete(values);
    }
    r->ep = ep;
    if (group) {
        r->group = group;
    }
    r->lqi = lqi;
    r->due_ms = now_ms + ZB_MERGE_MS;
}

void zb_report_clear(zb_report_t *r)
{
    cJSON_Delete(r->values);
    memset(r, 0, sizeof(*r));
}

char *zb_report_text(const zb_report_t *r, uint16_t node, const char *name, int battery)
{
    char addr[8];
    snprintf(addr, sizeof(addr), "0x%04X", node);
    cJSON *root = cJSON_CreateObject();
    cJSON *rec = cJSON_AddObjectToObject(root, "ZbReceived");
    cJSON *dev = cJSON_AddObjectToObject(rec, name && *name ? name : addr);
    cJSON_AddStringToObject(dev, "Device", addr);
    if (name && *name) {
        cJSON_AddStringToObject(dev, "Name", name);
    }
    for (const cJSON *v = r->values ? r->values->child : NULL; v; v = v->next) {
        cJSON_AddItemToObject(dev, v->string, cJSON_Duplicate(v, true));
    }
    if (battery >= 0 && !cJSON_GetObjectItemCaseSensitive(dev, "BatteryPercentage")) {
        cJSON_AddNumberToObject(dev, "BatteryPercentage", battery);
    }
    cJSON_AddNumberToObject(dev, "Endpoint", r->ep);
    if (r->group) {
        cJSON_AddNumberToObject(dev, "Group", r->group);
    }
    cJSON_AddNumberToObject(dev, "LinkQuality", r->lqi);
    char *s = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return s;
}

void zb_topic_level(char *out, size_t len, const char *name, uint16_t node)
{
    if (!name || !*name) {
        snprintf(out, len, "%04X", node);
        return;
    }
    snprintf(out, len, "%s", name);
    for (char *p = out; *p; p++) {
        if (*p == '+' || *p == '#' || *p == ' ') {
            *p = '_';
        }
    }
}

char *zb_value_text(const cJSON *v)
{
    if (cJSON_IsString(v)) {
        char *s = malloc(strlen(v->valuestring) + 1);
        return s ? strcpy(s, v->valuestring) : NULL;
    }
    return cJSON_PrintUnformatted(v);
}
