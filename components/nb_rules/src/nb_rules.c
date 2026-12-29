// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_rules.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "nb_features.h"

#define RULES_MAX 64
#define WHEN_MAX 8
#define IF_MAX 8
#define DO_MAX 12
#define LINKS_MAX 32
#define MEMBERS_MAX 8
#define RUNS_MAX 16             // rules in the middle of a wait
#define TEXT_MAX 512
#define DEPTH_MAX 4             // of rules that set off rules

#define LOOP_COUNT 20           // runs within LOOP_MS that can't be meant
#define LOOP_MS 10000
#define LOOP_REST_MS 60000

// A device that was told something says so, and that may set off the next
// command. After so many, one after the other, nobody presses anything any
// more: they go round, at whatever speed the mesh has.
#define HOPS_MAX 12
#define ECHOES 48               // commands whose answers are looked out for
#define LATE_MS 20000           // how long an answer may take
#define TWICE_MS 2000           // and how long it may be said again

#define LINK_ECHO_MS 2000       // what a follower may take to do as told
#define LINK_TRIES 2
#define LINK_AGAIN 3            // and how often it is put right after that

#define MESSAGE_MS 350          // values within it are one message (ZB_MERGE_MS)

typedef enum { UNKNOWN, NO, YES } state_t;

typedef struct {
    const cJSON *j;             // in s.doc
    state_t is[WHEN_MAX];       // of value triggers
    double was[WHEN_MAX];       // for "changes"; NAN while unknown
    uint32_t count;
    int64_t last;
    uint32_t burst_ms, rest_ms; // since when
    uint8_t burst;
    bool loop;
    int alt;                    // what an alternating action did last
    uint32_t each_ms;           // the last report that counted by itself
#ifdef USE_TASMOTA_RULES
    uint32_t all_ms;            // the message that is coming in
    uint8_t all;                // which triggers it has met
#endif
} rule_t;

typedef struct {
    const char *dev;            // in s.doc
    uint8_t ep;
    int8_t want;                // -1 unknown, else what it is or was told to be
    int8_t sent;                // what it was told last
    bool told;                  // and hasn't confirmed
    bool lost;                  // it never did
    uint8_t tries, again;
    uint8_t owed[2];            // commands to be off, on, that weren't answered
    uint32_t told_ms;
} member_t;

typedef struct {
    const cJSON *j;
    member_t m[MEMBERS_MAX];
    uint8_t n;
    bool loop;
    uint32_t rest_ms;
} link_t;

typedef struct {
    char dev[17];               // "": free
    uint8_t ep, hops;
    int8_t v;                   // the state it was told, 2 the other one, -1 something else
    uint8_t owed;               // how many times without an answer yet
    uint32_t ms, seen_ms;       // told, answered
} echo_t;

typedef struct {
    rule_t *rule;               // NULL: free
    int at;                     // the action to go on with
    uint32_t due_ms;
    double amount;
    char text[40];              // the value that set it off
} run_t;

static struct {
    nb_rules_host_t h;
    cJSON *doc;
    rule_t *rule;               // as many as doc has; NULL: none
    int n_rules;
    link_t *link;
    int n_links;
    run_t run[RUNS_MAX];
    int depth;
    echo_t echo[ECHOES];
    uint8_t echo_at;
    uint8_t hops;               // commands that led to what happens now
    int minute;                 // of the local day, -1 while unknown
    int64_t minute_utc;
    bool started;               // the network was online once
} s;

// ---- Reading the document --------------------------------------------------------

static const cJSON *get(const cJSON *o, const char *key)
{
    return cJSON_GetObjectItemCaseSensitive(o, key);
}

static const char *str(const cJSON *o, const char *key)
{
    const cJSON *v = get(o, key);
    return cJSON_IsString(v) ? v->valuestring : "";
}

static double num(const cJSON *o, const char *key, double none)
{
    const cJSON *v = get(o, key);
    return cJSON_IsNumber(v) ? v->valuedouble : none;
}

// Devices, files and other tools may bring any number, and what doesn't fit an
// integer isn't defined in C.
static int64_t whole(double v)
{
    return v > -1e15 && v < 1e15 ? (int64_t)v : 0;
}

static bool is_on(const cJSON *o)
{
    return !cJSON_IsFalse(get(o, "on"));
}

// "07:30" to minutes, -1 when it isn't a time.
static int minutes(const char *t)
{
    if (strlen(t) != 5 || t[2] != ':' || strspn(t, "0123456789:") != 5) {
        return -1;
    }
    int h = (t[0] - '0') * 10 + t[1] - '0', m = (t[3] - '0') * 10 + t[4] - '0';
    return h < 24 && m < 60 ? h * 60 + m : -1;
}

static bool is_dev(const cJSON *o)
{
    const char *d = str(o, "dev");
    return strlen(d) == 16 && strspn(d, "0123456789ABCDEF") == 16;
}

static bool one_of(const char *what, const char *const *list)
{
    for (; *list; list++) {
        if (!strcmp(what, *list)) {
            return true;
        }
    }
    return false;
}

static bool days_ok(const cJSON *o)
{
    const cJSON *a = get(o, "days"), *d;
    cJSON_ArrayForEach(d, a)
    {
        if (!cJSON_IsNumber(d) || d->valuedouble < 1 || d->valuedouble > 7) {
            return false;
        }
    }
    return !a || cJSON_IsArray(a);
}

static bool value_ok(const cJSON *o, bool trigger)
{
    static const char *const OPS[] = {"=", "!=", "<", ">", NULL};
    const char *op = str(o, "op");
    const cJSON *v = get(o, "v");
    return is_dev(o) && *str(o, "attr") &&
           ((trigger && !strcmp(op, "changes")) ||
            (one_of(op, OPS) && (cJSON_IsNumber(v) || (cJSON_IsString(v) && op[0] != '<' && op[0] != '>'))));
}

static const char *check_when(const cJSON *o)
{
    const char *t = str(o, "t");
    if (!strcmp(t, "press")) {
        return is_dev(o) ? NULL : "device";
    }
    if (!strcmp(t, "value")) {
        return !is_dev(o) ? "device" : value_ok(o, true) ? NULL : "value";
    }
    if (!strcmp(t, "time")) {
        return minutes(str(o, "at")) >= 0 && days_ok(o) ? NULL : "time";
    }
    if (!strcmp(t, "sun")) {
        const char *at = str(o, "at");
        return (!strcmp(at, "sunrise") || !strcmp(at, "sunset")) && fabs(num(o, "offset", 0)) <= 180 && days_ok(o)
                   ? NULL : "time";
    }
    if (!strcmp(t, "event")) {
        return *str(o, "name") ? NULL : "name";
    }
    return strcmp(t, "start") ? "unknown_type" : NULL;
}

static const char *check_if(const cJSON *o)
{
    const char *c = str(o, "c");
    if (!strcmp(c, "value")) {
        return !is_dev(o) ? "device" : value_ok(o, false) ? NULL : "value";
    }
    if (!strcmp(c, "time")) {
        return minutes(str(o, "from")) >= 0 && minutes(str(o, "to")) >= 0 && days_ok(o) ? NULL : "time";
    }
    if (!strcmp(c, "night") || !strcmp(c, "day")) {
        return NULL;
    }
    return "unknown_type";
}

static const char *check_do(const cJSON *o)
{
    const char *a = str(o, "a");
    if (!strcmp(a, "set") || !strcmp(a, "group")) {
        double g = num(o, "group", -1);
        const cJSON *v = get(o, "v"), *x;
        if (a[0] == 's' ? !is_dev(o) : g < 0 || g > 65527) {
            return a[0] == 's' ? "device" : "group";
        }
        if (!*str(o, "cmd")) {
            return "command";
        }
        cJSON_ArrayForEach(x, v)
        {
            if (!cJSON_IsNumber(x) &&
                !(cJSON_IsString(x) && (!strcmp(x->valuestring, "$") || !strcmp(x->valuestring, "alt")))) {
                return "value";
            }
        }
        return (v && !cJSON_IsArray(v)) || cJSON_GetArraySize(v) > 3 ? "value" : NULL;
    }
    if (!strcmp(a, "web")) {
        const char *u = str(o, "url");
        return strlen(u) < TEXT_MAX && (!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) ? NULL : "url";
    }
    if (!strcmp(a, "mqtt")) {
        const char *t = str(o, "topic");
        return *t && strlen(t) < 128 && !strpbrk(t, "+#") && strlen(str(o, "payload")) < TEXT_MAX ? NULL : "topic";
    }
    if (!strcmp(a, "yeelight")) {
        static const char *const W[] = {"on", "off", "toggle", "$", NULL};
        const double b = num(o, "bright", 100);
        return b < 1 || b > 100 ? "value" : *str(o, "host") && one_of(str(o, "v"), W) ? NULL : "host";
    }
    if (!strcmp(a, "event")) {
        return *str(o, "name") ? NULL : "name";
    }
    if (!strcmp(a, "wait")) {
        double t = num(o, "s", 0);
        return t > 0 && t <= 86400 ? NULL : "time";
    }
    return "unknown_type";
}

static const char *check_list(const cJSON *rule, const char *key, int min, int max, const char *(*check)(const cJSON *),
                              char *where, size_t len, int index)
{
    const cJSON *a = get(rule, key), *o;
    int n = 0;
    cJSON_ArrayForEach(o, a)
    {
        const char *why = check(o);
        if (why) {
            snprintf(where, len, "rules/%d/%s/%d", index, key, n);
            return why;
        }
        n++;
    }
    if (n < min || n > max || (a && !cJSON_IsArray(a))) {
        snprintf(where, len, "rules/%d/%s", index, key);
        return n > max ? "too_many" : "empty";
    }
    return NULL;
}

static const char *check(const cJSON *doc, char *where, size_t len)
{
    const cJSON *rules = get(doc, "rules"), *links = get(doc, "links"), *r, *m;
    snprintf(where, len, "%s", "");
    if (!cJSON_IsObject(doc) || (rules && !cJSON_IsArray(rules)) || (links && !cJSON_IsArray(links))) {
        return "bad_document";
    }
    if (cJSON_GetArraySize(rules) > RULES_MAX || cJSON_GetArraySize(links) > LINKS_MAX) {
        return "too_many";
    }
    int i = 0;
    cJSON_ArrayForEach(r, rules)
    {
        const char *why;
        if (!*str(r, "id")) {
            snprintf(where, len, "rules/%d", i);
            return "id";
        }
        if ((why = check_list(r, "when", 1, WHEN_MAX, check_when, where, len, i)) ||
            (why = check_list(r, "if", 0, IF_MAX, check_if, where, len, i)) ||
            (why = check_list(r, "do", 1, DO_MAX, check_do, where, len, i))) {
            return why;
        }
        if (cJSON_IsTrue(get(r, "all"))) {
            snprintf(where, len, "rules/%d/when", i);
#ifdef USE_TASMOTA_RULES
            // All of one message, so all of one device.
            const cJSON *o, *first = get(r, "when")->child;
            cJSON_ArrayForEach(o, get(r, "when"))
            {
                if (!is_dev(o) || strcmp(str(o, "dev"), str(first, "dev"))) {
                    return "same_device";
                }
            }
#else
            return "not_supported";
#endif
        }
        i++;
    }
    i = 0;
    cJSON_ArrayForEach(r, links)
    {
        snprintf(where, len, "links/%d", i++);
        const cJSON *all = get(r, "members");
        int n = cJSON_GetArraySize(all);
        if (!*str(r, "id")) {
            return "id";
        }
        if (n < 2 || n > MEMBERS_MAX) {
            return n > MEMBERS_MAX ? "too_many" : "empty";
        }
        cJSON_ArrayForEach(m, all)
        {
            double ep = num(m, "ep", 0);
            if (!is_dev(m) || ep < 1 || ep > 240) {
                return "device";
            }
            // One switch in two links would tie them together unseen.
            const cJSON *r2, *m2;
            cJSON_ArrayForEach(r2, links)
            {
                cJSON_ArrayForEach(m2, get(r2, "members"))
                {
                    if (m2 != m && !strcmp(str(m, "dev"), str(m2, "dev")) && num(m2, "ep", 0) == ep) {
                        return "twice";
                    }
                }
            }
        }
    }
    const cJSON *place = get(doc, "place");
    if (place && (fabs(num(place, "lat", 999)) > 90 || fabs(num(place, "lon", 999)) > 180)) {
        snprintf(where, len, "place");
        return "place";
    }
    snprintf(where, len, "%s", "");
    return NULL;
}

// ---- Time ---------------------------------------------------------------------------

typedef struct {
    int minute;     // of the local day
    int day;        // 1 Monday … 7 Sunday
    int64_t utc;
    int32_t off;
} local_t;

static bool local(local_t *t)
{
    t->utc = s.h.utc ? s.h.utc(s.h.ctx) : 0;
    if (!t->utc) {
        return false;
    }
    t->off = s.h.utc_offset ? s.h.utc_offset(s.h.ctx) : 0;
    int64_t l = t->utc + t->off;
    t->minute = (int)(l % 86400 / 60);
    t->day = (int)((l / 86400 + 3) % 7) + 1; // 1970-01-01 was a Thursday
    return true;
}

static bool sun(const local_t *t, int *rise, int *set)
{
    const cJSON *p = get(s.doc, "place");
    return p && nb_sun(num(p, "lat", 0), num(p, "lon", 0), t->utc, t->off, rise, set);
}

bool nb_rules_sun(int *rise, int *set)
{
    local_t t;
    return local(&t) && sun(&t, rise, set);
}

static bool on_day(const cJSON *o, int day)
{
    const cJSON *a = get(o, "days"), *d;
    if (!a || !cJSON_GetArraySize(a)) {
        return true;
    }
    cJSON_ArrayForEach(d, a)
    {
        if ((int)d->valuedouble == day) {
            return true;
        }
    }
    return false;
}

// ---- Values --------------------------------------------------------------------------

static double as_number(const cJSON *v)
{
    char *end;
    if (cJSON_IsNumber(v)) {
        return v->valuedouble;
    }
    if (cJSON_IsBool(v)) {
        return cJSON_IsTrue(v);
    }
    if (cJSON_IsString(v) && *v->valuestring) {
        double d = strtod(v->valuestring, &end);
        return *end ? NAN : d;
    }
    return NAN;
}

static bool holds(const char *op, const cJSON *is, const cJSON *want)
{
    if (!is || cJSON_IsNull(is)) {
        return false;
    }
    if (cJSON_IsString(want)) {
        bool same = cJSON_IsString(is) && !strcmp(is->valuestring, want->valuestring);
        return op[0] == '!' ? !same : same;
    }
    double a = as_number(is), b = as_number(want);
    if (isnan(a)) {
        return op[0] == '!';
    }
    return op[0] == '=' ? a == b : op[0] == '!' ? a != b : op[0] == '<' ? a < b : a > b;
}

static double fingerprint(const cJSON *v)
{
    double d = as_number(v);
    if (isnan(d) && cJSON_IsString(v)) {
        uint32_t h = 2166136261u;
        for (const char *p = v->valuestring; *p; p++) {
            h = (h ^ (uint8_t)*p) * 16777619u;
        }
        d = 1e12 + h;
    }
    return d;
}

static const cJSON *known(const cJSON *o)
{
    return s.h.value ? s.h.value(s.h.ctx, str(o, "dev"), (uint8_t)whole(num(o, "ep", 0)), str(o, "attr")) : NULL;
}

const char *nb_rules_press(const char *attr, const cJSON *v, double *amount)
{
    static const struct {
        const char *attr;
        int value;              // -1: any
        const char *press;
        bool amount;
    } PRESS[] = {
        {"LidlPower", 0, "single", false},      {"LidlPower", 1, "double", false},
        {"LidlPower", 2, "hold", false},        {"DimmerStepUp", -1, "turn_up", true},
        {"DimmerStepDown", -1, "turn_down", true}, {"ColorTempStepUp", -1, "press_turn_up", true},
        {"ColorTempStepDown", -1, "press_turn_down", true}, {"DimmerMove", 0, "hold_up", false},
        {"DimmerMove", 1, "hold_down", false},  {"DimmerStop", -1, "release", false},
        {"DimmerUp", -1, "hold_up", false},     {"SceneRecall", -1, "scene", true},
    };
    *amount = -1;
    if (!strcmp(attr, "Click") && cJSON_IsString(v)) {
        return v->valuestring;
    }
    if (!strcmp(attr, "Power")) { // as a command: the caller knows
        double d = as_number(v);
        return d == 0 ? "off" : d == 1 ? "on" : d == 2 ? "toggle" : NULL;
    }
    double d = as_number(cJSON_IsArray(v) ? v->child : v);
    for (size_t i = 0; i < sizeof(PRESS) / sizeof(PRESS[0]); i++) {
        if (!strcmp(attr, PRESS[i].attr) && (PRESS[i].value < 0 || PRESS[i].value == whole(d))) {
            if (PRESS[i].amount && !isnan(d)) {
                *amount = d;
            }
            return PRESS[i].press;
        }
    }
    return NULL;
}

// ---- Actions ---------------------------------------------------------------------------

static void fire_event(const char *name, const char *value);

// {value} and {name} in a URL or a message, and {alt}, 1 and 0 in turn. In a
// URL they are escaped.
static void fill(char *out, size_t len, const char *in, run_t *r, bool url)
{
    size_t n = 0;
    while (*in && n + 4 < len) {
        const char *v = NULL;
        if (!strncmp(in, "{value}", 7)) {
            v = r->text;
            in += 7;
        } else if (!strncmp(in, "{name}", 6)) {
            v = str(r->rule->j, "name");
            in += 6;
#ifdef USE_TASMOTA_RULES
        } else if (!strncmp(in, "{alt}", 5)) {
            r->rule->alt = !r->rule->alt;
            v = r->rule->alt ? "1" : "0";
            in += 5;
#endif
        } else {
            out[n++] = *in++;
            continue;
        }
        for (; *v && n + 4 < len; v++) {
            if (url && !strchr("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.~", *v)) {
                n += (size_t)snprintf(out + n, len - n, "%%%02X", (uint8_t)*v);
            } else {
                out[n++] = *v;
            }
        }
    }
    out[n] = 0;
}

static bool awaited(const echo_t *e, uint32_t now)
{
    return e->dev[0] && now - e->ms < LATE_MS && (e->owed || now - e->seen_ms < TWICE_MS);
}

// A device is told something, after so many commands; to: as echo_t.v; sure: it
// answers also when it is like that already.
static void expect(const char *dev, uint8_t ep, int8_t to, uint8_t hops, bool sure)
{
    const uint32_t now = s.h.now_ms(s.h.ctx);
    echo_t *same = NULL;
    bool busy = false;
    for (int i = 0; i < ECHOES; i++) {
        echo_t *e = &s.echo[i];
        if (e->dev[0] && e->ep == ep && !strcmp(e->dev, dev)) {
            busy |= awaited(e, now) && e->owed;
            same = e->v == to ? e : same;
        }
    }
    // Told to be as it is, it has nothing to answer.
    const cJSON *is = !sure && to >= 0 && !busy && s.h.value ? s.h.value(s.h.ctx, dev, ep, "Power") : NULL;
    if (!(is && as_number(is) == to)) {
        uint8_t owed = 1;
        if (same && awaited(same, now)) {
            // Of several chains the longest counts, or they would hide each
            // other.
            hops = same->hops > hops ? same->hops : hops;
            owed += same->owed < 99 ? same->owed : 98;
        }
        if (!same) {
            same = &s.echo[s.echo_at];
            s.echo_at = (uint8_t)((s.echo_at + 1) % ECHOES);
        }
        *same = (echo_t){.ep = ep, .hops = hops, .v = to, .owed = owed, .ms = now};
        snprintf(same->dev, sizeof(same->dev), "%s", dev);
    }
}

// Every command goes this way, to know its answer when it comes.
static void command(const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n)
{
    if (dev) {
        expect(dev, ep, !strcmp(cmd, "Power") && n && v[0] <= 2 ? (int8_t)v[0] : -1, s.hops + 1, false);
    }
    s.h.command(s.h.ctx, dev, ep, group, cmd, v, n);
}

// How many commands led to what a device says now: 0 when somebody pressed
// it, or it says something else than it was told.
uint8_t nb_rules_answers(const char *dev, uint8_t ep, const cJSON *values)
{
    const double power = as_number(get(values, "Power"));
    const uint32_t now = s.h.now_ms(s.h.ctx);
    uint8_t hops = 0;
    for (int i = 0; i < ECHOES; i++) {
        echo_t *e = &s.echo[i];
        if (awaited(e, now) && (!e->ep || e->ep == ep) && (e->v < 0 || e->v == 2 || e->v == power) && !strcmp(e->dev, dev)) {
            hops = e->hops > hops ? e->hops : hops;
            if (e->owed) {
                e->owed--;
                e->seen_ms = now;
            }
        }
    }
    return hops;
}

static void act(const cJSON *o, run_t *r)
{
    const char *a = str(o, "a");
    char text[TEXT_MAX];
    if (!strcmp(a, "set") || !strcmp(a, "group")) {
        uint32_t v[3] = {0};
        int n = 0;
        const cJSON *x;
        cJSON_ArrayForEach(x, get(o, "v"))
        {
            if (n == 3) {
                break;
            }
            if (cJSON_IsNumber(x)) {
                v[n++] = (uint32_t)whole(x->valuedouble);
            } else if (x->valuestring[0] == '$') {
                if (r->amount < 0) {
                    return; // tried from the page: there is no value
                }
                v[n++] = (uint32_t)whole(r->amount);
            } else {
                r->rule->alt = !r->rule->alt;
                v[n++] = (uint32_t)r->rule->alt;
            }
        }
        bool group = a[0] == 'g';
        command(group ? NULL : str(o, "dev"), (uint8_t)whole(num(o, "ep", 0)), group ? (uint16_t)whole(num(o, "group", 0)) : 0,
                str(o, "cmd"), v, n);
    } else if (!strcmp(a, "web")) {
        fill(text, sizeof(text), str(o, "url"), r, true);
        s.h.web(s.h.ctx, text, cJSON_IsTrue(get(o, "any_cert")));
    } else if (!strcmp(a, "mqtt")) {
        fill(text, sizeof(text), str(o, "payload"), r, false);
        s.h.mqtt(s.h.ctx, str(o, "topic"), text, cJSON_IsTrue(get(o, "retain")));
    } else if (!strcmp(a, "yeelight")) {
        const char *v = str(o, "v");
        s.h.yeelight(s.h.ctx, str(o, "host"),
                     strcmp(v, "$") ? v : r->amount == 0 ? "off" : r->amount == 1 ? "on" : "toggle",
                     (int)num(o, "bright", 0));
    } else if (!strcmp(a, "event")) {
        // The page sends a number as one.
        if (cJSON_IsNumber(get(o, "v"))) {
            snprintf(text, sizeof(text), "%.14g", num(o, "v", 0));
        } else {
            fill(text, sizeof(text), str(o, "v"), r, false);
        }
        fire_event(str(o, "name"), text);
    }
}

// Carries on until the end or a wait.
static void go(run_t *r)
{
    const cJSON *list = get(r->rule->j, "do");
    const int n = cJSON_GetArraySize(list);
    while (r->at < n) {
        const cJSON *o = cJSON_GetArrayItem(list, r->at++);
        if (!strcmp(str(o, "a"), "wait")) {
            r->due_ms = s.h.now_ms(s.h.ctx) + (uint32_t)(num(o, "s", 0) * 1000);
            // A rule that is set off again while it waits starts over: the
            // light goes off five minutes after the last movement.
            run_t *slot = NULL;
            for (int i = 0; i < RUNS_MAX; i++) {
                if (s.run[i].rule == r->rule) {
                    slot = &s.run[i];
                    break;
                }
                if (!s.run[i].rule && !slot) {
                    slot = &s.run[i];
                }
            }
            if (slot) {
                *slot = *r;
            }
            return;
        }
        act(o, r);
    }
}

static void forget_run(const rule_t *rule)
{
    for (int i = 0; i < RUNS_MAX; i++) {
        if (s.run[i].rule == rule) {
            s.run[i].rule = NULL;
        }
    }
}

static bool conditions(const rule_t *rule)
{
    const cJSON *o;
    local_t t;
    bool timed = local(&t);
    cJSON_ArrayForEach(o, get(rule->j, "if"))
    {
        const char *c = str(o, "c");
        if (!strcmp(c, "value")) {
            if (!holds(str(o, "op"), known(o), get(o, "v"))) {
                return false;
            }
        } else if (!strcmp(c, "time")) {
            int from = minutes(str(o, "from")), to = minutes(str(o, "to"));
            bool in = from <= to ? t.minute >= from && t.minute < to : t.minute >= from || t.minute < to;
            if (!timed || !in || !on_day(o, t.day)) {
                return false;
            }
        } else { // night, day: false while the time or the place isn't known
            int rise, set;
            if (!timed || !sun(&t, &rise, &set)) {
                return false;
            }
            bool light = rise < set ? t.minute >= rise && t.minute < set : t.minute >= rise || t.minute < set;
            if (light == (c[0] == 'n')) {
                return false;
            }
        }
    }
    return true;
}

typedef enum { BY_ITSELF, BY_HAND, TRIED } cause_t;

// by: BY_HAND when somebody touched a remote, which no command can bring
// about, so a knob may be turned as fast as one likes.
static void fire(rule_t *rule, double amount, const char *text, cause_t by)
{
    uint32_t now = s.h.now_ms(s.h.ctx);
    if (by != TRIED) {
        if (rule->loop) {
            if (now - rule->rest_ms < LOOP_REST_MS) {
                return;
            }
            rule->loop = false;
            rule->burst = 0;
        }
        if (s.depth >= DEPTH_MAX || !conditions(rule)) {
            return;
        }
        if (!rule->burst || now - rule->burst_ms > LOOP_MS) {
            rule->burst = 0;
            rule->burst_ms = now;
        }
        if ((by == BY_ITSELF && ++rule->burst > LOOP_COUNT) || s.hops >= HOPS_MAX) {
            // Two rules that undo each other would flicker for ever.
            rule->loop = true;
            rule->rest_ms = now;
            forget_run(rule);
            return;
        }
    }
    run_t r = {.rule = rule, .amount = amount};
    snprintf(r.text, sizeof(r.text), "%s", text);
    rule->count++;
    rule->last = s.h.utc ? s.h.utc(s.h.ctx) : 0;
    forget_run(rule);
    if (s.h.ran) {
        s.h.ran(s.h.ctx, str(rule->j, "id"), str(rule->j, "name"));
    }
    s.depth++;
    go(&r);
    s.depth--;
}

// ---- Links ----------------------------------------------------------------------------

static void tell_member(member_t *m)
{
    uint32_t args[3] = {(uint32_t)m->want};
    m->told = true;
    m->lost = false;
    m->owed[m->want] += m->owed[m->want] < 9;
    m->sent = m->want;
    m->told_ms = s.h.now_ms(s.h.ctx);
    m->tries++;
    command(m->dev, m->ep, 0, "Power", args, 1);
}

// The others of a link are to be as this one is.
static void follow(link_t *l, const member_t *m, bool news, uint32_t now)
{
    if (l->loop && now - l->rest_ms >= LOOP_REST_MS) {
        l->loop = false;
    }
    if (news && is_on(l->j) && s.hops >= HOPS_MAX) {
        l->loop = true; // a trigger undoes what it does
        l->rest_ms = now;
    }
    news &= !l->loop;
    for (int x = 0; news && is_on(l->j) && x < l->n; x++) {
        member_t *o = &l->m[x];
        if (o != m && o->want != m->want) {
            o->want = m->want;
            if (!o->told) {
                o->tries = o->again = 0;
                tell_member(o);
            }
        }
    }
}

static void link_value(const char *dev, uint8_t ep, int v)
{
    for (int i = 0; i < s.n_links; i++) {
        link_t *l = &s.link[i];
        for (int k = 0; k < l->n; k++) {
            member_t *m = &l->m[k];
            if (m->ep != ep || strcmp(m->dev, dev)) {
                continue;
            }
            const uint32_t now = s.h.now_ms(s.h.ctx);
            const bool late = now - m->told_ms < LATE_MS;
            const bool owed = late && m->owed[v];
            if (!late) {
                m->owed[0] = m->owed[1] = 0;
            } else if (owed) {
                m->owed[v]--;
            }
            if (m->told) {
                // It was told to follow. Until it has, or had its time, what
                // it says is how it was before. Only one word is under way to
                // it at a time, or its answers to a quick on, off, on couldn't
                // be told from somebody pressing it, and went round and round.
                if (v == m->sent) {
                    m->told = false;
                    m->tries = m->again = 0;
                    if (v != m->want) {
                        tell_member(m);
                    }
                }
                return;
            }
            bool news = m->want != v;
            if (news && late && (owed || m->lost)) {
                // The answer to an earlier command, which took its time, or
                // what one says that couldn't be reached just now. Taken for
                // a press, it would send the others back, and they it.
                if (m->again < LINK_AGAIN && is_on(l->j)) {
                    m->again++;
                    m->tries = 0;
                    tell_member(m);
                }
                return;
            }
            m->want = (int8_t)v;
            m->again = 0;
            follow(l, m, news, now);
            return;
        }
    }
}

static void link_tick(uint32_t now)
{
    for (int i = 0; i < s.n_links; i++) {
        for (int k = 0; k < s.link[i].n; k++) {
            member_t *m = &s.link[i].m[k];
            if (m->told && now - m->told_ms >= LINK_ECHO_MS) {
                if (m->sent != m->want) {
                    m->tries = 0;
                }
                if (m->tries < LINK_TRIES) {
                    tell_member(m);
                } else {
                    m->told = false; // out of reach; it joins in again when it speaks
                    m->lost = true;
                    m->tries = 0;
                }
            }
        }
    }
}

// ---- What happens -----------------------------------------------------------------------

static bool from_here(const cJSON *o, const char *dev, uint8_t ep)
{
    uint8_t want = (uint8_t)whole(num(o, "ep", 0));
    return !strcmp(str(o, "dev"), dev) && (!want || want == ep);
}

static void text_of(char *out, size_t len, const cJSON *v)
{
    if (cJSON_IsNumber(v)) {
        snprintf(out, len, "%.10g", v->valuedouble);
    } else if (cJSON_IsBool(v)) {
        snprintf(out, len, "%d", cJSON_IsTrue(v) ? 1 : 0);
    } else {
        snprintf(out, len, "%s", cJSON_IsString(v) ? v->valuestring : "");
    }
}

#ifdef USE_TASMOTA_RULES
// "all": every trigger is met by the same message, as a list of patterns is in
// Berry. A message is what a device says without a pause, as over MQTT. met and
// unmet: which triggers this part of it speaks of. True when it completes them.
static bool all_met(rule_t *rule, uint8_t met, uint8_t unmet)
{
    const uint32_t now = s.h.now_ms(s.h.ctx);
    const int n = cJSON_GetArraySize(get(rule->j, "when"));
    if (now - rule->all_ms >= MESSAGE_MS || (rule->all & unmet)) {
        rule->all = 0; // another one
    }
    rule->all_ms = now;
    rule->all |= met;
    if (!met || rule->all != (1 << n) - 1) {
        return false;
    }
    rule->all = 0;
    return true;
}
#endif

static void values_in(const char *dev, uint8_t ep, const cJSON *values, bool command)
{
    const cJSON *v;
    char text[40];
    if (!command) {
        v = get(values, "Power");
        double d = as_number(v);
        if (d == 0 || d == 1) {
            link_value(dev, ep, (int)whole(d));
        }
    }
    for (int i = 0; i < s.n_rules; i++) {
        rule_t *rule = &s.rule[i];
        const cJSON *o;
        int k = 0;
        bool here = false, hit = false, hand = false;
        uint8_t met = 0, unmet = 0;
        double amount = -1;
        text[0] = 0;
        cJSON_ArrayForEach(o, get(rule->j, "when"))
        {
            const int at = k++;
            const char *t = str(o, "t");
            if (!from_here(o, dev, ep)) {
                continue;
            }
            here = true;
            if (!strcmp(t, "press")) {
                const char *want = str(o, "press");
                cJSON_ArrayForEach(v, values)
                {
                    double x;
                    const char *p = command || !strcmp(v->string, "Click") ? nb_rules_press(v->string, v, &x) : NULL;
                    if (p && (!*want || !strcmp(want, "any") || !strcmp(want, p))) {
                        hit = hand = true;
                        met |= (uint8_t)(1 << at);
                        amount = x;
                        text_of(text, sizeof(text), v);
                    }
                }
            } else if (!strcmp(t, "value") && !command && (v = get(values, str(o, "attr")))) {
                const char *op = str(o, "op");
                const double f = fingerprint(v);
                const bool changes = !strcmp(op, "changes"), h = changes || holds(op, v, get(o, "v"));
                // On becoming true, not each time a sensor repeats it, unless
                // it is asked for; and then once for a message, which some
                // devices send twice.
                bool now;
                if (cJSON_IsTrue(get(o, "each"))) {
                    const uint32_t ms = s.h.now_ms(s.h.ctx);
                    now = h && (f != rule->was[at] || ms - rule->each_ms >= MESSAGE_MS);
                    rule->each_ms = h ? ms : rule->each_ms;
                } else {
                    now = changes ? !isnan(rule->was[at]) && f != rule->was[at] : h && rule->is[at] != YES;
                }
                rule->was[at] = f;
                rule->is[at] = h ? YES : NO;
                *(h ? &met : &unmet) |= (uint8_t)(1 << at);
                if (h) {
                    amount = as_number(v);
                    amount = isnan(amount) ? -1 : amount;
                    text_of(text, sizeof(text), v);
                }
                hit |= now;
            }
        }
#ifdef USE_TASMOTA_RULES
        if (here && cJSON_IsTrue(get(rule->j, "all"))) {
            hit = all_met(rule, met, unmet);
        }
#endif
        (void)here;
        if (hit && is_on(rule->j)) {
            fire(rule, amount, text, hand ? BY_HAND : BY_ITSELF);
        }
    }
}

void nb_rules_values(const char *dev, uint8_t ep, const cJSON *values, bool command, uint8_t hops)
{
    const uint8_t before = s.hops;
    s.hops = hops;
    values_in(dev, ep, values, command);
    s.hops = before;
}

uint8_t nb_rules_hops(void)
{
    return s.hops;
}

void nb_rules_told(const char *dev, uint8_t ep, int power, uint8_t hops)
{
    expect(dev, ep, (int8_t)power, hops < HOPS_MAX ? hops + 1 : HOPS_MAX, true);
}

void nb_rules_dark(const char *dev, uint8_t ep, uint8_t hops, bool now_off)
{
    const uint8_t before = s.hops;
    const uint32_t now = s.h.now_ms(s.h.ctx);
    // What it was told is void: it can't answer any more.
    for (int i = 0; i < ECHOES; i++) {
        if ((!s.echo[i].ep || s.echo[i].ep == ep) && !strcmp(s.echo[i].dev, dev)) {
            memset(&s.echo[i], 0, sizeof(s.echo[i]));
        }
    }
    s.hops = hops;
    for (int i = 0; i < s.n_links; i++) {
        for (int k = 0; k < s.link[i].n; k++) {
            member_t *m = &s.link[i].m[k];
            if (m->ep == ep && !strcmp(m->dev, dev)) {
                const bool news = now_off && m->want != 0;
                *m = (member_t){.dev = m->dev, .ep = ep, .told_ms = m->told_ms};
                follow(&s.link[i], m, news, now);
            }
        }
    }
    s.hops = before;
}

static void fire_event(const char *name, const char *value)
{
    char *end;
    double d = strtod(value, &end);
    if (!*value || *end || d < 0) {
        d = -1;
    }
    char text[40];
    snprintf(text, sizeof(text), "%s", value);
    for (int i = 0; i < s.n_rules; i++) {
        const cJSON *o;
        bool hit = false;
        cJSON_ArrayForEach(o, get(s.rule[i].j, "when"))
        {
            hit |= !strcmp(str(o, "t"), "event") && !strcasecmp(str(o, "name"), name);
        }
        if (hit && is_on(s.rule[i].j)) {
            fire(&s.rule[i], d, text, BY_ITSELF);
        }
    }
}

void nb_rules_event(const char *name, const char *value)
{
    fire_event(name, value ? value : "");
}

void nb_rules_online(void)
{
    if (s.started) {
        return; // the radio had a hiccup; the bridge didn't start
    }
    s.started = true;
    for (int i = 0; i < s.n_rules; i++) {
        const cJSON *o;
        bool hit = false;
        cJSON_ArrayForEach(o, get(s.rule[i].j, "when"))
        {
            hit |= !strcmp(str(o, "t"), "start");
        }
        if (hit && is_on(s.rule[i].j)) {
            fire(&s.rule[i], -1, "", BY_ITSELF);
        }
    }
}

static void minute_tick(void)
{
    local_t t;
    if (!local(&t)) {
        return;
    }
    int64_t m = t.utc / 60;
    int64_t before = s.minute_utc;
    s.minute_utc = m;
    // The first minute after a start, and a clock that was set, are not
    // times that came.
    if (!before || m <= before || m > before + 2) {
        return;
    }
    int rise = -1, set = -1;
    if (!sun(&t, &rise, &set)) {
        rise = set = -10000;
    }
    for (int i = 0; i < s.n_rules; i++) {
        const cJSON *o;
        bool hit = false;
        cJSON_ArrayForEach(o, get(s.rule[i].j, "when"))
        {
            const char *k = str(o, "t");
            int at = -10000;
            if (!strcmp(k, "time")) {
                at = minutes(str(o, "at"));
            } else if (!strcmp(k, "sun")) {
                at = strcmp(str(o, "at"), "sunset") ? rise : set;
                at = at < 0 ? at : (at + (int)num(o, "offset", 0) + 1440) % 1440;
            }
            // The one or two minutes that went by.
            int late = (t.minute - at + 1440) % 1440;
            hit |= at >= 0 && late < (int)(m - before) && on_day(o, t.day);
        }
        if (hit && is_on(s.rule[i].j)) {
            fire(&s.rule[i], -1, "", BY_ITSELF);
        }
    }
}

void nb_rules_tick(void)
{
    if (!s.h.now_ms) {
        return;
    }
    uint32_t now = s.h.now_ms(s.h.ctx);
    for (int i = 0; i < RUNS_MAX; i++) {
        if (s.run[i].rule && (int32_t)(now - s.run[i].due_ms) >= 0) {
            run_t r = s.run[i];
            s.run[i].rule = NULL;
            s.depth++;
            go(&r);
            s.depth--;
        }
    }
    link_tick(now);
    minute_tick();
}

bool nb_rules_run(const char *id)
{
    for (int i = 0; i < s.n_rules; i++) {
        if (!strcmp(str(s.rule[i].j, "id"), id)) {
            fire(&s.rule[i], -1, "", TRIED);
            return true;
        }
    }
    return false;
}

// ---- The document ---------------------------------------------------------------------

const cJSON *nb_rules_doc(void)
{
    return s.doc;
}

// With the document: in the PSRAM, where there is one.
static void *zeros(int n, size_t size)
{
    void *p = n ? cJSON_malloc((size_t)n * size) : NULL;
    return p ? memset(p, 0, (size_t)n * size) : NULL;
}

const char *nb_rules_set(cJSON *doc, char *where, size_t where_len)
{
    const char *why = check(doc, where, where_len);
    if (why) {
        return why;
    }
    // As many as there are, since a board without PSRAM has little to spare for
    // those that might come. Until both have their memory nothing changes.
    const int n_rules = cJSON_GetArraySize(get(doc, "rules")), n_links = cJSON_GetArraySize(get(doc, "links"));
    rule_t *rule = zeros(n_rules, sizeof(rule_t));
    link_t *link = zeros(n_links, sizeof(link_t));
    if ((n_rules && !rule) || (n_links && !link)) {
        cJSON_free(rule);
        cJSON_free(link);
        return "memory";
    }
    // What a rule did so far stays with it when others are edited.
    rule_t *old = s.rule;
    const int n_old = s.n_rules;
    cJSON *old_doc = s.doc;
    cJSON_free(s.link);
    s.doc = doc;
    s.rule = rule;
    s.link = link;
    memset(s.run, 0, sizeof(s.run)); // they point to the old ones
    memset(s.echo, 0, sizeof(s.echo));
    s.n_rules = s.n_links = 0;
    const cJSON *j, *o;
    cJSON_ArrayForEach(j, get(doc, "rules"))
    {
        rule_t *r = &s.rule[s.n_rules++];
        r->j = j;
        for (int i = 0; i < n_old; i++) {
            if (!strcmp(str(old[i].j, "id"), str(j, "id"))) {
                r->count = old[i].count;
                r->last = old[i].last;
                r->alt = old[i].alt;
            }
        }
        int k = 0;
        cJSON_ArrayForEach(o, get(j, "when"))
        {
            r->was[k] = NAN;
            if (!strcmp(str(o, "t"), "value")) {
                const cJSON *v = known(o);
                r->was[k] = v ? fingerprint(v) : NAN;
                r->is[k] = !v ? UNKNOWN : holds(str(o, "op"), v, get(o, "v")) ? YES : NO;
            }
            k++;
        }
    }
    cJSON_ArrayForEach(j, get(doc, "links"))
    {
        link_t *l = &s.link[s.n_links++];
        l->j = j;
        cJSON_ArrayForEach(o, get(j, "members"))
        {
            member_t *m = &l->m[l->n++];
            m->dev = str(o, "dev");
            m->ep = (uint8_t)whole(num(o, "ep", 0));
            const cJSON *v = s.h.value ? s.h.value(s.h.ctx, m->dev, m->ep, "Power") : NULL;
            double d = as_number(v);
            m->want = d == 0 || d == 1 ? (int8_t)d : -1;
        }
    }
    cJSON_free(old);
    cJSON_Delete(old_doc);
    return NULL;
}

cJSON *nb_rules_status(void)
{
    cJSON *o = cJSON_CreateObject();
    for (int i = 0; i < s.n_rules; i++) {
        const rule_t *r = &s.rule[i];
        if (r->count || r->loop) {
            cJSON *j = cJSON_AddObjectToObject(o, str(r->j, "id"));
            cJSON_AddNumberToObject(j, "count", r->count);
            if (r->last) {
                cJSON_AddNumberToObject(j, "last", (double)r->last);
            }
            if (r->loop) {
                cJSON_AddTrueToObject(j, "loop");
            }
        }
    }
    for (int i = 0; i < s.n_links; i++) {
        if (s.link[i].loop) {
            char key[64]; // a trigger may have the same id
            snprintf(key, sizeof(key), "link/%s", str(s.link[i].j, "id"));
            cJSON_AddTrueToObject(cJSON_AddObjectToObject(o, key), "loop");
        }
    }
    return o;
}

void nb_rules_start(const nb_rules_host_t *host)
{
    s.h = *host;
}

void nb_rules_stop(void)
{
    cJSON_Delete(s.doc);
    cJSON_free(s.rule);
    cJSON_free(s.link);
    memset(&s, 0, sizeof(s));
}
