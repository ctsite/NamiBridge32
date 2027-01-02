// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON shapes of docs/http-api.md.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nb_bridge.h"
#include "nb_board.h"
#include "nb_features.h"
#include "nb_mqtt.h"
#include "nb_net.h"
#include "nb_ota.h"
#include "nb_settings.h"
#include "nb_usage.h"
#include "nb_web_priv.h"

static void add_str_or_null(cJSON *o, const char *name, const char *v)
{
    if (v && v[0]) {
        cJSON_AddStringToObject(o, name, v);
    } else {
        cJSON_AddNullToObject(o, name);
    }
}

cJSON *json_info(const web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "product", "NamiBridge32");
    cJSON_AddStringToObject(o, "version", nb_ota_version());
    cJSON_AddStringToObject(o, "bridge_id", nb_net_bridge_id());
    char host[48];
    nb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    cJSON_AddStringToObject(o, "mode", ctx->setup ? "setup" : "normal");
    cJSON_AddStringToObject(o, "admin", auth_admin_name(auth_admin()));
    cJSON_AddBoolToObject(o, "session", ctx->session);
    cJSON_AddStringToObject(o, "via", ctx->hotspot ? "hotspot" : "home");
    char lang[NB_LANG_MAX + 1] = "";
    nb_settings_get_str("ui", "lang", lang, sizeof(lang));
    add_str_or_null(o, "lang", lang);
    if (nb_ota_finishing()) {
        cJSON_AddBoolToObject(o, "finishing", true);
    }
    if (ctx->session) {
        add_str_or_null(o, "update", ctx->update);
        cJSON_AddStringToObject(o, "role", nb_bridge_role());
        cJSON *usage = nb_usage_info_json();
        if (usage) {
            cJSON_AddItemToObject(o, "usage", usage);
        }
    }
    // What this build has (nb_features.h): the page leaves out the rest.
    static const char *const HAS[] = {
        "devices_wait",
#ifdef USE_ETHERNET
        "ethernet",
#endif
#ifdef USE_BLUETOOTH
        "bluetooth",
#endif
#ifdef USE_BLUETOOTH_LAMPS
        "lamps",
#endif
#ifdef USE_BLUETOOTH_AROUND
        "around",
#endif
#ifdef USE_BLUETOOTH_KEYS
        "keys",
#endif
#ifdef USE_DEVICE_TOPICS
        "topics",
#endif
#ifdef USE_TASMOTA_RULES
        "messages",
#endif
#ifdef USE_GROUPS_FOUND
        "groups_found",
#endif
#ifdef USE_TUYA_SETTINGS
        "tuya",
#endif
#ifdef USE_TUYA_DEVICES
        "tuya_devices",
#endif
#ifdef USE_DEVICE_UPDATES
        "device_updates",
#endif
#ifdef USE_READ_LATER
        "read_later",
#endif
#ifdef USE_CIRCUITS
        "circuits",
#endif
#ifdef USE_WIFI_BACKUP
        "relay",
#endif
#ifdef USE_RESTART_LOG
        "restarts",
#endif
#ifdef USE_MQTT_LOG
        "mqtt_log",
#endif
#ifdef USE_THREAD
        "thread",
#endif
#ifdef USE_HOMEKIT
        "homekit",
#endif
#ifdef USE_MATTER
        "matter",
#endif
#ifdef USE_HA_DISCOVERY
        "ha",
#endif
#ifdef USE_YEELIGHT
        "yeelight",
#endif
#ifdef USE_ZIGBEE_REPEATER
        "repeater",
#endif
#ifdef USE_ZIGBEE_MOVE
        "move",
#endif
#ifdef USE_TASMOTA
        "tasmota",
#endif
#ifdef CONFIG_NB_BOARD_MR5U
        "mg24",
#endif
#ifdef USE_ZIGBEE_ZNP
        "znp",
#else
        "ezsp",
#endif
    };
    cJSON_AddItemToObject(o, "features", cJSON_CreateStringArray(HAS, sizeof(HAS) / sizeof(HAS[0])));
    return o;
}

static const char *reset_reason(void)
{
    return nb_sys_restart_reason();
}

cJSON *json_bridge_info(void)
{
    cJSON *o = cJSON_CreateObject();
    const esp_app_desc_t *app = esp_app_get_description();
    cJSON_AddStringToObject(o, "version", app->version);
    cJSON_AddStringToObject(o, "idf", esp_get_idf_version());
    char built[40];
    snprintf(built, sizeof(built), "%s %s", app->date, app->time);
    cJSON_AddStringToObject(o, "build_time", built);
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    cJSON_AddStringToObject(o, "board", CONFIG_NB_BOARD_MODEL);
    cJSON_AddStringToObject(o, "chip", nb_ota_chip_name());
    cJSON_AddNumberToObject(o, "cores", chip.cores);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    cJSON_AddNumberToObject(o, "flash_mb", flash / (1024 * 1024));
    cJSON_AddBoolToObject(o, "psram", heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0);
    cJSON_AddNumberToObject(o, "heap_free", esp_get_free_heap_size());
    cJSON_AddNumberToObject(o, "heap_min", esp_get_minimum_free_heap_size());
    cJSON_AddNumberToObject(o, "heap_largest", heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
#if CONFIG_SPIRAM // the radios can't use it, so it says nothing of what they have left
    cJSON_AddNumberToObject(o, "internal_free", heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    cJSON_AddNumberToObject(o, "internal_min", heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
#endif
    cJSON_AddNumberToObject(o, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(o, "longest_ms", nb_bridge_longest_ms());
    cJSON_AddStringToObject(o, "reset_reason", reset_reason());

    cJSON *wifi = nb_net_info_json(); // Ethernet too
    uint8_t mac[6];
    nb_net_base_mac(mac);
    char macs[18];
    snprintf(macs, sizeof(macs), "%02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    cJSON_AddStringToObject(wifi, "mac", macs);
    cJSON_AddItemToObject(o, "network", wifi);

    cJSON_AddItemToObject(o, "mqtt", nb_mqtt_info_json());

    return o;
}
