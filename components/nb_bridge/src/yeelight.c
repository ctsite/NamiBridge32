// SPDX-License-Identifier: GPL-3.0-or-later

#include "yeelight.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "cJSON.h"

const char YL_SEARCH[] = "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1982\r\nMAN: \"ssdp:discover\"\r\nST: wifi_bulb\r\n";
const char YL_ASK[] = "{\"id\":1,\"method\":\"get_prop\",\"params\":[\"power\"]}\r\n";

int yl_tell(char out[YL_LINES], const yl_want_t *w)
{
    int n = 0, len = 0;
    out[0] = 0;
    // On before the rest, which a lamp that is off refuses.
    if (w->on >= 0) {
        len += snprintf(out + len, YL_LINES - (size_t)len, "{\"id\":%d,\"method\":\"set_power\",\"params\":[\"%s\",\"smooth\",300]}\r\n", ++n,
                        w->on ? "on" : "off");
    }
    if (w->bright && w->on) {
        len += snprintf(out + len, YL_LINES - (size_t)len, "{\"id\":%d,\"method\":\"set_bright\",\"params\":[%u,\"smooth\",300]}\r\n", ++n, w->bright);
    }
    if (w->kelvin && w->on) {
        len += snprintf(out + len, YL_LINES - (size_t)len, "{\"id\":%d,\"method\":\"set_ct_abx\",\"params\":[%u,\"smooth\",300]}\r\n", ++n, w->kelvin);
    }
    return n;
}

int yl_answer(const char *text, int id, bool *on)
{
    // Whole lines only; what it says unasked has no id.
    for (const char *end; (end = strchr(text, '\n')); text = end + 1) {
        cJSON *o = cJSON_ParseWithLength(text, (size_t)(end - text));
        const cJSON *n = cJSON_GetObjectItemCaseSensitive(o, "id"), *r = cJSON_GetObjectItemCaseSensitive(o, "result");
        const cJSON *first = cJSON_GetArrayItem(r, 0);
        int is = 0;
        if (cJSON_IsNumber(n) && n->valueint == id) {
            is = cJSON_IsString(first) ? 1 : -1;
            if (is == 1 && on) {
                *on = !strcmp(first->valuestring, "on");
            }
        }
        cJSON_Delete(o);
        if (is) {
            return is;
        }
    }
    return 0;
}

// The value of a header, up to the end of its line.
static bool header(const char *text, const char *name, char *out, size_t size)
{
    const size_t len = strlen(name);
    for (const char *p = text; (p = strchr(p, '\n'));) {
        p++;
        if (!strncasecmp(p, name, len) && p[len] == ':') {
            p += len + 1;
            p += strspn(p, " ");
            size_t n = strcspn(p, "\r\n");
            if (n >= size) {
                return false;
            }
            memcpy(out, p, n);
            out[n] = 0;
            return true;
        }
    }
    return false;
}

bool yl_found(const char *text, yl_lamp_t *l)
{
    char v[24];
    memset(l, 0, sizeof(*l));
    if (strncmp(text, "HTTP/1.1 200", 12) || !header(text, "id", v, sizeof(v)) || strncasecmp(v, "0x", 2)) {
        return false;
    }
    const size_t n = strlen(v + 2);
    if (!n || n > 16 || strspn(v + 2, "0123456789abcdefABCDEF") != n) {
        return false;
    }
    // Sixteen digits, of which the first four are nothing.
    const unsigned long long id = strtoull(v + 2, NULL, 16) & 0xFFFFFFFFFFFFULL;
    if (!id) {
        return false;
    }
    snprintf(l->id, sizeof(l->id), "%012llx", id);
    header(text, "model", l->model, sizeof(l->model));
    l->on = header(text, "power", v, sizeof(v)) && !strcmp(v, "on");
    const int bright = header(text, "bright", v, sizeof(v)) ? atoi(v) : 0;
    l->bright = (uint8_t)(bright < 1 ? 1 : bright > 100 ? 100 : bright);
    const int kelvin = header(text, "ct", v, sizeof(v)) ? atoi(v) : 0;
    l->kelvin = (uint16_t)(kelvin < 0 || kelvin > 10000 ? 0 : kelvin);
    // The list of what it can do is longer than any value above.
    const char *can = strcasestr(text, "\nsupport:"), *end = can ? strchr(can + 1, '\n') : NULL, *p;
    l->dims = end && (p = strstr(can, "set_bright")) && p < end;
    l->warms = end && (p = strstr(can, "set_ct_abx")) && p < end;
    return true;
}

uint8_t yl_percent(int dimmer)
{
    const int p = (dimmer * 100 + 127) / 254;
    return (uint8_t)(p < 1 ? 1 : p > 100 ? 100 : p);
}

int yl_dimmer(int percent)
{
    return (percent * 254 + 50) / 100;
}

uint16_t yl_kelvin(int mired)
{
    const int k = mired > 0 ? (1000000 + mired / 2) / mired : YL_KELVIN_MAX;
    return (uint16_t)(k < YL_KELVIN_MIN ? YL_KELVIN_MIN : k > YL_KELVIN_MAX ? YL_KELVIN_MAX : k);
}

int yl_mired(int kelvin)
{
    return kelvin > 0 ? (1000000 + kelvin / 2) / kelvin : 0;
}
