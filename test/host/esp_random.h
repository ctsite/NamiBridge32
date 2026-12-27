// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of ESP-IDF's: the same numbers in every run.

#pragma once

#include <stdint.h>
#include <stdlib.h>

static inline uint32_t esp_random(void)
{
    return (uint32_t)rand();
}

static inline void esp_fill_random(void *p, size_t n)
{
    for (uint8_t *b = p; n--;) {
        *b++ = (uint8_t)rand();
    }
}
