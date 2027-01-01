# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_bridge.c" "src/carry.c" "src/mi_cloud.c" "src/nb_carry.c" "src/nb_circuits.c" "src/nb_groups.c" "src/nb_ha.c" "src/nb_keys.c" "src/nb_kinds.c" "src/nb_lamps.c" "src/nb_mi_cloud.c" "src/nb_move.c" "src/nb_names.c" "src/nb_near.c" "src/near_names.c" "src/nb_out.c" "src/nb_radio_uart.c"
         "src/nb_radio_update.c" "src/nb_relay.c" "src/relay.c" "src/nb_restarts.c" "src/nb_sensors.c" "src/nb_tas_client.c" "src/nb_topics.c" "src/nb_yeelight.c" "src/yeelight.c"
    INCLUDE_DIRS "include"
    REQUIRES nb_zigbee nb_rules
    PRIV_REQUIRES nb_ble nb_board nb_fs nb_mqtt nb_net nb_settings esp-tls esp_http_client esp_driver_uart
                  esp_driver_gpio esp_app_format esp_timer esp_system lwip log freertos mbedtls
    LDFRAGMENTS linker.lf)
# Watches in the tests that no file is opened with the bridge's lock held (nb_bridge.c).
if(CONFIG_NB_BOARD_EMULATOR)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=open")
endif()
