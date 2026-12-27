// SPDX-License-Identifier: GPL-3.0-or-later
// See zb_tasmota.h. The layouts are zb_radio_znp.c's.

#include "nb_features.h"
#if defined(USE_ZIGBEE_MOVE) || defined(USE_ZIGBEE_ZNP) // the radio's own link table, too

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zb_dev.h"
#include "zb_tasmota.h"

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

// "0x" and 2 * n digits, the highest byte first; out has the lowest first.
static bool hex(const cJSON *v, uint8_t *out, int n)
{
    if (!cJSON_IsString(v)) {
        return false;
    }
    const char *t = v->valuestring;
    if (t[0] != '0' || (t[1] | 0x20) != 'x' || strlen(t + 2) != (size_t)(2 * n) ||
        strspn(t + 2, "0123456789abcdefABCDEF") != (size_t)(2 * n)) {
        return false;
    }
    for (int i = 0; i < n; i++) {
        unsigned x;
        sscanf(t + 2 + 2 * i, "%2x", &x);
        out[n - 1 - i] = (uint8_t)x;
    }
    return true;
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

bool zb_tas_network(const cJSON *c, zb_network_t *n)
{
    memset(n, 0, sizeof(*n));
    uint8_t pan[2];
    const cJSON *channel = get(c, "Channel");
    if (!cJSON_IsNumber(channel) || channel->valueint < 11 || channel->valueint > 26 || !hex(get(c, "PanID"), pan, 2) ||
        !hex(get(c, "ExtPanID"), n->ext_pan, 8) || !hex(get(c, "KeyL"), n->key, 8) ||
        !hex(get(c, "KeyH"), n->key + 8, 8)) {
        return false;
    }
    n->channel = (uint8_t)channel->valueint;
    n->pan = (uint16_t)(pan[0] | pan[1] << 8);
    return n->pan && n->pan < 0xFFFE;
}

bool zb_tas_address(const cJSON *status, uint8_t ieee[8])
{
    return hex(get(status, "IEEEAddr"), ieee, 8) && zb_ieee_set(ieee);
}

static void copy_text(cJSON *to, const char *key, const cJSON *v)
{
    if (cJSON_IsString(v) && v->valuestring[0]) {
        cJSON_AddStringToObject(to, key, v->valuestring);
    }
}

static void copy_number(cJSON *to, const char *key, const cJSON *v)
{
    if (cJSON_IsNumber(v)) {
        cJSON_AddNumberToObject(to, key, v->valuedouble);
    }
}

// What kind of alarm it is: as the device had told, or from "A01.2" in what
// Tasmota keeps of each endpoint, Z_Alarm_Types in its xdrv_23_zigbee_2_devices.ino.
// Without it an alarm has no name, and many a sensor is slow to be asked.
static int alarm_kind(const cJSON *z)
{
    static const uint16_t ZONE[] = {0, 0x00D, 0x015, 0x028, 0x02A, 0x02B, 0x02C, 0x02D, 0x10F, 0x226};
    const cJSON *v = get(z, "ZoneType");
    if (cJSON_IsNumber(v) && v->valuedouble > 0 && v->valuedouble < 0xFFFF) {
        return (int)v->valuedouble;
    }
    cJSON_ArrayForEach(v, get(z, "Config"))
    {
        const char *t = cJSON_IsString(v) ? v->valuestring : "";
        if (t[0] == 'A' && strlen(t) == 5 && t[3] == '.' && t[4] > '0' && t[4] <= '9') {
            return ZONE[t[4] - '0'];
        }
    }
    return 0;
}

cJSON *zb_tas_device(const cJSON *z)
{
    uint8_t ieee[8], node[2];
    char t[20];
    if (!hex(get(z, "IEEEAddr"), ieee, 8) || !zb_ieee_set(ieee)) {
        return NULL;
    }
    cJSON *d = cJSON_CreateObject();
    zb_ieee_text(t, ieee);
    cJSON_AddStringToObject(d, "ieee", t);
    if (hex(get(z, "Device"), node, 2)) {
        cJSON_AddNumberToObject(d, "node", node[0] | node[1] << 8);
    }
    const cJSON *name = get(z, "Name"), *battery = get(z, "BatteryPercentage"), *seen = get(z, "LastSeenEpoch"), *e;
    if (cJSON_IsString(name) && zb_name_valid(name->valuestring)) {
        copy_text(d, "name", name);
    }
    copy_text(d, "model", get(z, "ModelId"));
    copy_text(d, "manuf", get(z, "Manufacturer"));
    // Asked here again once the network runs; until then a battery is the
    // best sign that it mostly sleeps.
    cJSON_AddBoolToObject(d, "sleepy", cJSON_IsNumber(battery));
    cJSON_AddBoolToObject(d, "ready", false);
    copy_number(d, "battery", battery);
    copy_number(d, "battery_at", cJSON_IsNumber(battery) ? get(z, "BatteryLastSeenEpoch") : NULL);
    copy_number(d, "seen", seen);
    const int kind = alarm_kind(z);
    if (kind) {
        cJSON_AddNumberToObject(d, "zone", kind);
    }
    copy_number(d, "lqi", cJSON_IsNumber(seen) ? get(z, "LinkQuality") : NULL);
    cJSON *eps = cJSON_AddArrayToObject(d, "eps");
    cJSON_ArrayForEach(e, get(z, "Endpoints"))
    {
        if (!cJSON_IsNumber(e) || e->valueint < 1 || e->valueint > 240) {
            continue; // 242 is Green Power's, on every newer device
        }
        cJSON *j = cJSON_CreateObject();
        cJSON_AddNumberToObject(j, "id", e->valueint);
        snprintf(t, sizeof(t), "%d", e->valueint);
        name = get(get(z, "Names"), t);
        if (cJSON_IsString(name) && zb_name_valid(name->valuestring)) {
            copy_text(j, "name", name);
        }
        cJSON_AddItemToArray(eps, j);
    }
    return d;
}

// ---- The radio, through Tasmota ---------------------------------------------------

void zb_tas_ask_nv(char out[ZB_TAS_REQ], uint16_t id)
{
    snprintf(out, ZB_TAS_REQ, "211C%02X%02X0000", id & 0xFF, id >> 8);
}

void zb_tas_ask_entry(char out[ZB_TAS_REQ], uint16_t table, uint16_t entry, uint8_t len)
{
    snprintf(out, ZB_TAS_REQ, "213301%02X%02X%02X%02X0000%02X", table & 0xFF, table >> 8, entry & 0xFF, entry >> 8, len);
}

bool zb_tas_log_next(const char *log, uint32_t *next)
{
    // "<next>}1<level>}1", then the lines
    char *end;
    const unsigned long n = strtoul(log, &end, 10);
    if (end == log || end[0] != '}' || end[1] != '1') {
        return false;
    }
    *next = (uint32_t)n;
    return true;
}

int zb_tas_reply(const char *log, bool entry, uint8_t *out, int max)
{
    const char *p = strstr(log, entry ? "\"ZbZNPReceived\":\"6133" : "\"ZbZNPReceived\":\"611C");
    if (!p) {
        return -1;
    }
    p += 21;
    const int digits = (int)strspn(p, "0123456789ABCDEFabcdef");
    uint8_t head[2] = {1, 0}; // status, length
    for (int i = 0; i < 2 && 2 * i + 1 < digits; i++) {
        unsigned x;
        sscanf(p + 2 * i, "%2x", &x);
        head[i] = (uint8_t)x;
    }
    if (head[0] || !head[1]) {
        return 0;
    }
    if (p[digits] != '"' || digits != 4 + 2 * head[1] || head[1] > max) {
        return -1; // cut off
    }
    for (int i = 0; i < head[1]; i++) {
        unsigned x;
        sscanf(p + 4 + 2 * i, "%2x", &x);
        out[i] = (uint8_t)x;
    }
    return head[1];
}

bool zb_tas_link(const uint8_t seed[ZB_KEY_LEN], const uint8_t e[ZB_TAS_LINK_LEN], zb_link_key_t *k)
{
    static const uint8_t NOBODY[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    // 1: the device has its key and didn't confirm it, 2: it did.
    if (!zb_ieee_set(e + 8) || !memcmp(e + 8, NOBODY, 8) || (e[16] != 1 && e[16] != 2) || e[18] > 15) {
        return false;
    }
    memset(k, 0, sizeof(*k));
    k->node = 0xFFFE;
    k->tx = le32(e);
    k->rx = le32(e + 4);
    memcpy(k->ieee, e + 8, 8);
    for (int i = 0; i < ZB_KEY_LEN; i++) {
        k->key[i] = seed[(i + e[18]) % ZB_KEY_LEN] ^ k->ieee[i % 8];
    }
    return true;
}

bool zb_tas_counter(const uint8_t e[ZB_TAS_COUNTER_LEN], const uint8_t ext_pan[8], uint32_t *out)
{
    if (memcmp(e + 4, ext_pan, 8)) {
        return false;
    }
    *out = le32(e);
    return true;
}

bool zb_tas_nib(const uint8_t *nib, int len, zb_network_t *n)
{
    if (len != 116 || (nib[36] | nib[37] << 8) != n->pan || memcmp(nib + 57, n->ext_pan, 8)) {
        return false;
    }
    n->channel = nib[24];
    n->update_id = nib[114];
    return n->channel >= 11 && n->channel <= 26;
}
#endif
