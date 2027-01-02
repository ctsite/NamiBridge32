# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(SRCS "namibridge32.c"
                       PRIV_REQUIRES nb_settings nb_log nb_net nb_web nb_ota nb_mqtt nb_button nb_led nb_fs nb_bridge nb_thread nb_usage nb_home
                                     log esp_timer esp_psram heap mbedtls)
