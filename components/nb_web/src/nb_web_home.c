// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of the API that is about HomeKit and Matter (docs/http-api.md).
#include "nb_features.h"
#include "nb_web_priv.h"

#ifdef USE_HOME

#include <stdlib.h>
#include <string.h>

#include "nb_home.h"

#define MAX_CHOICE (16 * 1024)  // 128 devices, each key by itself

static cJSON *body(web_ctx_t *ctx, size_t max)
{
    size_t len;
    char *text = web_read_body(ctx->req, max, &len);
    cJSON *o = text ? cJSON_Parse(text) : NULL;
    free(text);
    return o;
}

static cJSON *restarts(bool restart)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "restart", restart);
    return o;
}

static esp_err_t platform(web_ctx_t *ctx)
{
    bool restart;
    cJSON *b = body(ctx, 256);
    const char *why = nb_home_set(b, &restart);
    cJSON_Delete(b);
    if (why) {
        return web_answer(ctx, why);
    }
    if (restart) {
        web_restart_later("restart");
    }
    return web_json(ctx->req, 200, restarts(restart));
}

static esp_err_t devices(web_ctx_t *ctx)
{
    if (ctx->req->method == HTTP_PUT) {
        cJSON *b = body(ctx, MAX_CHOICE);
        const char *why = nb_home_devices_put(b);
        cJSON_Delete(b);
        return web_answer(ctx, why);
    }
    char query[32] = "", app[12] = "";
    cJSON *o = NULL;
    if (httpd_req_get_url_query_str(ctx->req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "for", app, sizeof(app));
    }
    const char *why = nb_home_devices_json(app[0] ? app : NULL, &o);
    return why ? web_answer(ctx, why) : web_json(ctx->req, 200, o);
}

static esp_err_t pairing(web_ctx_t *ctx)
{
    cJSON *o = NULL;
    const char *why = nb_home_pairing_json(&o);
    return why ? web_answer(ctx, why) : web_json(ctx->req, 200, o);
}

static esp_err_t unpair(web_ctx_t *ctx, const char *id)
{
    char *end = "";
    const long n = id ? strtol(id, &end, 10) : -1;
    int removed;
    bool restart;
    if (id && (end == id || *end || n < 0 || n > 255)) {
        return web_answer(ctx, "bad_request");
    }
    const char *why = nb_home_unpair((int)n, &removed, &restart);
    if (why) {
        return web_answer(ctx, why);
    }
    cJSON *o = restarts(restart);
    cJSON_AddNumberToObject(o, "removed", removed);
    return web_json(ctx->req, 200, o);
}

bool api_home(web_ctx_t *ctx, esp_err_t *result)
{
    const char *p = ctx->path, *id = !strncmp(p, "home/pairing/", 13) ? p + 13 : NULL;
    const int m = ctx->req->method;
    const bool base = !strcmp(p, "home"), list = !strcmp(p, "home/devices"), code = !strcmp(p, "home/pairing");
    if (!base && !list && !code && !id) {
        return false;
    }
    const bool get = m == HTTP_GET && !id, put = m == HTTP_PUT && (base || list), del = m == HTTP_DELETE && (code || id);
    if (!ctx->session) {
        *result = web_error(ctx->req, 401, "login_required");
    } else if (!get && !put && !del) {
        *result = web_error(ctx->req, 405, "bad_method");
    } else if (list) {
        *result = devices(ctx);
    } else if (del) {
        *result = unpair(ctx, id);
    } else if (code) {
        *result = pairing(ctx);
    } else {
        *result = put ? platform(ctx) : web_json(ctx->req, 200, nb_home_json());
    }
    return true;
}

#else

bool api_home(web_ctx_t *ctx, esp_err_t *result)
{
    (void)ctx;
    (void)result;
    return false;
}

#endif
