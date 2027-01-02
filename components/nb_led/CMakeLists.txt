# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_led.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nb_board esp_driver_gpio esp_timer esp_wifi)

# The light for Wi-Fi winks when something is sent, so nb_led.c counts what goes out.
if(CONFIG_IDF_TARGET_ESP32S3)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_wifi_internal_tx" "-Wl,--wrap=esp_wifi_internal_tx_by_ref")
endif()
