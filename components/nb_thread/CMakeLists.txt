# SPDX-License-Identifier: GPL-3.0-or-later
# What a component needs can't hang on a setting: openthread's own settings are
# only there once somebody needs it. Without them it is empty.
set(ot)
if("${IDF_TARGET}" STREQUAL "esp32s3")
    set(ot openthread lwip esp_netif esp_event vfs esp_driver_uart esp_hw_support esp_system)
endif()
idf_component_register(
    SRCS "src/nb_thread.c" "src/rcp.c"
    INCLUDE_DIRS "include"
    REQUIRES nb_board esp_common
    PRIV_REQUIRES nb_bridge nb_zigbee nb_net nb_settings heap log freertos esp_timer ${ot}
    LDFRAGMENTS linker.lf)
if(CONFIG_OPENTHREAD_BORDER_ROUTER)
    # OpenThread's memory comes from the PSRAM (nb_thread.c).
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_openthread_get_alloc_caps"
        "-Wl,--wrap=_uart_set_pin6" "-Wl,--wrap=esp_vfs_select_triggered_isr"
        "-Wl,--wrap=esp_openthread_task_queue_post")
endif()
