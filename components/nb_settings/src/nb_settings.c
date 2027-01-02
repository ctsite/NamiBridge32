// SPDX-License-Identifier: GPL-3.0-or-later
//
// Settings documents in NVS. Each document is one blob of JSON text in the
// "nami" namespace, beside whatever Tasmota left in the partition. NVS writes
// a new blob completely before it drops the old one, so a power cut during a
// save leaves the previous document intact.

#include "nb_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nb_crash.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "soc/soc.h"

#define NS_SETTINGS "nami"
#define NS_SYS "nb_sys"
#define K_STARTS "starts"
#define MAX_DOC (32 * 1024)

static const char *TAG = "boot";
static SemaphoreHandle_t s_lock;
static uint32_t s_boot_count;
static char s_recorded_reason[24];
static nb_starts_t s_starts; // written at the start and by nb_sys_starts_clear() only

static char *read_text(const char *key, size_t *out_len)
{
    nvs_handle_t h;
    if (nvs_open(NS_SETTINGS, NVS_READONLY, &h) != ESP_OK) {
        return NULL;
    }
    size_t len = 0;
    char *text = NULL;
    if (nvs_get_blob(h, key, NULL, &len) == ESP_OK && len > 0 && len <= MAX_DOC) {
        text = malloc(len + 1);
        if (text && nvs_get_blob(h, key, text, &len) == ESP_OK) {
            text[len] = '\0';
            if (out_len) {
                *out_len = len;
            }
        } else {
            free(text);
            text = NULL;
        }
    }
    nvs_close(h);
    return text;
}

static esp_err_t write_text(const char *key, const char *text, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_SETTINGS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(h, key, text, len);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static void sys_init(void)
{
    nvs_handle_t h;
    if (nvs_open(NS_SYS, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    uint32_t boots = 0;
    nvs_get_u32(h, "boots", &boots);
    s_boot_count = boots + 1;
    nvs_set_u32(h, "boots", s_boot_count);
    size_t len = sizeof(s_recorded_reason);
    if (nvs_get_str(h, "reason", s_recorded_reason, &len) != ESP_OK) {
        s_recorded_reason[0] = '\0';
    }
    nvs_erase_key(h, "reason");
    nvs_commit(h);
    nvs_close(h);
}

esp_err_t nb_settings_init(void)
{
    s_lock = xSemaphoreCreateRecursiveMutex();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES) {
        // The partition is full of stale pages: the only way to boot is to
        // erase it. Settings are lost; say so loudly.
        ESP_LOGE(TAG, "NVS is full and was erased; settings are lost");
        nvs_flash_erase();
        err = nvs_flash_init();
    } else if (err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // Written by a newer ESP-IDF. Never erase it: a later version that
        // understands it may still run. Run without settings until then.
        ESP_LOGE(TAG, "NVS was written by a newer ESP-IDF; settings are not readable by this version");
        return err;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return err;
    }
    sys_init();
    nvs_stats_t st;
    if (nvs_get_stats(NULL, &st) == ESP_OK) {
        ESP_LOGI(TAG, "Settings: %u of %u entries used, %u to write to", (unsigned)st.used_entries,
                 (unsigned)st.total_entries, (unsigned)st.available_entries);
    }
    return ESP_OK;
}

cJSON *nb_settings_load(const char *key)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    char *text = read_text(key, NULL);
    xSemaphoreGiveRecursive(s_lock);
    if (!text) {
        return NULL;
    }
    cJSON *doc = cJSON_Parse(text);
    if (!doc) {
        ESP_LOGW(TAG, "Settings document %s is not valid JSON; keeping it as is", key);
    }
    free(text);
    return doc;
}

cJSON *nb_settings_load_obj(const char *key)
{
    if (!nb_settings_exists(key)) {
        return cJSON_CreateObject();
    }
    cJSON *doc = nb_settings_load(key);
    if (doc && !cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    return doc;
}

esp_err_t nb_settings_save(const char *key, const cJSON *doc)
{
    if (!nb_settings_key_valid(key) || !doc) {
        return ESP_ERR_INVALID_ARG;
    }
    char *text = cJSON_PrintUnformatted(doc);
    if (!text) {
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t err = write_text(key, text, strlen(text));
    xSemaphoreGiveRecursive(s_lock);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Saving settings document %s failed: %s", key, esp_err_to_name(err));
    }
    free(text);
    return err;
}

esp_err_t nb_settings_erase(const char *key)
{
    nvs_handle_t h;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    esp_err_t err = nvs_open(NS_SETTINGS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_erase_key(h, key);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGiveRecursive(s_lock);
    return err;
}

esp_err_t nb_settings_erase_all(void)
{
    // Ours only: what Tasmota left is its way back. The lock stays taken,
    // since a restart follows.
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    static const char *const NS[] = {
        NS_SETTINGS, NS_SYS,
#if CONFIG_NB_THREAD
        "openthread", // its network's key among it
#endif
#if CONFIG_NB_HOMEKIT
        "hap_main", "hap_ctrl",
#endif
#if CONFIG_NB_MATTER
        "esp_matter_kvs", "CHIP_KVS", "chip-config", "chip-counters", "chip-factory",
#endif
    };
    esp_err_t err = ESP_OK;
    for (size_t i = 0; i < sizeof(NS) / sizeof(NS[0]) && err == ESP_OK; i++) {
        nvs_handle_t h;
        err = nvs_open(NS[i], NVS_READWRITE, &h);
        if (err == ESP_OK) {
            err = nvs_erase_all(h);
            err = err == ESP_OK ? nvs_commit(h) : err;
            nvs_close(h);
        }
    }
    nb_sys_set_str("tasmota", "1"); // erased means erased: no Wi-Fi from there again
    return err;
}

bool nb_settings_exists(const char *key)
{
    nvs_handle_t h;
    if (nvs_open(NS_SETTINGS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    bool found = nvs_get_blob(h, key, NULL, &len) == ESP_OK;
    nvs_close(h);
    return found;
}

void nb_settings_foreach(const char *prefix, nb_settings_key_cb cb, void *ctx)
{
    // Collect first: the callback may save documents, which would disturb
    // a running iterator.
    char (*keys)[16] = calloc(128, 16);
    if (!keys) {
        return;
    }
    int n = 0;
    size_t plen = prefix ? strlen(prefix) : 0;
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    nvs_iterator_t it = NULL;
    esp_err_t res = nvs_entry_find(NVS_DEFAULT_PART_NAME, NS_SETTINGS, NVS_TYPE_BLOB, &it);
    while (res == ESP_OK && n < 128) {
        nvs_entry_info_t info;
        nvs_entry_info(it, &info);
        if (strncmp(info.key, prefix ? prefix : "", plen) == 0) {
            strlcpy(keys[n++], info.key, 16);
        }
        res = nvs_entry_next(&it);
    }
    nvs_release_iterator(it);
    xSemaphoreGiveRecursive(s_lock);
    for (int i = 0; i < n; i++) {
        cb(keys[i], ctx);
    }
    free(keys);
}

bool nb_settings_get_str(const char *key, const char *field, char *out, size_t len)
{
    cJSON *doc = nb_settings_load(key);
    const char *v = nb_json_str(doc, field, NULL);
    if (v) {
        strlcpy(out, v, len);
    }
    cJSON_Delete(doc);
    return v != NULL;
}

esp_err_t nb_settings_set_str(const char *key, const char *field, const char *value)
{
    xSemaphoreTakeRecursive(s_lock, portMAX_DELAY);
    cJSON *doc = nb_settings_load_obj(key);
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (doc) {
        nb_json_set_str(doc, field, value);
        err = nb_settings_save(key, doc);
        cJSON_Delete(doc);
    }
    xSemaphoreGiveRecursive(s_lock);
    return err;
}

// ---- System records ----------------------------------------------------

uint32_t nb_sys_boot_count(void)
{
    return s_boot_count;
}

void nb_sys_set_restart_reason(const char *reason)
{
    nb_sys_set_str("reason", reason);
}

const char *nb_sys_recorded_restart_reason(void)
{
    return s_recorded_reason;
}

const char *nb_sys_restart_reason(void)
{
    if (s_recorded_reason[0]) {
        return s_recorded_reason;
    }
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return "power_on";
    case ESP_RST_EXT:
        return "reset_button";
    case ESP_RST_SW:
        return "restart";
    case ESP_RST_PANIC:
        return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "watchdog";
    case ESP_RST_BROWNOUT:
        return "brownout";
    default:
        return "unknown";
    }
}

// The code of this image, and the chip's ROM.
static bool in_code(uint32_t a)
{
    extern const char _text_start[], _text_end[], _iram_text_start[], _iram_text_end[];
    return (a >= (uintptr_t)_text_start && a < (uintptr_t)_text_end) ||
           (a >= (uintptr_t)_iram_text_start && a < (uintptr_t)_iram_text_end) ||
           (a >= SOC_IROM_MASK_LOW && a < SOC_IROM_MASK_HIGH);
}

static void starts_save(void)
{
    nvs_handle_t h;
    if (nvs_open(NS_SYS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, K_STARTS, &s_starts, sizeof(s_starts));
        nvs_commit(h);
        nvs_close(h);
    }
}

void nb_sys_count_start(void)
{
    nvs_handle_t h;
    size_t size = sizeof(s_starts);
    bool have = false;
    if (nvs_open(NS_SYS, NVS_READONLY, &h) == ESP_OK) {
        have = nvs_get_blob(h, K_STARTS, &s_starts, &size) == ESP_OK && size == sizeof(s_starts);
        nvs_close(h);
    }
    if (!have) {
        memset(&s_starts, 0, sizeof(s_starts));
    }
    // The build's own hash: two builds may have the same version.
    uint32_t image, at[NB_CRASH_AT];
    memcpy(&image, esp_app_get_description()->app_elf_sha256, sizeof(image));
    nb_crash_t c;
    const bool crashed = nb_crash_take(&c);
    if (crashed) {
        char where[NB_CRASH_AT * 11 + 1] = "";
        nb_crash_where(at, c.trace, NB_CRASH_TRACE, in_code);
        for (int i = 0, k = 0; i < NB_CRASH_AT && at[i]; i++) {
            k += snprintf(where + k, sizeof(where) - (size_t)k, " 0x%08x", (unsigned)at[i]);
        }
        ESP_LOGW(TAG, "It crashed after %u s in task %s: %s, at%s", (unsigned)c.uptime_s, c.task, c.why, where[0] ? where : " an unknown place");
    }
    nb_starts_count(&s_starts, image, nb_sys_restart_reason(), crashed ? (int64_t)c.uptime_s : -1, crashed ? at : NULL);
    starts_save();
}

void nb_sys_starts(nb_starts_t *out)
{
    *out = s_starts;
}

void nb_sys_starts_clear(void)
{
    nb_starts_clear(&s_starts);
    starts_save();
}

esp_err_t nb_sys_set_str(const char *key, const char *value)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS_SYS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = value ? nvs_set_str(h, key, value) : nvs_erase_key(h, key);
    nvs_commit(h);
    nvs_close(h);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

bool nb_sys_get_str(const char *key, char *out, size_t len)
{
    nvs_handle_t h;
    if (nvs_open(NS_SYS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool ok = nvs_get_str(h, key, out, &len) == ESP_OK;
    nvs_close(h);
    return ok;
}

