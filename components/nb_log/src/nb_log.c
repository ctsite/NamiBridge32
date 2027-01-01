// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every line of ESP-IDF's log ("I (1234) tag: message"), kept in a ring
// (nb_ring.c).
//
// The buffer is 64 KB in PSRAM, and 16 KB of internal RAM without it: a
// classic ESP32 without PSRAM needs the rest for Wi-Fi and the sample stream.

#include "nb_log.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define BUF_PSRAM (64 * 1024)
#define BUF_INTERNAL (16 * 1024)
#define MAX_TAG 15
#define MAX_MSG 300
#define LINE_BUF 384

static nb_ring_t s_ring;
static SemaphoreHandle_t s_lock;
static vprintf_like_t s_prev_vprintf;
static TaskHandle_t s_writer; // task currently inside the hook (re-entry guard)
static char s_line[LINE_BUF];
// The Wi-Fi library prints "I (1234) wifi:" and its message in two calls:
// a piece without a newline waits here for the rest from the same task.
static size_t s_part;
static TaskHandle_t s_part_task;

// What the libraries say over and over, or warn of what is so on purpose: it
// would push out what somebody looks for. The serial line has it still.
static const char *const DULL[] = {
    "FT-PSK present but FT disabled", "Password length matches WPA2", "<ba-", "skip_common_name",
    "esp_bt_controller_rom_mem_release already", "Failed to persist local IRK",
    // What the Wi-Fi driver is made of, at every start.
    "Init static ", "Init dynamic ", "Init management ", "Init data ", "config NVS flash", "config nano ",
    "wifi driver task", "wifi firmware ", "wifi certification ",
    // Each time another border router tells of its Thread network.
    "Received RIO", "prefix ",
};

static bool dull(const char *msg, size_t len)
{
    for (size_t i = 0; i < sizeof(DULL) / sizeof(DULL[0]); i++) {
        const size_t n = strlen(DULL[i]);
        if (len >= n && !memcmp(msg, DULL[i], n)) {
            return true;
        }
    }
    return false;
}

static void store(char level, const char *tag, size_t tag_len, const char *msg, size_t msg_len)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    nb_ring_add(&s_ring, level, (uint32_t)(esp_timer_get_time() / 1000000), tv.tv_sec > 1600000000 ? (uint32_t)tv.tv_sec : 0,
                tag, nb_utf8_cut(tag, tag_len, MAX_TAG), msg, nb_utf8_cut(msg, msg_len, MAX_MSG));
}

// Parse "I (1234) tag: message\n". Anything else is kept as an info line
// with tag "-".
static void capture(const char *line)
{
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        n--;
    }
    if (n == 0) {
        return;
    }
    char level = 'I';
    const char *tag = "-";
    size_t tag_len = 1;
    const char *msg = line;
    size_t msg_len = n;
    if (n > 4 && (line[0] == 'I' || line[0] == 'W' || line[0] == 'E' || line[0] == 'D' || line[0] == 'V') &&
        line[1] == ' ' && line[2] == '(') {
        const char *p = memchr(line, ')', n);
        if (p && p + 2 < line + n && p[1] == ' ') {
            const char *t = p + 2;
            const char *colon = memchr(t, ':', (size_t)(line + n - t));
            if (colon && colon + 1 <= line + n) {
                level = (line[0] == 'W' || line[0] == 'E') ? line[0] : 'I';
                tag = t;
                tag_len = (size_t)(colon - t);
                msg = colon + 1;
                if (msg < line + n && *msg == ' ') {
                    msg++;
                }
                msg_len = (size_t)(line + n - msg);
            }
        }
    }
    if (!dull(msg, msg_len)) {
        store(level, tag, tag_len, msg, msg_len);
    }
}

static int hook_vprintf(const char *fmt, va_list args)
{
    va_list copy;
    va_copy(copy, args);
    int ret = s_prev_vprintf ? s_prev_vprintf(fmt, args) : vprintf(fmt, args);

    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    if (!s_ring.buf || s_writer == self || xPortInIsrContext()) {
        va_end(copy);
        return ret;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        va_end(copy);
        return ret;
    }
    s_writer = self;
    if (s_part && s_part_task != self) {
        // Another task's unfinished line: keep it as far as it got.
        capture(s_line);
        s_part = 0;
    }
    vsnprintf(s_line + s_part, sizeof(s_line) - s_part, fmt, copy);
    size_t n = s_part + strlen(s_line + s_part);
    if (n > 0 && s_line[n - 1] != '\n' && n < sizeof(s_line) - 1) {
        s_part = n;
        s_part_task = self;
    } else {
        capture(s_line);
        s_part = 0;
    }
    s_writer = NULL;
    xSemaphoreGive(s_lock);
    va_end(copy);
    return ret;
}

void nb_log_init(void)
{
    if (s_ring.buf) {
        return;
    }
    s_lock = xSemaphoreCreateMutex();
    nb_ring_move(&s_ring, malloc(BUF_INTERNAL), BUF_INTERNAL);
    if (!s_ring.buf) {
        ESP_LOGE("boot", "No memory for the log buffer");
        return;
    }
    s_prev_vprintf = esp_log_set_vprintf(hook_vprintf);
    // Numbers of the build, the same at every start.
    esp_log_level_set("wifi_init", ESP_LOG_WARN);
    esp_log_level_set("phy_init", ESP_LOG_WARN);
    esp_log_level_set("BTDM_INIT", ESP_LOG_WARN);
}

void nb_log_to_psram(void)
{
    uint8_t *more = s_ring.buf ? heap_caps_malloc(BUF_PSRAM, MALLOC_CAP_SPIRAM) : NULL;
    if (!more) {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint8_t *old = s_ring.buf;
    nb_ring_move(&s_ring, more, BUF_PSRAM);
    xSemaphoreGive(s_lock);
    free(old);
}

bool nb_log_next(uint32_t after, nb_log_line_t *line, char *text, size_t text_len)
{
    if (!s_ring.buf) {
        return false;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool found = nb_ring_next(&s_ring, after, line, text, text_len);
    xSemaphoreGive(s_lock);
    return found;
}

void nb_log_format_time(const nb_log_line_t *line, char out[9])
{
    if (line->epoch) {
        time_t t = (time_t)line->epoch;
        struct tm tm;
        localtime_r(&t, &tm);
        snprintf(out, 9, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    } else {
        uint32_t s = line->uptime_s;
        snprintf(out, 9, "%02u:%02u:%02u", (unsigned)((s / 3600) % 100), (unsigned)((s / 60) % 60),
                 (unsigned)(s % 60));
    }
}
