# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_settings.c" "src/nb_settings_doc.c" "src/nb_tasmota.c" "src/nb_tasmota_text.c"
         "src/nb_crash.c" "src/nb_starts.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES nvs_flash log freertos esp_rom esp_app_format esp_timer esp_system soc)
# nb_crash.c notes what a crash was before ESP-IDF prints it and restarts.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler" "-u __wrap_esp_panic_handler")
