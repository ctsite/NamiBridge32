// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of ESP-IDF's: the host tests keep no log.

#pragma once

#define ESP_LOGE(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGI(tag, ...) ((void)(tag))
