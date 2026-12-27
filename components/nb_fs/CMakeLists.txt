# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_fs.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_partition
    PRIV_REQUIRES log)
