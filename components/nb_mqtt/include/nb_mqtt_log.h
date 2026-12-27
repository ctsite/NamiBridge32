// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_mqtt_log: the messages that came and went while MQTT is on, for the
// page. They never go through the log itself: a home that talks a lot would
// push everything else out of it (USE_MQTT_LOG).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nb_features.h"
#include "nb_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

// What a line's level is: received or sent, small when it was retained.
#define NB_MQTT_CAME 'R'
#define NB_MQTT_WENT 'S'
// The longest text of a line: topic, payload and the ends of both.
#define NB_MQTT_LINE (192 + 1024 + 2)

#ifdef USE_MQTT_LOG
// Room for them, or none. By the task that owns the client.
void nb_mqtt_log_switch(bool on);
bool nb_mqtt_log_on(void);
// Any task: it takes no memory and hardly ever waits.
void nb_mqtt_log(char what, bool retained, const char *topic, size_t topic_len, const char *payload, size_t len);
// The oldest one with a seq above `after`; its strings are in `text`.
bool nb_mqtt_log_next(uint32_t after, nb_log_line_t *line, char *text, size_t text_len);
#else
static inline void nb_mqtt_log_switch(bool on) { (void)on; }
static inline bool nb_mqtt_log_on(void) { return false; }
static inline void nb_mqtt_log(char what, bool retained, const char *topic, size_t topic_len, const char *payload, size_t len)
{
    (void)what, (void)retained, (void)topic, (void)topic_len, (void)payload, (void)len;
}
static inline bool nb_mqtt_log_next(uint32_t after, nb_log_line_t *line, char *text, size_t text_len)
{
    (void)after, (void)line, (void)text, (void)text_len;
    return false;
}
#endif

#ifdef __cplusplus
}
#endif
