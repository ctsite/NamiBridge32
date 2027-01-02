// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_home: shows the bridge's devices in the app of a smart home, by HomeKit
// (Apple Home) or by Matter, never both (docs/smart-home.md). Errors are stable
// codes, NULL when fine; without USE_HOME everything is "not_supported".

#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "nb_features.h"

void nb_home_start(void);           // after the bridge and the network
// Before all settings and files are erased: nothing is written from then on.
void nb_home_erase(void);

// {"platform":"off","shown":0,...}; NULL where no board has it.
cJSON *nb_home_json(void);
// {"platform":"off"|"homekit"|"matter"}; *restart: one has to follow.
const char *nb_home_set(const cJSON *body, bool *restart);

// What is shown, for this platform or, with NULL, for the one that is on.
const char *nb_home_devices_json(const char *platform, cJSON **out);
const char *nb_home_devices_put(const cJSON *body);

// Shown to whoever may see it: with the code anybody can add the bridge. Asking
// for it opens pairing for a while.
const char *nb_home_pairing_json(cJSON **out);
// One app's (Matter), or with -1 all of them; *restart: the bridge does it by itself.
const char *nb_home_unpair(int id, int *removed, bool *restart);
