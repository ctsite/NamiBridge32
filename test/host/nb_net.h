// SPDX-License-Identifier: GPL-3.0-or-later
// In place of nb_net's, for the host tests: what nb_ha.c asks of it.
#pragma once
#include <stddef.h>
const char *nb_net_bridge_id(void);
void nb_net_hostname(char *out, size_t len);
