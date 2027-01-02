# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_led.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nb_board esp_driver_gpio esp_timer)
