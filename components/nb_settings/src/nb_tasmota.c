// SPDX-License-Identifier: GPL-3.0-or-later
//
// What Tasmota left behind when its upload page installed this firmware: the
// Wi-Fi network, so that the first start is reachable without a hotspot, and
// the MQTT server, filled in for the setup but not switched on. Read
// again only after Tasmota has run again; its own copy stays for the way back.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_rom_crc.h"
#include "nb_settings.h"
#include "nb_settings_doc.h"
#include "nb_tasmota_text.h"
#include "nvs.h"

static const char *TAG = "boot";

// The mark is the checksum of Tasmota's settings, which it writes at each of
// its starts; "1" stands for what they are now.
#define MARK "tasmota"
#define NONE "-"

bool nb_settings_from_tasmota(void)
{
    char seen[12] = "", now[12] = NONE;
    nvs_handle_t h;
    const bool known = nb_sys_get_str(MARK, seen, sizeof(seen));
    bool ran = !known;
    size_t len = TAS_SETTINGS_SIZE;
    uint8_t *t = nvs_open("main", NVS_READONLY, &h) == ESP_OK ? malloc(len) : NULL;
    if (t) {
        if (nvs_get_blob(h, "Settings", t, &len) != ESP_OK) {
            len = 0;
        }
        nvs_close(h);
        snprintf(now, sizeof(now), "%08x", (unsigned)esp_rom_crc32_le(0, t, len));
        ran = ran || (strcmp(seen, "1") && strcmp(seen, now));
    }
    ESP_LOGI(TAG, "Tasmota's settings here: %s", !t ? "none" : ran ? "new" : "as before");
    if (t && ran) {
        const char *ssid = tas_text(t, len, TAS_SSID1), *pass = tas_text(t, len, TAS_PASSWORD1);
        if (!*ssid) {
            ssid = tas_text(t, len, TAS_SSID2);
            pass = tas_text(t, len, TAS_PASSWORD2);
        }
        cJSON *net = !nb_settings_exists("net") && *ssid && strlen(ssid) <= 32 && strlen(pass) <= 64 ? cJSON_CreateObject() : NULL;
        if (net) {
            nb_json_set_str(net, "ssid", ssid);
            nb_json_set_str(net, "pass", pass);
            ESP_LOGI(TAG, "Wi-Fi network taken over from Tasmota: %s",
                     nb_settings_save("net", net) == ESP_OK ? "yes" : "could not be stored");
            cJSON_Delete(net);
        }
        const char *host = tas_text(t, len, TAS_MQTT_HOST), *topic = tas_text(t, len, TAS_MQTT_TOPIC);
        cJSON *mqtt = *host && !nb_settings_exists("mqtt") ? cJSON_CreateObject() : NULL;
        if (mqtt) {
            nb_json_set_bool(mqtt, "enabled", false);
            nb_json_set_str(mqtt, "host", host);
            nb_json_set_num(mqtt, "port", tas_mqtt_port(t, len) ? tas_mqtt_port(t, len) : 1883);
            nb_json_set_str(mqtt, "user", tas_text(t, len, TAS_MQTT_USER));
            nb_json_set_str(mqtt, "pass", tas_text(t, len, TAS_MQTT_PASSWORD));
            if (*topic && !strchr(topic, '%')) {
                nb_json_set_str(mqtt, "topic", topic);
            }
            nb_settings_save("mqtt", mqtt);
            cJSON_Delete(mqtt);
        }
    }
    free(t);
    if (strcmp(seen, now)) {
        nb_sys_set_str(MARK, now);
    }
    return ran;
}

bool nb_settings_had_tasmota(void)
{
    char seen[12];
    return nb_sys_get_str(MARK, seen, sizeof(seen)) && strcmp(seen, NONE);
}
