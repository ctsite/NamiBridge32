// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of ESP-IDF's: the host tests keep no log, but what would be in it is
// compiled.

#pragma once

#include <stdio.h>

#define ESP_LOGE(tag, ...) ((void)(tag), (void)(0 && printf(__VA_ARGS__)))
#define ESP_LOGW(tag, ...) ((void)(tag), (void)(0 && printf(__VA_ARGS__)))
#define ESP_LOGI(tag, ...) ((void)(tag), (void)(0 && printf(__VA_ARGS__)))
