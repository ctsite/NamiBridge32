// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_log: the last 16 KB of log lines in RAM, or 64 KB in PSRAM, for the Logs page and bug
// reports. It hooks the ESP-IDF log output, so every ESP_LOGx line lands
// here as well as on the serial port. Lines are English; tags in use are
// listed in docs/http-api.md#bridge.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nb_ring.h"

#ifdef __cplusplus
extern "C" {
#endif

// Allocate the buffer and hook the ESP-IDF log output. Call as early as
// possible in app_main.
void nb_log_init(void);

// Once there is PSRAM: more room there, and the 16 KB back.
void nb_log_to_psram(void);

// The oldest line with a seq above `after`; its strings are in `text`.
bool nb_log_next(uint32_t after, nb_log_line_t *line, char *text, size_t text_len);

// "HH:MM:SS" in the bridge's time zone once the clock is set, else uptime.
void nb_log_format_time(const nb_log_line_t *line, char out[9]);

#ifdef __cplusplus
}
#endif
