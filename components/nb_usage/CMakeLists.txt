# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_usage.c" "src/nb_usage_report.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES nb_board nb_bridge nb_mqtt nb_net nb_ota nb_settings esp_http_client mbedtls esp_timer
                  esp_hw_support heap log freertos)
