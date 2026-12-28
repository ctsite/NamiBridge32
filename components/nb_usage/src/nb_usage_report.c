// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_usage_report.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- The report -------------------------------------------------------------

// As the relay has it (NAME and ADDRESS in relay/usage/worker.mjs).
static bool good_name(const char *s, size_t n)
{
    static const char MARKS[] = " ._+/()-";
    int hex = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = s[i], low = (char)(c | 0x20);
        const bool digit = c >= '0' && c <= '9';
        if (!digit && !(low >= 'a' && low <= 'z') && c != '_' && (!i || !c || !strchr(MARKS, c))) {
            return false;
        }
        hex = digit || (low >= 'a' && low <= 'f') ? hex + 1 : 0;
        if (hex >= 16) {
            return false;
        }
    }
    return n > 0 && n < USAGE_NAME_LEN;
}

void usage_name(const char *told, char out[USAGE_NAME_LEN])
{
    told += strspn(told, " ");
    size_t n = strlen(told);
    while (n && told[n - 1] == ' ') {
        n--;
    }
    if (!n) {
        strcpy(out, "unknown");
    } else if (good_name(told, n)) {
        memcpy(out, told, n);
        out[n] = 0;
    } else {
        strcpy(out, "other");
    }
}

void usage_add_device(usage_report_t *r, const char *via, const char *kind, const char *maker, const char *model)
{
    usage_model_t m = {.via = via, .kind = kind, .devices = 1};
    if (!strcmp(via, "zigbee")) {
        usage_name(maker, m.maker);
        usage_name(model, m.model);
    }
    r->devices++;
    for (int i = 0; i < r->n_models; i++) {
        usage_model_t *o = &r->models[i];
        if (!strcmp(o->via, via) && !strcmp(o->kind, kind) && !strcmp(o->maker, m.maker) && !strcmp(o->model, m.model)) {
            o->devices++;
            return;
        }
    }
    if (r->n_models < USAGE_MODELS_MAX) {
        r->models[r->n_models++] = m;
    }
}

// The length of a number of up to three digits, 0 when there is none.
static size_t number(const char *p)
{
    const size_t n = strspn(p, "0123456789");
    return n <= 3 ? n : 0;
}

void usage_version(const char *version, char out[USAGE_VERSION_LEN])
{
    static const char BETA[] = "-beta.";
    const char *p = version;
    for (int i = 0; i < 3; i++) {
        const size_t n = number(p);
        if (!n || (i < 2 && p[n] != '.')) {
            strcpy(out, "0.0.0");
            return;
        }
        p += n + (i < 2);
    }
    if (strncmp(p, BETA, sizeof(BETA) - 1) == 0 && number(p + sizeof(BETA) - 1)) {
        p += sizeof(BETA) - 1;
        p += number(p);
    }
    snprintf(out, USAGE_VERSION_LEN, "%.*s", (int)(p - version), version);
}

// The most devices first; nothing of the order they were added in.
static int by_devices(const void *a, const void *b)
{
    const usage_model_t *x = a, *y = b;
    int c = y->devices - x->devices;
    c = c ? c : strcmp(x->via, y->via);
    c = c ? c : strcmp(x->kind, y->kind);
    c = c ? c : strcmp(x->maker, y->maker);
    return c ? c : strcmp(x->model, y->model);
}

typedef struct {
    char *text;
    size_t len, size;
} out_t;

static __attribute__((format(printf, 2, 3))) void put(out_t *o, const char *format, ...)
{
    va_list v;
    va_start(v, format);
    const int n = vsnprintf(o->text + o->len, o->size - o->len, format, v);
    va_end(v);
    o->len += n > 0 && (size_t)n < o->size - o->len ? (size_t)n : 0;
}

static int64_t most(int64_t n, int64_t max)
{
    return n < 0 ? 0 : n < max ? n : max;
}

static const char *yes(bool b)
{
    return b ? "true" : "false";
}

// "EmberZNet 9.1.2.0", "Z-Stack 20250321"; not what somebody's own firmware
// might be called.
static bool known_radio(const char *s)
{
    static const char *const NAMES[] = {"EmberZNet ", "EZSP ", "Z-Stack ", "ZNP "};
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        const size_t n = strlen(NAMES[i]);
        if (!strncmp(s, NAMES[i], n)) {
            const size_t len = strlen(s + n);
            return len && len <= 15 && s[n] != '.' && strspn(s + n, "0123456789.") == len;
        }
    }
    return false;
}

// How long it runs, how often it restarted and why.
static void put_health(out_t *o, const usage_report_t *r)
{
    const nb_starts_t *n = &r->starts;
    put(o, ",\"uptime_h\":%d,\"restarts\":{", (int)most(r->uptime_s / 3600, USAGE_HOURS_MAX));
    for (int i = 0; i < NB_START_CAUSES; i++) {
        put(o, "%s\"%s\":%d", i ? "," : "", nb_start_cause_name(i), (int)most(n->n[i], USAGE_COUNT_MAX));
    }
    const bool crashed = n->n[NB_START_CRASH] || n->n[NB_START_WATCHDOG];
    if (crashed && n->crash_after_h != NB_CRASH_AFTER_UNKNOWN) {
        put(o, "},\"crash_after_h\":%d,\"crash_at\":", n->crash_after_h);
    } else {
        put(o, "},\"crash_after_h\":null,\"crash_at\":");
    }
    // Only the project's own builds can be looked up, so others don't tell.
    const bool where = crashed && r->official && n->crash_at[0];
    for (int i = 0; where && i < NB_CRASH_AT && n->crash_at[i]; i++) {
        put(o, "%s%08" PRIx32, i ? " " : "\"", n->crash_at[i]);
    }
    put(o, where ? "\"" : "null");
}

char *usage_report_text(usage_report_t *r, usage_kind_t kind)
{
    static const char *const KINDS[] = {"daily", "first", "daily", "update"};
    qsort(r->models, (size_t)r->n_models, sizeof(r->models[0]), by_devices);
    out_t o = {.size = USAGE_BODY_MAX};
    o.text = malloc(o.size);
    if (!o.text) {
        return NULL;
    }
    // Nothing in it needs escaping: names are usage_name()'s, all else is ours.
    put(&o, "{\"schema\":%d,\"report\":\"%s\"", USAGE_SCHEMA, KINDS[kind]);
    if (kind == USAGE_UPDATE) {
        put(&o, ",\"updated_from\":\"%s\"", r->updated_from);
    }
    if (r->id[0]) {
        put(&o, ",\"id\":\"%s\"", r->id);
    } else {
        put(&o, ",\"id\":null");
    }
    put(&o, ",\"firmware\":\"%s\",\"official\":%s,\"board\":\"%s\",\"channel\":\"%s\",\"layout\":\"%s\",\"psram\":%s", r->firmware,
        yes(r->official), r->board, r->channel, r->layout, yes(r->psram));
    put(&o, ",\"network\":\"%s\",\"zigbee\":\"%s\"", r->network, r->zigbee);
    if (known_radio(r->radio)) {
        put(&o, ",\"radio\":\"%s\"", r->radio);
    } else {
        put(&o, ",\"radio\":null");
    }
    put(&o, ",\"bluetooth\":%s,\"mqtt\":%s", yes(r->bluetooth), yes(r->mqtt));
    put_health(&o, r);
    put(&o, ",\"triggers\":%d,\"links\":%d,\"zigbee_groups\":%d,\"circuits\":%d,\"devices\":%d,\"models\":[", (int)most(r->triggers, USAGE_COUNT_MAX),
        (int)most(r->links, USAGE_COUNT_MAX), (int)most(r->groups, USAGE_COUNT_MAX), (int)most(r->circuits, USAGE_COUNT_MAX),
        (int)most(r->devices, USAGE_COUNT_MAX));
    for (int i = 0; i < r->n_models; i++) {
        const usage_model_t *m = &r->models[i];
        put(&o, "%s{\"via\":\"%s\",\"kind\":\"%s\"", i ? "," : "", m->via, m->kind);
        if (m->maker[0]) {
            put(&o, ",\"maker\":\"%s\",\"model\":\"%s\"", m->maker, m->model);
        } else {
            put(&o, ",\"maker\":null,\"model\":null");
        }
        put(&o, ",\"devices\":%d}", m->devices);
    }
    put(&o, "]}");
    char *fit = realloc(o.text, o.len + 1);
    return fit ? fit : o.text;
}

// The form Analytics' own documentation gives a client ID: two positive 31-bit
// numbers.
void usage_make_id(uint32_t a, uint32_t b, char out[USAGE_ID_LEN])
{
    snprintf(out, USAGE_ID_LEN, "%u.%u", (unsigned)(a % 2147483647u + 1), (unsigned)(b % 2147483647u + 1));
}

// ---- When --------------------------------------------------------------------

// Days change at midnight in UTC+8, wherever the bridge is: that is the
// Analytics property's time zone, so every bridge counts once in each of its
// days.
#define DAY_S 86400
#define DAY_SHIFT_S (8 * 3600)
// How long to wait for the clock before reporting without it.
#define NO_CLOCK_S 3600

int64_t usage_day(int64_t now, int64_t uptime_s)
{
    return now > 0 ? (now + DAY_SHIFT_S) / DAY_S : -1 - uptime_s / DAY_S;
}

usage_kind_t usage_due(const usage_when_t *w)
{
    if (!w->share || !w->ready || w->refused || w->failures >= USAGE_MAX_FAILURES) {
        return USAGE_NONE;
    }
    if (!w->sent_version[0]) {
        return USAGE_FIRST;
    }
    if (strcmp(w->sent_version, w->version) != 0) {
        return USAGE_UPDATE;
    }
    const int64_t since = w->sent_uptime_s < 0 ? -1 : w->uptime_s - w->sent_uptime_s;
    if (w->now <= 0) {
        return w->uptime_s >= NO_CLOCK_S && (since < 0 || since >= DAY_S) ? USAGE_DAILY : USAGE_NONE;
    }
    // A report sent before the clock was set has only its uptime.
    const int64_t sent = since < 0 ? w->sent_at : w->now - since;
    return usage_day(w->now, 0) != usage_day(sent > 0 ? sent : 1, 0) ? USAGE_DAILY : USAGE_NONE;
}

usage_result_t usage_result(int status)
{
    if (status >= 200 && status < 300) {
        return USAGE_SENT;
    }
    // 429 is about the moment, not about the report.
    return status >= 400 && status < 500 && status != 429 ? USAGE_REFUSED : USAGE_FAILED;
}

void usage_host(const char *url, char *out, size_t len)
{
    const char *h = strstr(url, "://");
    h = h ? h + 3 : "";
    snprintf(out, len, "%.*s", (int)strcspn(h, "/:?"), h);
}

bool usage_covers(const char *agreed, const char *url)
{
    const char *h = strstr(url, "://");
    if (!agreed[0] || !h) {
        return false;
    }
    const size_t len = strcspn(h + 3, "/:?");
    return strlen(agreed) == len && strncasecmp(agreed, h + 3, len) == 0;
}
