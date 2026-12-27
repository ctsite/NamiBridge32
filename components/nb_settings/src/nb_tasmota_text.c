// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_tasmota_text.h"

#define POOL 0x17
#define POOL_SIZE 699
#define SIZE_AT 2
#define PORT_AT 0xEFC

static int u16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static int ours(const uint8_t *settings, size_t len)
{
    return len == TAS_SETTINGS_SIZE && u16(settings + SIZE_AT) == TAS_SETTINGS_SIZE;
}

const char *tas_text(const uint8_t *settings, size_t len, int index)
{
    if (!ours(settings, len)) {
        return "";
    }
    const char *p = (const char *)settings + POOL, *end = p + POOL_SIZE;
    for (; index > 0; index--) {
        while (p < end && *p) {
            p++;
        }
        p++;
    }
    for (const char *q = p; q < end; q++) {
        if (!*q) {
            return p;
        }
    }
    return "";
}

int tas_mqtt_port(const uint8_t *settings, size_t len)
{
    return ours(settings, len) ? u16(settings + PORT_AT) : 0;
}
