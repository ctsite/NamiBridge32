# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_web.c" "src/nb_web_api.c" "src/nb_web_auth.c" "src/nb_web_json.c" "src/nb_web_pbkdf2.c"
         "src/nb_web_hmac.c" "src/nb_web_zigbee.c" "src/nb_web_home.c" "src/nb_web_wait.c" "src/nb_web_news.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nb_board nb_bridge nb_settings nb_log nb_net nb_mqtt nb_ota nb_thread nb_usage nb_home
                  esp_http_server esp_timer esp_system esp_app_format esp_hw_support heap mbedtls lwip log
                  freertos spi_flash)

# The one-file web UI, built from web/src/ and the language data in i18n/
# by tools/build_web.py at build time.
idf_build_get_property(python PYTHON)
set(page_dir "${CMAKE_CURRENT_BINARY_DIR}/page")
set(page "${page_dir}/index.html.gz")
file(GLOB_RECURSE page_sources CONFIGURE_DEPENDS
    "${PROJECT_DIR}/web/src/*" "${PROJECT_DIR}/web/icon.svg" "${PROJECT_DIR}/web/touch-icon.png" "${PROJECT_DIR}/i18n/ui/*")
set(limit)
if(CONFIG_IDF_TARGET_ESP32S3) # the SLZB-MR5U, with 16 MB of flash
    set(limit --limit 256)
endif()
set(without)
if(NOT CONFIG_NB_ZIGBEE_MOVE)
    set(without --without move)
endif()
if(NOT CONFIG_NB_BLUETOOTH_AROUND)
    list(APPEND without --without around)
endif()
if(NOT CONFIG_NB_DEVICE_TOPICS)
    list(APPEND without --without topics)
endif()
if(NOT CONFIG_NB_CIRCUITS)
    list(APPEND without --without circuits)
endif()
if(NOT CONFIG_NB_RESTART_LOG)
    list(APPEND without --without restarts)
endif()
if(NOT CONFIG_NB_MQTT_LOG)
    list(APPEND without --without mqttlog)
endif()
if(NOT CONFIG_NB_HA_DISCOVERY)
    list(APPEND without --without ha)
endif()
if(NOT CONFIG_NB_WIFI_BACKUP)
    list(APPEND without --without relay)
endif()
if(CONFIG_NB_BOARD_ZBBPRO) # its CC2652P is a coordinator only (nb_features.h)
    list(APPEND without --without repeater)
endif()
if(NOT CONFIG_NB_THREAD)
    list(APPEND without --without thread)
endif()
if(NOT CONFIG_NB_HOMEKIT AND NOT CONFIG_NB_MATTER)
    list(APPEND without --without home)
endif()
if(NOT CONFIG_NB_TUYA_SETTINGS)
    list(APPEND without --without tuya)
endif()
if(NOT CONFIG_NB_DEVICE_UPDATES)
    list(APPEND without --without updates)
endif()
if(NOT CONFIG_NB_READ_LATER)
    list(APPEND without --without wake)
endif()
if(NOT CONFIG_NB_YEELIGHT)
    list(APPEND without --without yeelight)
endif()
if(NOT CONFIG_NB_BLUETOOTH_KEYS)
    list(APPEND without --without keys)
endif()
if(CONFIG_NB_USAGE_URL STREQUAL "")
    list(APPEND without --without usage)
endif()
if(CONFIG_NB_BOARD_EMULATOR)
    list(APPEND without --warn-size) # it has every part at once, which no board does
endif()
add_custom_command(
    OUTPUT "${page}"
    COMMAND ${python} "${PROJECT_DIR}/tools/build_web.py" --out "${page_dir}" ${limit} ${without}
    DEPENDS ${page_sources} "${PROJECT_DIR}/i18n/languages.json" "${PROJECT_DIR}/tools/build_web.py"
            "${PROJECT_DIR}/tools/i18n.py" "${PROJECT_DIR}/tools/shrink_page.mjs"
    COMMENT "Building the web UI"
    VERBATIM)
add_custom_target(nb_web_page DEPENDS "${page}")
add_dependencies(${COMPONENT_LIB} nb_web_page)
target_add_binary_data(${COMPONENT_LIB} "${page}" BINARY DEPENDS nb_web_page)
