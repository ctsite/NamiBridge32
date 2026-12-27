// SPDX-License-Identifier: GPL-3.0-or-later
//
// Device drivers, uploaded at run time or built in: Tasmota's Zigbee plug-in
// files (.zb, "#Z2Tv1"). A driver names attributes of the models it lists, scales
// them, or maps one attribute onto another. It is data, never code.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct zb_driver zb_driver_t;

typedef struct {
    uint16_t cluster, attr;
    uint8_t type;               // for writing; ZT_UNKNOWN when not given
    bool synonym;               // to_* instead of name
    uint16_t to_cluster, to_attr; // to_attr 0xFFFF: the attribute is dropped
    const char *name;
    int32_t mul, div, add;
    uint16_t manuf;
} zb_driver_rule_t;

// Parses a file. NULL when it can't be used: *line is where (from 1) and
// *why a stable code (docs/drivers.md) for the page.
zb_driver_t *zb_driver_parse(const char *name, const char *text, size_t len, int *line, const char **why);
void zb_driver_free(zb_driver_t *d);
const char *zb_driver_name(const zb_driver_t *d);
int zb_driver_rules(const zb_driver_t *d);

// The drivers in use, a linked list in the order they were added; adding one
// with the name of another replaces it. The list owns them.
void zb_driver_add(zb_driver_t **list, zb_driver_t *d);
bool zb_driver_remove(zb_driver_t **list, const char *name);
const zb_driver_t *zb_driver_next(const zb_driver_t *d);

// True when d has rules for this device. A model or manufacturer the driver
// leaves empty matches any; one ending in * matches what starts with it.
bool zb_driver_matches(const zb_driver_t *d, const char *model, const char *manuf);

// The drivers this firmware brings itself (zb_builtin.c), as one. NULL when it
// has none.
zb_driver_t *zb_driver_own(void);
// The model lines of a driver, counted from 0; false past the last.
bool zb_driver_model(const zb_driver_t *d, int i, const char **model, const char **manuf);
bool zb_driver_model_is(const zb_driver_t *d, int i, const char *model, const char *manuf);
// True when own says the same about every model of d, so that d could go.
bool zb_driver_covered(const zb_driver_t *d, const zb_driver_t *own);
// True when d is for a device that own is for as well.
bool zb_driver_meets(const zb_driver_t *d, const zb_driver_t *own);
const zb_driver_rule_t *zb_driver_synonym(const zb_driver_t *list, const char *model, const char *manuf,
                                          uint16_t cluster, uint16_t attr);
// EF00 attributes also match FFxx, a data point of any type.
const zb_driver_rule_t *zb_driver_attr(const zb_driver_t *list, const char *model, const char *manuf,
                                       uint16_t cluster, uint16_t attr);
const zb_driver_rule_t *zb_driver_by_name(const zb_driver_t *list, const char *model, const char *manuf,
                                          const char *name);
