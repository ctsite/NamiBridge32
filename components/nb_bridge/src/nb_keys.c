// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keys of Bluetooth sensors that say their readings encrypted. One stays
// for as long as its sensor does, in a file of its own, so that nothing that
// tells about devices can tell it, too. What a Xiaomi account has besides
// waits an hour in memory for its device to be heard: a button or a door says
// nothing until it is used.

#include "nb_bridge_i.h"
#ifdef USE_BLUETOOTH_KEYS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nb_fs.h"

#define KEYS_MAX 160            // 32 kept, and what an account may have
#define WAIT_MS 3600000

static const char *TAG = "keys";

typedef struct {
    uint8_t mac[6], key[BLE_KEY];
    bool kept, fits, wrong;     // the last two: tried on what it said
    char name[33];              // in its maker's app
} entry_t;

static struct {
    entry_t *e;
    int n;
    bool dirty;
    uint32_t offered_ms;
} s;

static entry_t *find(const uint8_t mac[6], bool kept)
{
    for (int i = 0; i < s.n; i++) {
        if (s.e[i].kept == kept && !memcmp(s.e[i].mac, mac, 6)) {
            return &s.e[i];
        }
    }
    return NULL;
}

static void drop(entry_t *e)
{
    if (e) {
        s.dirty |= e->kept;
        *e = s.e[--s.n];
        memset(&s.e[s.n], 0, sizeof(*e));
    }
}

static bool add(const uint8_t mac[6], const uint8_t key[BLE_KEY], const char *name, bool kept)
{
    if (!s.e) {
        s.e = heap_caps_calloc_prefer(KEYS_MAX, sizeof(*s.e), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    }
    entry_t *e = find(mac, kept);
    if (!e && (!s.e || s.n == KEYS_MAX)) {
        return false;
    }
    e = e ? e : &s.e[s.n++];
    *e = (entry_t){.kept = kept};
    memcpy(e->mac, mac, 6);
    memcpy(e->key, key, BLE_KEY);
    size_t n = strlen(name);
    if (n >= sizeof(e->name)) { // not in the middle of a character
        for (n = sizeof(e->name) - 1; ((uint8_t)name[n] & 0xC0) == 0x80; n--) {
        }
    }
    memcpy(e->name, name, n);
    if (!zb_name_valid(e->name)) {
        e->name[0] = 0;
    }
    return true;
}

// A newer key replaces the one of before: a device gets another one each time
// it is added to its app.
void keys_keep(const uint8_t mac[6])
{
    entry_t *e = find(mac, false);
    if (e && e->fits) {
        drop(find(mac, true));
        find(mac, false)->kept = true; // the last one may have moved into the gap
        s.dirty = true;
    }
}

void keys_withdraw(const uint8_t mac[6])
{
    drop(find(mac, false));
}

void keys_remove(const uint8_t mac[6])
{
    drop(find(mac, true));
}

bool keys_offer(const uint8_t mac[6], const uint8_t key[BLE_KEY], const char *name)
{
    s.offered_ms = bridge_ms();
    return add(mac, key, name, false);
}

bool keys_open(ble_adv_t *a, zb_dev_t *of)
{
    for (int kept = 0; kept < 2 && a->encrypted; kept++) {
        entry_t *e = find(a->mac, kept);
        if (e && ble_adv_open(a, e->key)) {
            e->wrong = false;
            e->fits = true;
            if (e->name[0]) {
                strlcpy(a->name, e->name, sizeof(a->name));
            }
            if (of && !kept) {
                keys_keep(a->mac);
                bridge_touch(of);
            }
            return true;
        } else if (e) {
            e->wrong = true;
        }
    }
    return false;
}

const char *keys_state(const uint8_t mac[6])
{
    const entry_t *e = find(mac, false), *k = find(mac, true);
    return (e && e->wrong) || (k && k->wrong) ? "wrong" : "none";
}

cJSON *keys_waiting(void)
{
    cJSON *l = cJSON_CreateArray();
    for (int i = 0; i < s.n; i++) {
        if (!s.e[i].kept) {
            char id[17];
            const uint8_t *m = s.e[i].mac;
            snprintf(id, sizeof(id), "0000%02X%02X%02X%02X%02X%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
            cJSON *j = cJSON_CreateObject();
            cJSON_AddStringToObject(j, "id", id);
            cJSON_AddStringToObject(j, "name", s.e[i].name);
            cJSON_AddItemToArray(l, j);
        }
    }
    return l;
}

void keys_forget(void)
{
    for (int i = s.n - 1; i >= 0; i--) {
        if (!s.e[i].kept) {
            drop(&s.e[i]);
        }
    }
}

void keys_tick(void)
{
    if (s.offered_ms && bridge_ms() - s.offered_ms > WAIT_MS) {
        s.offered_ms = 0;
        keys_forget();
    }
}

// ---- Their file --------------------------------------------------------------------

void keys_load(bool (*known)(const uint8_t mac[6]))
{
    char *text = nb_fs_read(KEYS_FILE, 8192, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    const cJSON *j;
    cJSON_ArrayForEach(j, doc)
    {
        uint8_t mac[6], ieee[8], key[BLE_KEY];
        char id[17];
        snprintf(id, sizeof(id), "0000%.12s", j->string);
        if (!cJSON_IsString(j) || !zb_ieee_parse(ieee, id) || !ble_key_parse(key, j->valuestring)) {
            ESP_LOGE(TAG, "A stored key can't be read");
            continue;
        }
        for (int i = 0; i < 6; i++) {
            mac[i] = ieee[5 - i];
        }
        if (known(mac)) {
            add(mac, key, "", true);
        }
    }
    cJSON_Delete(doc);
    free(text);
}

void keys_save(void)
{
    bridge_lock();
    const bool due = s.dirty;
    s.dirty = false;
    cJSON *doc = due ? cJSON_CreateObject() : NULL;
    for (int i = 0; due && i < s.n; i++) {
        const entry_t *e = &s.e[i];
        char mac[13], key[2 * BLE_KEY + 1];
        if (e->kept) {
            snprintf(mac, sizeof(mac), "%02X%02X%02X%02X%02X%02X", e->mac[0], e->mac[1], e->mac[2], e->mac[3], e->mac[4], e->mac[5]);
            for (int b = 0; b < BLE_KEY; b++) {
                snprintf(key + 2 * b, 3, "%02x", e->key[b]);
            }
            cJSON_AddStringToObject(doc, mac, key);
        }
    }
    bridge_unlock();
    if (!due) {
        return;
    }
    char *text = cJSON_PrintUnformatted(doc);
    if (!text || nb_fs_write(KEYS_FILE, text, strlen(text)) != ESP_OK) {
        ESP_LOGE(TAG, "The keys of Bluetooth sensors could not be stored");
        bridge_lock();
        s.dirty = true;
        bridge_unlock();
    }
    cJSON_free(text);
    cJSON_Delete(doc);
}

#endif // USE_BLUETOOTH_KEYS
