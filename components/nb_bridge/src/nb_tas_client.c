// SPDX-License-Identifier: GPL-3.0-or-later
//
// Asking a Tasmota bridge something over its web server: its commands, and
// its log. Blocking, for a task of its own.

#include "nb_bridge_i.h"

#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"

#define MAX_ANSWER (16 * 1024)

const char *tas_from(const cJSON *body, tas_from_t **out)
{
    const cJSON *host = cJSON_GetObjectItemCaseSensitive(body, "host"), *pw = cJSON_GetObjectItemCaseSensitive(body, "password");
    const char *h = cJSON_IsString(host) ? host->valuestring : "", *p = cJSON_IsString(pw) ? pw->valuestring : "";
    tas_from_t *f = calloc(1, sizeof(*f));
    if (!f) {
        return "memory";
    }
    if (!*h || strlen(h) >= sizeof(f->host) || strlen(p) >= sizeof(f->password) ||
        strspn(h, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-:") != strlen(h)) {
        free(f);
        return "host";
    }
    strcpy(f->host, h);
    strcpy(f->password, p);
    *out = f;
    return NULL;
}

static void encode(char *out, size_t max, const char *in)
{
    size_t n = 0;
    for (; *in && n + 4 < max; in++) {
        const bool plain = (*in >= '0' && *in <= '9') || (*in >= 'A' && *in <= 'Z') || (*in >= 'a' && *in <= 'z');
        n += (size_t)snprintf(out + n, max - n, plain ? "%c" : "%%%02X", (uint8_t)*in);
    }
    out[n] = 0;
}

// The log's page takes the password only this way.
static void sign_in(esp_http_client_handle_t c, const tas_from_t *f)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char in[sizeof(f->password) + 9] = "", out[8 + 4 * (sizeof(in) / 3 + 1)] = "Basic ";
    const int len = snprintf(in, sizeof(in), "admin:%s", f->password);
    char *o = out + 6;
    for (int i = 0; i < len; i += 3) {
        const uint32_t v = (uint32_t)(uint8_t)in[i] << 16 | (uint32_t)(uint8_t)in[i + 1] << 8 | (uint8_t)in[i + 2];
        *o++ = B64[v >> 18];
        *o++ = B64[v >> 12 & 63];
        *o++ = i + 1 < len ? B64[v >> 6 & 63] : '=';
        *o++ = i + 2 < len ? B64[v & 63] : '=';
    }
    *o = 0;
    esp_http_client_set_header(c, "Authorization", out);
    memset(in, 0, sizeof(in));
    memset(out, 0, sizeof(out));
}

char *tas_get(const tas_from_t *f, const char *path, const char **why)
{
    const esp_http_client_config_t cfg = {.host = "tasmota", .path = "/", .timeout_ms = f->ms ? f->ms : 6000, .buffer_size = 1024,
                                          .buffer_size_tx = 640};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    char *b = NULL, url[420];
    *why = "no_answer";
    snprintf(url, sizeof(url), "http://%s/", f->host);
    if (c) {
        // Tasmota may want its pages to be asked for by one of them.
        esp_http_client_set_header(c, "Referer", url);
        snprintf(url, sizeof(url), "http://%s%s", f->host, path);
        esp_http_client_set_url(c, url);
        if (f->password[0]) {
            sign_in(c, f);
        }
    }
    memset(url, 0, sizeof(url));
    const bool there = c && esp_http_client_open(c, 0) == ESP_OK;
    if (there) {
        *why = "no_reply";
    }
    if (there && esp_http_client_fetch_headers(c) >= 0) {
        const int status = esp_http_client_get_status_code(c);
        int n = 0, r = 0;
        b = status == 200 ? malloc(MAX_ANSWER) : NULL;
        while (b && n < MAX_ANSWER - 1 && (r = esp_http_client_read(c, b + n, MAX_ANSWER - 1 - n)) > 0) {
            n += r;
        }
        *why = status == 401 ? "password" : status != 200 ? "not_tasmota" : !b ? "memory" : NULL;
        if (b) {
            b[n] = 0;
        }
        if (*why) {
            free(b);
            b = NULL;
        }
    }
    if (c) {
        esp_http_client_cleanup(c);
    }
    return b;
}

cJSON *tas_ask(const tas_from_t *f, const char *command, const char **why)
{
    char path[340], pw[3 * sizeof(f->password)], cmd[80];
    encode(pw, sizeof(pw), f->password);
    encode(cmd, sizeof(cmd), command);
    snprintf(path, sizeof(path), "/cm?%s%s%scmnd=%s", pw[0] ? "user=admin&password=" : "", pw, pw[0] ? "&" : "", cmd);
    char *b = tas_get(f, path, why);
    memset(path, 0, sizeof(path));
    memset(pw, 0, sizeof(pw));
    if (!b) {
        return NULL;
    }
    cJSON *o = cJSON_Parse(b);
    memset(b, 0, strlen(b)); // it may have had the network key
    free(b);
    if (!o) {
        *why = "not_tasmota";
    } else if (cJSON_GetObjectItemCaseSensitive(o, "WARNING")) {
        *why = "password";
        cJSON_Delete(o);
        o = NULL;
    }
    return o;
}
