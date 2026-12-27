// SPDX-License-Identifier: GPL-3.0-or-later
//
// 64 KB in PSRAM hold some 250 messages of a home. Without PSRAM it is 4 KB,
// a dozen: the rest of the memory is for the network.

#include "nb_mqtt_log.h"

#ifdef USE_MQTT_LOG

#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define ROOM_PSRAM (64 * 1024)
#define ROOM_INTERNAL (4 * 1024)
#define MAX_TOPIC 192
#define MAX_PAYLOAD 1020 // and the mark that says that more followed

static nb_ring_t ring;
static SemaphoreHandle_t lock;
static char line[MAX_PAYLOAD + 4]; // a payload that was cut; under the lock

void nb_mqtt_log_switch(bool on)
{
    if (!lock && !(lock = xSemaphoreCreateMutex())) {
        return;
    }
    if (on == (ring.buf != NULL)) {
        return;
    }
    // Asked first: a try that fails is told in the log as memory that ran out.
    size_t size = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) > ROOM_PSRAM ? ROOM_PSRAM : ROOM_INTERNAL;
    uint8_t *buf = on ? heap_caps_malloc(size, size == ROOM_PSRAM ? MALLOC_CAP_SPIRAM : MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) : NULL;
    xSemaphoreTake(lock, portMAX_DELAY);
    uint8_t *old = ring.buf;
    nb_ring_move(&ring, buf, size);
    xSemaphoreGive(lock);
    free(old);
}

bool nb_mqtt_log_on(void)
{
    return ring.buf != NULL;
}

void nb_mqtt_log(char what, bool retained, const char *topic, size_t topic_len, const char *payload, size_t len)
{
    // Whoever holds the lock copies a line or two. Should that ever take
    // long, the message goes its way without being noted.
    if (!ring.buf || xSemaphoreTake(lock, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;
    }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (len > MAX_PAYLOAD) {
        len = nb_utf8_cut(payload, len, MAX_PAYLOAD);
        memcpy(line, payload, len);
        memcpy(line + len, "\xE2\x80\xA6", 3); // …
        payload = line;
        len += 3;
    }
    nb_ring_add(&ring, retained ? (char)(what + 0x20) : what, (uint32_t)(esp_timer_get_time() / 1000000),
                tv.tv_sec > 1600000000 ? (uint32_t)tv.tv_sec : 0, topic, nb_utf8_cut(topic, topic_len, MAX_TOPIC), payload, len);
    xSemaphoreGive(lock);
}

bool nb_mqtt_log_next(uint32_t after, nb_log_line_t *l, char *text, size_t text_len)
{
    if (!ring.buf) {
        return false;
    }
    xSemaphoreTake(lock, portMAX_DELAY);
    bool found = nb_ring_next(&ring, after, l, text, text_len);
    xSemaphoreGive(lock);
    return found;
}

#endif // USE_MQTT_LOG
