// SPDX-License-Identifier: GPL-3.0-or-later
//
// What somebody has chosen to show in the smart home's app, and the numbers the
// devices go by there. Plain C.
//
// HomeKit and Matter know a device by a number alone: one that changes, or that
// another device gets, takes rooms and automations to the wrong one. So each is
// given once and never again, also when its device is gone or isn't shown, and
// written before it is used. Where to go on counting is kept in the settings as
// well (home_list_marks()), so that a lost file costs the app its rooms, and never
// mixes devices up.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#define HOME_FIRST_AID 2        // 1 is the bridge itself
#define HOME_FIRST_EP 2         // Matter's 0 is the bridge, 1 what holds the devices
#define HOME_LAST 65000         // of 16 bits; nobody gets there by pairing devices

typedef struct {
    cJSON *doc;
    bool changed;               // to be written
} home_list_t;

// text: the file, or NULL. aid, ep: from the settings, 0 when there are none. False
// without memory.
bool home_list_load(home_list_t *l, const char *text, uint32_t aid, uint32_t ep);
void home_list_free(home_list_t *l);
char *home_list_text(const home_list_t *l);         // to be freed by cJSON_free()
void home_list_marks(const home_list_t *l, uint32_t *aid, uint32_t *ep);  // the next of each

bool home_list_chosen(const home_list_t *l);        // somebody has, ever
bool home_list_auto(const home_list_t *l);          // new devices are shown by themselves

// A device is one it has decided about, or nobody has been asked yet.
bool home_list_known(const home_list_t *l, const char *ieee);
bool home_list_know(home_list_t *l, const char *ieee, bool out);
void home_list_forget(home_list_t *l, const char *ieee);
// Whether a part isn't to be shown; ep 0: all of it.
bool home_list_out(const home_list_t *l, const char *ieee, uint8_t ep);

// Its number, given now if it has none yet. 0: no memory, or no number left.
uint16_t home_list_aid(home_list_t *l, const char *ieee);
uint16_t home_list_ep(home_list_t *l, const char *ieee, uint8_t ep, uint8_t what);
uint16_t home_list_ep_had(const home_list_t *l, const char *ieee, uint8_t ep, uint8_t what); // or 0

// What somebody chose: {"out":["<ieee>","<ieee>/<endpoint>"],"auto":true}, each
// may be missing. NULL, or why not. Of devices that aren't known by now nothing is
// kept: know them first.
const char *home_list_put(home_list_t *l, const cJSON *body);
void home_list_json(const home_list_t *l, cJSON *o); // the same, for the page
// Adds to "out" each of "items" nobody has decided about yet and that wouldn't be
// shown by itself: new ones aren't, it has been silent for long ("quiet"), or there is
// no room for it below max.
void home_list_propose(const home_list_t *l, cJSON *o, int max);
