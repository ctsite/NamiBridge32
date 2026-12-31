// SPDX-License-Identifier: GPL-3.0-or-later
// In place of nb_net's, for the host tests: what nb_ha.c asks of it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
const char *nb_net_bridge_id(void);
void nb_net_hostname(char *out, size_t len);
bool nb_net_connected(void);
bool nb_net_knows(uint32_t addr);
