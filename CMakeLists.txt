# SPDX-License-Identifier: GPL-3.0-or-later
#
# NamiBridge32 firmware. The build directory and sdkconfig go outside
# the source tree (see README.md).

cmake_minimum_required(VERSION 3.16)

# HomeKit's and Matter's SDKs, when tools/build.sh says that this board has them.
# The manifests of components ask for the second one, set or not.
foreach(sdk NB_HOMEKIT NB_MATTER)
    if(NOT DEFINED ENV{${sdk}})
        set(ENV{${sdk}} 0)
    endif()
endforeach()
if("$ENV{NB_HOMEKIT}")
    list(APPEND EXTRA_COMPONENT_DIRS "$ENV{HOMEKIT_PATH}/components/homekit")
endif()
if("$ENV{NB_MATTER}")
    set(ESP_MATTER_PATH $ENV{ESP_MATTER_PATH})
    set(MATTER_SDK_PATH ${ESP_MATTER_PATH}/connectedhomeip/connectedhomeip)
    list(APPEND EXTRA_COMPONENT_DIRS "${MATTER_SDK_PATH}/config/esp32/components" "${ESP_MATTER_PATH}/components")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

if("$ENV{NB_MATTER}")
    idf_build_set_property(CXX_COMPILE_OPTIONS "-std=gnu++17;-Os;-DCHIP_HAVE_CONFIG_H;-Wno-overloaded-virtual" APPEND)
    idf_build_set_property(COMPILE_OPTIONS "-Wno-format-nonliteral;-Wno-format-security" APPEND)
endif()

# Only the components main/ pulls in are built.
idf_build_set_property(MINIMAL_BUILD ON)

# QEMU runs the two cores as two threads of this computer, and Apple's chips
# may show one thread's writes to another out of order. A lock then seems free
# before its count is 0, and FreeRTOS stops at "assert failed" now and then.
# This makes it write in order; the ESP32 itself always does.
if("${NB_BOARD}" MATCHES "^emulator")
    idf_build_set_property(C_COMPILE_OPTIONS "-DCONFIG_SPIRAM_WORKAROUND_NEED_VOLATILE_SPINLOCK=1" APPEND)
endif()

# What the component manager found for another chip, or another set of SDKs, isn't the same.
# A trial with other options than the board's keeps its own beside the build.
if("${NB_BOARD}" STREQUAL "mr5u" AND "$ENV{NB_HOMEKIT}" AND "$ENV{NB_MATTER}")
    idf_build_set_property(DEPENDENCIES_LOCK "dependencies.lock.mr5u")
elseif("$ENV{NB_HOMEKIT}" OR "$ENV{NB_MATTER}")
    idf_build_set_property(DEPENDENCIES_LOCK "${CMAKE_BINARY_DIR}/dependencies.lock")
elseif("${IDF_TARGET}" STREQUAL "esp32s3")
    idf_build_set_property(DEPENDENCIES_LOCK "dependencies.lock.esp32s3")
endif()

project(namibridge32)

# How long esp-mqtt waits for the broker; the header says why.
idf_component_get_property(mqtt_lib espressif__mqtt COMPONENT_LIB)
target_compile_options(${mqtt_lib} PRIVATE -include ${CMAKE_SOURCE_DIR}/components/nb_mqtt/esp_mqtt_wait.h)
idf_component_get_property(httpd_lib esp_http_server COMPONENT_LIB)
target_compile_options(${httpd_lib} PRIVATE -include ${CMAKE_SOURCE_DIR}/components/nb_web/httpd_ipv4.h)

# ESP-IDF 6 makes every warning an error, and esp-matter gives texts to pointers
# that could change them.
if("$ENV{NB_MATTER}")
    idf_component_get_property(matter_lib esp_matter COMPONENT_LIB)
    target_compile_options(${matter_lib} PRIVATE -Wno-error=write-strings)
endif()
