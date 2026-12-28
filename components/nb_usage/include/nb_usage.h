// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_usage: usage statistics, sent once a day and only after somebody
// chose Share (docs/usage-statistics.md). Until then, and with sharing off,
// nothing leaves the bridge and no number exists for it.

#pragma once

#include <stdbool.h>

#include "cJSON.h"
#include "esp_err.h"

// Last in the start. Finds out in the background whether the project signed
// this image, which a report says. A build without CONFIG_NB_USAGE_URL doesn't
// have the feature.
void nb_usage_start(void);

// "usage" in GET /api/info: {"share","seen"}, or {"ready":false} until the
// image is checked; NULL when this image doesn't have the feature.
cJSON *nb_usage_info_json(void);

// GET /api/usage: the choice, and the report the bridge would send now. NULL
// when the feature isn't there (yet).
cJSON *nb_usage_json(void);

// share: 1 or 0, or -1 to leave the choice as it is. seen: the page has asked.
// ESP_ERR_NOT_SUPPORTED when the feature isn't there.
esp_err_t nb_usage_set(int share, bool seen);
