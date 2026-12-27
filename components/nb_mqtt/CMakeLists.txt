# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_mqtt.c" "src/nb_mqtt_log.c" "src/nb_mqtt_rules.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common nb_board nb_log
    PRIV_REQUIRES esp-tls nb_net nb_ota nb_settings mqtt esp_timer esp_system heap log freertos)
