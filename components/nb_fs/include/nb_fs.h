// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_fs: what grows (devices, names, triggers, drivers) as files under
// /fs/nami. The file system is the one Tasmota left: LittleFS on the
// partition named "spiffs", with whatever Tasmota kept there, which stays.
// Where that partition has more than 320 KB, only its end is used: with one
// app slot of 1856 KB the room before it is what lets the bridge update
// itself (nb_ota_slot.c). A board with our own table (partitions_16mb.csv) has
// all of it.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "esp_err.h"
#include "esp_partition.h"

#define NB_FS_DIR "/fs/nami"

// Mounts it. With format an unreadable one is formatted; without, there may be
// something of Tasmota's. Again when it is ready does nothing.
esp_err_t nb_fs_init(bool format);
bool nb_fs_ready(void);
// The part of the flash it uses, also before it is mounted; NULL: none.
const esp_partition_t *nb_fs_area(void);
void nb_fs_usage(size_t *total, size_t *used);

// A whole file, ended by a 0. NULL when it isn't there or is over max.
char *nb_fs_read(const char *name, size_t max, size_t *len);
// Replaces a file in one step: whoever reads it gets the old one or the new
// one, also after a power cut.
esp_err_t nb_fs_write(const char *name, const void *data, size_t len);
esp_err_t nb_fs_remove(const char *name);
// The same in parts: write to f, then commit it or give it up.
FILE *nb_fs_begin(const char *name);
esp_err_t nb_fs_commit(const char *name, FILE *f, bool ok);
// Every file of a folder ("drivers"), which is made when it isn't there.
void nb_fs_list(const char *dir, void (*each)(const char *file, size_t size, void *ctx), void *ctx);
