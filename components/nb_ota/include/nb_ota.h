// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_ota: firmware updates from the project's releases or by upload,
// signed, with rollback when a new image doesn't come up
// (docs/firmware-update.md, docs/http-api.md#firmware).

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NB_OTA_IDLE = 0,
    NB_OTA_DOWNLOAD,
    NB_OTA_UPLOAD,
    NB_OTA_VERIFY,
    NB_OTA_RESTART,
    NB_OTA_CONFIRM,  // a new image runs and the self-test has not passed yet
    NB_OTA_DONE,
    NB_OTA_REJECTED,
} nb_ota_phase_t;

// Early in boot: goes back from a version nobody can reach, finishes an update,
// notes whether this image is still on trial, and gives the start a deadline.
void nb_ota_boot(void);
// The last step of the start: ends its deadline, and begins the self-test when
// this image is on trial.
void nb_ota_started(void);
// Tasmota ran before this start: the version has to find a network, or Tasmota
// comes back. Until then nothing of Tasmota's is written over.
void nb_ota_after_tasmota(void);
bool nb_ota_is_after_tasmota(void);

const char *nb_ota_chip_name(void);   // "ESP32"
const char *nb_ota_build_name(void);  // "zbgw03"
const char *nb_ota_version(void);

cJSON *nb_ota_firmware_json(void);    // GET /api/firmware
cJSON *nb_ota_progress_json(void);    // "ota" in /api/firmware

// Where releases are looked for: the address of a release.json, "" for the
// build's own. NULL, or why not.
const char *nb_ota_set_source(const char *url);
// The channel of the build's own source, "stable" or "beta": NULL, or
// "bad_channel", "busy", "storage".
const char *nb_ota_set_channel(const char *id);
// Whether only versions with the project's signature are installed: yes, unless
// somebody has said otherwise. False when it couldn't be stored.
bool nb_ota_set_signed_only(bool on);

// Ask the release source for the latest release: {"latest", "available",
// "notes"}. ESP_ERR_INVALID_STATE without Wi-Fi, ESP_FAIL when the source
// can't be read.
esp_err_t nb_ota_check(cJSON **result);
// The bridge looks once a day by itself. Whether that, or the last check,
// found a newer version with a file for this build, and which; else "".
bool nb_ota_update(char *out, size_t len);
// Whether the bridge has nothing more important to do than to look now.
void nb_ota_idle(bool (*cb)(void));
// Whether now is a moment for such a thing: online, no update and no self-test,
// enough memory for TLS, and the bridge has nothing more important to do.
bool nb_ota_good_moment(void);
// One connection of the bridge's own at a time, since TLS takes some 40 KB:
// waits for the turn, false when it didn't come. Then nb_ota_turn_end().
bool nb_ota_turn(uint32_t wait_ms);
void nb_ota_turn_end(void);
const char *nb_ota_channel(void);     // "stable" or "beta"
const char *nb_ota_layout(void);      // "two", "single" or "none" (slots)
// Whether the running image carries the project's signature: 1 or 0, below 0
// when it couldn't be read now. Reads all of it, on the caller's task.
int nb_ota_official(void);
#if CONFIG_NB_BOARD_EMULATOR
void nb_ota_source(char *out, size_t len);
#endif
// Download and install the latest release in the background (checks first
// when needed). ESP_ERR_INVALID_STATE while busy, ESP_ERR_NOT_FOUND when
// there is no newer release with a file for this build.
esp_err_t nb_ota_install_latest(void);

// Called when an update begins, to store what a restart would lose and to give
// memory back.
void nb_ota_before(void (*cb)(void));

// An uploaded image, streamed in. err gets the stable error code. `foreign`
// takes another firmware, such as Tasmota's: the way back.
esp_err_t nb_ota_upload_begin(size_t size, bool foreign, char *err, size_t err_len);
esp_err_t nb_ota_upload_write(const void *data, size_t len, char *err, size_t err_len);
esp_err_t nb_ota_upload_end(char *err, size_t err_len); // then the bridge restarts
void nb_ota_upload_abort(void);

bool nb_ota_busy(void);

// Room for a file that is needed for a while, behind the running image in
// flash. Written in order from 0 on, then read where it is until it is dropped.
size_t nb_ota_spare(void);
esp_err_t nb_ota_spare_write(size_t at, const void *data, size_t len);
const void *nb_ota_spare_map(size_t size);
void nb_ota_spare_drop(void *image);

// Restarts into Tasmota's safeboot app, where the flash has one. NULL, or why not.
const char *nb_ota_rescue(void);

// Restarts and changes a board with one slot to two, which takes the place of
// Tasmota's safeboot app. NULL, or why not.
const char *nb_ota_split(void);
// Whether the bridge is about to do that by itself, as the end of its
// installation, and restarts once more for it.
bool nb_ota_finishing(void);

typedef void (*nb_ota_listener_t)(void *ctx);
void nb_ota_set_listener(nb_ota_listener_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
