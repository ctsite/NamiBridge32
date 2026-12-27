# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/ble_adv.c" "src/lamp_codec.c" "src/nb_ble.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nb_board bt lwip log freertos mbedtls)
