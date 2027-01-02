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
