// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of the API that is about Zigbee, triggers, groups and drivers
// (docs/http-api.md).

#include <stdlib.h>
#include <string.h>

#include "nb_bridge.h"
#include "nb_features.h"
#include "nb_thread.h"
#include "nb_web_priv.h"

#ifdef USE_DEVICE_UPDATES
#include "esp_heap_caps.h"
#include "nb_ota.h"
#endif

#define MAX_RULES (34 * 1024)
#define MAX_DRIVER (16 * 1024 + 1)

// What a code from nb_bridge means as an HTTP status.
esp_err_t web_answer(web_ctx_t *ctx, const char *why)
{
    if (!why) {
        return web_json(ctx->req, 200, NULL);
    }
    int status = !strcmp(why, "no_bootloader")                      ? 502
                 : !strcmp(why, "no_clock")                          ? 409
                 : !strncmp(why, "no_", 3)                           ? 404
                 : !strncmp(why, "not_supported", 14)                ? 404
                 : !strcmp(why, "has_devices") || !strcmp(why, "not_read") || !strcmp(why, "changed") ? 409
                 : !strcmp(why, "offline") || !strcmp(why, "busy") || !strcmp(why, "not_running") || !strcmp(why, "zigbee_off") || !strcmp(why, "repeater") ||
                           !strcmp(why, "bluetooth_off") ? 409
                 : !strcmp(why, "storage") || !strcmp(why, "memory") ? 500
                                                                     : 400;
    return web_error(ctx->req, status, why);
}

static esp_err_t answer_at(web_ctx_t *ctx, const char *why, const char *key, cJSON *where)
{
    if (!why) {
        cJSON_Delete(where);
        return web_json(ctx->req, 200, NULL);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", why);
    cJSON_AddItemToObject(o, key, where);
    return web_json(ctx->req, 400, o);
}

// Small pieces go out together: each chunk is a packet or more. One buffer
// serves every request, since they run one at a time on the server's task.
static struct {
    char text[1400];
    size_t len;
} s_out;

static bool flush(httpd_req_t *req)
{
    bool ok = !s_out.len || httpd_resp_send_chunk(req, s_out.text, (ssize_t)s_out.len) == ESP_OK;
    s_out.len = 0;
    return ok;
}

static bool sink(void *arg, const char *text, size_t len)
{
    while (len) {
        size_t n = sizeof(s_out.text) - s_out.len;
        n = n < len ? n : len;
        memcpy(s_out.text + s_out.len, text, n);
        s_out.len += n;
        text += n;
        len -= n;
        if (s_out.len == sizeof(s_out.text) && !flush(arg)) {
            return false;
        }
    }
    return true;
}

static void chunked(httpd_req_t *req)
{
    s_out.len = 0;
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
}

static esp_err_t chunked_end(httpd_req_t *req)
{
    return flush(req) ? httpd_resp_send_chunk(req, NULL, 0) : ESP_FAIL;
}

static cJSON *body_json(web_ctx_t *ctx, size_t max)
{
    size_t len;
    char *text = web_read_body(ctx->req, max, &len);
    cJSON *o = text ? cJSON_Parse(text) : NULL;
    free(text);
    if (o && !cJSON_IsObject(o)) {
        cJSON_Delete(o);
        o = NULL;
    }
    return o;
}

esp_err_t web_devices(httpd_req_t *req, uint32_t since, nb_bridge_asked_t how)
{
    chunked(req);
    nb_bridge_devices(since, how, sink, req);
    return chunked_end(req);
}

static esp_err_t devices(web_ctx_t *ctx)
{
    char query[64] = "", text[16] = "0", wait[16] = "0";
    if (httpd_req_get_url_query_str(ctx->req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "since", text, sizeof(text));
        httpd_query_key_value(query, "wait", wait, sizeof(wait));
    }
    const uint32_t since = (uint32_t)strtoul(text, NULL, 10), seconds = (uint32_t)strtoul(wait, NULL, 10);
    if (!seconds) {
        return web_devices(ctx->req, since, NB_LOOKS);
    }
    if (!since) {
        return web_devices(ctx->req, 0, NB_WAITED); // everything, and at once
    }
    return web_wait(ctx->req, since, seconds) ? ESP_OK : web_devices(ctx->req, since, NB_NOT_WAITED);
}

static esp_err_t map(web_ctx_t *ctx)
{
    char query[16] = "";
    httpd_req_get_url_query_str(ctx->req, query, sizeof(query));
    chunked(ctx->req);
    nb_bridge_map(sink, ctx->req, !strcmp(query, "live=1"));
    return chunked_end(ctx->req);
}

#ifdef USE_ZIGBEE_REPEATER
static esp_err_t near(web_ctx_t *ctx)
{
    chunked(ctx->req); // nothing is on its way before the first part
    return nb_bridge_near(sink, ctx->req) ? chunked_end(ctx->req) : web_error(ctx->req, 409, "offline");
}

static esp_err_t near_names(web_ctx_t *ctx)
{
    cJSON *b = body_json(ctx, 512);
    const char *why = b ? nb_bridge_near_names(b) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}
#endif

static esp_err_t permit(web_ctx_t *ctx)
{
    cJSON *b = body_json(ctx, 256);
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(b, "seconds");
    const char *why = cJSON_IsNumber(s) ? nb_bridge_permit((int)s->valuedouble) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

// devices/<ieee> and devices/<ieee>/<what>
#ifdef USE_DEVICE_UPDATES

#define DEVICE_FW_SPARE_PS (384 * 1024) // of PSRAM: the devices, triggers and all answers are there
#define DEVICE_FW_PART 4096             // of the image at a time, on its way into flash

// The whole image is taken in first and kept while the device fetches it,
// which takes minutes: in PSRAM, or without that in flash, behind the running
// firmware. What there is room for is told beforehand, so that nobody is
// offered a file that can't be taken.
static size_t device_fw_room(void)
{
    const size_t all = heap_caps_get_free_size(MALLOC_CAP_SPIRAM), one = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    const size_t ram = all <= DEVICE_FW_SPARE_PS ? 0 : one < all - DEVICE_FW_SPARE_PS ? one : all - DEVICE_FW_SPARE_PS;
    const size_t flash = nb_ota_spare();
    return ram > flash ? ram : flash;
}

static const char *take_firmware(httpd_req_t *req, const char *ieee)
{
    const size_t size = req->content_len;
    const char *why = nb_ota_busy() ? "busy" : nb_bridge_device_fw_check(ieee);
    if (why || !size) {
        return why ? why : "bad_request";
    }
    uint8_t *p = NULL;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > size + DEVICE_FW_SPARE_PS) {
        p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    const bool flash = !p;
    if (flash && size > nb_ota_spare()) {
        return "too_large";
    }
    if (flash && !(p = malloc(DEVICE_FW_PART))) {
        return "memory";
    }
    int timeouts = 0;
    for (size_t have = 0; have < size;) {
        int r = httpd_req_recv(req, (char *)p + (flash ? 0 : have), size - have < DEVICE_FW_PART ? size - have : DEVICE_FW_PART);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (r <= 0) {
            free(p);
            return "upload_failed";
        }
        timeouts = 0;
        if (flash && nb_ota_spare_write(have, p, (size_t)r) != ESP_OK) {
            free(p);
            return "flash";
        }
        have += (size_t)r;
    }
    if (flash) {
        free(p);
        const uint8_t *there = nb_ota_spare_map(size);
        return there ? nb_bridge_device_fw_begin(ieee, there, size, nb_ota_spare_drop) : "flash";
    }
    return nb_bridge_device_fw_begin(ieee, p, size, free);
}

static esp_err_t device_firmware(web_ctx_t *ctx, const char *ieee)
{
    const int m = ctx->req->method;
    if (m == HTTP_GET) {
        cJSON *o = nb_bridge_device_fw_json(ieee);
        if (o) {
            cJSON_AddNumberToObject(o, "room", (double)device_fw_room());
        }
        return o ? web_json(ctx->req, 200, o) : web_answer(ctx, "no_device");
    }
    return web_answer(ctx, m == HTTP_POST     ? nb_bridge_device_fw_ask(ieee)
                       : m == HTTP_PUT    ? take_firmware(ctx->req, ieee)
                       : m == HTTP_DELETE ? nb_bridge_device_fw_stop(ieee) : "bad_method");
}

#endif

static esp_err_t device(web_ctx_t *ctx, const char *rest)
{
    char ieee[17] = "";
    size_t n = strcspn(rest, "/");
    if (n != 16) {
        return web_error(ctx->req, 404, "no_device");
    }
    memcpy(ieee, rest, 16);
    const char *what = rest[16] ? rest + 17 : "";
    const int m = ctx->req->method;
    if (!*what && m == HTTP_DELETE) {
        return web_answer(ctx, nb_bridge_device_remove(ieee));
    }
    if (!strcmp(what, "interview") && m == HTTP_POST) {
        return web_answer(ctx, nb_bridge_device_interview(ieee));
    }
#ifdef USE_DEVICE_UPDATES
    if (!strcmp(what, "firmware")) {
        return device_firmware(ctx, ieee);
    }
#endif
#ifdef USE_READ_LATER
    if (!strcmp(what, "reads")) {
        if (m == HTTP_GET) {
            cJSON *o = nb_bridge_device_reads_json(ieee);
            return o ? web_json(ctx->req, 200, o) : web_answer(ctx, "no_device");
        }
        if (m == HTTP_DELETE) {
            return web_answer(ctx, nb_bridge_device_reads_end(ieee));
        }
        cJSON *b = m == HTTP_POST || m == HTTP_PATCH ? body_json(ctx, 1024) : NULL;
        const cJSON *often = cJSON_GetObjectItemCaseSensitive(b, "often");
        const char *why = m != HTTP_POST && m != HTTP_PATCH ? "bad_method"
                          : !b                              ? "bad_request"
                          : m == HTTP_POST                  ? nb_bridge_device_reads_begin(ieee, b)
                          : cJSON_IsBool(often) ? nb_bridge_device_reads_often(ieee, cJSON_IsTrue(often)) : "bad_request";
        cJSON_Delete(b);
        return web_answer(ctx, why);
    }
#endif
#ifdef USE_TUYA_SETTINGS
    if (!strcmp(what, "settings")) {
        if (m == HTTP_GET) {
            cJSON *o = nb_bridge_device_settings_json(ieee);
            return o ? web_json(ctx->req, 200, o) : web_answer(ctx, "no_device");
        }
        cJSON *b = m == HTTP_PUT || ctx->req->content_len ? body_json(ctx, 256) : NULL;
        const bool anew = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b, "anew"));
        const char *why = m == HTTP_POST ? nb_bridge_device_settings_ask(ieee, anew)
                          : m != HTTP_PUT ? "bad_method"
                          : b ? nb_bridge_device_settings_set(ieee, b) : "bad_request";
        cJSON_Delete(b);
        return web_answer(ctx, why);
    }
#endif
#ifdef USE_WIFI_BACKUP
    if (!strcmp(what, "relay") && m == HTTP_POST) {
        return web_answer(ctx, nb_bridge_relay_test(ieee));
    }
    if (!strcmp(what, "relay") && m == HTTP_GET) {
        return web_json(ctx->req, 200, nb_bridge_relay_test_json(ieee));
    }
#endif
    const bool command = !strcmp(what, "command") && m == HTTP_POST;
    if (!command && (*what || m != HTTP_PATCH)) {
        return web_error(ctx->req, *what ? 404 : 405, *what ? "not_found" : "bad_method");
    }
    cJSON *b = body_json(ctx, 2048);
    cJSON *wrong = cJSON_CreateArray();
    const char *why = !b ? "bad_request" : command ? nb_bridge_device_command(ieee, b) : nb_bridge_device_edit(ieee, b, wrong);
    cJSON_Delete(b);
    if (why && cJSON_GetArraySize(wrong)) {
        return answer_at(ctx, why, "names", wrong);
    }
    cJSON_Delete(wrong);
    return web_answer(ctx, why);
}

static esp_err_t rules(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        return web_json_text(ctx->req, 200, nb_bridge_rules_text());
    }
    char where[48] = "";
    const size_t bytes = ctx->req->content_len;
    const char *why = bytes > MAX_RULES ? "too_large" : nb_bridge_rules_room(bytes);
    if (!why) {
        cJSON *b = body_json(ctx, MAX_RULES);
        why = b ? nb_bridge_rules_put(b, where, sizeof(where)) : "bad_document";
    }
    return answer_at(ctx, why, "where", cJSON_CreateString(where));
}

static esp_err_t rule_run(web_ctx_t *ctx)
{
    cJSON *b = body_json(ctx, 256);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(b, "id");
    const char *why = cJSON_IsString(id) ? nb_bridge_rule_run(id->valuestring) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

static esp_err_t groups(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        // Nothing would pass for a home without groups, and be saved.
        cJSON *o = nb_bridge_groups_json();
        return o ? web_json(ctx->req, 200, o) : web_answer(ctx, "memory");
    }
    cJSON *b = body_json(ctx, MAX_RULES);
    const char *why = b ? nb_bridge_groups_put(b) : "bad_document";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

// The radio's new firmware goes on to its bootloader as it comes in, about
// half a minute for the usual file, and the radio then installs it.
typedef struct {
    const char *(*begin)(const uint8_t *head, size_t n, size_t total), *(*write)(const uint8_t *data, size_t n), *(*end)(bool complete);
} radio_t;

static esp_err_t radio_firmware(web_ctx_t *ctx, const radio_t *to)
{
    httpd_req_t *req = ctx->req;
    size_t left = req->content_len, have = 0;
    uint8_t *buf = malloc(1024);
    if (!buf) {
        return web_answer(ctx, "memory");
    }
    const char *why = NULL;
    bool begun = false, cut = false;
    int timeouts = 0;
    while (left && !why) {
        int r = httpd_req_recv(req, (char *)buf + have, left < 1024 - have ? left : 1024 - have);
        if (r == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 5) {
            continue;
        }
        if (r <= 0) {
            cut = true;
            break;
        }
        timeouts = 0;
        left -= (size_t)r;
        have += (size_t)r;
        if (!begun) {
            if (have < 32 && left) { // what the checks of a file want to see
                continue;
            }
            why = to->begin(buf, have, req->content_len);
            begun = !why;
        }
        if (begun) {
            why = to->write(buf, have);
            have = 0;
        }
    }
    free(buf);
    if (begun) {
        const char *end = to->end(!why && !cut);
        why = why ? why : end;
    }
    return web_answer(ctx, why ? why : cut || !begun ? "upload_failed" : NULL);
}

static esp_err_t names(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        char query[16] = "";
        httpd_req_get_url_query_str(ctx->req, query, sizeof(query));
        return web_json(ctx->req, 200, nb_bridge_names_json(!strcmp(query, "list=1")));
    }
    if (ctx->req->method == HTTP_DELETE) {
        return web_answer(ctx, nb_bridge_names_forget());
    }
    cJSON *b = body_json(ctx, 512);
    const char *why = b ? nb_bridge_names_fetch(b) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

static int more(void *ctx, char *buf, size_t max)
{
    int r = HTTPD_SOCK_ERR_TIMEOUT;
    for (int i = 0; r == HTTPD_SOCK_ERR_TIMEOUT && i < 5; i++) {
        r = httpd_req_recv(ctx, buf, max);
    }
    return r;
}

// In place of a Tasmota bridge: read it, look at what was read, take over.
static esp_err_t move(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        cJSON *o = nb_bridge_move_json();
        return o ? web_json(ctx->req, 200, o) : web_answer(ctx, "not_supported");
    }
    if (ctx->req->method == HTTP_DELETE) {
        return web_answer(ctx, nb_bridge_move_forget());
    }
    cJSON *b = body_json(ctx, 512);
    const bool take = ctx->req->method == HTTP_PUT;
    const char *why = !b ? "bad_request" : take ? nb_bridge_move_take(b) : nb_bridge_move_read(b);
    cJSON_Delete(b);
    if (!why && take) {
        web_restart_later("move");
    }
    return web_answer(ctx, why);
}

static esp_err_t zigbee_switch(web_ctx_t *ctx)
{
    bool restart = false;
    cJSON *b = body_json(ctx, 256);
    const char *why = b ? nb_bridge_zigbee_set(b, &restart) : "bad_request";
    cJSON_Delete(b);
    if (why) {
        return web_answer(ctx, why);
    }
    if (restart) {
        web_restart_later("restart");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "restart", restart);
    return web_json(ctx->req, 200, o);
}

static esp_err_t bluetooth(web_ctx_t *ctx, bool keep)
{
    if (ctx->req->method == HTTP_GET) {
        return web_json(ctx->req, 200, nb_bridge_bluetooth_json());
    }
    cJSON *b = body_json(ctx, 256);
    const char *why = !b ? "bad_request" : keep ? nb_bridge_bluetooth_keep(b) : nb_bridge_bluetooth_set(b);
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

#ifdef USE_BLUETOOTH_KEYS

// Out of a Xiaomi account, or one typed in. Nothing here ever answers with one.
static esp_err_t keys(web_ctx_t *ctx)
{
    const int m = ctx->req->method;
    if (m == HTTP_GET) {
        char q[48] = "", view[33] = "";
        if (httpd_req_get_url_query_str(ctx->req, q, sizeof(q)) == ESP_OK) {
            httpd_query_key_value(q, "view", view, sizeof(view));
        }
        return web_json(ctx->req, 200, nb_bridge_mi_json(view));
    }
    if (m == HTTP_DELETE) {
        nb_bridge_mi_stop();
        return web_answer(ctx, NULL);
    }
    cJSON *b = body_json(ctx, 256);
    const char *why = !b ? "bad_request" : m == HTTP_PUT ? nb_bridge_bluetooth_key(b) : nb_bridge_mi_start(b);
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

#endif

static esp_err_t lamp(web_ctx_t *ctx)
{
    char id[17] = "";
    cJSON *b = body_json(ctx, 256);
    const char *why = b ? nb_bridge_lamp(b, id) : "bad_request";
    cJSON_Delete(b);
    if (why || !id[0]) {
        return web_answer(ctx, why);
    }
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", id);
    return web_json(ctx->req, 200, o);
}

#ifdef USE_YEELIGHT
// GET what a search found, POST {} or {"host"} searches, PUT {"id"} takes one.
static esp_err_t yeelight(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        return web_json(ctx->req, 200, nb_bridge_yeelight_json());
    }
    cJSON *b = body_json(ctx, 128);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(b, "id");
    const char *why = !b                                  ? "bad_request"
                      : ctx->req->method == HTTP_POST     ? nb_bridge_yeelight_search(b)
                      : cJSON_IsString(id)                ? nb_bridge_yeelight_keep(id->valuestring)
                                                          : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}
#endif

static esp_err_t repeater(web_ctx_t *ctx)
{
    cJSON *b = body_json(ctx, 256);
    const char *why = b ? nb_bridge_repeater(b) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

static esp_err_t group_command(web_ctx_t *ctx)
{
    cJSON *b = body_json(ctx, 256);
    const char *why = b ? nb_bridge_group_command(b) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

static esp_err_t driver(web_ctx_t *ctx, const char *name)
{
    if (ctx->req->method == HTTP_DELETE) {
        return web_answer(ctx, nb_bridge_driver_remove(name));
    }
    if (ctx->req->method != HTTP_PUT) {
        return web_error(ctx->req, 405, "bad_method");
    }
    size_t len = 0;
    int line = 0;
    char *text = web_read_body(ctx->req, MAX_DRIVER, &len);
    const char *why = text ? nb_bridge_driver_put(name, text, len, &line) : "too_large";
    free(text);
    return answer_at(ctx, why, "line", cJSON_CreateNumber(line));
}

static esp_err_t backup(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_GET) {
        cJSON *o = nb_bridge_backup_json();
        return o ? web_json(ctx->req, 200, o) : web_error(ctx->req, 409, "offline");
    }
    cJSON *b = body_json(ctx, 4096);
    const char *why = b ? nb_bridge_restore(b) : "bad_backup";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}

#ifdef USE_THREAD
static esp_err_t thread_put(web_ctx_t *ctx, bool network)
{
    cJSON *b = body_json(ctx, 1024);
    const cJSON *on = cJSON_GetObjectItemCaseSensitive(b, "on"), *set = cJSON_GetObjectItemCaseSensitive(b, "dataset");
    const char *why = network ? cJSON_IsString(set) ? nb_thread_network_set(set->valuestring) : "bad_request"
                              : cJSON_IsBool(on)    ? nb_thread_switch(cJSON_IsTrue(on)) : "bad_request";
    cJSON_Delete(b);
    return web_answer(ctx, why);
}
#endif

bool api_zigbee(web_ctx_t *ctx, esp_err_t *result)
{
    enum { GET = 1, PUT = 2, POST = 4, DEL = 8 };
    static const struct {
        const char *path;
        uint8_t methods;
    } PATHS[] = {
        {"zigbee", GET | PUT},     {"zigbee/permit", POST}, {"zigbee/network", GET | PUT}, {"zigbee/new-network", POST},
        {"devices", GET},          {"map", GET},            {"map/scan", POST},            {"rules", GET | PUT},
        {"rules/status", GET},     {"rules/run", POST},     {"groups", GET | PUT},         {"groups/command", POST},
        {"drivers", GET},         {"zigbee/firmware", POST}, {"zigbee/names", GET | POST | DEL},
        {"bluetooth", GET | PUT}, {"bluetooth/keep", POST}, {"bluetooth/lamp", POST},
        {"zigbee/repeater", POST}, {"zigbee/move", GET | POST | PUT | DEL}, {"zigbee/move/file", POST},
#ifdef USE_BLUETOOTH_AROUND
        {"bluetooth/around", GET},
#endif
#ifdef USE_BLUETOOTH_KEYS
        {"bluetooth/keys", GET | POST | PUT | DEL},
#endif
#ifdef USE_RESTART_LOG
        {"restarts", GET},
#endif
#ifdef USE_YEELIGHT
        {"yeelight", GET | POST | PUT},
#endif
#ifdef USE_WIFI_BACKUP
        {"relays", GET},
#endif
#ifdef USE_ZIGBEE_REPEATER
        {"zigbee/near", GET}, {"zigbee/near/names", POST},
#endif
#ifdef USE_THREAD
        {"thread", GET | PUT}, {"thread/network", GET | PUT}, {"thread/new-network", POST}, {"thread/firmware", POST},
#endif
    };
    const char *p = ctx->path;
    const int m = ctx->req->method;
    const uint8_t bit = m == HTTP_GET ? GET : m == HTTP_PUT ? PUT : m == HTTP_POST ? POST : m == HTTP_DELETE ? DEL : 0;
    int at = -1;
    for (int i = 0; i < (int)(sizeof(PATHS) / sizeof(PATHS[0])); i++) {
        if (!strcmp(p, PATHS[i].path)) {
            at = i;
        }
    }
    const bool one = !strncmp(p, "devices/", 8), drv = !strncmp(p, "drivers/", 8);
    if (at < 0 && !one && !drv) {
        return false;
    }
#ifdef USE_BLUETOOTH_KEYS
    if (ctx->session && at >= 0 && !strcmp(p, "bluetooth/keys")) {
        *result = PATHS[at].methods & bit ? keys(ctx) : web_error(ctx->req, 405, "bad_method");
        return true;
    }
#endif
    if (!ctx->session) {
        *result = web_error(ctx->req, 401, "login_required");
    } else if (one) {
        *result = device(ctx, p + 8);
    } else if (drv) {
        *result = driver(ctx, p + 8);
    } else if (!(PATHS[at].methods & bit)) {
        *result = web_error(ctx->req, 405, "bad_method");
#ifdef USE_RESTART_LOG
    } else if (!strcmp(p, "restarts")) {
        *result = web_json(ctx->req, 200, nb_bridge_restarts_json());
#endif
#ifdef USE_WIFI_BACKUP
    } else if (!strcmp(p, "relays")) {
        *result = web_json(ctx->req, 200, nb_bridge_relays_json());
#endif
#ifdef USE_THREAD
    } else if (!strcmp(p, "thread")) {
        *result = m == HTTP_PUT ? thread_put(ctx, false) : web_json(ctx->req, 200, nb_thread_json());
    } else if (!strcmp(p, "thread/network")) {
        cJSON *net = m == HTTP_PUT ? NULL : nb_thread_network_json();
        *result = m == HTTP_PUT ? thread_put(ctx, true) : net ? web_json(ctx->req, 200, net) : web_answer(ctx, "thread_offline");
    } else if (!strcmp(p, "thread/new-network")) {
        *result = web_answer(ctx, nb_thread_network_new());
    } else if (!strcmp(p, "thread/firmware")) {
        *result = radio_firmware(ctx, &(const radio_t){nb_thread_radio_begin, nb_thread_radio_write, nb_thread_radio_end});
#endif
#ifdef USE_YEELIGHT
    } else if (!strcmp(p, "yeelight")) {
        *result = yeelight(ctx);
#endif
#ifdef USE_ZIGBEE_REPEATER
    } else if (!strcmp(p, "zigbee/near")) {
        *result = near(ctx);
    } else if (!strcmp(p, "zigbee/near/names")) {
        *result = near_names(ctx);
#endif
    } else {
        switch (at) {
        case 0:
            *result = m == HTTP_PUT ? zigbee_switch(ctx) : web_json(ctx->req, 200, nb_bridge_zigbee_json());
            break;
        case 1:
            *result = permit(ctx);
            break;
        case 2:
            *result = backup(ctx);
            break;
        case 3:
            *result = web_answer(ctx, nb_bridge_new_network());
            break;
        case 4:
            *result = devices(ctx);
            break;
        case 5:
            *result = map(ctx);
            break;
        case 6:
            *result = web_answer(ctx, nb_bridge_map_scan());
            break;
        case 7:
            *result = rules(ctx);
            break;
        case 8:
            *result = web_json(ctx->req, 200, nb_bridge_rules_status());
            break;
        case 9:
            *result = rule_run(ctx);
            break;
        case 10:
            *result = groups(ctx);
            break;
        case 11:
            *result = group_command(ctx);
            break;
        case 13:
            *result = radio_firmware(ctx, &(const radio_t){nb_bridge_radio_begin, nb_bridge_radio_write, nb_bridge_radio_end});
            break;
        case 14:
            *result = names(ctx);
            break;
        case 15:
        case 16:
            *result = bluetooth(ctx, at == 16);
            break;
        case 17:
            *result = lamp(ctx);
            break;
        case 18:
            *result = repeater(ctx);
            break;
        case 19:
            *result = move(ctx);
            break;
        case 20:
            *result = web_answer(ctx, nb_bridge_move_file(more, ctx->req, ctx->req->content_len));
            break;
#ifdef USE_BLUETOOTH_AROUND
        case 21:
            *result = web_json(ctx->req, 200, nb_bridge_bluetooth_around_json());
            break;
#endif
        default:
            *result = web_json(ctx->req, 200, nb_bridge_drivers_json());
            break;
        }
    }
    return true;
}
