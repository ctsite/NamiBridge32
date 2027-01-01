// SPDX-License-Identifier: GPL-3.0-or-later
//
// From ZCL frames to named values, and the messages made of them. Names,
// scaling, order and layout are Tasmota's (docs/mqtt.md): what reads its
// tele/<bridge>/<device>/SENSOR reads ours.

#pragma once

#include "cJSON.h"
#include "zb_driver.h"
#include "zb_zcl.h"

// What decoding needs to know about the sender.
typedef struct {
    const char *model, *manuf;  // NULL while unknown
    uint16_t zone_type;         // IAS; 0xFFFF while unknown
    uint16_t ac[6];             // 0B04/0600..0605, 0 while unknown: voltage,
                                // current and power, multiplier and divisor
    const zb_driver_t *drivers, *own; // uploaded ones, and ours for what those leave alone
    uint8_t key;                // of a Tuya device's data points, those of this key; from 1
} zb_from_t;

// What a frame said about the device itself.
typedef struct {
    char model[33], manuf[33];  // "" when it didn't say
    uint16_t zone_type;         // 0xFFFF
    int8_t ac_index;            // -1
    uint16_t ac_value;
    int16_t battery;            // percent, -1
    bool tuya_time;             // it asks for the time (EF00 command 24)
    bool command;               // a command (a press), not a value
    uint16_t keys;              // a bit for each other key the message is of
} zb_learned_t;

// Decodes a frame: an object with one member per value, in Tasmota's order,
// or NULL when there is nothing to tell. *merge is set when the values
// should wait for more of the same device (zb_report_add).
cJSON *zb_attr_decode(const zb_from_t *from, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t *payload,
                      zb_learned_t *learned, bool *merge);

// How many keys of a remote speak from its one endpoint and say in the message
// which they are; 0 for everything else.
uint8_t zb_attr_keys(const char *model, const char *manuf);

// The Tasmota name of an attribute, or NULL.
const char *zb_attr_name(uint16_t cluster, uint16_t attr);
typedef struct {
    uint16_t cluster, attr;
    uint8_t type;
    uint16_t manuf;
    double scale;               // value = raw * scale + add
    double add;
} zb_attr_ref_t;
// An attribute by name ("Dimmer") or number ("0008/0000"), for reading and
// writing. The type is ZT_UNKNOWN when neither table nor driver knows it.
bool zb_attr_find(const zb_from_t *from, const char *name, zb_attr_ref_t *out);

// Builds a command by its Tasmota name: v holds its x, y and z. False when
// there is none of that name.
bool zb_command_build(const char *name, const uint32_t v[3], int n, uint16_t *cluster, uint8_t *cmd, zb_wr_t *payload);

// ---- Messages ----

#define ZB_MERGE_MS 350         // values of one device within it share a message

// One device's values waiting to be published.
typedef struct {
    cJSON *values;              // NULL when nothing waits
    uint8_t ep;
    uint16_t group;             // 0: not to a group
    uint8_t lqi;
    uint32_t due_ms;
} zb_report_t;

// True when values can't join what waits: another endpoint or group, or a
// value that changed meanwhile. Publish what waits first.
bool zb_report_conflicts(const zb_report_t *r, const cJSON *values, uint8_t ep, uint16_t group);
// Takes values.
void zb_report_add(zb_report_t *r, cJSON *values, uint8_t ep, uint16_t group, uint8_t lqi, uint32_t now_ms);
void zb_report_clear(zb_report_t *r);
// The payload of tele/<bridge>/<device>/SENSOR; freed by the caller. name is
// the endpoint's name if it has one, else the device's, or NULL; battery is
// the last known percentage or -1.
char *zb_report_text(const zb_report_t *r, uint16_t node, const char *name, int battery);
// The level of a topic for a device: its name with +, # and spaces as _, or
// its short address as 4 hex digits.
void zb_topic_level(char *out, size_t len, const char *name, uint16_t node);
// A value alone, as in tele/<bridge>/<device>/Temperature; freed by the caller.
char *zb_value_text(const cJSON *v);
