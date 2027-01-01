idf_component_register(SRC_DIRS "src" INCLUDE_DIRS "include" PRIV_REQUIRES nb_board LDFRAGMENTS linker.lf)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra)
