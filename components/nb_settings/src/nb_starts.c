// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_starts.h"

#include <stddef.h>
#include <string.h>

const char *nb_start_cause_name(nb_start_cause_t cause)
{
    static const char *const NAMES[NB_START_CAUSES] = {
        [NB_START_POWER] = "power",
        [NB_START_PLANNED] = "planned",
        [NB_START_ROLLBACK] = "rollback",
        [NB_START_LOW_VOLTAGE] = "low_voltage",
        [NB_START_CRASH] = "crash",
        [NB_START_WATCHDOG] = "watchdog",
        [NB_START_ZIGBEE] = "zigbee",
        [NB_START_OTHER] = "other",
    };
    return NAMES[cause];
}

static nb_start_cause_t cause_of(const char *reason)
{
    static const struct {
        const char *reason;
        nb_start_cause_t cause;
    } KNOWN[] = {
        {"power_on", NB_START_POWER},     {"reset_button", NB_START_POWER},
        {"restart", NB_START_PLANNED},    {"update", NB_START_PLANNED},
        {"move", NB_START_PLANNED},       {"wifi_needed", NB_START_PLANNED},
        {"no_network", NB_START_PLANNED}, {"rollback", NB_START_ROLLBACK},
        {"brownout", NB_START_LOW_VOLTAGE},
        {"crash", NB_START_CRASH},        {"watchdog", NB_START_WATCHDOG},
        {"zigbee_silent", NB_START_ZIGBEE},
    };
    for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
        if (strcmp(KNOWN[i].reason, reason) == 0) {
            return KNOWN[i].cause;
        }
    }
    return NB_START_OTHER;
}

void nb_starts_clear(nb_starts_t *r)
{
    memset(r->n, 0, sizeof(r->n));
    r->crash_after_h = NB_CRASH_AFTER_UNKNOWN;
    memset(r->crash_at, 0, sizeof(r->crash_at));
}

void nb_starts_count(nb_starts_t *r, uint32_t image, const char *reason, int64_t ran_s, const uint32_t *at)
{
    nb_start_cause_t cause = cause_of(reason);
    const uint32_t before = r->image;
    if (before != image) {
        nb_starts_clear(r);
        r->image = image;
        // An update that crashed during its self-test: the bootloader went back
        // to this image, and only the reason of the crash is left.
        if (before && (cause == NB_START_CRASH || cause == NB_START_WATCHDOG)) {
            cause = NB_START_ROLLBACK;
        }
    }
    if (r->n[cause] < UINT16_MAX) {
        r->n[cause]++;
    }
    if (cause == NB_START_CRASH || cause == NB_START_WATCHDOG) {
        const int64_t h = ran_s / 3600;
        r->crash_after_h = ran_s < 0 ? NB_CRASH_AFTER_UNKNOWN : h < NB_CRASH_AFTER_UNKNOWN ? (uint16_t)h : NB_CRASH_AFTER_UNKNOWN - 1;
        if (at) {
            memcpy(r->crash_at, at, sizeof(r->crash_at));
        } else {
            memset(r->crash_at, 0, sizeof(r->crash_at));
        }
    }
}

void nb_crash_where(uint32_t at[NB_CRASH_AT], const uint32_t *trace, int n, bool (*in_code)(uint32_t))
{
    memset(at, 0, NB_CRASH_AT * sizeof(at[0]));
    int k = 0;
    for (int i = 0; i < n && k < NB_CRASH_AT; i++) {
        if (in_code(trace[i])) {
            at[k++] = trace[i];
        } else if (i > 0) { // the first: a jump to nowhere, whose callers are good
            break;
        }
    }
}
