// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of the component's: the test has the files.

#pragma once

#include <stddef.h>

#include "esp_err.h"

char *nb_fs_read(const char *name, size_t max, size_t *len);
esp_err_t nb_fs_write(const char *name, const void *data, size_t len);
