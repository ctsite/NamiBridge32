// SPDX-License-Identifier: GPL-3.0-or-later
//
// Zigbee groups: which endpoints belong to which, and what they are called.
// The devices keep their memberships themselves; the document is what the
// page shows and what a device that was paired again is told once more.
//
//   {"groups":[{"id":100,"name":"Upstairs","members":[{"dev","ep"}]}]}
//
// With USE_GROUPS_FOUND every device that listens is asked, too, which groups
// it is in: those made by a bridge before, or by a remote, are then listed as
// well, without a name. An answer only ever adds a member. "rev" goes out with
// the document and comes back with a changed one, so that a list from before
// such an answer doesn't put a device out of its group.

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "nb_bridge_i.h"
#include "nb_fs.h"

static const char *TAG = "groups";
#define FILE_NAME "groups.json"
#define FILE_MAX (24 * 1024)
#define OPS_MAX 96
#define GROUPS_MAX 32
#define ARRIVES_MS 25000        // or the device is known to have missed it
#define TELL_AGAIN_MS 10000
#define SAVE_MS 5000
#define AGAIN_MS 60000          // after a write that failed

typedef struct {
    uint8_t ieee[8];
    uint8_t ep;
    uint16_t group;
    bool add;
    bool told, sent;            // once at least; and it is on its way
    uint32_t told_ms;
} op_t;

static cJSON *s_doc;
static op_t s_op[OPS_MAX];      // still to be told to devices
static int s_n;
static uint32_t s_rev;          // of the document
static bool s_save;             // members were found: to be stored
static uint32_t s_save_ms, s_pause;

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

int groups_count(void)
{
    return cJSON_GetArraySize(get(s_doc, "groups"));
}

cJSON *groups_json(void)
{
    cJSON *o = cJSON_Duplicate(s_doc, true);
    if (o && !cJSON_AddNumberToObject(o, "rev", s_rev)) {
        cJSON_Delete(o); // without it, what comes back couldn't be told from an old one
        o = NULL;
    }
    return o;
}

bool groups_known(uint16_t id)
{
    const cJSON *g;
    cJSON_ArrayForEach(g, get(s_doc, "groups"))
    {
        if ((uint16_t)get(g, "id")->valuedouble == id) {
            return true;
        }
    }
    return false;
}

static bool member(const cJSON *m, uint8_t ieee[8], uint8_t *ep)
{
    const cJSON *dev = get(m, "dev"), *e = get(m, "ep");
    if (!cJSON_IsString(dev) || !zb_ieee_parse(ieee, dev->valuestring) || !cJSON_IsNumber(e) || e->valuedouble < 1 ||
        e->valuedouble > 240) {
        return false;
    }
    *ep = (uint8_t)e->valuedouble;
    return true;
}

static bool has(const cJSON *doc, uint16_t id, const uint8_t ieee[8], uint8_t ep)
{
    const cJSON *g, *m;
    cJSON_ArrayForEach(g, get(doc, "groups"))
    {
        if ((uint16_t)get(g, "id")->valuedouble != id) {
            continue;
        }
        cJSON_ArrayForEach(m, get(g, "members"))
        {
            uint8_t i2[8], e2;
            if (member(m, i2, &e2) && e2 == ep && !memcmp(i2, ieee, 8)) {
                return true;
            }
        }
    }
    return false;
}

bool groups_has(uint16_t id, const uint8_t ieee[8], uint8_t ep)
{
    return has(s_doc, id, ieee, ep);
}

static void later(const uint8_t ieee[8], uint8_t ep, uint16_t group, bool add)
{
    int i = 0;
    while (i < s_n && (memcmp(s_op[i].ieee, ieee, 8) || s_op[i].ep != ep || s_op[i].group != group)) {
        i++;
    }
    if (i == OPS_MAX) {
        ESP_LOGW(TAG, "Too many group changes at once");
        return;
    }
    s_op[i] = (op_t){.ep = ep, .group = group, .add = add}; // in place of what it wasn't told yet
    memcpy(s_op[i].ieee, ieee, 8);
    s_n += i == s_n;
}

// How many are in a and not in b; tell: the devices, too.
static int difference(const cJSON *a, const cJSON *b, bool add, bool tell)
{
    int n = 0;
    const cJSON *g, *m;
    cJSON_ArrayForEach(g, get(a, "groups"))
    {
        uint16_t id = (uint16_t)get(g, "id")->valuedouble;
        cJSON_ArrayForEach(m, get(g, "members"))
        {
            uint8_t ieee[8], ep;
            if (member(m, ieee, &ep) && !has(b, id, ieee, ep)) {
                n++;
                if (tell) {
                    later(ieee, ep, id, add);
                }
            }
        }
    }
    return n;
}

static const char *check(const cJSON *doc)
{
    const cJSON *list = get(doc, "groups"), *g, *g2, *m;
    if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) > GROUPS_MAX) {
        return cJSON_IsArray(list) ? "too_many" : "bad_document";
    }
    cJSON_ArrayForEach(g, list)
    {
        const cJSON *id = get(g, "id"), *name = get(g, "name");
        if (!cJSON_IsNumber(id) || id->valuedouble < 1 || id->valuedouble > 65527) {
            return "group";
        }
        if (name && (!cJSON_IsString(name) || !zb_name_valid(name->valuestring))) {
            return "name";
        }
        cJSON_ArrayForEach(g2, list)
        {
            const cJSON *id2 = get(g2, "id");
            if (g2 != g && cJSON_IsNumber(id2) && id2->valuedouble == id->valuedouble) {
                return "twice";
            }
        }
        cJSON_ArrayForEach(m, get(g, "members"))
        {
            uint8_t ieee[8], ep;
            if (!member(m, ieee, &ep)) {
                return "device";
            }
        }
    }
    return NULL;
}

static void listen_all(void)
{
    const cJSON *g;
    cJSON_ArrayForEach(g, get(s_doc, "groups"))
    {
        zb_net_listen((uint16_t)get(g, "id")->valuedouble);
    }
}

static const char *too_long(const char *text)
{
    return !text ? "memory" : strlen(text) >= FILE_MAX ? "too_many" : NULL;
}

bool groups_due(void)
{
    return s_save && bridge_ms() - s_save_ms >= s_pause;
}

// Without the lock: writing takes long. What is stored is always the newest.
const char *groups_save(void)
{
    bridge_lock();
    s_save = false;
    char *text = cJSON_PrintUnformatted(s_doc);
    bridge_unlock();
    const char *why = too_long(text);
    if (!why && nb_fs_write(FILE_NAME, text, strlen(text)) != ESP_OK) {
        why = "storage";
    }
    if (why) {
        ESP_LOGE(TAG, "The groups can't be stored: %s", why);
        bridge_lock();
        if (!s_save && strcmp(why, "too_many")) {
            s_save = true;
            s_save_ms = bridge_ms();
            s_pause = AGAIN_MS;
        }
        bridge_unlock();
    }
    cJSON_free(text);
    return why;
}

const char *groups_put(const cJSON *doc, const char *resting)
{
    const char *why = check(doc);
    if (why) {
        return why;
    }
    const cJSON *rev = get(doc, "rev");
    if (cJSON_IsNumber(rev) && (uint32_t)rev->valuedouble != s_rev) {
        return "changed";
    }
    if (resting && difference(s_doc, doc, false, false) + difference(doc, s_doc, true, false)) {
        return resting; // the devices couldn't be told
    }
    if (s_n && s_n + difference(s_doc, doc, false, false) + difference(doc, s_doc, true, false) > OPS_MAX) {
        return "busy"; // it still tells the devices what was changed before
    }
    cJSON *copy = cJSON_Duplicate(doc, true);
    if (!copy) {
        return "memory";
    }
    cJSON_DeleteItemFromObjectCaseSensitive(copy, "rev");
    char *text = cJSON_PrintUnformatted(copy);
    why = too_long(text);
    cJSON_free(text);
    if (why) {
        cJSON_Delete(copy);
        return why;
    }
    difference(s_doc, copy, false, true);
    difference(copy, s_doc, true, true);
    cJSON_Delete(s_doc);
    s_doc = copy;
    s_rev++;
    listen_all();
    return NULL;
}

void groups_load(void)
{
    s_rev = esp_random() >> 8; // a page from before the restart has another
    char *text = nb_fs_read(FILE_NAME, FILE_MAX, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    free(text);
    if (doc && check(doc)) {
        ESP_LOGE(TAG, "The stored groups can't be used");
        cJSON_Delete(doc);
        doc = NULL;
    }
    s_doc = doc ? doc : cJSON_Parse("{\"groups\":[]}");
    listen_all();
}

#ifdef USE_GROUPS_FOUND
// Devices are asked one endpoint after the other, slowly, once the network has
// been up for a while. Who doesn't answer is asked again later, less and less
// often; who is out of reach waits until it is heard again.
#define ASK_FIRST_MS 20000
#define ASK_NEXT_MS 2000
#define ASK_AGAIN_MS 60000
#define MEMBERS_MAX 400         // of all groups together

static struct {
    int at;                     // of the walk: device * ZB_EP_MAX + endpoint
    int walks;                  // since somebody new came
    uint32_t next_ms;
} s_ask;

static bool passed(uint32_t t, uint32_t ms)
{
    return (int32_t)(t - ms) >= 0;
}

static void ask_tick(uint32_t t)
{
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        s_ask.next_ms = t + ASK_FIRST_MS;
        s_ask.at = s_ask.walks = 0;
        return;
    }
    if (!passed(t, s_ask.next_ms)) {
        return;
    }
    int i = 0;
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next, i += ZB_EP_MAX) {
        for (int e = 0; e < d->n_ep; e++) {
            if (i + e >= s_ask.at && d->ready && !d->sleepy && !d->failed && !circuits_dark(d) && !(d->groups_told & 1 << e) &&
                zb_ep_has(&d->ep[e], 0x0004, false)) {
                if (zb_net_groups_ask(d, d->ep[e].id)) {
                    s_ask.at = i + e + 1;
                }
                s_ask.next_ms = t + ASK_NEXT_MS;
                return;
            }
        }
    }
    s_ask.at = 0;
    s_ask.next_ms = t + (ASK_AGAIN_MS << (s_ask.walks < 6 ? s_ask.walks++ : 6));
}

static cJSON *group_for(uint16_t id)
{
    cJSON *list = cJSON_GetObjectItemCaseSensitive(s_doc, "groups"), *g;
    cJSON_ArrayForEach(g, list)
    {
        if ((uint16_t)get(g, "id")->valuedouble == id) {
            return g;
        }
    }
    g = cJSON_GetArraySize(list) < GROUPS_MAX ? cJSON_CreateObject() : NULL;
    if (g) {
        cJSON_AddNumberToObject(g, "id", id);
        cJSON_AddItemToArray(list, g);
    }
    return g;
}

static int members_all(void)
{
    int n = 0;
    const cJSON *g;
    cJSON_ArrayForEach(g, get(s_doc, "groups"))
    {
        n += cJSON_GetArraySize(get(g, "members"));
    }
    return n;
}

void groups_found(zb_dev_t *d, uint8_t ep, const uint16_t *ids, int n)
{
    for (int i = 0; i < s_n; i++) {
        if (!memcmp(s_op[i].ieee, d->ieee, 8)) {
            return; // it is about to change: asked again later
        }
    }
    for (int e = 0; e < d->n_ep; e++) {
        d->groups_told |= d->ep[e].id == ep ? 1 << e : 0;
    }
    char ieee[17];
    zb_ieee_text(ieee, d->ieee);
    for (int i = 0; i < n; i++) {
        if (ids[i] < 1 || ids[i] > 65527 || has(s_doc, ids[i], d->ieee, ep)) {
            continue;
        }
        cJSON *g = members_all() < MEMBERS_MAX ? group_for(ids[i]) : NULL;
        if (!g) {
            ESP_LOGW(TAG, "No room for another group or member");
            return;
        }
        cJSON *list = cJSON_GetObjectItemCaseSensitive(g, "members"), *m = cJSON_CreateObject();
        list = list ? list : cJSON_AddArrayToObject(g, "members");
        cJSON_AddStringToObject(m, "dev", ieee);
        cJSON_AddNumberToObject(m, "ep", ep);
        cJSON_AddItemToArray(list, m);
        ESP_LOGI(TAG, "0x%04X/%u is in group %u", d->node, ep, ids[i]);
        zb_net_listen(ids[i]);
        s_rev++;
        s_save = true;
        s_save_ms = bridge_ms();
        s_pause = SAVE_MS;
    }
    // One of ours it doesn't know: it had no power when it was to be told, and
    // the bridge was restarted before it came back.
    const cJSON *g;
    cJSON_ArrayForEach(g, get(s_doc, "groups"))
    {
        const uint16_t id = (uint16_t)get(g, "id")->valuedouble;
        int i = 0;
        while (i < n && ids[i] != id) {
            i++;
        }
        if (i == n && has(s_doc, id, d->ieee, ep)) {
            later(d->ieee, ep, id, true);
        }
    }
}
#endif

void groups_device_ready(zb_dev_t *d)
{
#ifdef USE_GROUPS_FOUND
    d->groups_told = 0;
    s_ask.at = s_ask.walks = 0;
    s_ask.next_ms = bridge_ms() + ASK_FIRST_MS;
#endif
    // A device that was reset has forgotten its groups.
    const cJSON *g, *m;
    cJSON_ArrayForEach(g, get(s_doc, "groups"))
    {
        cJSON_ArrayForEach(m, get(g, "members"))
        {
            uint8_t ieee[8], ep;
            if (member(m, ieee, &ep) && !memcmp(ieee, d->ieee, 8)) {
                later(ieee, ep, (uint16_t)get(g, "id")->valuedouble, true);
            }
        }
    }
}

void groups_tick(void)
{
#ifdef USE_GROUPS_FOUND
    ask_tick(bridge_ms());
#endif
    if (zb_net_state() != ZB_RADIO_ONLINE) {
        // The devices are told once they can be, and those that were being
        // told once more: what was on its way is gone.
        for (int i = 0; i < s_n; i++) {
            s_op[i].sent = s_op[i].told = false;
        }
        return;
    }
    const uint32_t t = bridge_ms();
    for (int i = 0; i < s_n; i++) {
        op_t *o = &s_op[i];
        zb_dev_t *d = zb_net_by_ieee(o->ieee);
        if (d) {
            // A lamp may have no power just now: it is told once it is heard.
            o->sent &= !d->failed;
            if (o->sent ? t - o->told_ms < ARRIVES_MS : d->failed || d->node == 0xFFFF || (o->told && t - o->told_ms < TELL_AGAIN_MS)) {
                continue;
            }
            const char *why = o->sent ? NULL : zb_net_group_member(d, o->ep, o->group, o->add);
            if (why && (!strcmp(why, "busy") || !strcmp(why, "offline"))) {
                return; // in a moment
            }
            if (!why && !o->sent) {
                o->told = o->sent = true;
                o->told_ms = t;
                continue;
            }
            if (why) {
                ESP_LOGW(TAG, "0x%04X can't be told about group %u: %s", d->node, o->group, why);
            }
        }
        s_n--;
        memmove(o, o + 1, (size_t)(s_n - i) * sizeof(op_t));
        i--;
    }
}
