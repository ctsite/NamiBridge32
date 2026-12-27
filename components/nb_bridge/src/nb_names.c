// SPDX-License-Identifier: GPL-3.0-or-later
//
// Names from a Tasmota Zigbee bridge, for its devices and their endpoints.
// They are only read there (ZbStatus1 and ZbStatus3) and wait here until the
// device they belong to is paired with this bridge: in a file, and as text in
// memory while there are any, since a device that is ready comes with the
// bridge's lock held, and files are never waited for with that.
//
// It holds {"<IEEE>":{"name":"…","eps":{"1":"…"}}}.

#include "nb_bridge_i.h"

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nb_fs.h"

#define FILE_NAME "names.json"
#define MAX_FILE (32 * 1024)
#define MAX_DEVICES 200
#define AGAIN_MS 60000

static const char *TAG = "names";

// Kept under the bridge's lock.
static struct {
    bool running;
    int done, total, waiting;
    const char *error;
    char *text;         // NULL when none waits
    bool unsaved;       // it is newer than the file
    bool failed;        // to write it
    uint32_t failed_ms;
} s;

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static cJSON *load(void)
{
    cJSON *doc = s.text ? cJSON_Parse(s.text) : NULL;
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        doc = cJSON_CreateObject();
    }
    return doc;
}

void names_load(void)
{
    char *text = nb_fs_read(FILE_NAME, MAX_FILE, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    free(text);
    s.waiting = cJSON_GetArraySize(doc);
    s.text = s.waiting ? cJSON_PrintUnformatted(doc) : NULL;
    cJSON_Delete(doc);
}

// Takes doc, to be written in a moment.
static void store(cJSON *doc)
{
    s.waiting = cJSON_GetArraySize(doc);
    free(s.text);
    s.text = cJSON_PrintUnformatted(doc);
    s.unsaved = s.text != NULL;
    cJSON_Delete(doc);
}

bool names_due(void)
{
    return s.unsaved && (!s.failed || bridge_ms() - s.failed_ms >= AGAIN_MS);
}

// Without the lock: writing takes long.
void names_save(void)
{
    bridge_lock();
    char *text = s.unsaved && s.text ? strdup(s.text) : NULL;
    bridge_unlock();
    if (!text) {
        return;
    }
    const bool ok = nb_fs_write(FILE_NAME, text, strlen(text)) == ESP_OK;
    if (!ok) {
        ESP_LOGE(TAG, "Storing the names failed");
    }
    bridge_lock();
    s.failed = !ok;
    s.failed_ms = bridge_ms();
    if (ok && s.text && !strcmp(s.text, text)) { // or there are newer ones by now
        s.unsaved = false;
        if (!s.waiting) {
            free(s.text);
            s.text = NULL;
        }
    }
    bridge_unlock();
    free(text);
}

// Names what has none yet. A name given here, or in use, stays as it is.
static bool apply(cJSON *doc, zb_dev_t *d)
{
    char ieee[20];
    zb_ieee_text(ieee, d->ieee);
    cJSON *j = cJSON_DetachItemFromObjectCaseSensitive(doc, ieee);
    if (!j) {
        return false;
    }
    topics_was_t was = topics_was(d); // it may have been told under its address
    uint8_t ep;
    const cJSON *name = get(j, "name"), *e;
    if (cJSON_IsString(name) && !d->name && !zb_net_find(name->valuestring, &ep)) {
        zb_name_set(&d->name, name->valuestring);
    }
    cJSON_ArrayForEach(e, get(j, "eps"))
    {
        zb_ep_t *p = zb_dev_ep(d, (uint8_t)atoi(e->string));
        if (p && !p->name && !zb_net_find(e->valuestring, &ep)) {
            zb_name_set(&p->name, e->valuestring);
        }
    }
    topics_now(&was, d);
    cJSON_Delete(j);
    return true;
}

void names_device_ready(zb_dev_t *d)
{
    if (!s.waiting || s.running) {
        return; // when it runs, it looks at every device at its end
    }
    cJSON *doc = load();
    if (apply(doc, d)) {
        store(doc);
    } else {
        cJSON_Delete(doc);
    }
}

// ---- Reading the other bridge ----------------------------------------------------------

// One device of ZbStatus3 as an entry of the document.
static void take(cJSON *doc, const cJSON *z)
{
    const cJSON *ieee = get(z, "IEEEAddr"), *name = get(z, "Name"), *e;
    uint8_t a[8];
    char key[20];
    if (!cJSON_IsString(ieee) || !zb_ieee_parse(a, ieee->valuestring)) {
        return;
    }
    zb_ieee_text(key, a);
    cJSON *j = cJSON_CreateObject(), *eps = NULL;
    if (cJSON_IsString(name) && name->valuestring[0] && zb_name_valid(name->valuestring)) {
        cJSON_AddStringToObject(j, "name", name->valuestring);
    }
    cJSON_ArrayForEach(e, get(z, "Names"))
    {
        if (cJSON_IsString(e) && e->valuestring[0] && zb_name_valid(e->valuestring) && atoi(e->string) > 0) {
            eps = eps ? eps : cJSON_AddObjectToObject(j, "eps");
            cJSON_AddStringToObject(eps, e->string, e->valuestring);
        }
    }
    cJSON_DeleteItemFromObjectCaseSensitive(doc, key);
    if (j->child) {
        cJSON_AddItemToObject(doc, key, j);
    } else {
        cJSON_Delete(j);
    }
}

static void read_task(void *arg)
{
    tas_from_t *f = arg;
    const char *why = NULL;
    bridge_lock();
    cJSON *doc = load();
    bridge_unlock();
    cJSON *all = tas_ask(f, "ZbStatus1", &why);
    const cJSON *list = get(all, "ZbStatus1"), *x;
    int total = cJSON_IsArray(list) ? cJSON_GetArraySize(list) : 0, done = 0;
    if (all && !cJSON_IsArray(list)) {
        why = "not_tasmota";
    } else if (all) {
        why = NULL;
        ESP_LOGI(TAG, "Reading the names of %d devices from %s", total, f->host);
    }
    cJSON_ArrayForEach(x, list)
    {
        const cJSON *dev = get(x, "Device");
        char cmd[40];
        bridge_lock();
        s.done = done++;
        s.total = total;
        bridge_unlock();
        if (!cJSON_IsString(dev) || strlen(dev->valuestring) > 8 || done > MAX_DEVICES) {
            continue;
        }
        snprintf(cmd, sizeof(cmd), "ZbStatus3 %s", dev->valuestring);
        const char *no = NULL;
        cJSON *one = tas_ask(f, cmd, &no);
        if (!one) {
            why = no;
            break;
        }
        take(doc, cJSON_GetArrayItem(get(one, "ZbStatus3"), 0));
        cJSON_Delete(one);
        vTaskDelay(pdMS_TO_TICKS(60)); // the other bridge has its own work
    }
    cJSON_Delete(all);
    bridge_lock();
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d->ready && apply(doc, d)) {
            bridge_touch(d);
        }
    }
    store(doc);
    s.done = done;
    s.error = why;
    s.running = false;
    ESP_LOGI(TAG, "%d names wait for their devices%s%s", s.waiting, why ? "; stopped: " : "", why ? why : "");
    bridge_unlock();
    memset(f, 0, sizeof(*f));
    free(f);
    vTaskDelete(NULL);
}

cJSON *nb_bridge_names_json(bool list)
{
    cJSON *o = cJSON_CreateObject();
    bridge_lock();
    cJSON_AddBoolToObject(o, "running", s.running);
    cJSON_AddNumberToObject(o, "done", s.done);
    cJSON_AddNumberToObject(o, "total", s.total);
    cJSON_AddNumberToObject(o, "waiting", s.waiting);
    if (s.error) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (list) {
        // One name for each device that isn't here yet, by itself or its first key.
        cJSON *names = cJSON_AddArrayToObject(o, "names"), *doc = s.waiting ? load() : NULL;
        const cJSON *d;
        cJSON_ArrayForEach(d, doc)
        {
            const cJSON *n = get(d, "name");
            n = n ? n : get(d, "eps") ? get(d, "eps")->child : NULL;
            cJSON_AddItemToArray(names, cJSON_CreateString(cJSON_IsString(n) ? n->valuestring : d->string));
        }
        cJSON_Delete(doc);
    }
    bridge_unlock();
    return o;
}

const char *nb_bridge_names_forget(void)
{
    bridge_lock();
    const bool busy = s.running;
    if (!busy) {
        store(cJSON_CreateObject());
        s.error = NULL;
    }
    bridge_unlock();
    return busy ? "busy" : NULL;
}

const char *nb_bridge_names_fetch(const cJSON *body)
{
    tas_from_t *f;
    const char *why = tas_from(body, &f);
    if (why) {
        return why;
    }
    bridge_lock();
    const bool busy = s.running;
    if (!busy) {
        s.running = true;
        s.done = s.total = 0;
        s.error = NULL;
    }
    bridge_unlock();
    if (busy || xTaskCreate(read_task, "names", 5120, f, 3, NULL) != pdPASS) {
        free(f);
        if (!busy) {
            bridge_lock();
            s.running = false;
            bridge_unlock();
        }
        return busy ? "busy" : "memory";
    }
    return NULL;
}
