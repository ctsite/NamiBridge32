// SPDX-License-Identifier: GPL-3.0-or-later
//
// Where a new image goes, in either layout Tasmota leaves behind:
//
//  - two slots: the other one, and the bootloader switches over;
//  - one slot beside Tasmota's "safeboot" app: the image waits behind the
//    running one, in the same slot. After a restart, before anything else
//    runs, it is copied over the running one by code that needs no flash.
//    Tasmota's bootloader starts a half-written image without a look at its
//    hash, so the safeboot app is selected first, and the slot again only
//    once every byte was read back. A power cut in between ends in
//    Tasmota's safeboot, which takes an upload.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// "two" or "single"; "none" when the table has no slot for updates.
const char *slot_layout(void);
// The largest image that fits now.
size_t slot_room(void);

// Write an image of exactly `size` bytes. `foreign`: another firmware,
// whose signature isn't checked; only with two slots. `any`: one of this
// firmware may do without the project's signature, as long as it is whole.
esp_err_t slot_begin(size_t size, bool foreign, bool any);
esp_err_t slot_write(const void *data, size_t len);
// Checks what was written and selects it for the next start.
// ESP_ERR_OTA_VALIDATE_FAILED when the image or its signature is wrong.
esp_err_t slot_end(void);
// Whether the one just refused has a signature at all, and so a wrong one.
bool slot_signed(void);
// That one can't be started any more, whatever goes back to the other slot later.
void slot_drop(void);

// Whether the running image carries the project's signature; below 0 without the
// memory to find out.
int slot_official(void);

// At boot, once the settings can be read: finishes a waiting update. Doesn't
// return when there was one. False: two slots were asked for (below), and this
// board can't have them.
bool slot_apply(void);

// Whether a board with one slot can have two, as a new installation has, in the
// place of Tasmota's rescue system. slot_split() has it done at the next start,
// by slot_apply().
bool slot_can_split(void);
esp_err_t slot_split(void);

// The other of two slots at the next start: a version of ours, or the
// Tasmota this was installed from, which has no signature.
esp_err_t slot_select_other(void);
// Tasmota's safeboot app at the next start.
bool slot_has_rescue(void);
esp_err_t slot_select_rescue(void);
