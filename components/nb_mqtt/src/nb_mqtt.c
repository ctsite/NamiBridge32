// SPDX-License-Identifier: GPL-3.0-or-later
//
// MQTT with Tasmota's topic layout (docs/mqtt.md). The bridge has a device
// topic, <topic> (nami_<bridge ID> unless set):
//
//   tele/<topic>/LWT              Online / Offline, retained (the last will)
//   tele/<topic>/STATE            the bridge's telemetry, every interval
//   tele/<topic>/INFO1..3         what it is and why it started, once
//   cmnd/<topic>/<Command>        a command; the answer on stat/<topic>/RESULT
//
// What the devices report and which commands reach them is nb_bridge's; it
// publishes through nb_mqtt_publish() and takes the commands this file
// doesn't know. Nothing is kept while MQTT is down: a report sent late
// would tell of something that is over.

#include "nb_mqtt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_tls_errors.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nb_features.h"
#include "nb_mqtt_log.h"
#include "nb_mqtt_rules.h"
#include "nb_net.h"
#include "nb_ota.h"
#include "nb_settings.h"
#include "mqtt_client.h"

static const char *TAG = "mqtt";

#define SPARE_BYTES (24 * 1024)
#define TRIES_STOPPED_S 180
#define TOPIC_LEN (MQR_TOPIC_MAX + 48)

typedef struct {
    bool enabled;
    char host[64];
    int port;
    char user[64];
    char pass[64];
    char topic[MQR_TOPIC_MAX + 1];
    int tele_s;
    bool ha;
} cfg_t;

typedef enum {
    Q_RECONFIG,   // settings changed
    Q_CONNECTED,
} q_type_t;

typedef struct {
    uint8_t type;
} q_item_t;

static struct {
    cfg_t cfg;
    nb_mqtt_state_t state;
    char error[20];
    esp_mqtt_client_handle_t client;
    SemaphoreHandle_t gate;     // held while another task uses the client,
    bool open;                  // which it may; never held for long
    QueueHandle_t q;
    TaskHandle_t task;
    nb_mqtt_listener_t listener;
    void *listener_ctx;
    nb_mqtt_command_t on_command;
    char bridge_dt[MQR_TOPIC_MAX + 1];
    int64_t next_tele_ms;
    int connects;
    bool info_sent;
    volatile bool deaf, unsaid; // to be subscribed, and "Online" to be sent
    volatile uint32_t tried_s;  // when the client last tried to connect
    bool waits;                 // for a network before it is started
    volatile uint32_t unsent;   // messages there was no room for
    // What a flood of messages takes: the most bytes that waited in the client,
    // and the least internal memory that was free when one was queued.
    volatile uint32_t queued_max, free_min;
    uint32_t unsent_told, told_s;
} s;

// ---- Settings ------------------------------------------------------------------

static void load_cfg(cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    cJSON *d = nb_settings_load("mqtt");
    c->enabled = nb_json_bool(d, "enabled", false);
    strlcpy(c->host, nb_json_str(d, "host", ""), sizeof(c->host));
    c->port = (int)nb_json_num(d, "port", 1883);
    strlcpy(c->user, nb_json_str(d, "user", ""), sizeof(c->user));
    strlcpy(c->pass, nb_json_str(d, "pass", ""), sizeof(c->pass));
    mqr_topic(nb_json_str(d, "topic", ""), nb_net_bridge_id(), c->topic, sizeof(c->topic));
    c->tele_s = (int)nb_json_num(d, "tele", 300);
#if CONFIG_NB_HA_DISCOVERY_ON
    c->ha = nb_json_bool(d, "ha", true);
#else
    c->ha = nb_json_bool(d, "ha", false);
#endif
    cJSON_Delete(d);
    if (c->tele_s < 10) {
        c->tele_s = 10;
    }
}

void nb_mqtt_topic(char *out, size_t len)
{
    char topic[MQR_TOPIC_MAX + 1] = "";
    nb_settings_get_str("mqtt", "topic", topic, sizeof(topic));
    mqr_topic(topic, nb_net_bridge_id(), out, len);
}

const char *nb_mqtt_state_name(nb_mqtt_state_t st)
{
    switch (st) {
    case NB_MQTT_CONNECTING:
        return "connecting";
    case NB_MQTT_CONNECTED:
        return "connected";
    case NB_MQTT_ERROR:
        return "error";
    default:
        return "off";
    }
}

nb_mqtt_state_t nb_mqtt_state(void)
{
    return s.state;
}

const char *nb_mqtt_error(void)
{
    return s.error[0] ? s.error : NULL;
}

void nb_mqtt_set_listener(nb_mqtt_listener_t cb, void *ctx)
{
    s.listener_ctx = ctx;
    s.listener = cb;
}

static void set_state(nb_mqtt_state_t st, const char *error)
{
    bool changed = st != s.state || strcmp(s.error, error ? error : "") != 0;
    if (s.state == NB_MQTT_CONNECTED) {
        s.tried_s = (uint32_t)(esp_timer_get_time() / 1000000); // it worked until now
    }
    s.state = st;
    strlcpy(s.error, error ? error : "", sizeof(s.error));
    if (changed && s.listener) {
        s.listener(s.listener_ctx);
    }
}

cJSON *nb_mqtt_config_json(void)
{
    cfg_t c;
    load_cfg(&c);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "enabled", c.enabled);
    cJSON_AddStringToObject(o, "host", c.host);
    cJSON_AddNumberToObject(o, "port", c.port);
    cJSON_AddStringToObject(o, "user", c.user);
    cJSON *pw = cJSON_AddObjectToObject(o, "password");
    cJSON_AddBoolToObject(pw, "set", c.pass[0] != '\0');
    cJSON_AddStringToObject(o, "topic", c.topic);
    char def[MQR_TOPIC_MAX + 1];
    mqr_topic(NULL, nb_net_bridge_id(), def, sizeof(def));
    cJSON_AddStringToObject(o, "topic_default", def);
    cJSON_AddNumberToObject(o, "telemetry_s", c.tele_s);
#ifdef USE_HA_DISCOVERY
    cJSON_AddBoolToObject(o, "ha_discovery", c.ha);
#endif
    cJSON_AddNumberToObject(o, "unsent", s.unsent); // all three since the start
    cJSON_AddNumberToObject(o, "queued_max", s.queued_max);
    cJSON_AddNumberToObject(o, "free_min", s.free_min);
    cJSON_AddStringToObject(o, "state", nb_mqtt_state_name(s.state));
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    memset(&c, 0, sizeof(c));
    return o;
}

static esp_err_t start_task(void);

esp_err_t nb_mqtt_config_put(const cJSON *b, char *err, size_t err_len)
{
    cJSON *d = nb_settings_load_obj("mqtt");
    if (!d) {
        strlcpy(err, "storage", err_len);
        return ESP_FAIL;
    }
    const cJSON *v;
    esp_err_t res = ESP_OK;
#define FAIL(code)                         \
    do {                                   \
        strlcpy(err, code, err_len);       \
        res = ESP_ERR_INVALID_ARG;         \
        goto done;                         \
    } while (0)
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "enabled"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        nb_json_set_bool(d, "enabled", cJSON_IsTrue(v));
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "host"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64 || strchr(v->valuestring, '/')) {
            FAIL("bad_host");
        }
        nb_json_set_str(d, "host", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "port"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 1 || v->valueint > 65535) {
            FAIL("bad_port");
        }
        nb_json_set_num(d, "port", v->valueint);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "user"))) {
        if (!cJSON_IsString(v) || strlen(v->valuestring) >= 64) {
            FAIL("bad_request");
        }
        nb_json_set_str(d, "user", v->valuestring);
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "password"))) {
        if (cJSON_IsNull(v)) {
            nb_json_set_str(d, "pass", "");
        } else if (cJSON_IsString(v) && strlen(v->valuestring) < 64) {
            nb_json_set_str(d, "pass", v->valuestring);
        } else {
            FAIL("bad_request");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "topic"))) {
        // Null, empty or the default itself: follow the default, so a
        // bridge whose settings move to another keeps its own ID.
        char def[MQR_TOPIC_MAX + 1];
        mqr_topic(NULL, nb_net_bridge_id(), def, sizeof(def));
        if (cJSON_IsNull(v) || (cJSON_IsString(v) && (!v->valuestring[0] || strcmp(v->valuestring, def) == 0))) {
            nb_json_set_str(d, "topic", NULL);
        } else if (cJSON_IsString(v) && mqr_name_ok(v->valuestring, MQR_TOPIC_MAX)) {
            nb_json_set_str(d, "topic", v->valuestring);
        } else {
            FAIL("bad_topic");
        }
    }
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "telemetry_s"))) {
        if (!cJSON_IsNumber(v) || v->valueint < 10 || v->valueint > 3600) {
            FAIL("bad_request");
        }
        nb_json_set_num(d, "tele", v->valueint);
    }
#ifdef USE_HA_DISCOVERY
    if ((v = cJSON_GetObjectItemCaseSensitive(b, "ha_discovery"))) {
        if (!cJSON_IsBool(v)) {
            FAIL("bad_request");
        }
        nb_json_set_bool(d, "ha", cJSON_IsTrue(v));
    }
#endif
    if (nb_json_bool(d, "enabled", false) && !nb_json_str(d, "host", "")[0]) {
        FAIL("bad_host");
    }
    if (nb_settings_save("mqtt", d) != ESP_OK) {
        FAIL("storage");
    }
#undef FAIL
done:
    cJSON_Delete(d);
    if (res == ESP_OK && s.q) {
        if (s.task) {
            q_item_t it = {.type = Q_RECONFIG};
            xQueueSend(s.q, &it, pdMS_TO_TICKS(100));
        } else {
            // The task starts once MQTT is first enabled, and reads the
            // new settings itself.
            cfg_t *c = malloc(sizeof(*c));
            if (c) {
                load_cfg(c);
                if (c->enabled && start_task() != ESP_OK) {
                    res = ESP_ERR_NO_MEM;
                    strlcpy(err, "no_memory", err_len);
                }
                free(c);
            }
        }
    }
    return res;
}

cJSON *nb_mqtt_info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", nb_mqtt_state_name(s.state));
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (s.cfg.enabled && s.cfg.host[0]) {
        cJSON_AddStringToObject(o, "client_id", s.bridge_dt);
    } else {
        cJSON_AddNullToObject(o, "client_id");
    }
    return o;
}

// ---- Publishing --------------------------------------------------------------------

// What the bridge says of itself, from the tasks that may wait for the client.
static bool say(const char *topic, const char *payload, bool retain)
{
    bool ok = esp_mqtt_client_publish(s.client, topic, payload, 0, retain ? 1 : 0, retain) >= 0;
    if (ok) {
        nb_mqtt_log(NB_MQTT_WENT, retain, topic, strlen(topic), payload, strlen(payload));
    }
    return ok;
}

static void pub(const char *topic, const char *payload, bool retain)
{
    if (s.client && s.state == NB_MQTT_CONNECTED) {
        say(topic, payload, retain);
    }
}

static void pub_json(const char *topic, cJSON *o, bool retain)
{
    char *t = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (t) {
        pub(topic, t, retain);
        free(t);
    }
}

// Queued, so a slow broker never holds up the caller's task. Not publish():
// it waits for the client, whose events wait for the bridge's lock.
// When memory runs short nothing is queued: without any, the network stands
// still, and what is queued already can't leave either.
bool nb_mqtt_publish_raw(const char *topic, const char *payload, bool retain)
{
    if (s.state != NB_MQTT_CONNECTED) {
        return false;
    }
    xSemaphoreTake(s.gate, portMAX_DELAY);
    const uint32_t room = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    bool ok = s.open && room > SPARE_BYTES &&
              esp_mqtt_client_enqueue(s.client, topic, payload, 0, 0, retain, true) >= 0;
    if (s.open && (!s.free_min || room < s.free_min)) {
        s.free_min = room;
    }
    if (ok) {
        const uint32_t queued = (uint32_t)esp_mqtt_client_get_outbox_size(s.client);
        s.queued_max = queued > s.queued_max ? queued : s.queued_max;
        nb_mqtt_log(NB_MQTT_WENT, retain, topic, strlen(topic), payload, strlen(payload));
    } else if (s.open) {
        s.unsent++;
    }
    xSemaphoreGive(s.gate);
    return ok;
}

#ifdef USE_HA_DISCOVERY
#define LITTLE_BYTES 2048

uint32_t nb_mqtt_session(void)
{
    return s.state == NB_MQTT_CONNECTED && !s.unsaid && !s.deaf ? (uint32_t)s.connects : 0;
}

bool nb_mqtt_room(size_t bytes)
{
    xSemaphoreTake(s.gate, portMAX_DELAY);
    const bool ok = s.open && esp_mqtt_client_get_outbox_size(s.client) < LITTLE_BYTES &&
                    heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > SPARE_BYTES + bytes;
    xSemaphoreGive(s.gate);
    return ok;
}

bool nb_mqtt_ha(void)
{
    return s.cfg.ha;
}
#endif

bool nb_mqtt_publish(const char *prefix, const char *leaf, const char *payload, bool retain)
{
    if (!s.bridge_dt[0]) {
        return false;
    }
    char topic[192];
    int n = snprintf(topic, sizeof(topic), "%s/%s/%s", prefix, s.bridge_dt, leaf);
    return n > 0 && n < (int)sizeof(topic) && nb_mqtt_publish_raw(topic, payload, retain);
}

void nb_mqtt_set_command_handler(nb_mqtt_command_t cb)
{
    s.on_command = cb;
}

static void topic_of(char *out, size_t len, const char *prefix, const char *leaf)
{
    snprintf(out, len, "%s/%s/%s", prefix, s.bridge_dt, leaf);
}

// "0T20:29:21", days first.
static void uptime_text(char *out, size_t len, int64_t sec)
{
    snprintf(out, len, "%dT%02d:%02d:%02d", (int)(sec / 86400), (int)(sec / 3600 % 24), (int)(sec / 60 % 60),
             (int)(sec % 60));
}

// Tasmota's STATE, without what we have no counterpart for (docs/mqtt.md).
static cJSON *tele_json(void)
{
    char buf[64];
    int64_t up = esp_timer_get_time() / 1000000;
    cJSON *o = cJSON_CreateObject();
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
    cJSON_AddStringToObject(o, "Time", buf);
    uptime_text(buf, sizeof(buf), up);
    cJSON_AddStringToObject(o, "Uptime", buf);
    cJSON_AddNumberToObject(o, "UptimeSec", (double)up);
    cJSON_AddNumberToObject(o, "Heap", esp_get_free_heap_size() / 1024);
    cJSON_AddNumberToObject(o, "MqttCount", s.connects);
    int rssi = nb_net_rssi();
    if (nb_net_wifi_connected() && rssi) {
        cJSON *w = cJSON_AddObjectToObject(o, "Wifi");
        if (nb_net_current_ssid(buf, sizeof(buf))) {
            cJSON_AddStringToObject(w, "SSId", buf);
        }
        // Tasmota's quality in percent, from -100 dBm to -50 dBm.
        cJSON_AddNumberToObject(w, "RSSI", rssi <= -100 ? 0 : rssi >= -50 ? 100 : 2 * (rssi + 100));
        cJSON_AddNumberToObject(w, "Signal", rssi);
    }
    nb_net_hostname(buf, sizeof(buf));
    char *local = strstr(buf, ".local");
    if (local) {
        *local = '\0';
    }
    cJSON_AddStringToObject(o, "Hostname", buf);
    char ip[16];
    cJSON_AddStringToObject(o, "IPAddress", nb_net_ip(ip, sizeof(ip)) ? ip : "0.0.0.0");
    return o;
}

static const char *reset_text(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON:
        return "Vbat power on reset";
    case ESP_RST_EXT:
        return "Reset by pin";
    case ESP_RST_SW:
        return "Software reset CPU";
    case ESP_RST_PANIC:
        return "Exception";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return "Watchdog reset";
    case ESP_RST_BROWNOUT:
        return "Brownout reset";
    default:
        return "Unknown";
    }
}

// What Tasmota tells after a start, on INFO1 to INFO3.
static void publish_info(void)
{
    char topic[TOPIC_LEN], ip[16], host[64];
    cJSON *o = cJSON_CreateObject();
    cJSON *i = cJSON_AddObjectToObject(o, "Info1");
    cJSON_AddStringToObject(i, "Module", "NamiBridge32");
    cJSON_AddStringToObject(i, "Version", nb_ota_version());
    topic_of(topic, sizeof(topic), "tele", "INFO1");
    pub_json(topic, o, false);

    o = cJSON_CreateObject();
    i = cJSON_AddObjectToObject(o, "Info2");
    cJSON_AddStringToObject(i, "WebServerMode", "Admin");
    nb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(i, "Hostname", host);
    cJSON_AddStringToObject(i, "IPAddress", nb_net_ip(ip, sizeof(ip)) ? ip : "0.0.0.0");
    topic_of(topic, sizeof(topic), "tele", "INFO2");
    pub_json(topic, o, false);

    o = cJSON_CreateObject();
    i = cJSON_AddObjectToObject(o, "Info3");
    cJSON_AddStringToObject(i, "RestartReason", reset_text());
    topic_of(topic, sizeof(topic), "tele", "INFO3");
    pub_json(topic, o, false);
}

static void publish_tele(void)
{
    char topic[TOPIC_LEN];
    topic_of(topic, sizeof(topic), "tele", "STATE");
    pub_json(topic, tele_json(), false);
}

// Both are refused while what waits from before a lost connection takes all
// the room, and without them nobody hears the bridge, or the bridge nobody.
static bool subscribe(void)
{
    char topic[TOPIC_LEN];
    topic_of(topic, sizeof(topic), "cmnd", "+");
    return esp_mqtt_client_subscribe(s.client, topic, 0) >= 0;
}

static bool say_online(void)
{
    char topic[TOPIC_LEN];
    topic_of(topic, sizeof(topic), "tele", "LWT");
    return say(topic, "Online", true);
}

// ---- Commands ----------------------------------------------------------------------

// cmnd/<topic>/State (or Status 11): the telemetry on stat/<topic>/RESULT.
// Anything else goes to the command handler, whose answer goes there too.
static void handle_device_command(const char *cmd, const char *payload)
{
    char topic[TOPIC_LEN];
    topic_of(topic, sizeof(topic), "stat", "RESULT");
    cJSON *o;
    if (strcasecmp(cmd, "State") == 0 || (strcasecmp(cmd, "Status") == 0 && atoi(payload) == 11)) {
        o = tele_json();
    } else if (s.on_command && (o = s.on_command(cmd, payload)) != NULL) {
        // answered
    } else {
        o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "Command", "Error");
        cJSON_AddStringToObject(o, "Error", "unknown_command");
        cJSON_AddStringToObject(o, "Input", cmd);
    }
    pub_json(topic, o, false);
}

// ---- The client -------------------------------------------------------------------------

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = data;
    switch ((esp_mqtt_event_id_t)id) {
    case MQTT_EVENT_CONNECTED: {
        ESP_LOGI(TAG, "Connected to %s:%d", s.cfg.host, s.cfg.port);
        set_state(NB_MQTT_CONNECTED, NULL);
        s.connects++;
        s.unsaid = !say_online();
        s.deaf = true; // a new session starts without subscriptions
        q_item_t it = {.type = Q_CONNECTED};
        xQueueSend(s.q, &it, 0);
        break;
    }
    case MQTT_EVENT_DISCONNECTED:
        if (s.state == NB_MQTT_CONNECTED) {
            ESP_LOGW(TAG, "Disconnected");
        }
        if (s.state != NB_MQTT_ERROR) {
            set_state(NB_MQTT_CONNECTING, NULL);
        }
        break;
    case MQTT_EVENT_ERROR: {
        const char *code = "unreachable";
        if (ev->error_handle) {
            if (ev->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                code = ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_BAD_USERNAME ||
                               ev->error_handle->connect_return_code == MQTT_CONNECTION_REFUSE_NOT_AUTHORIZED
                           ? "auth"
                           : "refused";
            } else if (ev->error_handle->esp_tls_last_esp_err == ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME) {
                code = "dns";
            }
        }
        if (strcmp(s.error, code) != 0) {
            ESP_LOGW(TAG, "Connection to %s:%d failed: %s", s.cfg.host, s.cfg.port, code);
        }
        set_state(NB_MQTT_ERROR, code);
        break;
    }
    case MQTT_EVENT_BEFORE_CONNECT:
        s.tried_s = (uint32_t)(esp_timer_get_time() / 1000000);
        break;
    case MQTT_EVENT_DATA: {
        if (!ev->current_data_offset) {
            nb_mqtt_log(NB_MQTT_CAME, ev->retain, ev->topic, (size_t)ev->topic_len, ev->data, (size_t)ev->data_len);
        }
        // cmnd/<topic>/<Command>
        if (ev->topic_len < 6 || ev->topic_len > 120 || ev->current_data_offset || ev->data_len != ev->total_data_len) {
            break;
        }
        char topic[128];
        const char *cmd;
        memcpy(topic, ev->topic, ev->topic_len);
        topic[ev->topic_len] = '\0';
        char *payload = malloc(ev->data_len + 1);
        if (!payload) {
            break;
        }
        memcpy(payload, ev->data, ev->data_len);
        payload[ev->data_len] = '\0';
        if (mqr_split_dev_cmnd(topic, s.bridge_dt, &cmd)) {
            handle_device_command(cmd, payload);
        }
        free(payload);
        break;
    }
    default:
        break;
    }
}

static void stop_client(void)
{
    if (s.client) {
        // Devices go on talking while the client is taken down.
        xSemaphoreTake(s.gate, portMAX_DELAY);
        s.open = false;
        xSemaphoreGive(s.gate);
        char topic[TOPIC_LEN];
        topic_of(topic, sizeof(topic), "tele", "LWT");
        if (s.state == NB_MQTT_CONNECTED) {
            if (s.bridge_dt[0]) {
                say(topic, "Offline", true);
            }
            // Wait, up to 3 s, for the broker to acknowledge what was sent.
            // Closing with its replies unread resets the connection: what
            // is still unsent is lost and the broker fires the last will.
            for (int i = 0; i < 60 && esp_mqtt_client_get_outbox_size(s.client) > 0; i++) {
                vTaskDelay(pdMS_TO_TICKS(50));
            }
        }
        esp_mqtt_client_stop(s.client);
        esp_mqtt_client_destroy(s.client);
        s.client = NULL;
    }
    s.waits = false;
    set_state(NB_MQTT_OFF, NULL);
}

static void start_client(void)
{
    load_cfg(&s.cfg);
    strlcpy(s.bridge_dt, s.cfg.topic, sizeof(s.bridge_dt));
    nb_mqtt_log_switch(s.cfg.enabled && s.cfg.host[0]);
    if (!s.cfg.enabled || !s.cfg.host[0]) {
        return;
    }
    // Without a network its first try fails, and the next is ten seconds away.
    s.waits = !nb_net_connected();
    if (s.waits) {
        set_state(NB_MQTT_CONNECTING, NULL);
        return;
    }
    s.tried_s = (uint32_t)(esp_timer_get_time() / 1000000);
    char lwt[TOPIC_LEN];
    topic_of(lwt, sizeof(lwt), "tele", "LWT");
    esp_mqtt_client_config_t cfg = {
        .broker.address.hostname = s.cfg.host,
        .broker.address.port = (uint32_t)s.cfg.port,
        .broker.address.transport = MQTT_TRANSPORT_OVER_TCP,
        .credentials.client_id = s.bridge_dt,
        .credentials.username = s.cfg.user[0] ? s.cfg.user : NULL,
        .credentials.authentication.password = s.cfg.pass[0] ? s.cfg.pass : NULL,
        .session.last_will.topic = lwt,
        .session.last_will.msg = "Offline",
        .session.last_will.qos = 1,
        .session.last_will.retain = true,
        .session.keepalive = 60,
        .outbox.limit = 16384,  // what waits for a slow broker; without one, all memory
        .network.reconnect_timeout_ms = 10000,
        .buffer.size = 1536,
        .buffer.out_size = 1536,
        .task.stack_size = 5120,
    };
    s.client = esp_mqtt_client_init(&cfg);
    if (!s.client) {
        set_state(NB_MQTT_ERROR, "no_memory");
        return;
    }
    // A line or two for every try, every ten seconds while the broker is
    // away, would push the rest out of the log; on_event() says it once.
    esp_log_level_set("mqtt_client", ESP_LOG_NONE);
    esp_log_level_set("transport_base", ESP_LOG_NONE);
    esp_log_level_set("esp-tls", ESP_LOG_NONE);
    esp_mqtt_client_register_event(s.client, MQTT_EVENT_ANY, on_event, NULL);
    s.open = true;
    set_state(NB_MQTT_CONNECTING, NULL);
    ESP_LOGI(TAG, "Connecting to %s:%d", s.cfg.host, s.cfg.port);
    esp_mqtt_client_start(s.client);
}

// ---- The task ---------------------------------------------------------------------------

static void hello(void)
{
    if (s.unsaid) {
        s.unsaid = false; // first: a new connection may set it meanwhile
        if (!say_online()) {
            s.unsaid = true;
        }
    }
    if (s.deaf) {
        s.deaf = false;
        if (!subscribe()) {
            s.deaf = true;
        }
    }
}

static void mqtt_task(void *arg)
{
    (void)arg;
    start_client();
    static q_item_t it;
    while (true) {
        int64_t now = esp_timer_get_time() / 1000;
        int64_t wait = s.waits ? 250 : s.next_tele_ms > now && !s.deaf && !s.unsaid ? s.next_tele_ms - now : 1000;
        if (xQueueReceive(s.q, &it, pdMS_TO_TICKS(wait > 60000 ? 60000 : wait)) == pdTRUE) {
            switch (it.type) {
            case Q_RECONFIG: {
                // Retained topics under the old name go when the name
                // changes.
                cfg_t *next = malloc(sizeof(*next));
                if (next) {
                    load_cfg(next);
                    if (s.state == NB_MQTT_CONNECTED) {
                        if (strcmp(next->topic, s.bridge_dt) != 0) {
                            char topic[TOPIC_LEN];
                            topic_of(topic, sizeof(topic), "tele", "LWT");
                            say(topic, "", true);
                            s.bridge_dt[0] = '\0';  // no "Offline" under the old name
                        }
                    }
                    memset(next, 0, sizeof(*next));
                    free(next);
                }
                stop_client();
                start_client();
                break;
            }
            case Q_CONNECTED:
                if (!s.info_sent) {
                    s.info_sent = true;
                    publish_info();
                }
                s.next_tele_ms = esp_timer_get_time() / 1000 + 3000;
                break;
            }
        }
        now = esp_timer_get_time() / 1000;
        if (s.unsent != s.unsent_told && (uint32_t)(now / 1000) - s.told_s >= 60) {
            uint32_t n = s.unsent;
            ESP_LOGW(TAG, "No room for messages to send: %u tries failed", (unsigned)(n - s.unsent_told));
            s.unsent_told = n;
            s.told_s = (uint32_t)(now / 1000);
        }
        if (s.waits) {
            if (nb_net_connected()) {
                start_client();
            }
        } else if (s.state == NB_MQTT_CONNECTED) {
            hello();
        } else if (s.cfg.enabled && s.cfg.host[0] && (int32_t)((uint32_t)(now / 1000) - s.tried_s) > TRIES_STOPPED_S) {
            // It tries every ten seconds, but ends without a word when there
            // is no memory for a connection, or for itself.
            ESP_LOGW(TAG, "The client stopped trying; it is started again");
            stop_client();
            start_client();
        }
        if (s.state == NB_MQTT_CONNECTED && now >= s.next_tele_ms) {
            s.next_tele_ms = now + (int64_t)s.cfg.tele_s * 1000;
            publish_tele();
        }
    }
}

static esp_err_t start_task(void)
{
    if (s.task) {
        return ESP_OK;
    }
    if (xTaskCreate(mqtt_task, "nb_mqtt", 4608, NULL, 3, &s.task) != pdPASS) {
        s.task = NULL;
        ESP_LOGE(TAG, "No memory for the MQTT task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t nb_mqtt_start(void)
{
    if (s.q) {
        return ESP_OK;
    }
    s.gate = xSemaphoreCreateMutex();
    s.q = s.gate ? xQueueCreate(8, sizeof(q_item_t)) : NULL;
    if (!s.q) {
        return ESP_ERR_NO_MEM;
    }
    // A bridge that doesn't use MQTT has no task for it.
    cfg_t *c = malloc(sizeof(*c));
    if (!c) {
        return ESP_ERR_NO_MEM;
    }
    load_cfg(c);
    bool enabled = c->enabled;
    free(c);
    return enabled ? start_task() : ESP_OK;
}
