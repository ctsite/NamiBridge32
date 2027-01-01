// SPDX-License-Identifier: GPL-3.0-or-later
//
// A border router for Thread, on a board whose second radio is free for it
// (USE_THREAD): the home's network and a Thread network reach each other
// through the bridge. Thread's devices themselves belong to whoever adds them,
// Home Assistant for example; the bridge only carries.
//
// Everything that changes something returns NULL, or why not (stable codes,
// docs/http-api.md).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "nb_features.h"

#ifdef USE_THREAD

void nb_thread_start(void);         // once, after the network
cJSON *nb_thread_json(void);        // GET thread
const char *nb_thread_switch(bool on);

// The network with its keys, for other border routers and whoever adds devices.
// NULL while there is none.
cJSON *nb_thread_network_json(void);
const char *nb_thread_network_set(const char *dataset); // another's, in hex
const char *nb_thread_network_new(void);

// New firmware for the radio, as nb_bridge_radio_begin() and its like.
const char *nb_thread_radio_begin(const uint8_t *head, size_t n, size_t total);
const char *nb_thread_radio_write(const uint8_t *data, size_t n);
const char *nb_thread_radio_end(bool complete);

#else

static inline void nb_thread_start(void) {}

#endif
