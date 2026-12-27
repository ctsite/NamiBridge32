// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_driver.h"

#include <stdlib.h>
#include <string.h>

#include "zb_zcl.h"

#define LINE_MAX_LEN 96     // Tasmota's limit, comments not counted
#define MATCHERS_MAX 64
#define RULES_MAX 128

typedef struct {
    const char *model, *manuf; // "" matches any
    uint8_t group;             // the block of rules it belongs to
} matcher_t;

struct zb_driver {
    zb_driver_t *next;
    char *name;
    char *text;                // the cleaned text the names point into
    matcher_t *m;
    zb_driver_rule_t *r;
    uint8_t *rgroup;
    int nm, nr;
};

void zb_driver_free(zb_driver_t *d)
{
    if (d) {
        free(d->name);
        free(d->text);
        free(d->m);
        free(d->r);
        free(d->rgroup);
        free(d);
    }
}

const char *zb_driver_name(const zb_driver_t *d)
{
    return d->name;
}

int zb_driver_rules(const zb_driver_t *d)
{
    return d->nr;
}

const zb_driver_t *zb_driver_next(const zb_driver_t *d)
{
    return d->next;
}

// "CCCC/AAAA" at *p, which moves past it.
static bool pair(const char **p, uint16_t *c, uint16_t *a)
{
    char *end;
    unsigned long v = strtoul(*p, &end, 16);
    if (end == *p || *end != '/' || v > 0xFFFF) {
        return false;
    }
    *c = (uint16_t)v;
    const char *q = end + 1;
    v = strtoul(q, &end, 16);
    if (end == q || v > 0xFFFF) {
        return false;
    }
    *a = (uint16_t)v;
    *p = end;
    return true;
}

static char *cut(char **rest)
{
    char *s = *rest;
    if (!s) {
        return NULL;
    }
    char *comma = strchr(s, ',');
    if (comma) {
        *comma = 0;
        *rest = comma + 1;
    } else {
        *rest = NULL;
    }
    return s;
}

static const char *add_rule(zb_driver_t *d, char *line, uint8_t group)
{
    if (d->nr == RULES_MAX) {
        return "too_many";
    }
    zb_driver_rule_t r = {.type = ZT_UNKNOWN, .mul = 1, .div = 1};
    char *rest = line;
    const char *p = cut(&rest);
    if (!pair(&p, &r.cluster, &r.attr)) {
        return "attribute";
    }
    if (*p == '=') {
        p++;
        r.synonym = true;
        if (!pair(&p, &r.to_cluster, &r.to_attr) || *p) {
            return "attribute";
        }
    } else {
        if (*p == '%') {
            r.type = zcl_type_by_name(p + 1);
            if (r.type == ZT_UNKNOWN) {
                return "type";
            }
        } else if (*p) {
            return "attribute";
        }
        r.name = cut(&rest);
        if (!r.name || !*r.name) {
            return "name";
        }
    }
    for (char *t; (t = cut(&rest));) {
        if (!strncmp(t, "mul:", 4)) {
            r.mul = (int32_t)strtol(t + 4, NULL, 10);
        } else if (!strncmp(t, "div:", 4)) {
            r.div = (int32_t)strtol(t + 4, NULL, 10);
        } else if (!strncmp(t, "add:", 4)) {
            r.add = (int32_t)strtol(t + 4, NULL, 10);
        } else if (!strncmp(t, "manuf:", 6)) {
            r.manuf = (uint16_t)strtoul(t + 6, NULL, 16);
        } else if (*t) {
            return "modifier";
        }
    }
    if (r.div == 0) {
        return "modifier";
    }
    zb_driver_rule_t *nr = realloc(d->r, sizeof(*nr) * (size_t)(d->nr + 1));
    if (nr) {
        d->r = nr;
    }
    uint8_t *ng = realloc(d->rgroup, (size_t)(d->nr + 1));
    if (ng) {
        d->rgroup = ng;
    }
    if (!nr || !ng) {
        return "memory";
    }
    d->r[d->nr] = r;
    d->rgroup[d->nr++] = group;
    return NULL;
}

static const char *add_matcher(zb_driver_t *d, char *line, uint8_t group)
{
    if (d->nm == MATCHERS_MAX) {
        return "too_many";
    }
    matcher_t *nm = realloc(d->m, sizeof(*nm) * (size_t)(d->nm + 1));
    if (!nm) {
        return "memory";
    }
    d->m = nm;
    char *rest = line + 1;
    const char *model = cut(&rest);
    const char *manuf = cut(&rest);
    d->m[d->nm++] = (matcher_t){.model = model ? model : "", .manuf = manuf ? manuf : "", .group = group};
    return NULL;
}

zb_driver_t *zb_driver_parse(const char *name, const char *text, size_t len, int *line, const char **why)
{
    int no = 1;
    const char *err = NULL;
    *line = 1;
    *why = NULL;
    if (len < 6 || memcmp(text, "#Z2Tv1", 6)) {
        *why = "header";
        return NULL;
    }
    zb_driver_t *d = calloc(1, sizeof(*d));
    if (!d || !(d->text = malloc(len + 1)) || !(d->name = malloc(strlen(name) + 1))) {
        zb_driver_free(d);
        *why = "memory";
        return NULL;
    }
    strcpy(d->name, name);
    char *out = d->text;
    uint8_t group = 0;
    bool in_rules = true; // so that the first model line opens a group
    for (size_t i = 0; i < len && !err; no++) {
        char *start = out;
        bool comment = false;
        while (i < len && text[i] != '\n') {
            char c = text[i++];
            comment |= c == '#';
            if (!comment && (unsigned char)c > ' ') {
                *out++ = c;
            }
        }
        i++; // the newline
        *out++ = 0;
        *line = no;
        size_t n = strlen(start);
        if (n >= LINE_MAX_LEN) {
            err = "long_line";
        } else if (*start == ':') {
            if (in_rules) {
                if (group == 255) {
                    err = "too_many";
                    break;
                }
                group++;
                in_rules = false;
            }
            err = add_matcher(d, start, group);
        } else if (*start) {
            if (!d->nm) {
                err = "no_model"; // a rule before any model never applies
                break;
            }
            in_rules = true;
            err = add_rule(d, start, group);
        }
    }
    if (!err && !d->nr) {
        err = "empty";
    }
    if (err) {
        zb_driver_free(d);
        *why = err;
        return NULL;
    }
    return d;
}

bool zb_driver_remove(zb_driver_t **list, const char *name)
{
    for (zb_driver_t **p = list; *p; p = &(*p)->next) {
        if (!strcmp((*p)->name, name)) {
            zb_driver_t *d = *p;
            *p = d->next;
            zb_driver_free(d);
            return true;
        }
    }
    return false;
}

void zb_driver_add(zb_driver_t **list, zb_driver_t *d)
{
    zb_driver_t **p = list;
    while (*p) {
        if (!strcmp((*p)->name, d->name)) {
            d->next = (*p)->next;
            zb_driver_free(*p);
            *p = d;
            return;
        }
        p = &(*p)->next;
    }
    d->next = NULL;
    *p = d;
}

static bool like(const char *pattern, const char *s)
{
    if (!*pattern) {
        return true;
    }
    if (!s) {
        return false;
    }
    size_t n = strlen(pattern);
    return pattern[n - 1] == '*' ? !strncmp(pattern, s, n - 1) : !strcmp(pattern, s);
}

static bool group_matches(const zb_driver_t *d, uint8_t group, const char *model, const char *manuf)
{
    for (int i = 0; i < d->nm; i++) {
        if (d->m[i].group == group && like(d->m[i].model, model) && like(d->m[i].manuf, manuf)) {
            return true;
        }
    }
    return false;
}

bool zb_driver_matches(const zb_driver_t *d, const char *model, const char *manuf)
{
    for (int i = 0; i < d->nm; i++) {
        if (like(d->m[i].model, model) && like(d->m[i].manuf, manuf)) {
            return true;
        }
    }
    return false;
}

bool zb_driver_model(const zb_driver_t *d, int i, const char **model, const char **manuf)
{
    if (!d || i >= d->nm) {
        return false;
    }
    *model = d->m[i].model;
    *manuf = d->m[i].manuf;
    return true;
}

bool zb_driver_model_is(const zb_driver_t *d, int i, const char *model, const char *manuf)
{
    return like(d->m[i].model, model) && like(d->m[i].manuf, manuf);
}

static bool same_rule(const zb_driver_rule_t *a, const zb_driver_rule_t *b)
{
    return a->cluster == b->cluster && a->attr == b->attr && a->type == b->type && a->synonym == b->synonym &&
           a->to_cluster == b->to_cluster && a->to_attr == b->to_attr && a->mul == b->mul && a->div == b->div &&
           a->add == b->add && a->manuf == b->manuf && (a->synonym || !strcmp(a->name, b->name));
}

// The rules of one block and of another, in the same order.
static bool same_rules(const zb_driver_t *a, uint8_t ga, const zb_driver_t *b, uint8_t gb)
{
    int i = 0, k = 0;
    while (true) {
        while (i < a->nr && a->rgroup[i] != ga) {
            i++;
        }
        while (k < b->nr && b->rgroup[k] != gb) {
            k++;
        }
        if (i == a->nr || k == b->nr) {
            return i == a->nr && k == b->nr;
        }
        if (!same_rule(&a->r[i++], &b->r[k++])) {
            return false;
        }
    }
}

bool zb_driver_covered(const zb_driver_t *d, const zb_driver_t *own)
{
    for (int i = 0; i < d->nm; i++) {
        bool same = false;
        for (int k = 0; own && k < own->nm && !same; k++) {
            same = !strcmp(d->m[i].model, own->m[k].model) && !strcmp(d->m[i].manuf, own->m[k].manuf) &&
                   same_rules(d, d->m[i].group, own, own->m[k].group);
        }
        if (!same) {
            return false;
        }
    }
    return true;
}

bool zb_driver_meets(const zb_driver_t *d, const zb_driver_t *own)
{
    for (int k = 0; own && k < own->nm; k++) {
        if (zb_driver_matches(d, own->m[k].model, own->m[k].manuf)) {
            return true;
        }
    }
    return false;
}

static const zb_driver_rule_t *find(const zb_driver_t *list, const char *model, const char *manuf, bool synonym,
                                    uint16_t cluster, uint16_t attr, const char *name)
{
    for (const zb_driver_t *d = list; d; d = d->next) {
        for (int i = 0; i < d->nr; i++) {
            const zb_driver_rule_t *r = &d->r[i];
            if (r->synonym == synonym && (name ? !strcmp(r->name, name) : r->cluster == cluster && r->attr == attr) &&
                group_matches(d, d->rgroup[i], model, manuf)) {
                return r;
            }
        }
    }
    return NULL;
}

const zb_driver_rule_t *zb_driver_synonym(const zb_driver_t *list, const char *model, const char *manuf,
                                          uint16_t cluster, uint16_t attr)
{
    return find(list, model, manuf, true, cluster, attr, NULL);
}

const zb_driver_rule_t *zb_driver_attr(const zb_driver_t *list, const char *model, const char *manuf,
                                       uint16_t cluster, uint16_t attr)
{
    const zb_driver_rule_t *r = find(list, model, manuf, false, cluster, attr, NULL);
    if (!r && cluster == 0xEF00) {
        r = find(list, model, manuf, false, cluster, (uint16_t)(0xFF00 | (attr & 0xFF)), NULL);
    }
    return r;
}

const zb_driver_rule_t *zb_driver_by_name(const zb_driver_t *list, const char *model, const char *manuf,
                                          const char *name)
{
    return find(list, model, manuf, false, 0, 0, name);
}
