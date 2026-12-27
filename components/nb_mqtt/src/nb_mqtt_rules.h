// SPDX-License-Identifier: GPL-3.0-or-later
//
// Topic rules with no ESP-IDF dependency (docs/mqtt.md#topics).

#pragma once

#include <stdbool.h>
#include <stddef.h>

// The longest device topic. It is also the client ID.
#define MQR_TOPIC_MAX 32

// 1 to max ASCII letters, digits, '_' or '-': what a topic level and a
// Home Assistant node ID both accept.
bool mqr_name_ok(const char *s, size_t max);

// The device topic: the stored one when valid, else nami_<bridge ID>.
void mqr_topic(const char *stored, const char *bridge_id, char *out, size_t len);

// The bridge's own commands, cmnd/<device topic>/<Command>: true with *cmd
// pointing at the command name inside topic.
bool mqr_split_dev_cmnd(const char *topic, const char *device, const char **cmd);
