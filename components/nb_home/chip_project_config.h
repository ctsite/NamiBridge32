// SPDX-License-Identifier: GPL-3.0-or-later
//
// For Matter's SDK itself (CONFIG_CHIP_PROJECT_CONFIG), read before its defaults.

#pragma once

// While the bridge can be added it is announced by its name, so that an app lists
// it by that. The SDK takes the name from a macro; nb_matter.cpp fills it in.
#define CHIP_DEVICE_CONFIG_ENABLE_COMMISSIONABLE_DEVICE_NAME 1
#ifdef __cplusplus
extern "C" {
#endif
extern char nb_matter_device_name[33];
#ifdef __cplusplus
}
#endif
#define CHIP_DEVICE_CONFIG_DEVICE_NAME nb_matter_device_name

// An answer waits here until it was confirmed. The SDK counts with lwIP's pool of 16
// packets, which there isn't on an ESP32 (nb_matter.cpp): from the 16th command under
// way on, what was asked for was done and the answer never sent.
#define CHIP_CONFIG_RMP_RETRANS_TABLE_SIZE CHIP_CONFIG_MAX_EXCHANGE_CONTEXTS

// What has changed since the last report. With the SDK's 8 a scene for more lamps than
// that became "everything has changed", and for seven seconds the whole home was told
// anew. Each lamp may change two or three things.
#define CHIP_IM_SERVER_MAX_NUM_DIRTY_SET 192

// How far behind the newest number a message may be and still be looked at. With
// Matter's 32 one that was lost on the way is taken for one that was here before when
// it is sent again a third of a second later, beside forty others: it is confirmed, and
// the lamp stays as it was. Each that was seen is remembered, so nothing counts twice.
#define CHIP_CONFIG_MESSAGE_COUNTER_WINDOW_SIZE 256
