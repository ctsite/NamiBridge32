// SPDX-License-Identifier: GPL-3.0-or-later
//
// The keys of the Bluetooth sensors in a Xiaomi account. Its owner signs in on
// Xiaomi's own page, by a code they scan or a link they open, so the bridge
// never sees a password. What Xiaomi then gives it to ask with is as good as
// one: it is only ever in memory, for as long as the asking takes, and in no
// log line. A log line says which step it was and how it was answered, since
// Xiaomi documents none of this and may change it (mi_cloud.h).
//
// It takes minutes, most of them waiting, so it has a task of its own.

#include "nb_bridge_i.h"
#ifdef USE_BLUETOOTH_KEYS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mi_cloud.h"
#include "psa/crypto.h"

// What must be free: a connection with TLS takes some 45 KB of internal
// memory for a while, and MQTT stops below 24.
#define NEEDS_FREE (64 * 1024)
#define ANSWER_MS 15000
#define SCAN_MS 1000            // between two looks at whether to go on
#define BODY_MAX (512 * 1024)
#define HOMES_MAX 24
// From 4 KB on malloc() takes the PSRAM.
#define LINE_BYTES 4608

static const char *TAG = "xiaomi";
static const char *const REGIONS[] = {"cn", "de", "us", "ru", "tw", "sg", "in", "i2"};
#define N_REGIONS ((int)(sizeof(REGIONS) / sizeof(REGIONS[0])))

typedef enum { MI_OFF, MI_START, MI_WAIT, MI_FETCH, MI_DONE, MI_FAILED } mi_state_t;

// With the bridge's lock.
static struct {
    mi_state_t state;
    bool running, stop;
    char view[33], locale[8];
    char *qr, *link;
    uint32_t until_ms;
    int region, found;
    const char *error;
#if CONFIG_NB_BOARD_EMULATOR
    char cloud[64];             // a made-up one, for the tests; a board has no such thing
#endif
} s;

// The task's.
typedef struct {
    esp_http_client_handle_t http;
    char *body;
    size_t len, size;
    bool full;
    char *lp, *location;
    char secret[MI_SECRET], user[24], token[1200], agent[72];
    char homes[HOMES_MAX][2][24]; // each with its owner
    int n_homes, answers;
    bool refused;
} mi_t;

void mi_sha1(uint8_t out[20], const void *data, size_t len)
{
    size_t n;
    psa_hash_compute(PSA_ALG_SHA_1, data, len, out, 20, &n);
}

void mi_sha256(uint8_t out[32], const void *data, size_t len)
{
    size_t n;
    psa_hash_compute(PSA_ALG_SHA_256, data, len, out, 32, &n);
}

// ---- Memory that is left clean ---------------------------------------------------------

static void *room(size_t n)
{
    return heap_caps_calloc_prefer(1, n, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}

static void wipe(char **text)
{
    if (*text) {
        explicit_bzero(*text, strlen(*text));
        free(*text);
        *text = NULL;
    }
}

static void blank(cJSON *j)
{
    for (; j; j = j->next) {
        if (cJSON_IsString(j)) {
            explicit_bzero(j->valuestring, strlen(j->valuestring));
        }
        blank(j->child);
    }
}

static void wipe_json(cJSON *j)
{
    blank(j);
    cJSON_Delete(j);
}

static void body_empty(mi_t *m)
{
    if (m->body) {
        explicit_bzero(m->body, m->len);
        m->body[0] = 0;
    }
    m->len = 0;
    m->full = false;
}

// ---- Asking ----------------------------------------------------------------------------

static bool stopped(void)
{
    bridge_lock();
    const bool is = s.stop;
    bridge_unlock();
    return is;
}

static void body_add(mi_t *m, const char *p, size_t n)
{
    if (m->len + n + 1 > m->size && !m->full) {
        const size_t size = (m->len + n + 1) * 3 / 2 + 1024;
        char *more = size <= BODY_MAX ? room(size) : NULL;
        m->full = !more;
        if (more) {
            const size_t len = m->len;
            memcpy(more, m->body ? m->body : "", len);
            body_empty(m);
            free(m->body);
            m->body = more;
            m->size = size;
            m->len = len;
        }
    }
    if (!m->full) {
        memcpy(m->body + m->len, p, n);
        m->len += n;
        m->body[m->len] = 0;
    }
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    mi_t *m = e->user_data;
    if (e->event_id == HTTP_EVENT_HEADERS_SENT) {
        body_empty(m); // of the page before, when that sent us on
    } else if (e->event_id == HTTP_EVENT_ON_HEADER) {
        if (!strcasecmp(e->header_key, "Set-Cookie")) {
            mi_cookie(m->token, sizeof(m->token), e->header_value, "serviceToken");
        }
    } else if (e->event_id == HTTP_EVENT_ON_DATA) {
        body_add(m, e->data, (size_t)e->data_len);
    }
    return ESP_OK;
}

static void hang_up(mi_t *m)
{
    if (m->http) {
        esp_http_client_cleanup(m->http);
        m->http = NULL;
    }
}

static bool ours(const char *url)
{
#if CONFIG_NB_BOARD_EMULATOR
    if (s.cloud[0]) {
        return !strncmp(url, s.cloud, strlen(s.cloud));
    }
#endif
    return mi_url(url);
}

// To be freed.
static char *url_of(const char *region, const char *host, const char *path, const char *query)
{
    const char *base = "https:/";
#if CONFIG_NB_BOARD_EMULATOR
    base = s.cloud[0] ? s.cloud : base;
#endif
    const size_t n = strlen(base) + strlen(region) + strlen(host) + strlen(path) + strlen(query) + 4;
    char *url = room(n);
    if (url) {
        snprintf(url, n, "%s/%s%s%s%s%s", base, region, region[0] ? "." : "", host, path, query);
    }
    return url;
}

// The HTTP status, or 0. The answer is in m->body. While long, it waits for
// somebody to scan the code, on one connection if the other side lets it.
static int call(mi_t *m, const char *step, const char *url, esp_http_client_method_t method, bool scan, uint32_t until_ms)
{
    esp_err_t err = ESP_FAIL;
    int status = 0;
    for (int again = 0; again < 2 || scan; again++) {
        if (stopped() || (scan && (int32_t)(until_ms - bridge_ms()) <= 0)) {
            return 0;
        }
        const bool fresh = !m->http;
        if (fresh) {
            const esp_http_client_config_t cfg = {
                .url = url, .user_agent = m->agent, .event_handler = on_http, .user_data = m, .timeout_ms = ANSWER_MS,
                .max_redirection_count = 5, .buffer_size = LINE_BYTES, .buffer_size_tx = LINE_BYTES,
                .crt_bundle_attach = esp_crt_bundle_attach,
            };
            m->http = esp_http_client_init(&cfg);
            if (!m->http) {
                ESP_LOGW(TAG, "%s: no memory for a connection", step);
                return 0;
            }
        } else {
            esp_http_client_set_url(m->http, url);
        }
        esp_http_client_set_method(m->http, method);
        esp_http_client_set_timeout_ms(m->http, ANSWER_MS);
        if (method == HTTP_METHOD_POST) {
            // As its app does; all it is asked is in the URL.
            const size_t n = strlen(m->user) + 2 * strlen(m->token) + 200;
            char *cookie = room(n);
            if (!cookie) {
                return 0;
            }
            snprintf(cookie, n, "userId=%s; yetAnotherServiceToken=%s; serviceToken=%s; locale=en_GB; timezone=GMT+00:00; "
                     "is_daylight=0; dst_offset=0; channel=MI_APP_STORE", m->user, m->token, m->token);
            esp_http_client_set_header(m->http, "Cookie", cookie);
            esp_http_client_set_header(m->http, "Accept-Encoding", "identity");
            esp_http_client_set_header(m->http, "Content-Type", "application/x-www-form-urlencoded");
            esp_http_client_set_header(m->http, "x-xiaomi-protocal-flag-cli", "PROTOCAL-HTTP2");
            esp_http_client_set_header(m->http, "MIOT-ENCRYPT-ALGORITHM", "ENCRYPT-RC4");
            wipe(&cookie);
        }
        err = scan ? esp_http_client_open(m->http, 0) : esp_http_client_perform(m->http);
        if (scan && err == ESP_OK) {
            // Nothing comes until it is scanned.
            esp_http_client_set_timeout_ms(m->http, SCAN_MS);
            int64_t n;
            do {
                n = esp_http_client_fetch_headers(m->http);
            } while (n == -ESP_ERR_HTTP_EAGAIN && !stopped() && (int32_t)(until_ms - bridge_ms()) > 0);
            err = n < 0 ? ESP_FAIL : ESP_OK;
            esp_http_client_set_timeout_ms(m->http, ANSWER_MS);
            char part[256]; // on_http() has it already
            while (err == ESP_OK && esp_http_client_read(m->http, part, sizeof(part)) > 0) {
            }
            explicit_bzero(part, sizeof(part));
        }
        status = esp_http_client_get_status_code(m->http);
        if (scan ? err == ESP_OK && status == 200 : err == ESP_OK || status >= 400) {
            break;
        }
        hang_up(m);
        if (scan) {
            status = 0;
            vTaskDelay(pdMS_TO_TICKS(SCAN_MS));
        } else if (fresh) {
            break; // not just a connection that had grown old
        }
    }
    if (m->full) {
        ESP_LOGW(TAG, "%s: the answer is too long", step);
        return 0;
    }
    if (status != 200) {
        ESP_LOGW(TAG, "%s: HTTP %d, %s", step, status, esp_err_to_name(err));
    }
    return status > 0 ? status : 0;
}

static const char *text_of(const cJSON *o, const char *key)
{
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(j) ? j->valuestring : "";
}

// A number, however it is written.
static bool number_of(char out[24], const cJSON *o, const char *key)
{
    const cJSON *j = cJSON_GetObjectItemCaseSensitive(o, key);
    if (cJSON_IsNumber(j)) {
        snprintf(out, 24, "%.0f", j->valuedouble);
    } else {
        snprintf(out, 24, "%s", cJSON_IsString(j) ? j->valuestring : "");
    }
    return out[0] && strspn(out, "0123456789") == strlen(out);
}

static cJSON *parsed(mi_t *m, const char *step)
{
    static const char START[] = "&&&START&&&";
    const char *text = m->body ? m->body : "";
    cJSON *o = cJSON_Parse(strncmp(text, START, sizeof(START) - 1) ? text : text + sizeof(START) - 1);
    if (!o) {
        ESP_LOGW(TAG, "%s: %u bytes that aren't JSON", step, (unsigned)m->len);
    }
    body_empty(m);
    return o;
}

// It said something else than was expected: what it is called tells enough.
static void unexpected(const char *step, const cJSON *o)
{
    char names[160] = "";
    const cJSON *j;
    cJSON_ArrayForEach(j, o)
    {
        const size_t n = strlen(names);
        snprintf(names + n, sizeof(names) - n, " %s", j->string ? j->string : "?");
    }
    const cJSON *code = cJSON_GetObjectItemCaseSensitive(o, "code");
    ESP_LOGW(TAG, "%s: unexpected answer, code %d, with%s", step, cJSON_IsNumber(code) ? code->valueint : 0, names);
}

// "result" of the answer, still in what is to be freed (all).
static const cJSON *ask(mi_t *m, const char *step, const char *region, const char *path, const char *json, cJSON **all)
{
    uint8_t nonce[MI_NONCE], key[32], random[8];
    *all = NULL;
    esp_fill_random(random, sizeof(random));
    mi_nonce(nonce, random, (uint32_t)(time(NULL) / 60));
    char *query = mi_query(key, m->secret, path, json, nonce);
    char *in = room(strlen(path) + 6);
    char *url = NULL;
    if (query && in) {
        snprintf(in, strlen(path) + 6, "/app%s?", path);
        url = url_of(!strcmp(region, "cn") ? "" : region, "api.io.mi.com", in, query);
    }
    const int status = url ? call(m, step, url, HTTP_METHOD_POST, false, 0) : 0;
    wipe(&query);
    wipe(&url);
    free(in);
    if (status == 401 || status == 403) {
        m->refused = true;
    }
    if (status == 200 && mi_answer(m->body ? m->body : (char[]){0}, key)) {
        *all = parsed(m, step);
    } else if (status == 200) {
        ESP_LOGW(TAG, "%s: %u bytes that can't be decrypted", step, (unsigned)m->len);
    }
    body_empty(m);
    explicit_bzero(key, sizeof(key));
    const cJSON *result = cJSON_GetObjectItemCaseSensitive(*all, "result");
    if (cJSON_IsObject(result)) {
        m->answers++;
        return result;
    }
    if (*all) {
        unexpected(step, *all);
    }
    return NULL;
}

// ---- Step by step -----------------------------------------------------------------------

static const char *get_code(mi_t *m, uint32_t *until_ms)
{
    char query[320];
    snprintf(query, sizeof(query), "?_qrsize=480&qs=%%253Fsid%%253Dxiaomiio%%2526_json%%253Dtrue"
             "&callback=https%%3A%%2F%%2Fsts.api.io.mi.com%%2Fsts&_hasLogo=false&sid=xiaomiio&serviceParam=&_locale=%s&_dc=%lld000",
             s.locale, (long long)time(NULL));
    char *url = url_of("", "account.xiaomi.com", "/longPolling/loginUrl", query);
    const int status = url ? call(m, "code", url, HTTP_METHOD_GET, false, 0) : 0;
    free(url);
    hang_up(m);
    if (!status) {
        return "offline";
    }
    cJSON *o = parsed(m, "code");
    const char *qr = text_of(o, "qr"), *link = text_of(o, "loginUrl"), *lp = text_of(o, "lp");
    const cJSON *time = cJSON_GetObjectItemCaseSensitive(o, "timeout");
    const char *why = NULL;
    if (!ours(qr) || !ours(link) || !ours(lp)) {
        unexpected("code", o);
        why = "changed";
    } else {
        const int seconds = cJSON_IsNumber(time) && time->valueint > 0 && time->valueint < 600 ? time->valueint : 300;
        m->lp = strdup(lp);
        bridge_lock();
        s.qr = strdup(qr);
        s.link = strdup(link);
        *until_ms = s.until_ms = bridge_ms() + (uint32_t)seconds * 1000;
        s.state = MI_WAIT;
        why = m->lp && s.qr && s.link ? NULL : "memory";
        bridge_unlock();
    }
    wipe_json(o);
    return why;
}

static const char *get_token(mi_t *m, uint32_t until_ms)
{
    int status = call(m, "scan", m->lp, HTTP_METHOD_GET, true, until_ms);
    hang_up(m);
    bridge_lock();
    wipe(&s.qr);
    wipe(&s.link);
    if (status && !s.stop) {
        s.state = MI_FETCH;
    }
    bridge_unlock();
    if (!status) {
        return "expired";
    }
    cJSON *o = parsed(m, "scan");
    snprintf(m->secret, sizeof(m->secret), "%s", text_of(o, "ssecurity"));
    const bool known = number_of(m->user, o, "userId") && m->secret[0] && ours(text_of(o, "location"));
    if (known) {
        m->location = strdup(text_of(o, "location"));
    } else {
        unexpected("scan", o);
    }
    wipe_json(o);
    if (!known || !m->location) {
        return "changed";
    }
    ESP_LOGI(TAG, "Signed in");
    status = call(m, "token", m->location, HTTP_METHOD_GET, false, 0);
    hang_up(m);
    body_empty(m);
    if (!m->token[0]) {
        ESP_LOGW(TAG, "token: none came, HTTP %d", status);
        return status ? "changed" : "offline";
    }
    return NULL;
}

static void home(mi_t *m, const cJSON *o, const char *id, const char *owner)
{
    char(*h)[24] = m->homes[m->n_homes];
    if (m->n_homes < HOMES_MAX && number_of(h[0], o, id)) {
        if (!owner) {
            snprintf(h[1], sizeof(h[1]), "%s", m->user);
        } else if (!number_of(h[1], o, owner)) {
            return;
        }
        m->n_homes++;
    }
}

static bool mac_from(uint8_t mac[6], const char *text)
{
    unsigned v[6];
    if (strlen(text) != 17 || sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5]) != 6) {
        return false;
    }
    for (int i = 0; i < 6; i++) {
        mac[i] = (uint8_t)v[i];
    }
    return true;
}

static void device(mi_t *m, const char *region, const cJSON *d)
{
    const char *did = text_of(d, "did");
    uint8_t mac[6], key[BLE_KEY];
    char json[96];
    if (strncmp(did, "blt.", 4) || strlen(did) > 48 || strcspn(did, "\"\\") != strlen(did) || !mac_from(mac, text_of(d, "mac"))) {
        return; // on Wi-Fi, or part of another one
    }
    snprintf(json, sizeof(json), "{\"did\":\"%s\",\"pdid\":1}", did);
    cJSON *all;
    const cJSON *r = ask(m, "key", region, "/v2/device/blt_get_beaconkey", json, &all);
    if (r && ble_key_parse(key, text_of(r, "beaconkey"))) {
        bridge_lock();
        if (!s.stop && keys_offer(mac, key, text_of(d, "name"))) {
            s.found++;
            sensors_unlock(mac);
        }
        bridge_unlock();
    }
    explicit_bzero(key, sizeof(key));
    wipe_json(all);
}

static void region(mi_t *m, const char *name)
{
    cJSON *all;
    const cJSON *j, *r = ask(m, "homes", name, "/v2/homeroom/gethome",
                             "{\"fg\":true,\"fetch_share\":true,\"fetch_share_dev\":true,\"limit\":300,\"app_ver\":7}", &all);
    m->n_homes = 0;
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(r, "homelist"))
    {
        home(m, j, "id", NULL);
    }
    cJSON_Delete(all);
    if (!r) {
        return;
    }
    r = ask(m, "shared", name, "/v2/user/get_device_cnt", "{\"fetch_own\":true,\"fetch_share\":true}", &all);
    cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(r, "share"), "share_family"))
    {
        home(m, j, "home_id", "home_owner");
    }
    cJSON_Delete(all);
    int n = 0;
    for (int i = 0; i < m->n_homes && !stopped(); i++) {
        char json[160];
        snprintf(json, sizeof(json), "{\"home_owner\":%s,\"home_id\":%s,\"limit\":200,\"get_split_device\":true,\"support_smart_home\":true}",
                 m->homes[i][1], m->homes[i][0]);
        r = ask(m, "devices", name, "/v2/home/home_device_list", json, &all);
        cJSON_ArrayForEach(j, cJSON_GetObjectItemCaseSensitive(r, "device_info"))
        {
            n++;
            if (!stopped()) {
                device(m, name, j);
            }
        }
        cJSON_Delete(all);
    }
    ESP_LOGI(TAG, "Region %s: %d homes, %d devices", name, m->n_homes, n);
}

static void mi_task(void *arg)
{
    mi_t *m = arg;
    uint32_t until_ms = 0;
    // It would say where it is sent on to.
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_NONE);
    const char *why = get_code(m, &until_ms);
    why = why ? why : get_token(m, until_ms);
    for (int i = 0; i < N_REGIONS && !why && !stopped(); i++) {
        bridge_lock();
        s.region = i + 1;
        bridge_unlock();
        region(m, REGIONS[i]);
        hang_up(m);
    }
    if (!why && !m->answers) {
        why = m->refused ? "refused" : "changed";
    }
    hang_up(m);
    esp_log_level_set("HTTP_CLIENT", ESP_LOG_INFO);
    body_empty(m);
    free(m->body);
    wipe(&m->lp);
    wipe(&m->location);
    explicit_bzero(m, sizeof(*m));
    free(m);
    bridge_lock();
    s.running = false;
    s.state = s.stop ? MI_OFF : why ? MI_FAILED : MI_DONE;
    s.error = s.stop ? NULL : why;
    wipe(&s.qr);
    wipe(&s.link);
    if (s.stop) {
        keys_forget();
    } else if (why) {
        ESP_LOGW(TAG, "No keys: %s", why);
    } else {
        ESP_LOGI(TAG, "%d keys of Bluetooth sensors", s.found);
    }
    bridge_unlock();
    ESP_LOGI(TAG, "%u bytes of the stack never used, %u of internal memory free at the lowest", (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    vTaskDelete(NULL);
}

// ---- For the page --------------------------------------------------------------------------

const char *nb_bridge_mi_start(const cJSON *body)
{
    const char *view = text_of(body, "view"), *locale = text_of(body, "locale");
    if (strlen(view) < 16 || strlen(view) > 32 || strlen(locale) < 2 || strlen(locale) > 7 ||
        strspn(locale, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_") != strlen(locale)) {
        return "bad_request";
    }
    if (time(NULL) < 1700000000) {
        return "no_clock"; // certificates can't be checked, nor a request be signed
    }
    bridge_lock();
    const char *why = !sensors_listening() ? "bluetooth_off" : s.running ? "busy" : NULL;
#if !CONFIG_NB_BOARD_EMULATOR
    if (!why && heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) < NEEDS_FREE) {
        why = "memory";
    }
#endif
    mi_t *m = why ? NULL : room(sizeof(*m));
    if (m) {
        // A name like its app's; other words are turned away.
        uint8_t r[31];
        esp_fill_random(r, sizeof(r));
        for (int i = 0; i < 31; i++) {
            m->agent[i + (i >= 18)] = (char)(i < 18 ? 'a' + r[i] % 26 : 'A' + r[i] % 5);
        }
        m->agent[18] = '-';
        strcat(m->agent, " APP/com.xiaomi.mihome APPV/10.5.201");
        snprintf(s.view, sizeof(s.view), "%s", view);
        snprintf(s.locale, sizeof(s.locale), "%s", locale);
#if CONFIG_NB_BOARD_EMULATOR
        snprintf(s.cloud, sizeof(s.cloud), "%s", text_of(body, "cloud"));
#endif
        s.state = MI_START;
        s.stop = false;
        s.running = true;
        s.region = s.found = 0;
        s.error = NULL;
        if (xTaskCreate(mi_task, "nb_xiaomi", 8192, m, 3, NULL) != pdPASS) {
            free(m);
            s.running = false;
            s.state = MI_OFF;
            why = "memory";
        }
    } else if (!why) {
        why = "memory";
    }
    bridge_unlock();
    return why;
}

cJSON *nb_bridge_mi_json(const char *view)
{
    static const char *const STATES[] = {"off", "start", "wait", "fetch", "done", "failed"};
    cJSON *o = cJSON_CreateObject();
    bridge_lock();
    cJSON_AddStringToObject(o, "state", STATES[s.state]);
    if (s.state == MI_WAIT) {
        const int32_t left = (int32_t)(s.until_ms - bridge_ms()) / 1000;
        cJSON_AddNumberToObject(o, "left", left > 0 ? left : 0);
        // Whoever sees the code can also ask who scanned it, so nobody but the
        // page that started this gets it.
        if (s.qr && s.link && !strcmp(view, s.view)) {
            cJSON_AddStringToObject(o, "qr", s.qr);
            cJSON_AddStringToObject(o, "link", s.link);
        }
    }
    cJSON_AddNumberToObject(o, "region", s.region);
    cJSON_AddNumberToObject(o, "regions", N_REGIONS);
    cJSON_AddNumberToObject(o, "found", s.found);
    if (s.error) {
        cJSON_AddStringToObject(o, "error", s.error);
    }
    cJSON_AddItemToObject(o, "devices", keys_waiting());
    bridge_unlock();
    return o;
}

void mi_cloud_stop(void)
{
    if (s.running) {
        s.stop = true;
    }
}

void nb_bridge_mi_stop(void)
{
    bridge_lock();
    if (s.running) {
        s.stop = true;
    } else {
        s.state = MI_OFF;
        s.error = NULL;
        keys_forget();
    }
    bridge_unlock();
}

#endif // USE_BLUETOOTH_KEYS
