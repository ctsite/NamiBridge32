// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_settings_doc.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *nb_json_str(const cJSON *obj, const char *name, const char *def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsString(it) && it->valuestring ? it->valuestring : def;
}

double nb_json_num(const cJSON *obj, const char *name, double def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsNumber(it) ? it->valuedouble : def;
}

bool nb_json_bool(const cJSON *obj, const char *name, bool def)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    return cJSON_IsBool(it) ? cJSON_IsTrue(it) : def;
}

cJSON *nb_json_obj(cJSON *obj, const char *name)
{
    cJSON *it = cJSON_GetObjectItemCaseSensitive(obj, name);
    if (cJSON_IsObject(it)) {
        return it;
    }
    cJSON *fresh = cJSON_CreateObject();
    nb_json_set_item(obj, name, fresh);
    return fresh;
}

void nb_json_set_item(cJSON *obj, const char *name, cJSON *item)
{
    if (!obj || !item) {
        cJSON_Delete(item);
        return;
    }
    if (cJSON_GetObjectItemCaseSensitive(obj, name)) {
        cJSON_ReplaceItemInObjectCaseSensitive(obj, name, item);
    } else {
        cJSON_AddItemToObject(obj, name, item);
    }
}

void nb_json_set_str(cJSON *obj, const char *name, const char *value)
{
    if (!value) {
        cJSON_DeleteItemFromObjectCaseSensitive(obj, name);
        return;
    }
    nb_json_set_item(obj, name, cJSON_CreateString(value));
}

void nb_json_set_num(cJSON *obj, const char *name, double value)
{
    nb_json_set_item(obj, name, cJSON_CreateNumber(value));
}

void nb_json_set_bool(cJSON *obj, const char *name, bool value)
{
    nb_json_set_item(obj, name, cJSON_CreateBool(value));
}

void nb_json_set_null(cJSON *obj, const char *name)
{
    nb_json_set_item(obj, name, cJSON_CreateNull());
}

bool nb_settings_key_valid(const char *key)
{
    size_t n = key ? strlen(key) : 0;
    if (n == 0 || n > 15) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!isalnum((unsigned char)key[i]) && key[i] != '_') {
            return false;
        }
    }
    return true;
}

bool nb_settings_lang_valid(const char *code)
{
    size_t n = code ? strlen(code) : 0;
    if (n < 2 || n > NB_LANG_MAX) {
        return false;
    }
    size_t i = 0;
    while (i < n && code[i] >= 'a' && code[i] <= 'z') {
        i++;
    }
    if (i < 2 || i > 3) {
        return false;
    }
    while (i < n) {
        if (code[i++] != '-') {
            return false;
        }
        size_t start = i;
        while (i < n && isalnum((unsigned char)code[i])) {
            i++;
        }
        if (i - start < 1 || i - start > 8) {
            return false;
        }
    }
    return true;
}
