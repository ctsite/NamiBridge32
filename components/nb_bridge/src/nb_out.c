// SPDX-License-Identifier: GPL-3.0-or-later
//
// Web calls and Yeelight lamps. Each may take seconds to answer or to fail,
// so they have a task of their own.

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"
#include "nb_bridge_i.h"
#include "yeelight.h"

#define LAMP_US (5 * 1000000) // no new try after that
#define WEB_US (15 * 1000000) // the rest of an answer isn't waited for

static const char *TAG = "out";

typedef struct {
    bool yeelight, any_cert;
    uint8_t bright;
    char *to, *what;
} item_t;

static QueueHandle_t s_q;

// The part of a URL that may be shown: tokens are in the rest.
static int host_len(const char *url)
{
    const char *h = strstr(url, "://");
    h = h ? h + 3 : url;
    return (int)(h - url + strcspn(h, "/?"));
}

// The time in the settings is for each read; an answer that never ends, as a
// camera's, would keep everything after it from being called.
static esp_err_t on_web(esp_http_client_event_t *e)
{
    int64_t *until = e->user_data;
    if (e->event_id == HTTP_EVENT_ON_DATA && *until && esp_timer_get_time() > *until) {
        *until = 0;
        esp_http_client_close(e->client);
    }
    return ESP_OK;
}

static void web(const item_t *it)
{
    int64_t until = esp_timer_get_time() + WEB_US;
    const esp_http_client_config_t cfg = {
        .url = it->to,
        .timeout_ms = 8000,
        .event_handler = on_web,
        .user_data = &until,
        .max_redirection_count = 4,
        .buffer_size = 1024,
        .buffer_size_tx = 1024,
        .crt_bundle_attach = it->any_cert ? NULL : esp_crt_bundle_attach,
        .skip_cert_common_name_check = it->any_cert,
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        return;
    }
    esp_err_t err = esp_http_client_perform(c);
    int n = host_len(it->to);
    if (err == ESP_OK || !until) { // enough was heard of it
        int status = esp_http_client_get_status_code(c);
        if (status >= 400) {
            ESP_LOGW(TAG, "%.*s answered %d", n, it->to, status);
        } else {
            ESP_LOGI(TAG, "Called %.*s: %d", n, it->to, status);
        }
    } else {
        ESP_LOGW(TAG, "Calling %.*s failed: %s", n, it->to, esp_err_to_name(err));
    }
    esp_http_client_cleanup(c);
}

#ifdef USE_YEELIGHT

static bool connect_within(int fd, const struct addrinfo *a, int seconds)
{
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    if (connect(fd, a->ai_addr, a->ai_addrlen) != 0 && errno != EINPROGRESS) {
        return false;
    }
    fd_set w;
    FD_ZERO(&w);
    FD_SET(fd, &w);
    struct timeval t = {.tv_sec = seconds};
    int e = 0;
    socklen_t len = sizeof(e);
    return select(fd + 1, NULL, &w, NULL, &t) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &len) == 0 && !e;
}

// Says it, and waits for its answer. The connection is closed after each: a
// lamp that has rested often misses what it is told first, and answers on the
// next one.
static int ask_lamp(const struct addrinfo *a, const yl_want_t *w, bool *is_on, int seconds)
{
    char text[YL_LINES];
    int lines = 1, is = 0;
    if (is_on) {
        strcpy(text, YL_ASK);
    } else {
        lines = yl_tell(text, w);
    }
    const int fd = socket(a->ai_family, a->ai_socktype, 0);
    if (fd >= 0 && connect_within(fd, a, seconds) && send(fd, text, strlen(text), 0) == (int)strlen(text)) {
        size_t n = 0;
        while (!is && n < sizeof(text) - 1) {
            fd_set r;
            FD_ZERO(&r);
            FD_SET(fd, &r);
            struct timeval t = {.tv_sec = 2};
            const int got = select(fd + 1, &r, NULL, NULL, &t) == 1 ? recv(fd, text + n, sizeof(text) - 1 - n, 0) : 0;
            if (got <= 0) {
                break;
            }
            n += (size_t)got;
            text[n] = 0;
            is = yl_answer(text, lines, is_on);
        }
    }
    if (fd >= 0) {
        close(fd);
    }
    return is;
}

static void yeelight(const item_t *it)
{
    yl_want_t w = {.on = strcmp(it->what, "off") != 0, .bright = it->bright};
    bool flip = !strcmp(it->what, "toggle"), on = false;
    const struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM};
    struct addrinfo *a = NULL;
    if (getaddrinfo(it->to, "55443", &hints, &a) != 0 || !a) {
        ESP_LOGW(TAG, "Yeelight %s: no such address", it->to);
        return;
    }
    int is = 0;
    // Not for long, since other calls wait behind it.
    const int64_t begun = esp_timer_get_time();
    for (int i = 0; i < 4 && is != 1 && esp_timer_get_time() - begun < LAMP_US; i++) {
        vTaskDelay(pdMS_TO_TICKS(i * 200));
        if (flip && ask_lamp(a, NULL, &on, i ? 2 : 1) == 1) {
            // Told how it is to be: "the other way" twice would be no change.
            flip = false;
            w = (yl_want_t){.on = !on};
        }
        is = flip ? 0 : ask_lamp(a, &w, NULL, i ? 2 : 1);
    }
    freeaddrinfo(a);
    if (is == 1) {
        ESP_LOGI(TAG, "Yeelight %s: %s", it->to, it->what);
    } else {
        ESP_LOGW(TAG, "Yeelight %s %s (is LAN control on?)", it->to, is ? "refuses it" : "doesn't answer");
    }
}

#else
static void yeelight(const item_t *it)
{
    ESP_LOGW(TAG, "This build has no Yeelight lamps: %s", it->to);
}
#endif

static void out_task(void *arg)
{
    (void)arg;
    item_t it;
    for (;;) {
        if (xQueueReceive(s_q, &it, portMAX_DELAY) == pdTRUE) {
            it.yeelight ? yeelight(&it) : web(&it);
            free(it.to);
            free(it.what);
        }
    }
}

static void put(bool lamp, const char *to, const char *what, bool any_cert, int bright)
{
    item_t it = {.yeelight = lamp, .any_cert = any_cert, .bright = (uint8_t)bright, .to = strdup(to), .what = strdup(what)};
    if (!it.to || !it.what || !s_q || xQueueSend(s_q, &it, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Too many calls at once; one was dropped");
        free(it.to);
        free(it.what);
    }
}

void out_web(const char *url, bool any_cert)
{
    put(false, url, "", any_cert, 0);
}

void out_yeelight(const char *host, const char *what, int bright)
{
    put(true, host, what, false, bright);
}

void out_start(void)
{
    s_q = xQueueCreate(12, sizeof(item_t));
    xTaskCreate(out_task, "nb_out", 6144, NULL, 4, NULL);
}
