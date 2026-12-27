# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_ota.c" "src/nb_ota_rules.c" "src/nb_ota_slot.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES nb_board nb_fs nb_net nb_settings app_update bootloader_support esp_app_format esp_timer log freertos
                  esp_http_client esp_partition esp_rom spi_flash mbedtls heap)
# Which key is the project's, where ESP-IDF would ask the version that runs (nb_ota_slot.c).
if(CONFIG_SECURE_SIGNED_APPS_RSA_SCHEME)
    target_add_binary_data(${COMPONENT_LIB} "${PROJECT_DIR}/certs/signing_key_rsa_digest.bin" BINARY)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_secure_boot_init_checks")
endif()
