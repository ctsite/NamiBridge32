// SPDX-License-Identifier: GPL-3.0-or-later

#include "near_names.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zb_dev.h"

#define ID 0x4E42
_Static_assert(ZB_NAME_MAX == 64, "NEAR_TEXT goes by it");

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

// "0x1A02" and nothing else.
static bool node_of(const cJSON *j, uint16_t *node)
{
    const char *t = cJSON_IsString(j) ? j->valuestring : "";
    if (strncmp(t, "0x", 2) || strlen(t) != 6 || strspn(t + 2, "0123456789abcdefABCDEF") != 4) {
        return false;
    }
    *node = (uint16_t)strtoul(t + 2, NULL, 16);
    return true;
}

char *near_names_text(const cJSON *answer, near_names_t *h, const char **why)
{
    const cJSON *list = get(answer, "ZbStatus1"), *x;
    h->count = h->named = 0;
    *why = "not_tasmota";
    if (!cJSON_IsArray(list)) {
        return NULL;
    }
    size_t size = sizeof(h->host) + 48, n;
    int all = 0;
    cJSON_ArrayForEach(x, list)
    {
        const cJSON *name = get(x, "Name");
        size += 8 + (cJSON_IsString(name) ? strnlen(name->valuestring, ZB_NAME_MAX) : 0);
        if (++all == NEAR_DEVICES) {
            break;
        }
    }
    char *t = malloc(size), ext[20];
    *why = "memory";
    if (!t) {
        return NULL;
    }
    zb_ieee_text(ext, h->ext);
    n = (size_t)snprintf(t, size, "%s %lld %s\n", ext, (long long)h->utc, h->host);
    // As far as was counted above and no further: there is no room for more.
    cJSON_ArrayForEach(x, list)
    {
        const cJSON *name = get(x, "Name");
        uint16_t node;
        if (!all--) {
            break;
        }
        if (!node_of(get(x, "Device"), &node)) {
            continue;
        }
        const bool has = cJSON_IsString(name) && name->valuestring[0] && zb_name_valid(name->valuestring);
        n += (size_t)snprintf(t + n, size - n, "%04X %s\n", node, has ? name->valuestring : "");
        h->named += has;
        h->count++;
    }
    *why = NULL;
    return t;
}

bool near_names_read(const char *text, near_names_t *h)
{
    char ext[20];
    long long utc;
    memset(h, 0, sizeof(*h));
    const char *line = text ? strchr(text, '\n') : NULL;
    if (!line || line - text > (long)sizeof(h->host) + 40 || sscanf(text, "%16[0-9A-Fa-f] %lld %71[^\n ]", ext, &utc, h->host) != 3 || !zb_ieee_parse(h->ext, ext)) {
        memset(h, 0, sizeof(*h));
        return false;
    }
    h->utc = utc > 0 ? utc : 0;
    for (line++; *line; line++) {
        const char *end = strchr(line, '\n');
        if (!end || end - line < 5 || line[4] != ' ') {
            break;              // cut off: what is before it counts
        }
        h->count++;
        h->named += end - line > 5;
        line = end;
    }
    return true;
}

bool near_names_find(const char *text, uint16_t node, char *out, size_t size)
{
    char key[8];
    snprintf(key, sizeof(key), "\n%04X ", node);
    const char *at = text ? strstr(text, key) : NULL, *end = at ? strchr(at + 1, '\n') : NULL;
    if (size) {
        out[0] = 0;
    }
    if (!end) {
        return false;
    }
    const size_t len = (size_t)(end - at) - 6;
    if (len < size) {
        memcpy(out, at + 6, len);
        out[len] = 0;
    }
    return true;
}

bool near_names_is(const cJSON *answer, const uint8_t ieee[8])
{
    const cJSON *d = cJSON_GetArrayItem(get(answer, "ZbStatus2"), 0), *a = get(d, "IEEEAddr");
    uint8_t is[8];
    return cJSON_IsString(a) && zb_ieee_parse(is, a->valuestring) && !memcmp(is, ieee, 8);
}

size_t near_names_question(uint8_t *out, size_t size)
{
    static const uint8_t ASK[] = {ID >> 8, ID & 0xFF, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 5, '_', 'h', 't', 't', 'p', 4, '_', 't', 'c', 'p',
                                  5, 'l', 'o', 'c', 'a', 'l', 0, 0, 12 /* PTR */, 0, 1};
    if (size < sizeof(ASK)) {
        return 0;
    }
    memcpy(out, ASK, sizeof(ASK));
    return sizeof(ASK);
}

bool near_names_answers(const uint8_t *p, size_t len)
{
    return len > 12 && p[0] == ID >> 8 && p[1] == (ID & 0xFF) && p[2] & 0x80 && !(p[3] & 0x0F) && (p[6] || p[7]);
}

bool near_names_due(const near_names_when_t *w)
{
    if (w->locked) {
        return false;           // that takes somebody
    }
    // Where the coordinator isn't known the whole home is asked: again soon,
    // since it may have joined only just now, then only when somebody wants it.
    if (w->failed >= NEAR_TRIES ? !w->known || w->failed_s < 600 : w->failed && w->failed_s < 60) {
        return false;
    }
    return !w->have || w->age_s >= 3600 || (w->strange && w->age_s >= 600);
}
