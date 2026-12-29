// SPDX-License-Identifier: GPL-3.0-or-later
//
// The last starts and why each happened: what the page shows of them after a
// night in which the bridge restarted by itself.

#include "nb_bridge_i.h"

#ifdef USE_RESTART_LOG

#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "nb_fs.h"
#include "nb_settings.h"

#define KEEP 20

static const char *TAG = "restarts";
// [{"boot","at","why","version"}], the newest last. NULL once all of it is in the
// file: twenty starts take 6 KB, which a board without PSRAM has other uses for.
static cJSON *s_list;
static bool s_dated, s_write;

void restarts_note(void)
{
    char *text = nb_fs_read(RESTARTS_FILE, 8192, NULL);
    s_list = text ? cJSON_Parse(text) : NULL;
    free(text);
    if (!cJSON_IsArray(s_list)) {
        cJSON_Delete(s_list);
        s_list = cJSON_CreateArray();
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "boot", nb_sys_boot_count());
    cJSON_AddStringToObject(o, "why", nb_sys_restart_reason());
    cJSON_AddStringToObject(o, "version", esp_app_get_description()->version);
    cJSON_AddItemToArray(s_list, o);
    while (cJSON_GetArraySize(s_list) > KEEP) {
        cJSON_DeleteItemFromArray(s_list, 0);
    }
    s_write = true;
}

// Written at once, and again with the time when the clock is right: a start
// that crashes soon would leave nothing behind otherwise. Not before the
// bridge's task runs, since nothing of the start should wait for the flash.
char *restarts_due(void)
{
    const int64_t now = s_dated || !s_list ? 0 : bridge_utc();
    if (now) {
        s_dated = true;
        cJSON_AddNumberToObject(cJSON_GetArrayItem(s_list, cJSON_GetArraySize(s_list) - 1), "at",
                                (double)(now - bridge_ms() / 1000));
        s_write = true;
    }
    // Right after Tasmota there is no file system of ours for a while.
    if (!s_write || !nb_fs_ready()) {
        return NULL;
    }
    s_write = false;
    return cJSON_PrintUnformatted(s_list);
}

void restarts_write(char *text)
{
    if (nb_fs_write(RESTARTS_FILE, text, strlen(text)) != ESP_OK) {
        ESP_LOGW(TAG, "Not written");
    } else {
        bridge_lock();
        if (s_dated && !s_write) { // nothing is added to it before the next start
            cJSON_Delete(s_list);
            s_list = NULL;
        }
        bridge_unlock();
    }
    cJSON_free(text);
}

cJSON *nb_bridge_restarts_json(void)
{
    bridge_lock();
    cJSON *o = s_list ? cJSON_Duplicate(s_list, true) : NULL;
    bridge_unlock();
    if (!o) {
        char *text = nb_fs_read(RESTARTS_FILE, 8192, NULL);
        o = text ? cJSON_Parse(text) : NULL;
        free(text);
    }
    if (!cJSON_IsArray(o)) {
        cJSON_Delete(o);
        o = cJSON_CreateArray();
    }
    return o;
}

#else

void restarts_note(void)
{
}

char *restarts_due(void)
{
    return NULL;
}

void restarts_write(char *text)
{
    (void)text;
}

cJSON *nb_bridge_restarts_json(void)
{
    return NULL;
}

#endif
