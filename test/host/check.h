// SPDX-License-Identifier: GPL-3.0-or-later
//
// Counting checks for the host tests.

#pragma once

#include <stdio.h>
#include <string.h>

static int checks, failed;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failed++;                                                                                                  \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                          \
        }                                                                                                              \
    } while (0)

#define CHECK_STR(got, want) check_str(__FILE__, __LINE__, got, want)

static inline void check_str(const char *file, int line, const char *got, const char *want)
{
    checks++;
    if (!got || strcmp(got, want)) {
        failed++;
        printf("%s:%d:\n  got  %s\n  want %s\n", file, line, got ? got : "(null)", want);
    }
}

static inline int report(const char *name)
{
    printf("%s: %d checks, %d failed\n", name, checks, failed);
    return failed ? 1 : 0;
}
