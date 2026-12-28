// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_mqtt: optional MQTT client with Tasmota's topics
// (docs/mqtt.md).

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NB_MQTT_OFF = 0,
    NB_MQTT_CONNECTING,
    NB_MQTT_CONNECTED,
    NB_MQTT_ERROR,
} nb_mqtt_state_t;

// Reads the settings and connects when MQTT is enabled.
esp_err_t nb_mqtt_start(void);

nb_mqtt_state_t nb_mqtt_state(void);
const char *nb_mqtt_state_name(nb_mqtt_state_t s);
const char *nb_mqtt_error(void); // stable code, or NULL

// GET /api/mqtt.
cJSON *nb_mqtt_config_json(void);
// PUT /api/mqtt: saves and reconnects. On a bad field, err gets the code.
esp_err_t nb_mqtt_config_put(const cJSON *body, char *err, size_t err_len);
// "mqtt" in /api/bridge.
cJSON *nb_mqtt_info_json(void);
// The device topic every topic starts from: the one set on the MQTT tab,
// or the default (docs/mqtt.md#topics).
void nb_mqtt_topic(char *out, size_t len);

// Publish <prefix>/<device topic>/<leaf>, or a whole topic. False when MQTT
// isn't connected: nothing is kept for later. Any task may call them.
bool nb_mqtt_publish(const char *prefix, const char *leaf, const char *payload, bool retain);
bool nb_mqtt_publish_raw(const char *topic, const char *payload, bool retain);

// For what tells much at once (nb_ha.c). A number for each connection, 0 while
// there is none or the bridge hasn't said "Online" yet.
uint32_t nb_mqtt_session(void);
// Whether next to nothing waits to be sent, and memory is left beside `bytes`.
bool nb_mqtt_room(size_t bytes);
bool nb_mqtt_ha(void);          // "ha_discovery" in the settings

// cmnd/<device topic>/<command>, from the MQTT task: the answer for
// stat/<device topic>/RESULT (freed by the caller), or NULL for a command
// it doesn't know.
typedef cJSON *(*nb_mqtt_command_t)(const char *command, const char *payload);
void nb_mqtt_set_command_handler(nb_mqtt_command_t cb);

typedef void (*nb_mqtt_listener_t)(void *ctx);
void nb_mqtt_set_listener(nb_mqtt_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
