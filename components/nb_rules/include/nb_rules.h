// SPDX-License-Identifier: GPL-3.0-or-later
//
// Triggers: when something happens, if it may, do something. And links,
// switches that follow each other. Plain C over cJSON, so the host tests run
// it; the bridge supplies the devices, the time and the ways out.
//
// The document (docs/triggers.md):
//   {"rules":[{"id","name","on","when":[…],"if":[…],"do":[…]}],
//    "links":[{"id","name","on","members":[{"dev","ep"}]}],
//    "place":{"lat","lon"}}
//
// Every function is called with the bridge's lock held, and calls the host
// with it held; none of them waits.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

typedef struct {
    void *ctx;
    // A command by Tasmota's name to a device (IEEE address as 16 hex
    // digits; ep 0: the first that fits) or, with dev NULL, a group. False
    // when it can't be sent now.
    bool (*command)(void *ctx, const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n);
    void (*web)(void *ctx, const char *url, bool any_cert);
    void (*mqtt)(void *ctx, const char *topic, const char *payload, bool retain);
    // on, off or toggle; bright is a percentage for on, 0 as it was.
    void (*yeelight)(void *ctx, const char *host, const char *what, int bright);
    // The last known value, or NULL.
    const cJSON *(*value)(void *ctx, const char *dev, uint8_t ep, const char *attr);
    int64_t (*utc)(void *ctx);          // 0 while unknown
    int32_t (*utc_offset)(void *ctx);   // seconds east
    uint32_t (*now_ms)(void *ctx);
    void (*ran)(void *ctx, const char *id, const char *name); // a rule ran
} nb_rules_host_t;

void nb_rules_start(const nb_rules_host_t *host);
void nb_rules_stop(void);

// Takes over a new document, which is its own from then on: that of a large
// home takes some 60 KB, and a copy as much again. NULL, or why it can't be
// used, a stable code, with *where as "rules/2/do/0", or "memory"; the old one
// stays in use then, and doc the caller's. Members it doesn't know are kept.
const char *nb_rules_set(cJSON *doc, char *where, size_t where_len);
const cJSON *nb_rules_doc(void);
// For the page: {"<id>":{"count":3,"last":1800000000,"loop":true}}, and for a
// link that rests {"link/<id>":{"loop":true}}.
cJSON *nb_rules_status(void);

// What happens. values as zb_host_t gives them. First, once for each that isn't
// a command: how many commands, one because of the other, led to it; 0 when
// somebody pressed it. Then the values with that.
uint8_t nb_rules_answers(const char *dev, uint8_t ep, const cJSON *values);
void nb_rules_values(const char *dev, uint8_t ep, const cJSON *values, bool command, uint8_t hops);
uint8_t nb_rules_hops(void);                                 // to what is happening right now
// Somebody else (nb_circuits.c) tells a device to be on or off, after so many
// commands: its answer is no press.
void nb_rules_told(const char *dev, uint8_t ep, int power, uint8_t hops);
// It has lost its power: off, as its links see it, and no longer about to
// answer. No trigger is set off. now_off: the others of a link go off with it;
// not when it is only found to be so.
void nb_rules_dark(const char *dev, uint8_t ep, uint8_t hops, bool now_off);
void nb_rules_event(const char *name, const char *value);   // cmnd/<topic>/Event
void nb_rules_online(void);                                  // the Zigbee network came up
void nb_rules_tick(void);                                    // about ten times a second
bool nb_rules_run(const char *id);                           // to try one: its actions, whatever its conditions

// "single", "double", "turn_up"… for a value that means somebody touched a
// remote, else NULL. *amount is what came with it, or -1.
const char *nb_rules_press(const char *attr, const cJSON *value, double *amount);

// Today's where the document says the bridge is, as triggers use them; false
// without a place or a clock, too.
bool nb_rules_sun(int *rise, int *set);

// Sunrise and sunset in minutes after local midnight; false where the sun
// doesn't rise or set that day.
bool nb_sun(double lat, double lon, int64_t utc, int32_t utc_offset, int *rise, int *set);
