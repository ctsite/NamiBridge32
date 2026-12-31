// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the devices of another network are called, as its coordinator tells it:
// plain C, for the host tests. nb_near.c asks and keeps it.
//
// Kept as text, in the file as in memory: "<extended PAN> <UTC> <host>" on the
// first line, then "<node> <name>" for each device, the name empty when it has none.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"

#define NEAR_DEVICES 250        // so many of a list, whatever they are
#define NEAR_HOST 72
#define NEAR_TEXT (NEAR_HOST + 48 + NEAR_DEVICES * (6 + 64 /* ZB_NAME_MAX */)) // never longer
#define NEAR_TRIES 3            // that fail, then nobody else in the home is asked by itself

typedef struct {
    uint8_t ext[8];
    int64_t utc;            // 0: the clock wasn't set
    char host[NEAR_HOST];
    int count, named;
} near_names_t;

// The list of ZbStatus1 as that text, to be freed; h->count and h->named are
// filled in. NULL: it is no such list, or there is no memory (*why says which).
char *near_names_text(const cJSON *answer, near_names_t *h, const char **why);
bool near_names_read(const char *text, near_names_t *h); // false: it isn't one
// The name of a device, "" when it has none. False: it isn't in the list.
bool near_names_find(const char *text, uint16_t node, char *out, size_t size);
// Whether an answer to ZbStatus2 is about the device with this address.
bool near_names_is(const cJSON *answer, const uint8_t ieee[8]);

// Who in the home has a web page: one question by mDNS, and whether a packet
// answers it.
size_t near_names_question(uint8_t *out, size_t size);
bool near_names_answers(const uint8_t *p, size_t len);

// Whether it is time to ask by itself while somebody looks.
typedef struct {
    bool have, locked, strange; // names; a password is needed; it hears one that isn't in the list
    uint32_t age_s;         // of the names
    int failed;             // times in a row
    uint32_t failed_s;      // ago
    bool known;             // where the coordinator is
} near_names_when_t;
bool near_names_due(const near_names_when_t *w);
