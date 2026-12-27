// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_cmnd.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "zb_net_i.h"

// Bare text, as the MQTT message.
__attribute__((format(printf, 1, 2))) static cJSON *raw(const char *fmt, ...)
{
    char t[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t, sizeof(t), fmt, ap);
    va_end(ap);
    return cJSON_CreateRaw(t);
}

static cJSON *result(const char *command, const char *text)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, command, text);
    return o;
}

uint32_t zb_cmnd_number(const char *t)
{
    static const struct {
        const char *word;
        uint8_t v;
    } WORDS[] = {{"OFF", 0}, {"FALSE", 0}, {"STOP", 0}, {"OPEN", 0},   {"ON", 1},
                 {"TRUE", 1}, {"START", 1}, {"CLOSE", 1}, {"TOGGLE", 2}, {"ALL", 255}};
    for (size_t i = 0; i < sizeof(WORDS) / sizeof(WORDS[0]); i++) {
        if (!strcasecmp(t, WORDS[i].word)) {
            return WORDS[i].v;
        }
    }
    return (uint32_t)strtoul(t, NULL, 0);
}

// Somebody may write -1, or 1e30.
static uint32_t whole(double v)
{
    return v > 0 && v < 4294967296.0 ? (uint32_t)v : v > -2147483649.0 && v < 0 ? (uint32_t)(int32_t)v : 0;
}

static uint32_t number(const cJSON *v, uint32_t none)
{
    return cJSON_IsNumber(v) ? whole(v->valuedouble)
         : cJSON_IsTrue(v)   ? 1
         : cJSON_IsFalse(v)  ? 0
         : cJSON_IsString(v) ? zb_cmnd_number(v->valuestring)
                             : none;
}

// By name or address, or by its place in the list (1 is the first).
static zb_dev_t *device(const char *what, uint8_t *ep)
{
    zb_dev_t *d = zb_net_find(what, ep);
    d = d ? d : zn_other(what, ep);
    if (!d && *what && strspn(what, "0123456789") == strlen(what)) {
        int n = atoi(what);
        for (d = n > 0 ? zb_net_devices() : NULL; d && --n; d = d->next) {
        }
    }
    return d;
}

static const char *why_text(const char *why)
{
    static const char *const TEXT[][2] = {
        {"offline", "Zigbee not started"},     {"busy", "Too many commands at once"},
        {"no_endpoint", "Unknown endpoint"},   {"unknown_attribute", "Unknown attribute"},
        {"value", "Invalid parameter"},
    };
    for (size_t i = 0; i < sizeof(TEXT) / sizeof(TEXT[0]); i++) {
        if (!strcmp(why, TEXT[i][0])) {
            return TEXT[i][1];
        }
    }
    return why;
}

static int hex(const char **p, int max, uint32_t *v)
{
    int n = 0;
    *v = 0;
    for (; n < max; n++, (*p)++) {
        char c = **p;
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
              : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) {
            break;
        }
        *v = *v << 4 | (uint32_t)d;
    }
    return n;
}

static cJSON *send_object(const zb_target_t *t, const cJSON *send)
{
    int n = cJSON_GetArraySize(send);
    if (n != 1) {
        return n ? raw("Only 1 command allowed (%d)", n) : result("ZbSend", "Missing parameters");
    }
    const cJSON *c = send->child;
    uint32_t v[3] = {0};
    int count = 1;
    if (cJSON_IsString(c)) {
        char text[64];
        snprintf(text, sizeof(text), "%s", c->valuestring);
        count = 0;
        char *save = NULL;
        for (char *p = strtok_r(text, ", ", &save); p && count < 3; p = strtok_r(NULL, ", ", &save)) {
            v[count++] = zb_cmnd_number(p);
        }
    } else {
        v[0] = number(c, 0);
    }
    const char *why = zb_net_command(t, c->string, v, count);
    if (why && !strcmp(why, "unknown_command")) {
        return raw("Unrecognized zigbee command: %s", c->string);
    }
    return result("ZbSend", why ? why_text(why) : "Done");
}

// "CCCC!BB/payload": cluster, kind and command in hex.
static cJSON *send_text(const zb_target_t *t, uint32_t cluster, uint16_t manuf, const char *p)
{
    uint32_t c, cmd, byte;
    uint8_t data[ZB_APS_MAX];
    uint8_t n = 0;
    hex(&p, 4, &c);
    if (cluster != 0xFFFF && cluster != c) {
        return result("ZbSend", "No more than one cluster id per command");
    }
    char kind = *p;
    if (!kind || !strchr("_^!?", kind)) {
        return result("ZbSend", "Wrong delimiter for payload");
    }
    p++;
    hex(&p, 2, &cmd);
    if (*p == '/') {
        p++;
    }
    while (*p) {
        if (n == sizeof(data) || hex(&p, 2, &byte) != 2) {
            return result("ZbSend", "Invalid parameter");
        }
        data[n++] = (uint8_t)byte;
    }
    const char *why = zb_net_frame(t, (uint16_t)c, manuf, kind == '!' || kind == '?', kind == '^' || kind == '?',
                                   (uint8_t)cmd, data, n);
    return result("ZbSend", why ? why_text(why) : "Done");
}

static cJSON *read_attributes(const zb_target_t *t, uint32_t cluster, uint16_t manuf, const cJSON *read)
{
    const char *why = NULL;
    if (cJSON_IsObject(read)) {
        const char *names[16];
        int n = 0;
        const cJSON *a;
        cJSON_ArrayForEach(a, read)
        {
            if (n < 16) {
                names[n++] = a->string;
            }
        }
        why = n ? zb_net_read(t, names, n) : "missing";
    } else if (cluster == 0xFFFF) {
        why = "missing";
    } else {
        uint8_t b[32];
        zb_wr_t w = zb_wr(b, sizeof(b));
        if (cJSON_IsArray(read)) {
            const cJSON *a;
            cJSON_ArrayForEach(a, read)
            {
                zb_w16(&w, (uint16_t)number(a, 0));
            }
        } else {
            zb_w16(&w, (uint16_t)number(read, 0));
        }
        why = w.bad ? "value" : zb_net_frame(t, (uint16_t)cluster, manuf, false, false, ZCL_READ, b, (uint8_t)w.len);
    }
    return result("ZbSend", !why ? "Done" : !strcmp(why, "missing") ? "Missing parameters" : why_text(why));
}

static cJSON *cmnd_send(const char *payload)
{
    static const char *const KINDS[] = {"Send", "Read", "Write"};
    cJSON *in = cJSON_Parse(payload), *out = NULL;
    zb_target_t t = {0};
    const cJSON *what = NULL;
    int kind = -1, kinds = 0;
    if (!cJSON_IsObject(in)) {
        cJSON_Delete(in);
        return result("ZbSend", "Invalid JSON");
    }
    const cJSON *dev = cJSON_GetObjectItem(in, "Device"), *group = cJSON_GetObjectItem(in, "Group");
    if (dev) {
        char num[16] = "";
        if (cJSON_IsNumber(dev)) {
            snprintf(num, sizeof(num), "%u", (unsigned)whole(dev->valuedouble));
        }
        t.dev = device(cJSON_IsString(dev) ? dev->valuestring : num, &t.ep);
        if (!t.dev) {
            out = result("ZbSend", "Unknown device");
        }
    } else if (group) {
        t.group = (uint16_t)number(group, 0);
    } else {
        out = result("ZbSend", "Unknown device");
    }
    uint32_t cluster = number(cJSON_GetObjectItem(in, "Cluster"), 0xFFFF);
    uint16_t manuf = (uint16_t)number(cJSON_GetObjectItem(in, "Manuf"), 0);
    uint8_t ep = (uint8_t)number(cJSON_GetObjectItem(in, "Endpoint"), 0);
    if (!out && t.ep && ep && t.ep != ep) {
        out = result("ZbSend", "Conflicting destination endpoints");
    }
    t.ep = ep ? ep : t.ep;
    for (int i = 0; i < 3; i++) {
        const cJSON *v = cJSON_GetObjectItem(in, KINDS[i]);
        if (v) {
            kinds++;
            kind = i;
            what = v;
        }
    }
    if (out) {
        // said already
    } else if (kinds != 1) {
        out = kinds ? result("ZbSend", "Can only have one of: 'Send', 'Read' or 'Write'")
                    : raw("Missing zigbee 'Send', 'Read' or 'Write'");
    } else if (kind == 0) {
        out = cJSON_IsObject(what)   ? send_object(&t, what)
              : cJSON_IsString(what) ? send_text(&t, cluster, manuf, what->valuestring)
                                     : result("ZbSend", "Missing parameters");
    } else if (kind == 1) {
        out = read_attributes(&t, cluster, manuf, what);
    } else {
        const char *why = cJSON_IsObject(what) && what->child ? NULL : "value";
        const cJSON *a;
        cJSON_ArrayForEach(a, what)
        {
            double v = cJSON_IsNumber(a) ? a->valuedouble : number(a, 0);
            if (!why) {
                why = zb_net_write(&t, a->string, v);
            }
        }
        out = result("ZbSend", why ? why_text(why) : "Done");
    }
    cJSON_Delete(in);
    return out;
}

// The two commands of a Berry script for Tasmota, zb_switch.be, with its answers.
static cJSON *cmnd_switch(const char *payload, bool group)
{
    cJSON *in = cJSON_Parse(payload), *out = NULL;
    const cJSON *c;
    cJSON_ArrayForEach(c, (cJSON_IsObject(in) ? in : NULL))
    {
        zb_target_t t = {0};
        uint32_t v[3] = {number(c, 0)};
        const char *why;
        cJSON_Delete(out);
        if (group) {
            t.group = (uint16_t)strtoul(c->string, NULL, 0);
            why = zb_net_command(&t, "Power", v, 1);
            out = why ? result("ZbGroup", why_text(why))
                      : raw("ZbSend {\"group\":%s, \"send\":{\"Power\":\"%u\"}}", c->string, (unsigned)v[0]);
            continue;
        }
        t.dev = device(c->string, &t.ep);
        if (!t.dev) {
            out = result("ZbSwitch", "Unknown device");
            continue;
        }
        const cJSON *is = zb_dev_value(t.dev, t.ep ? t.ep : zb_net_ep_for(t.dev, 0x0006), "Power");
        if (v[0] < 2 && cJSON_IsNumber(is) && whole(is->valuedouble) == v[0] && !zb_net_routed(&t)) {
            out = raw("device:%s targetValue:%u currentValue:%u already synced", c->string, (unsigned)v[0],
                      (unsigned)v[0]);
            continue;
        }
        why = zb_net_command(&t, "Power", v, 1);
        out = why ? result("ZbSwitch", why_text(why))
                  : raw("ZbSend {\"device\":\"%s\", \"send\":{\"Power\":\"%u\"}}", c->string, (unsigned)v[0]);
    }
    cJSON_Delete(in);
    return out ? out : result(group ? "ZbGroup" : "ZbSwitch", "Invalid JSON");
}

static void add_node(cJSON *o, const zb_dev_t *d)
{
    char t[24];
    snprintf(t, sizeof(t), "0x%04X", d->node);
    cJSON_AddStringToObject(o, "Device", t);
    if (d->name) {
        cJSON_AddStringToObject(o, "Name", d->name);
    }
}

static cJSON *names(const zb_dev_t *d)
{
    cJSON *n = NULL;
    for (int i = 0; i < d->n_ep; i++) {
        if (d->ep[i].name) {
            char key[4];
            snprintf(key, sizeof(key), "%u", d->ep[i].id);
            n = n ? n : cJSON_CreateObject();
            cJSON_AddStringToObject(n, key, d->ep[i].name);
        }
    }
    return n;
}

static cJSON *status(zb_dev_t *d, int mode)
{
    cJSON *o = cJSON_CreateObject();
    add_node(o, d);
    if (mode < 2) {
        return o;
    }
    char t[24] = "0x";
    cJSON *n = names(d);
    if (n) {
        cJSON_AddItemToObject(o, "Names", n);
    }
    zb_ieee_text(t + 2, d->ieee);
    cJSON_AddStringToObject(o, "IEEEAddr", t);
    if (d->model[0]) {
        cJSON_AddStringToObject(o, "ModelId", d->model);
    }
    if (d->manuf[0]) {
        cJSON_AddStringToObject(o, "Manufacturer", d->manuf);
    }
    cJSON *eps = cJSON_AddArrayToObject(o, "Endpoints");
    for (int i = 0; i < d->n_ep; i++) {
        cJSON_AddItemToArray(eps, cJSON_CreateNumber(d->ep[i].id));
    }
    if (mode < 3) {
        return o;
    }
    for (int i = 0; i < d->n_ep; i++) {
        const cJSON *v;
        cJSON_ArrayForEach(v, d->ep[i].values)
        {
            char key[64];
            if (d->ep[i].id > 1) {
                snprintf(key, sizeof(key), "%s%u", v->string, d->ep[i].id); // Power2
            } else {
                snprintf(key, sizeof(key), "%s", v->string);
            }
            if (strcmp(key, "BatteryPercentage")) {
                cJSON_AddItemToObject(o, key, cJSON_Duplicate(v, true));
            }
        }
    }
    cJSON_AddBoolToObject(o, "Reachable", !d->failed);
    if (d->battery >= 0) {
        cJSON_AddNumberToObject(o, "BatteryPercentage", d->battery);
        if (d->battery_at) {
            cJSON_AddNumberToObject(o, "BatteryLastSeenEpoch", (double)d->battery_at);
        }
    }
    if (d->seen) {
        int64_t now = zn_utc();
        if (now >= d->seen) {
            cJSON_AddNumberToObject(o, "LastSeen", (double)(now - d->seen));
        }
        cJSON_AddNumberToObject(o, "LastSeenEpoch", (double)d->seen);
        cJSON_AddNumberToObject(o, "LinkQuality", d->lqi);
    }
    return o;
}

static cJSON *cmnd_status(const char *command, int mode, const char *payload)
{
    uint8_t ep;
    zb_dev_t *d = *payload ? device(payload, &ep) : NULL;
    if (mode && ((*payload && !d) || (!*payload && mode >= 2))) {
        return result(command, "Unknown device");
    }
    cJSON *o = cJSON_CreateObject();
    if (!mode) {
        char t[24] = "0x";
        cJSON *c = cJSON_AddObjectToObject(o, command);
        cJSON_AddStringToObject(c, "Device", "0x0000");
        zb_ieee_text(t + 2, zb_net_ieee());
        cJSON_AddStringToObject(c, "IEEEAddr", t);
        cJSON_AddNumberToObject(c, "TotalDevices", zb_net_count());
        return o;
    }
    cJSON *list = cJSON_AddArrayToObject(o, command);
    if (d) {
        cJSON_AddItemToArray(list, status(d, mode));
    } else {
        for (d = zb_net_devices(); d; d = d->next) {
            cJSON_AddItemToArray(list, status(d, mode));
        }
    }
    return o;
}

static cJSON *cmnd_name(const char *payload)
{
    char text[3 * ZB_NAME_MAX];
    snprintf(text, sizeof(text), "%s", payload);
    char *name = strchr(text, ','), *ep_text = NULL;
    if (name) {
        *name++ = 0;
        ep_text = strchr(name, ',');
        if (ep_text) {
            *ep_text++ = 0;
        }
    }
    uint8_t none;
    zb_dev_t *d = device(text, &none);
    if (!d) {
        return result("ZbName", "Unknown device");
    }
    if (name) {
        int n = ep_text ? atoi(ep_text) : 0;
        zb_ep_t *e = n > 0 && n < 256 ? zb_dev_ep(d, (uint8_t)n) : NULL;
        if (n && !e) {
            return result("ZbName", "Unknown endpoint");
        }
        // Those of Bluetooth have no short address to go by.
        if ((d->ble && !n && !*name) || !zb_name_valid(name)) {
            return result("ZbName", "Invalid parameter");
        }
        zn_event(ZB_EV_NAMING, d);
        zb_name_set(n ? &e->name : &d->name, name);
        zn_event(ZB_EV_CHANGED, d);
    }
    char key[8];
    snprintf(key, sizeof(key), "0x%04X", d->node);
    cJSON *o = cJSON_CreateObject(), *in = cJSON_AddObjectToObject(o, key), *eps = names(d);
    cJSON_AddStringToObject(in, "Name", d->name ? d->name : "");
    if (eps) {
        cJSON_AddItemToObject(in, "Names", eps);
    }
    return o;
}

cJSON *zb_cmnd(const char *command, const char *payload)
{
    if (!strcasecmp(command, "ZbSend")) {
        return cmnd_send(payload);
    }
    if (!strcasecmp(command, "ZbSwitch")) {
        return cmnd_switch(payload, false);
    }
    if (!strcasecmp(command, "ZbGroup")) {
        return cmnd_switch(payload, true);
    }
    if (!strcasecmp(command, "ZbName")) {
        return cmnd_name(payload);
    }
    if (!strcasecmp(command, "ZbPermitJoin")) {
        if (zb_net_state() != ZB_RADIO_ONLINE) {
            return result("ZbPermitJoin", "Zigbee not started");
        }
        int v = atoi(payload);
        zb_net_permit(v == 99 ? 254 : v > 0 ? 60 : 0);
        return result("ZbPermitJoin", "Done");
    }
    if (!strncasecmp(command, "ZbStatus", 8) && (!command[8] || (command[8] >= '0' && command[8] <= '3' && !command[9]))) {
        char name[] = "ZbStatus1"; // without a number it is 1
        if (command[8]) {
            name[8] = command[8];
        }
        return cmnd_status(name, name[8] - '0', payload);
    }
    return NULL;
}
