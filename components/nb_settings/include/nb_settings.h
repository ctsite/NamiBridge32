// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_settings: settings as JSON documents in NVS, one per area, that
// survive both upgrades and downgrades:
//
// - A version reads the keys it knows and ignores the rest.
// - When it saves, it changes only its own keys and writes every other key
//   back as it found it. So callers always load a document, edit the
//   parsed tree, and save that tree; never build a document from scratch
//   over an existing one.
// - Keys are only ever added. A missing key takes its default.
//
// Document keys (NVS keys, at most 15 characters, permanent):
//   net    Wi-Fi network              ui     UI language, time zone
//   setup  setup progress             admin  admin password hash
//   mqtt   MQTT settings              zigbee the Zigbee network's keys
//   bluetooth  whether to listen for sensors

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "nb_starts.h"
#include "nb_settings_doc.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nb_settings_init(void);

// The parsed document, or NULL when it doesn't exist. Caller frees.
cJSON *nb_settings_load(const char *key);

// Like nb_settings_load, but an empty object when the document doesn't
// exist. NULL only when a stored document can't be parsed: the caller must
// then leave it alone rather than overwrite it.
cJSON *nb_settings_load_obj(const char *key);

esp_err_t nb_settings_save(const char *key, const cJSON *doc);
esp_err_t nb_settings_erase(const char *key);
// Erase the whole nvs partition: every setting and the Wi-Fi driver's
// data. Holds the settings lock afterwards, so nothing is written before
// the caller restarts.
esp_err_t nb_settings_erase_all(void);
bool nb_settings_exists(const char *key);

// Visit every stored document key starting with `prefix` ("" for all).
typedef void (*nb_settings_key_cb)(const char *key, void *ctx);
void nb_settings_foreach(const char *prefix, nb_settings_key_cb cb, void *ctx);

// Convenience for one field of one document.
bool nb_settings_get_str(const char *key, const char *field, char *out, size_t len);
esp_err_t nb_settings_set_str(const char *key, const char *field, const char *value); // NULL removes

// ---- System records (not settings) --------------------------------------

// Incremented at every start by nb_settings_init().
// At the first start after Tasmota: takes over its Wi-Fi network and MQTT
// server (nb_tasmota.c).
// True at the first start after Tasmota ran.
bool nb_settings_from_tasmota(void);
// Whether Tasmota's own settings are in the flash. Known after the call above.
bool nb_settings_had_tasmota(void);

uint32_t nb_sys_boot_count(void);

// Record why the firmware is about to restart itself, so the next start
// can tell an update from a crash. The chip reports every deliberate
// restart only as a software reset.
void nb_sys_set_restart_reason(const char *reason);

// The reason recorded before this start ("" when none), read once at init.
const char *nb_sys_recorded_restart_reason(void);

// Why this start happened: the recorded reason, else the chip's own
// (power_on, reset_button, restart, crash, watchdog, brownout, unknown).
const char *nb_sys_restart_reason(void);

// Counts this start by its cause, and logs what the crash before it left
// behind. Once, after nb_ota_boot(): a start that only finishes an update
// isn't one.
void nb_sys_count_start(void);
// This image's starts since they were last cleared, this one included.
void nb_sys_starts(nb_starts_t *out);
void nb_sys_starts_clear(void);

// Small persistent values for the firmware's own bookkeeping (OTA
// self-test, previous version, restart reason). Not settings.
esp_err_t nb_sys_set_str(const char *key, const char *value);
bool nb_sys_get_str(const char *key, char *out, size_t len);

#ifdef __cplusplus
}
#endif
