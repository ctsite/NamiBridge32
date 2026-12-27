// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a Yeelight lamp is told and says over the network, without the network:
// one line of JSON for each command and answer (port 55443), and the answer to
// a search (port 1982). After Yeelight's "WiFi Light Third-Party Control
// Protocol". Plain C with cJSON, so that the host tests run the same code.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define YL_PORT 55443
#define YL_SEARCH_PORT 1982
#define YL_SEARCH_GROUP "239.255.255.250"
#define YL_LINES 256    // room for what one lamp is told at once
#define YL_KELVIN_MIN 2700 // what every lamp with a warmth can do
#define YL_KELVIN_MAX 6500

extern const char YL_SEARCH[]; // the same to one address and to everybody

// How it is to be. Nothing here says "the other way": told twice, because an
// answer got lost, a lamp would be back where it was.
typedef struct {
    int8_t on;          // 0, 1; -1 as it is
    uint8_t bright;     // percent, 0 as it is
    uint16_t kelvin;    // 0 as it is
} yl_want_t;

typedef struct {
    char id[13];        // twelve digits of its id, small
    char model[16];     // "desklamp"
    bool on, dims, warms;
    uint8_t bright;
    uint16_t kelvin;
} yl_lamp_t;

// The lines that ask for it, and how many there are; their ids are 1 to that.
int yl_tell(char out[YL_LINES], const yl_want_t *w);
extern const char YL_ASK[];     // whether it is on, with the id 1
// What came for an id so far: 0 nothing, 1 done, -1 refused. on, if wanted,
// gets the answer to YL_ASK.
int yl_answer(const char *text, int id, bool *on);
// Reads the answer to a search. False when it is something else.
bool yl_found(const char *text, yl_lamp_t *l);

uint8_t yl_percent(int dimmer);     // of Zigbee's 1 to 254
int yl_dimmer(int percent);
uint16_t yl_kelvin(int mired);      // within what lamps can do
int yl_mired(int kelvin);
