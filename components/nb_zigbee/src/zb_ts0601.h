// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tuya's TS0601 devices (USE_TUYA_DEVICES). They speak a protocol of their own
// in cluster EF00: numbered data points, whose meaning differs from maker to
// maker. For those the table knows it says them as a Zigbee device would, and
// turns Zigbee commands into data points, so names, triggers, links, MQTT and the
// page need nothing of their own.

#pragma once

#include "nb_features.h"
#include "zb_dev.h"

typedef struct {
    uint16_t cluster, attr;
    const char *name;           // what no attribute stands for; else NULL
    double v;                   // as the attribute has it
    uint8_t ep;                 // the first key is 1
    bool press;                 // a button told what was done to it
} ts_value_t;

#define TS_VALUES 3             // of one data point

typedef enum {
    TS_NUM,     // times mul / div
    TS_DEGREES, // that, and 16 bits below zero look like a large number
    TS_IS,      // 1 when it is mul
    TS_NOT,     // 1 when it isn't
    TS_LEVEL,   // whole steps
    TS_LEFT,    // what is missing to 100
    TS_PRESS,   // 0 single, 1 double, 2 held
    TS_SHADE,   // for commands only: what opens, stops and closes, a digit each in mul
    TS_PHASE,   // three numbers in one
} ts_how_t;

typedef struct {
    uint16_t cluster, attr, mul;
    uint8_t dp, ep, how;
} ts_point_t;

#ifdef USE_TUYA_DEVICES
// How many values a data point stands for; 0 when nothing is known about it.
int ts_values(const char *model, const char *maker, uint8_t dp, uint8_t type, const uint8_t *p, uint16_t len,
              ts_value_t out[TS_VALUES]);
// The data points of a device, counted from 0; false past the last.
bool ts_point(const char *model, const char *maker, int i, ts_point_t *out);

// zb_ts_dev.c
bool ts_knows(const zb_dev_t *d);
// Gives it the keys and clusters of what it is.
void ts_shape(zb_dev_t *d);
bool ts_has(const zb_dev_t *d, uint16_t cluster); // one that only its data points stand for
void ts_ask(zb_dev_t *d);     // how it is; it answers with all it has
// Takes a message to a cluster that only its data points stand for. False when it
// goes to the device as it is; *why is a code when it can't be done.
bool ts_out(zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, const uint8_t *payload, uint8_t len,
            const char **why);
#else
static inline bool ts_knows(const zb_dev_t *d)
{
    (void)d;
    return false;
}
static inline void ts_shape(zb_dev_t *d)
{
    (void)d;
}
static inline void ts_ask(zb_dev_t *d)
{
    (void)d;
}
static inline bool ts_out(zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, const uint8_t *payload,
                          uint8_t len, const char **why)
{
    (void)d, (void)ep, (void)cluster, (void)h, (void)payload, (void)len, (void)why;
    return false;
}
#endif
