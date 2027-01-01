# SPDX-License-Identifier: GPL-3.0-or-later
#
# NamiBridge32 firmware. The build directory and sdkconfig go outside
# the source tree (see README.md).

cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Only the components main/ pulls in are built.
idf_build_set_property(MINIMAL_BUILD ON)

# QEMU runs the two cores as two threads of this computer, and Apple's chips
# may show one thread's writes to another out of order. A lock then seems free
# before its count is 0, and FreeRTOS stops at "assert failed" now and then.
# This makes it write in order; the ESP32 itself always does.
if("${NB_BOARD}" MATCHES "^emulator")
    idf_build_set_property(C_COMPILE_OPTIONS "-DCONFIG_SPIRAM_WORKAROUND_NEED_VOLATILE_SPINLOCK=1" APPEND)
endif()

# What the component manager found for another chip isn't the same.
if("${IDF_TARGET}" STREQUAL "esp32s3")
    idf_build_set_property(DEPENDENCIES_LOCK "dependencies.lock.esp32s3")
endif()

project(namibridge32)

# How long esp-mqtt waits for the broker; the header says why.
idf_component_get_property(mqtt_lib espressif__mqtt COMPONENT_LIB)
target_compile_options(${mqtt_lib} PRIVATE -include ${CMAKE_SOURCE_DIR}/components/nb_mqtt/esp_mqtt_wait.h)
idf_component_get_property(httpd_lib esp_http_server COMPONENT_LIB)
target_compile_options(${httpd_lib} PRIVATE -include ${CMAKE_SOURCE_DIR}/components/nb_web/httpd_ipv4.h)
