// SPDX-License-Identifier: GPL-3.0-or-later
// In place of ESP-IDF's, for the host tests: what nb_ha.c reads of it.
#pragma once
typedef struct {
    char version[32];
} esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
