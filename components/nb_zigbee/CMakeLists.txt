# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRC_DIRS "src"
    INCLUDE_DIRS "include"
    REQUIRES nb_board
    LDFRAGMENTS linker.lf)
