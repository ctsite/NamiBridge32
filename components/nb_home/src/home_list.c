// SPDX-License-Identifier: GPL-3.0-or-later
//
// {"auto":true,"chosen":true,"aid":9,"ep":17,"devices":{"<ieee>":
//  {"out":true,"keys_out":[2],"aid":3,"eps":{"1.2":5,"2.2":6}}}}
//
// Nothing is shown of a device with "out", and of its keys_out either. In "eps" is
// the endpoint and what of it (HM_* in zb_home.h). Keys of other versions stay.
#include "home_list.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static uint32_t number(const cJSON *o, const char *key)
{
    const cJSON *v = get(o, key);
    return cJSON_IsNumber(v) && v->valuedouble >= 1 && v->valuedouble <= HOME_LAST ? (uint32_t)v->valuedouble : 0;
}

static bool put(cJSON *o, const char *key, cJSON *v)
{
    cJSON_DeleteItemFromObjectCaseSensitive(o, key);
    if (!v || !cJSON_AddItemToObject(o, key, v)) {
        cJSON_Delete(v);
        return false;
    }
    return true;
}

static uint32_t more(uint32_t a, uint32_t b)
{
    return a > b ? a : b;
}

// What is in there counts as well: a number that somebody has is never the next.
static void count_on(cJSON *doc, uint32_t aid, uint32_t ep)
{
    const cJSON *d, *e;
    aid = more(more(aid, number(doc, "aid")), HOME_FIRST_AID);
    ep = more(more(ep, number(doc, "ep")), HOME_FIRST_EP);
    cJSON_ArrayForEach(d, get(doc, "devices"))
    {
        aid = more(aid, number(d, "aid") + 1);
        cJSON_ArrayForEach(e, get(d, "eps"))
        {
            ep = more(ep, cJSON_IsNumber(e) && e->valuedouble >= 1 && e->valuedouble <= HOME_LAST ? (uint32_t)e->valuedouble + 1 : 0);
        }
    }
    put(doc, "aid", cJSON_CreateNumber(aid));
    put(doc, "ep", cJSON_CreateNumber(ep));
}

bool home_list_load(home_list_t *l, const char *text, uint32_t aid, uint32_t ep)
{
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    if (cJSON_IsObject(doc)) {
        aid = ep = 0;           // the file is never behind what it gave
    } else {
        cJSON_Delete(doc);
        doc = cJSON_CreateObject();
    }
    if (!cJSON_IsObject(get(doc, "devices"))) {
        put(doc, "devices", cJSON_CreateObject());
    }
    count_on(doc, aid, ep);
    *l = (home_list_t){.doc = doc};
    return get(doc, "devices") && number(doc, "aid") && number(doc, "ep");
}

void home_list_free(home_list_t *l)
{
    cJSON_Delete(l->doc);
    l->doc = NULL;
}

char *home_list_text(const home_list_t *l)
{
    return cJSON_PrintUnformatted(l->doc);
}

void home_list_marks(const home_list_t *l, uint32_t *aid, uint32_t *ep)
{
    *aid = number(l->doc, "aid");
    *ep = number(l->doc, "ep");
}

bool home_list_chosen(const home_list_t *l)
{
    return cJSON_IsTrue(get(l->doc, "chosen"));
}

bool home_list_auto(const home_list_t *l)
{
    return !cJSON_IsFalse(get(l->doc, "auto"));
}

static cJSON *device(const home_list_t *l, const char *ieee)
{
    return get(get(l->doc, "devices"), ieee);
}

bool home_list_known(const home_list_t *l, const char *ieee)
{
    return device(l, ieee);
}

bool home_list_know(home_list_t *l, const char *ieee, bool out)
{
    if (device(l, ieee)) {
        return true;
    }
    cJSON *d = cJSON_CreateObject();
    if (!d || (out && !cJSON_AddTrueToObject(d, "out")) || !cJSON_AddItemToObject(get(l->doc, "devices"), ieee, d)) {
        cJSON_Delete(d);
        return false;
    }
    l->changed = true;
    return true;
}

void home_list_forget(home_list_t *l, const char *ieee)
{
    if (device(l, ieee)) {
        cJSON_DeleteItemFromObjectCaseSensitive(get(l->doc, "devices"), ieee);
        l->changed = true;
    }
}

bool home_list_out(const home_list_t *l, const char *ieee, uint8_t ep)
{
    const cJSON *d = device(l, ieee), *k;
    if (cJSON_IsTrue(get(d, "out"))) {
        return true;
    }
    cJSON_ArrayForEach(k, get(d, "keys_out"))
    {
        if (ep && cJSON_IsNumber(k) && k->valuedouble == ep) {
            return true;
        }
    }
    return false;
}

// The next one is counted on first, in its place, which takes no memory: when there
// is none for the rest a number is lost, and none is ever given twice.
static uint16_t give(home_list_t *l, cJSON *to, const char *key, const char *counter)
{
    const uint32_t n = number(l->doc, counter);
    if (!n || n >= HOME_LAST) {
        return 0;
    }
    cJSON_SetNumberValue(get(l->doc, counter), n + 1);
    l->changed = true;
    return put(to, key, cJSON_CreateNumber(n)) ? (uint16_t)n : 0;
}

uint16_t home_list_aid(home_list_t *l, const char *ieee)
{
    cJSON *d = device(l, ieee);
    const uint32_t had = number(d, "aid");
    return had || !d ? (uint16_t)had : give(l, d, "aid", "aid");
}

static void key_of(char out[12], uint8_t ep, uint8_t what)
{
    snprintf(out, 12, "%u.%u", ep, what);
}

uint16_t home_list_ep_had(const home_list_t *l, const char *ieee, uint8_t ep, uint8_t what)
{
    char key[12];
    key_of(key, ep, what);
    return (uint16_t)number(get(device(l, ieee), "eps"), key);
}

uint16_t home_list_ep(home_list_t *l, const char *ieee, uint8_t ep, uint8_t what)
{
    cJSON *d = device(l, ieee), *eps = get(d, "eps");
    const uint16_t had = home_list_ep_had(l, ieee, ep, what);
    if (had || !d) {
        return had;
    }
    if (!cJSON_IsObject(eps)) {
        put(d, "eps", cJSON_CreateObject());
        eps = get(d, "eps");
    }
    char key[12];
    key_of(key, ep, what);
    return eps ? give(l, eps, key, "ep") : 0;
}

// "<ieee>" or "<ieee>/<endpoint>"; 0: all of it, -1: neither.
static int id_of(const cJSON *v, char ieee[17])
{
    const char *t = cJSON_IsString(v) ? v->valuestring : "";
    const size_t n = strspn(t, "0123456789ABCDEF");
    if (n != 16 || (t[16] && t[16] != '/')) {
        return -1;
    }
    memcpy(ieee, t, 16);
    ieee[16] = 0;
    if (!t[16]) {
        return 0;
    }
    const char *e = t + 17;
    const int ep = strlen(e) <= 3 && strspn(e, "0123456789") == strlen(e) ? atoi(e) : 0;
    return ep >= 1 && ep <= 240 ? ep : -1;
}

const char *home_list_put(home_list_t *l, const cJSON *body)
{
    const cJSON *out = get(body, "out"), *on = get(body, "auto"), *v;
    char ieee[17];
    if ((out && !cJSON_IsArray(out)) || (on && !cJSON_IsBool(on)) || (!out && !on)) {
        return "bad_request";
    }
    cJSON_ArrayForEach(v, out)
    {
        if (id_of(v, ieee) < 0) {
            return "bad_request";
        }
    }
    // Changed in a copy, or a lack of memory in the middle would show what
    // somebody has taken away.
    cJSON *doc = cJSON_Duplicate(l->doc, true), *d;
    bool ok = doc;
    if (ok && on) {
        ok = put(doc, "auto", cJSON_CreateBool(cJSON_IsTrue(on)));
    }
    if (ok && out) {
        cJSON_ArrayForEach(d, get(doc, "devices"))
        {
            cJSON_DeleteItemFromObjectCaseSensitive(d, "out");
            cJSON_DeleteItemFromObjectCaseSensitive(d, "keys_out");
        }
        cJSON_ArrayForEach(v, out)
        {
            const int ep = id_of(v, ieee);
            d = get(get(doc, "devices"), ieee);
            if (d && !ep) {
                ok &= put(d, "out", cJSON_CreateTrue());
            } else if (d) {
                cJSON *keys = get(d, "keys_out");
                keys = keys ? keys : cJSON_AddArrayToObject(d, "keys_out");
                cJSON *k = cJSON_CreateNumber(ep);
                if (!k || !keys || !cJSON_AddItemToArray(keys, k)) {
                    cJSON_Delete(k);
                    ok = false;
                }
            }
        }
        ok &= put(doc, "chosen", cJSON_CreateTrue());
    }
    if (!ok) {
        cJSON_Delete(doc);
        return "memory";
    }
    cJSON_Delete(l->doc);
    l->doc = doc;
    l->changed = true;
    return NULL;
}

void home_list_json(const home_list_t *l, cJSON *o)
{
    const cJSON *d, *k;
    cJSON_AddBoolToObject(o, "auto", home_list_auto(l));
    if (!home_list_chosen(l)) {
        cJSON_AddTrueToObject(o, "first");
    }
    cJSON *out = cJSON_AddArrayToObject(o, "out");
    cJSON_ArrayForEach(d, get(l->doc, "devices"))
    {
        if (cJSON_IsTrue(get(d, "out"))) {
            cJSON_AddItemToArray(out, cJSON_CreateString(d->string));
            continue;
        }
        cJSON_ArrayForEach(k, get(d, "keys_out"))
        {
            char id[24];
            snprintf(id, sizeof(id), "%.16s/%d", d->string, cJSON_IsNumber(k) ? k->valueint : 0);
            cJSON_AddItemToArray(out, cJSON_CreateString(id));
        }
    }
}

void home_list_propose(const home_list_t *l, cJSON *o, int max)
{
    cJSON *out = get(o, "out");
    const cJSON *i;
    int used = 0;
    // First what those take that somebody has decided about.
    for (int known = 1; known >= 0; known--) {
        cJSON_ArrayForEach(i, get(o, "items"))
        {
            char ieee[17];
            if (id_of(get(i, "id"), ieee) || get(i, "no") || home_list_known(l, ieee) != known) {
                continue;
            }
            int n = get(i, "n") ? get(i, "n")->valueint : 0;
            // Its keys are behind it.
            for (const cJSON *k = i->next; k; k = k->next) {
                char same[17];
                const int ep = id_of(get(k, "id"), same);
                if (ep <= 0 || strcmp(same, ieee)) {
                    break;
                }
                n += home_list_out(l, ieee, (uint8_t)ep) || !get(k, "n") ? 0 : get(k, "n")->valueint;
            }
            if (known) {
                used += home_list_out(l, ieee, 0) ? 0 : n;
            } else if (!home_list_auto(l) || get(i, "quiet") || used + n > max) {
                cJSON_AddItemToArray(out, cJSON_CreateString(ieee));
            } else {
                used += n;
            }
        }
    }
}
