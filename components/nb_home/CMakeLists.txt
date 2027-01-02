# SPDX-License-Identifier: GPL-3.0-or-later
# What a component needs can't hang on a setting, so this goes by what
# tools/build.sh says of the board. Without either SDK it is empty.
set(srcs src/nb_home.c src/home_list.c)
set(sdk)
if("$ENV{NB_HOMEKIT}")
    list(APPEND srcs src/nb_homekit.c)
    list(APPEND sdk esp_hap_core esp_hap_apple_profiles esp_hap_platform)
endif()
if("$ENV{NB_MATTER}")
    list(APPEND srcs src/nb_matter.cpp)
    list(APPEND sdk esp_matter)
endif()
if("$ENV{NB_HOMEKIT}" OR "$ENV{NB_MATTER}")
    list(APPEND sdk espressif__qrcode)
endif()
idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES nb_board esp_common
    PRIV_REQUIRES nb_bridge nb_zigbee nb_net nb_ota nb_fs nb_settings heap log freertos nvs_flash esp_timer esp_hw_support esp_event esp_netif esp_http_server mbedtls ${sdk}
    LDFRAGMENTS linker.lf)
# What they take for themselves goes to the PSRAM.
if("$ENV{NB_HOMEKIT}")
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=hap_platform_memory_malloc" "-Wl,--wrap=hap_platform_memory_calloc")
endif()
# What a bridged device is at isn't stored, its clusters are found without a search, and
# Wi-Fi isn't Matter's (nb_matter.cpp).
# By their C++ names.
if("$ENV{NB_MATTER}")
    target_link_libraries(${COMPONENT_LIB} INTERFACE
        "-Wl,--wrap=_Z21esp_matter_mem_callocjj" "-Wl,--wrap=_Z22esp_matter_mem_reallocPvj"
        "-Wl,--wrap=memp_malloc" "-Wl,--wrap=udp_recv"
        "-Wl,--wrap=_ZN10esp_matter9attribute16get_val_from_nvsEtmmR19esp_matter_attr_val"
        "-Wl,--wrap=_ZN10esp_matter9attribute16store_val_in_nvsEtmmRK19esp_matter_attr_val"
        "-Wl,--wrap=_ZN10esp_matter9attribute16erase_val_in_nvsEtmm"
        "-Wl,--wrap=_ZN4chip3app30ServerClusterInterfaceRegistry3GetERKNS0_19ConcreteClusterPathE"
        "-Wl,--wrap=_ZN4chip3app30ServerClusterInterfaceRegistry8RegisterERNS0_25ServerClusterRegistrationE"
        "-Wl,--wrap=_ZN4chip3app30ServerClusterInterfaceRegistry10UnregisterEPNS0_22ServerClusterInterfaceENS0_19ClusterShutdownTypeE"
        "-Wl,--wrap=_ZN4chip11DeviceLayer8Internal10ESP32Utils13InitWiFiStackEv"
        "-Wl,--wrap=_ZN4chip11DeviceLayer23ConnectivityManagerImpl8InitWiFiEv"
        "-Wl,--wrap=_ZN4chip11DeviceLayer23ConnectivityManagerImpl19OnWiFiPlatformEventEPKNS0_15ChipDeviceEventE")
endif()
