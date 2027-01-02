// SPDX-License-Identifier: GPL-3.0-or-later
//
// The JSON API of docs/http-api.md: access rules and every endpoint.

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nb_log.h"
#include "nb_bridge.h"
#include "nb_home.h"
#include "nb_mqtt.h"
#include "nb_mqtt_log.h"
#include "nb_net.h"
#include "nb_ota.h"
#include "nb_settings.h"
#include "nb_usage.h"
#include "nb_web_priv.h"
#include "sdkconfig.h"

static const char *TAG = "http";

// Who may call what (docs/http-api.md#access-rules). Setup creates the
// admin password first on the home network (the `protect` screen), so
// everything after it there runs with a session; the hotspot only does
// Wi-Fi and the handoff.
typedef enum {
    ACC_OPEN,           // always
    ACC_SESSION,        // an admin session, always
    ACC_SETUP_OPEN,     // open in setup mode (language, clock); a session afterwards
    ACC_SETUP_SESSION,  // an admin session (setup steps that also work after setup)
    ACC_SETUP_ONLY,     // setup mode only: a hotspot client or a session
    ACC_WIFI,           // hotspot clients during setup; otherwise a session
} access_t;

typedef esp_err_t (*handler_t)(web_ctx_t *ctx);

// ---- Helpers ------------------------------------------------------------------

static esp_err_t ok(web_ctx_t *ctx, int status)
{
    return web_json(ctx->req, status, NULL);
}

static esp_err_t bad(web_ctx_t *ctx)
{
    return web_error(ctx->req, 400, "bad_request");
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1500));
    nb_bridge_save();
    esp_restart();
}

void web_restart_later(const char *reason)
{
    nb_sys_set_restart_reason(reason);
    ESP_LOGI("boot", "Restarting (%s)", reason);
    if (xTaskCreate(restart_task, "nb_restart", 4096, NULL, 5, NULL) != pdPASS) {
        restart_task(NULL); // without the room for it, here
    }
}

static size_t utf8_chars(const char *s)
{
    size_t n = 0;
    for (; *s; s++) {
        if (((unsigned char)*s & 0xC0) != 0x80) {
            n++;
        }
    }
    return n;
}

// ---- Common ------------------------------------------------------------------------

static esp_err_t get_info(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, json_info(ctx));
}

// Any website may read this one: what it takes to list the bridge by its name,
// and nothing more.
static esp_err_t get_reach(web_ctx_t *ctx)
{
    httpd_resp_set_hdr(ctx->req, "Access-Control-Allow-Origin", "*");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "via", ctx->hotspot ? "hotspot" : "home");
    char name[48];
    nb_net_hostname(name, sizeof(name));
    char *local = strstr(name, ".local");
    if (local) {
        *local = 0;
    }
    cJSON_AddStringToObject(o, "product", "NamiBridge32");
    cJSON_AddStringToObject(o, "name", name);
    cJSON_AddStringToObject(o, "version", nb_ota_version());
    return web_json(ctx->req, 200, o);
}

static esp_err_t get_lang(web_ctx_t *ctx)
{
    char lang[NB_LANG_MAX + 1] = "";
    nb_settings_get_str("ui", "lang", lang, sizeof(lang));
    cJSON *o = cJSON_CreateObject();
    if (lang[0]) {
        cJSON_AddStringToObject(o, "lang", lang);
    } else {
        cJSON_AddNullToObject(o, "lang");
    }
    return web_json(ctx->req, 200, o);
}

static esp_err_t put_lang(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *l = cJSON_GetObjectItemCaseSensitive(b, "lang");
    const char *lang = cJSON_IsString(l) ? l->valuestring : NULL;
    // Any well-formed code is stored: the page owns the list of languages.
    if (!b || !(cJSON_IsNull(l) || nb_settings_lang_valid(lang))) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    esp_err_t err = nb_settings_set_str("ui", "lang", lang);
    cJSON_Delete(b);
    return err == ESP_OK ? ok(ctx, 200) : web_error(ctx->req, 500, "storage");
}

static esp_err_t put_time(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    const cJSON *tz = cJSON_GetObjectItemCaseSensitive(b, "tz_offset_min");
    const cJSON *now = cJSON_GetObjectItemCaseSensitive(b, "now");
    // The clock first: a zone's offset depends on the date.
    if (cJSON_IsNumber(now)) {
        nb_net_set_time((int64_t)now->valuedouble);
    }
    if (cJSON_IsNumber(tz)) {
        nb_net_browser_timezone(tz->valueint, nb_json_str(b, "tz_name", NULL), nb_json_str(b, "tz_rule", NULL));
    }
    cJSON_Delete(b);
    return ok(ctx, 200);
}

// ---- Wi-Fi --------------------------------------------------------------------------

static esp_err_t post_wifi_scan(web_ctx_t *ctx)
{
    return nb_net_scan_start() == ESP_OK ? ok(ctx, 202) : web_error(ctx->req, 409, "busy");
}

static esp_err_t get_wifi_scan(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, nb_net_scan_json());
}

static esp_err_t post_wifi_connect(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *ssid = nb_json_str(b, "ssid", NULL);
    const char *pass = nb_json_str(b, "password", "");
    esp_err_t err = !ssid ? ESP_ERR_INVALID_ARG : ctx->setup ? nb_net_join(ssid, pass) : nb_net_change(ssid, pass);
    if (err == ESP_OK && !ctx->setup) {
        ESP_LOGI(TAG, "Changing Wi-Fi network");
    }
    cJSON_Delete(b);
    return err == ESP_OK ? ok(ctx, 202) : bad(ctx);
}

static esp_err_t get_wifi_status(web_ctx_t *ctx)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "phase", nb_wifi_phase_name(nb_net_phase()));
    const char *e = nb_wifi_error_name(nb_net_error());
    if (e) {
        cJSON_AddStringToObject(o, "error", e);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    const char *ssid = nb_net_join_ssid();
    if (ssid[0]) {
        cJSON_AddStringToObject(o, "ssid", ssid);
    } else {
        cJSON_AddNullToObject(o, "ssid");
    }
    char ip[16];
    if (nb_net_wifi_ip(ip, sizeof(ip))) {
        cJSON_AddStringToObject(o, "ip", ip);
    } else {
        cJSON_AddNullToObject(o, "ip");
    }
    char host[48];
    nb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    return web_json(ctx->req, 200, o);
}

// ---- Setup ---------------------------------------------------------------------------

esp_err_t web_finish_setup(const char *why)
{
    if (auth_admin() == WEB_ADMIN_UNSET) {
        return ESP_ERR_INVALID_STATE;
    }
    cJSON *doc = nb_settings_load_obj("setup");
    if (!doc) {
        return ESP_FAIL;
    }
    nb_json_set_bool(doc, "done", true);
    esp_err_t err = nb_settings_save("setup", doc);
    cJSON_Delete(doc);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "Setup finished (%s)", why);
    nb_net_setup_done();
    nb_net_hotspot_stop_after(300);
    return ESP_OK;
}

static esp_err_t post_setup_finish(web_ctx_t *ctx)
{
    esp_err_t err = web_finish_setup("by the page");
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "no_password");
    }
    return err == ESP_OK ? ok(ctx, 200) : web_error(ctx->req, 500, "storage");
}

// ---- Admin ---------------------------------------------------------------------------

static esp_err_t post_admin_password(web_ctx_t *ctx)
{
    if (auth_admin_set()) {
        return web_error(ctx->req, 409, "password_set");
    }
    // During setup the hotspot is open to anyone in range, so the password
    // is created on the home network. After setup (a button-hold reset) it
    // may be set from either side.
    if (ctx->setup && ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = nb_json_str(b, "password", NULL);
    if (!pw || utf8_chars(pw) < 8 || strlen(pw) > 128) {
        cJSON_Delete(b);
        return bad(ctx);
    }
    esp_err_t err = auth_set_password(pw);
    cJSON_Delete(b);
    if (err != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGI(TAG, "Admin password set");
    auth_new_session(ctx);
    return ok(ctx, 200);
}

static esp_err_t post_admin_decline(web_ctx_t *ctx)
{
    if (auth_admin_set()) {
        return web_error(ctx->req, 409, "password_set");
    }
    // Without a password, home-network requests count as signed in; one
    // made over the hotspot would hand that to anyone in range.
    if (ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    if (auth_decline() != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGW(TAG, "Going without an admin password");
    auth_end_all();
    return ok(ctx, 200);
}

static esp_err_t too_many(web_ctx_t *ctx, int secs)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", "too_many_attempts");
    cJSON_AddNumberToObject(o, "retry_s", secs);
    return web_json(ctx->req, 429, o);
}

// Removing the password, from Bridge information: the bridge then goes
// without one, as if it had been declined in setup. It asks for the
// password again, as Erase All Settings does.
static esp_err_t delete_admin_password(web_ctx_t *ctx)
{
    if (!auth_admin_set()) {
        return web_error(ctx->req, 409, "no_password");
    }
    if (ctx->hotspot) {
        return web_error(ctx->req, 403, "home_network_only");
    }
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = nb_json_str(b, "password", NULL);
    bool good = pw && auth_check_password(pw);
    cJSON_Delete(b);
    if (!good) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Removing the admin password: wrong password");
        locked = auth_locked_s(ctx->client_ip);
        return locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    }
    auth_succeeded(ctx->client_ip);
    if (auth_decline() != ESP_OK) {
        return web_error(ctx->req, 500, "storage");
    }
    ESP_LOGW(TAG, "Admin password removed");
    auth_end_all();
    return ok(ctx, 200);
}

static esp_err_t post_login(web_ctx_t *ctx)
{
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *pw = nb_json_str(b, "password", NULL);
    bool good = pw && auth_check_password(pw);
    cJSON_Delete(b);
    if (!good) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Wrong admin password");
        locked = auth_locked_s(ctx->client_ip);
        return locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    }
    auth_succeeded(ctx->client_ip);
    auth_new_session(ctx);
    return ok(ctx, 200);
}

static esp_err_t post_logout(web_ctx_t *ctx)
{
    auth_end_session(ctx);
    return ok(ctx, 200);
}

// ---- Bridge --------------------------------------------------------------------------

static esp_err_t get_bridge(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, json_bridge_info());
}

static esp_err_t post_restart(web_ctx_t *ctx)
{
    web_restart_later("restart");
    return ok(ctx, 202);
}

static esp_err_t get_network(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, nb_net_network_json());
}

static esp_err_t put_network(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(b, "hostname");
    const cJSON *v4 = cJSON_GetObjectItemCaseSensitive(b, "ipv4");
    esp_err_t res = ESP_OK;
    // Both are checked before either changes.
    if (host && !cJSON_IsNull(host) && !(cJSON_IsString(host) && nb_net_hostname_valid(host->valuestring))) {
        res = web_error(ctx->req, 400, "bad_hostname");
    } else if (v4 && !cJSON_IsObject(v4)) {
        res = bad(ctx);
    } else {
        esp_err_t err = v4 ? nb_net_set_ipv4(v4) : ESP_OK;
        if (err == ESP_OK && host) {
            err = nb_net_set_hostname(cJSON_IsString(host) ? host->valuestring : NULL);
        }
        if (err == ESP_ERR_INVALID_ARG) {
            res = web_error(ctx->req, 400, "bad_address");
        } else if (err != ESP_OK) {
            res = web_error(ctx->req, 500, "storage");
        } else {
            res = web_json(ctx->req, 200, nb_net_network_json());
        }
    }
    cJSON_Delete(b);
    return res;
}

// The clock's zone and, for sunrise and sunset, the bridge's place.
static esp_err_t get_timezone(web_ctx_t *ctx)
{
    cJSON *o = nb_net_timezone_json();
    nb_bridge_sun_json(o);
    return web_json(ctx->req, 200, o);
}

static esp_err_t put_timezone(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(b, "auto"), *place = cJSON_GetObjectItemCaseSensitive(b, "place");
    const char *why = !a && !place ? "bad_request" : NULL;
    if (!why && a) {
        esp_err_t err = !cJSON_IsBool(a) ? ESP_ERR_INVALID_ARG
                                         : nb_net_set_timezone(cJSON_IsTrue(a), nb_json_str(b, "name", ""),
                                                               nb_json_str(b, "rule", NULL));
        why = err == ESP_ERR_INVALID_ARG ? "bad_request" : err != ESP_OK ? "storage" : NULL;
    }
    if (!why && place) {
        why = nb_bridge_place_put(place);
    }
    cJSON_Delete(b);
    return why ? web_error(ctx->req, strcmp(why, "storage") ? 400 : 500, why) : get_timezone(ctx);
}

static esp_err_t get_usage(web_ctx_t *ctx)
{
    cJSON *o = nb_usage_json();
    return o ? web_json(ctx->req, 200, o) : web_error(ctx->req, 404, "not_supported");
}

// {"share": true} or {"seen": true}, or both.
static esp_err_t put_usage(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *share = cJSON_GetObjectItemCaseSensitive(b, "share"), *seen = cJSON_GetObjectItemCaseSensitive(b, "seen");
    const bool good = (share || seen) && (!share || cJSON_IsBool(share)) && (!seen || cJSON_IsTrue(seen));
    const int want = share ? cJSON_IsTrue(share) : -1;
    const bool asked = seen != NULL;
    cJSON_Delete(b);
    if (!good) {
        return bad(ctx);
    }
    const esp_err_t err = nb_usage_set(want, asked);
    return err == ESP_ERR_NOT_SUPPORTED ? web_error(ctx->req, 404, "not_supported") : err != ESP_OK ? web_error(ctx->req, 500, "storage") : get_usage(ctx);
}

static void erase_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500)); // the reply goes out first
    ESP_LOGW("boot", "Erasing every setting");
    nb_home_erase(); // or it would write its file anew
    const bool asleep = nb_bridge_erase();
    esp_err_t err = nb_settings_erase_all();
    if (err != ESP_OK) {
        ESP_LOGE("boot", "Erasing the settings failed: %s", esp_err_to_name(err));
    }
    if (asleep) {
        nb_bridge_erased();
    }
    esp_restart();
}

static esp_err_t post_factory_reset(web_ctx_t *ctx)
{
    int locked = auth_locked_s(ctx->client_ip);
    if (locked) {
        return too_many(ctx, locked);
    }
    cJSON *b = web_read_json(ctx->req);
    const char *id = nb_json_str(b, "bridge_id", "");
    const char *pw = nb_json_str(b, "password", NULL);
    esp_err_t res = ESP_OK;
    if (strcasecmp(id, nb_net_bridge_id()) != 0) {
        res = web_error(ctx->req, 400, "bad_confirm");
    } else if (auth_admin_set() && !(pw && auth_check_password(pw))) {
        auth_failed(ctx->client_ip);
        ESP_LOGW(TAG, "Erase all settings: wrong admin password");
        locked = auth_locked_s(ctx->client_ip);
        res = locked ? too_many(ctx, locked) : web_error(ctx->req, 403, "wrong_password");
    } else if (xTaskCreate(erase_task, "nb_erase", 4096, NULL, 5, NULL) != pdPASS) {
        res = web_error(ctx->req, 503, "no_memory");
    } else {
        auth_succeeded(ctx->client_ip);
        ESP_LOGW(TAG, "Every setting will be erased");
        auth_end_all();
        res = ok(ctx, 202);
    }
    cJSON_Delete(b);
    return res;
}

// ---- MQTT ------------------------------------------------------------------------------

static esp_err_t get_mqtt(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, nb_mqtt_config_json());
}

static esp_err_t put_mqtt(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    if (!b) {
        return bad(ctx);
    }
    char why[32] = "bad_request";
    esp_err_t err = nb_mqtt_config_put(b, why, sizeof(why));
    cJSON_Delete(b);
    if (err == ESP_OK) {
        return ok(ctx, 202);
    }
    int status = strcmp(why, "storage") == 0      ? 500
                 : strcmp(why, "needs_full") == 0 ? 409
                 : strcmp(why, "no_memory") == 0  ? 503
                                                  : 400;
    return web_error(ctx->req, status, why);
}

// ---- Firmware ------------------------------------------------------------------------

static esp_err_t get_firmware(web_ctx_t *ctx)
{
    return web_json(ctx->req, 200, nb_ota_firmware_json());
}

// The latest release from the release source (docs/firmware-update.md).
static esp_err_t post_firmware_check(web_ctx_t *ctx)
{
    if (nb_ota_busy()) {
        return web_error(ctx->req, 409, "busy");
    }
    cJSON *r = NULL;
    esp_err_t err = nb_ota_check(&r);
    nb_ota_update(ctx->update, sizeof(ctx->update));
    if (err == ESP_ERR_NOT_SUPPORTED) {
        return web_error(ctx->req, 409, "no_source");
    }
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "offline");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 502, "check_failed");
    }
    return web_json(ctx->req, 200, r);
}

static esp_err_t post_firmware_install(web_ctx_t *ctx)
{
    if (!nb_net_connected()) {
        return web_error(ctx->req, 409, "offline");
    }
    esp_err_t err = nb_ota_install_latest();
    if (err == ESP_ERR_INVALID_STATE) {
        return web_error(ctx->req, 409, "busy");
    }
    if (err == ESP_ERR_NO_MEM) {
        return web_error(ctx->req, 503, "no_memory");
    }
    if (err != ESP_OK) {
        return web_error(ctx->req, 502, "check_failed");
    }
    return ok(ctx, 202);
}

static esp_err_t upload_error(web_ctx_t *ctx, const char *why)
{
    // "wrong_chip ESP32-S3" carries the image's chip, "wrong_build zbbpro" its board.
    char code[24];
    const char *space = strchr(why, ' ');
    size_t n = space ? (size_t)(space - why) : strlen(why);
    if (n >= sizeof(code)) {
        n = sizeof(code) - 1;
    }
    memcpy(code, why, n);
    code[n] = '\0';
    if (!code[0]) {
        strlcpy(code, "not_firmware", sizeof(code));
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", code);
    if (!strcmp(code, "wrong_chip")) {
        cJSON_AddStringToObject(o, "image_chip", space ? space + 1 : "unknown");
        cJSON_AddStringToObject(o, "chip", nb_ota_chip_name());
    } else if (!strcmp(code, "wrong_build")) {
        cJSON_AddStringToObject(o, "image_build", space ? space + 1 : "unknown");
        cJSON_AddStringToObject(o, "build", nb_ota_build_name());
    }
    return web_json(ctx->req, strcmp(code, "busy") == 0 ? 409 : 400, o);
}

static esp_err_t post_firmware_upload(web_ctx_t *ctx)
{
    httpd_req_t *req = ctx->req;
    char why[48] = "";
    if (req->content_len == 0) {
        return upload_error(ctx, "not_firmware");
    }
    char query[24] = "", other[4] = "";
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "other", other, sizeof(other));
    }
    if (nb_ota_upload_begin(req->content_len, !strcmp(other, "1"), why, sizeof(why)) != ESP_OK) {
        return upload_error(ctx, why);
    }
    char *buf = malloc(4096);
    if (!buf) {
        nb_ota_upload_abort();
        return web_error(req, 503, "no_memory");
    }
    size_t left = req->content_len;
    int timeouts = 0;
    esp_err_t err = ESP_OK;
    while (left > 0) {
        int r = httpd_req_recv(req, buf, left < 4096 ? left : 4096);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (r <= 0) {
            err = ESP_FAIL;
            strlcpy(why, "upload_failed", sizeof(why));
            break;
        }
        timeouts = 0;
        err = nb_ota_upload_write(buf, (size_t)r, why, sizeof(why));
        if (err != ESP_OK) {
            break;
        }
        left -= (size_t)r;
    }
    free(buf);
    if (err != ESP_OK) {
        nb_ota_upload_abort();
        return upload_error(ctx, why);
    }
    if (nb_ota_upload_end(why, sizeof(why)) != ESP_OK) {
        return upload_error(ctx, why);
    }
    return ok(ctx, 200);
}

static esp_err_t put_firmware_source(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const cJSON *only = cJSON_GetObjectItemCaseSensitive(b, "signed_only");
    const char *why = !cJSON_IsBool(only) ? nb_ota_set_source(nb_json_str(b, "url", NULL))
                      : nb_ota_set_signed_only(cJSON_IsTrue(only)) ? NULL : "storage";
    cJSON_Delete(b);
    nb_ota_update(ctx->update, sizeof(ctx->update));
    return why ? web_error(ctx->req, strcmp(why, "storage") ? 400 : 500, why) : ok(ctx, 200);
}

static esp_err_t put_firmware_channel(web_ctx_t *ctx)
{
    cJSON *b = web_read_json(ctx->req);
    const char *why = nb_ota_set_channel(nb_json_str(b, "channel", NULL));
    cJSON_Delete(b);
    nb_ota_update(ctx->update, sizeof(ctx->update));
    if (why) {
        return web_error(ctx->req, !strcmp(why, "busy") ? 409 : strcmp(why, "storage") ? 400 : 500, why);
    }
    return get_firmware(ctx);
}

static esp_err_t post_firmware_rescue(web_ctx_t *ctx)
{
    const char *why = nb_ota_rescue();
    return why ? web_error(ctx->req, 409, why) : ok(ctx, 200);
}

static esp_err_t post_firmware_split(web_ctx_t *ctx)
{
    const char *why = nb_ota_split();
    return why ? web_error(ctx->req, 409, why) : ok(ctx, 200);
}

// ---- Logs ---------------------------------------------------------------------------
// Lines newer than ?since=, oldest first, one after the other: nobody who logs
// waits for the network. ?of=mqtt gives the messages of MQTT instead.

// NULL without the memory for all of it.
static cJSON *log_line(const nb_log_line_t *line, bool mqtt)
{
    char t[9];
    nb_log_format_time(line, t);
    cJSON *o = cJSON_CreateObject();
    bool all = cJSON_AddNumberToObject(o, "seq", line->seq) && cJSON_AddStringToObject(o, "t", t);
    if (mqtt) {
        cJSON_AddBoolToObject(o, "in", (line->level | 0x20) == (NB_MQTT_CAME | 0x20));
        cJSON_AddBoolToObject(o, "retained", (line->level & 0x20) != 0);
        all = all && cJSON_AddStringToObject(o, "topic", line->tag);
    } else {
        char lv[2] = {line->level, 0};
        all = all && cJSON_AddStringToObject(o, "lv", lv) && cJSON_AddStringToObject(o, "tag", line->tag);
    }
    if (!all || !cJSON_AddStringToObject(o, "msg", line->msg)) {
        cJSON_Delete(o);
        return NULL;
    }
    return o;
}

static esp_err_t get_logs(web_ctx_t *ctx)
{
    httpd_req_t *req = ctx->req;
    uint32_t since = 0;
    char q[48], v[12];
    bool mqtt = false;
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK) {
        if (httpd_query_key_value(q, "since", v, sizeof(v)) == ESP_OK) {
            since = (uint32_t)strtoul(v, NULL, 10);
        }
        mqtt = httpd_query_key_value(q, "of", v, sizeof(v)) == ESP_OK && !strcmp(v, "mqtt");
    }
    enum { ROOM = 4096 };
    char *buf = malloc(ROOM), *text = malloc(NB_MQTT_LINE);
    if (!buf || !text) {
        free(buf);
        free(text);
        return web_error(req, 503, "no_memory");
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    // "mqtt" is there while its messages are kept, and says how it stands.
    size_t n = nb_mqtt_log_on() ? (size_t)snprintf(buf, ROOM, "{\"mqtt\":\"%s\",\"lines\":[", nb_mqtt_state_name(nb_mqtt_state()))
                                : strlcpy(buf, "{\"lines\":[", ROOM);
    esp_err_t err = ESP_OK;
    nb_log_line_t line;
    bool first = true;
    // Not for ever, should lines come as fast as they go: the page asks again.
    for (int i = 0; i < 1000 && err == ESP_OK && (mqtt ? nb_mqtt_log_next : nb_log_next)(since, &line, text, NB_MQTT_LINE); i++) {
        since = line.seq;
        cJSON *o = log_line(&line, mqtt);
        char *s = cJSON_PrintUnformatted(o);
        cJSON_Delete(o);
        if (!s) {
            break; // the page asks again from here
        }
        size_t l = strlen(s);
        if (l && n + l + 1 > ROOM) {
            err = httpd_resp_send_chunk(req, buf, n);
            n = 0;
        }
        if (l && err == ESP_OK && l + 1 <= ROOM) {
            if (!first) {
                buf[n++] = ',';
            }
            memcpy(buf + n, s, l);
            n += l;
            first = false;
        }
        free(s);
    }
    if (err == ESP_OK && n) {
        err = httpd_resp_send_chunk(req, buf, n);
    }
    free(buf);
    free(text);
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, "]}", 2);
    }
    if (err == ESP_OK) {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    return err;
}

// ---- Dispatch ------------------------------------------------------------------------------

typedef struct {
    int method;
    const char *path;
    access_t access;
    handler_t fn;
} route_t;

static const route_t ROUTES[] = {
    {HTTP_GET, "info", ACC_OPEN, get_info},
    {HTTP_GET, "reach", ACC_OPEN, get_reach},
    {HTTP_GET, "lang", ACC_OPEN, get_lang},
    {HTTP_PUT, "lang", ACC_SETUP_OPEN, put_lang},
    {HTTP_PUT, "time", ACC_SETUP_OPEN, put_time},
    {HTTP_POST, "wifi/scan", ACC_WIFI, post_wifi_scan},
    {HTTP_GET, "wifi/scan", ACC_WIFI, get_wifi_scan},
    {HTTP_POST, "wifi/connect", ACC_WIFI, post_wifi_connect},
    {HTTP_GET, "wifi/status", ACC_WIFI, get_wifi_status},
    {HTTP_POST, "setup/finish", ACC_SETUP_ONLY, post_setup_finish},
    {HTTP_POST, "admin/password", ACC_OPEN, post_admin_password},
    {HTTP_POST, "admin/decline", ACC_OPEN, post_admin_decline},
    {HTTP_DELETE, "admin/password", ACC_SESSION, delete_admin_password},
    {HTTP_POST, "login", ACC_OPEN, post_login},
    {HTTP_POST, "logout", ACC_OPEN, post_logout},
    {HTTP_GET, "bridge", ACC_SESSION, get_bridge},
    {HTTP_POST, "restart", ACC_SESSION, post_restart},
    {HTTP_GET, "logs", ACC_SESSION, get_logs},
    {HTTP_GET, "mqtt", ACC_SESSION, get_mqtt},
    {HTTP_PUT, "mqtt", ACC_SESSION, put_mqtt},
    {HTTP_GET, "firmware", ACC_SESSION, get_firmware},
    {HTTP_POST, "firmware/check", ACC_SESSION, post_firmware_check},
    {HTTP_POST, "firmware/install", ACC_SESSION, post_firmware_install},
    {HTTP_POST, "firmware/upload", ACC_SESSION, post_firmware_upload},
    {HTTP_PUT, "firmware/source", ACC_SESSION, put_firmware_source},
    {HTTP_PUT, "firmware/channel", ACC_SESSION, put_firmware_channel},
    {HTTP_POST, "firmware/rescue", ACC_SESSION, post_firmware_rescue},
    {HTTP_POST, "firmware/split", ACC_SESSION, post_firmware_split},
    {HTTP_POST, "factory-reset", ACC_SESSION, post_factory_reset},
    {HTTP_GET, "network", ACC_SESSION, get_network},
    {HTTP_PUT, "network", ACC_SESSION, put_network},
    {HTTP_GET, "timezone", ACC_SESSION, get_timezone},
    {HTTP_PUT, "timezone", ACC_SESSION, put_timezone},
    {HTTP_GET, "usage", ACC_SESSION, get_usage},
    {HTTP_PUT, "usage", ACC_SESSION, put_usage},
};

static esp_err_t check_access(web_ctx_t *ctx, access_t a)
{
    switch (a) {
    case ACC_OPEN:
        return ESP_OK;
    case ACC_SESSION:
        if (!ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_OPEN:
        if (!ctx->setup && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_SESSION:
        if (!ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_SETUP_ONLY:
        if (!ctx->setup) {
            web_error(ctx->req, 403, "setup_finished");
            return ESP_FAIL;
        }
        if (!ctx->hotspot && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    case ACC_WIFI:
        // Change Network after setup runs from the settings pages, on
        // either side; during setup the home network, which is the cable
        // then, needs the password first.
        if (!(ctx->setup && ctx->hotspot) && !ctx->session) {
            web_error(ctx->req, 401, "login_required");
            return ESP_FAIL;
        }
        return ESP_OK;
    }
    return ESP_FAIL;
}

esp_err_t api_dispatch(web_ctx_t *ctx)
{
    bool path_known = false;
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        const route_t *r = &ROUTES[i];
        if (strcmp(r->path, ctx->path) != 0) {
            continue;
        }
        path_known = true;
        if (r->method != ctx->req->method) {
            continue;
        }
        if (check_access(ctx, r->access) != ESP_OK) {
            return ESP_OK;
        }
        return r->fn(ctx);
    }
    esp_err_t result;
    if (!path_known && (api_zigbee(ctx, &result) || api_home(ctx, &result))) {
        return result;
    }
    if (path_known) {
        return web_error(ctx->req, 405, "bad_method");
    }
    return web_error(ctx->req, 404, "not_found");
}
