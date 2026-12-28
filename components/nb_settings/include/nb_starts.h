// SPDX-License-Identifier: GPL-3.0-or-later
//
// How often this version started, and why. Counted at every start and kept in
// the system records; usage statistics report the counts and clear them
// (docs/usage-statistics.md). No ESP-IDF headers here, so test/host/ covers it.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NB_START_POWER = 0,     // the power connected again, or the reset button
    NB_START_PLANNED,       // asked for: from the page, for an update
    NB_START_ROLLBACK,      // an update went back to this version
    NB_START_LOW_VOLTAGE,
    NB_START_CRASH,
    NB_START_WATCHDOG,      // something hung
    NB_START_ZIGBEE,        // the bridge itself, since no Zigbee device was heard any more
    NB_START_OTHER,
    NB_START_CAUSES
} nb_start_cause_t;

#define NB_CRASH_AFTER_UNKNOWN UINT16_MAX
#define NB_CRASH_AT 8 // as text they still fit one value of the statistics

// Stored as it is. An image with another layout is another image, and starts to
// count from zero anyway.
typedef struct {
    uint32_t image;         // whose starts these are, 0 before the first
    uint16_t n[NB_START_CAUSES];
    uint16_t crash_after_h; // hours it had run at the last crash or hang
    // Where in this image that was, then the callers, up to a 0. Nothing but
    // addresses of its code.
    uint32_t crash_at[NB_CRASH_AT];
} nb_starts_t;

// "power", "planned", "rollback", "low_voltage", "crash", "watchdog", "zigbee", "other".
const char *nb_start_cause_name(nb_start_cause_t cause);

// Counts one start. image tells this firmware from any other: a crash says
// something about the image that crashed, so another one starts at zero.
// reason is what nb_sys_restart_reason() gives; ran_s how long the bridge had
// run when it crashed, below 0 when that isn't known; at where, or NULL.
void nb_starts_count(nb_starts_t *r, uint32_t image, const char *reason, int64_t ran_s, const uint32_t *at);

// Zero again, for the same image.
void nb_starts_clear(nb_starts_t *r);

// Where a crash happened, from the n addresses the panic handler left. A damaged
// stack can hold anything, somebody's data included, so only what in_code()
// knows as code is taken, and nothing behind the first address that isn't.
void nb_crash_where(uint32_t at[NB_CRASH_AT], const uint32_t *trace, int n, bool (*in_code)(uint32_t));

#ifdef __cplusplus
}
#endif
