// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tasmota's Zigbee commands (docs/mqtt.md), for cmnd/<bridge>/<Command>.

#pragma once

#include "zb_net.h"

// The answer for stat/<bridge>/RESULT, or NULL when it isn't a command of
// ours. Some answers are bare text (a cJSON raw item), as Tasmota's are.
// Call it with the lock held.
cJSON *zb_cmnd(const char *command, const char *payload);
// A number, "0x1F", or ON, OFF, TOGGLE and the like.
uint32_t zb_cmnd_number(const char *text);
