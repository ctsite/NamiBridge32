# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_log.c" "src/nb_ring.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES log esp_timer freertos heap)
