// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the crash that caused this start left behind (nb_crash.c).

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define NB_CRASH_TRACE 12

typedef struct {
    uint32_t uptime_s;
    char task[16];                  // the one that ran on that core
    char why[80];                   // the exception, or the text of abort()
    uint32_t trace[NB_CRASH_TRACE]; // where it was, then the callers, up to a 0
} nb_crash_t;

// False when there was none. Once only.
bool nb_crash_take(nb_crash_t *out);
