// SPDX-License-Identifier: GPL-3.0-or-later
//
// Put in front of esp-mqtt's own source by the project's CMakeLists.txt.
//
// esp-mqtt waits this long for the broker before it sends the next queued
// message, and gives up the connection when the rest of a message it has begun
// to read doesn't come within the same time. The first has to be short, or
// messages leave slowly; the second long, since Wi-Fi loses packets and a lost
// one takes a while to come again. The macro is used in one place, where
// `client` is at hand.
#pragma once

#include "mqtt_config.h"

#undef MQTT_POLL_READ_TIMEOUT_MS
#define MQTT_POLL_READ_TIMEOUT_MS \
    (client->mqtt_state.inbound_message.read_len ? 5000 : CONFIG_MQTT_POLL_READ_TIMEOUT_MS)
