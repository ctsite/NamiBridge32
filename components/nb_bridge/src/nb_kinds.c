// SPDX-License-Identifier: GPL-3.0-or-later
//
// What each kind of device (maker, model and version) can be set to do, as the
// first of them has said it (zb_tuya.c), so that the next one is asked only how
// it is. In a file and nowhere else: it is read when somebody opens the page of
// a device's settings.

#include "nb_features.h"
#include "nb_bridge_i.h"

#ifdef USE_TUYA_SETTINGS

#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "nb_fs.h"

#define TAG "bridge"
#define FILE_NAME "kinds.json"
#define KINDS 48            // the one that was here longest makes room
#define FILE_MAX (16 * 1024)

static cJSON *all(void)
{
    char *text = nb_fs_read(FILE_NAME, FILE_MAX, NULL);
    cJSON *o = text ? cJSON_Parse(text) : NULL;
    free(text);
    if (!cJSON_IsObject(o)) {
        cJSON_Delete(o);
        o = cJSON_CreateObject();
    }
    return o;
}

char *kinds_find(const char *kind)
{
    cJSON *o = all();
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, kind);
    char *has = cJSON_IsString(x) ? strdup(x->valuestring) : NULL;
    cJSON_Delete(o);
    return has;
}

void kinds_put(cJSON *news)
{
    cJSON *o = all();
    bool changed = false;
    while (news && news->child) {
        cJSON *x = cJSON_DetachItemViaPointer(news, news->child);
        const bool had = cJSON_GetObjectItemCaseSensitive(o, x->string) != NULL;
        cJSON_DeleteItemFromObjectCaseSensitive(o, x->string);
        if (cJSON_IsString(x)) {
            cJSON_AddItemToObject(o, x->string, x);
        } else {
            cJSON_Delete(x);
        }
        changed |= had || cJSON_IsString(x);
    }
    while (cJSON_GetArraySize(o) > KINDS) {
        cJSON_DeleteItemFromArray(o, 0);
    }
    char *text = changed ? cJSON_PrintUnformatted(o) : NULL;
    if (text && nb_fs_write(FILE_NAME, text, strlen(text)) != ESP_OK) {
        ESP_LOGW(TAG, "What devices can be set to do isn't stored"); // they are asked again
    }
    cJSON_free(text);
    cJSON_Delete(o);
    cJSON_Delete(news);
}

#endif
