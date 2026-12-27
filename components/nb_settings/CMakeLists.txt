# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_settings.c" "src/nb_settings_doc.c" "src/nb_tasmota.c" "src/nb_tasmota_text.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES nvs_flash log freertos esp_rom)
