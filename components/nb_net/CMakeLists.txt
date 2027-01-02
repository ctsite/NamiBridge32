# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "src/nb_net.c" "src/nb_net_scan.c" "src/nb_net_dns.c" "src/nb_net_mdns.c" "src/nb_net_improv.c"
         "src/nb_net_cfg.c" "src/nb_net_rules.c" "src/nb_net_eth.c" "src/nb_net_neighbors.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_common
    PRIV_REQUIRES nb_board nb_settings esp_eth esp_hw_support esp_driver_gpio esp_wifi esp_netif esp_event esp_timer lwip log freertos esp_driver_uart
                  esp_driver_usb_serial_jtag esp_driver_spi vfs mdns)
# On a board with a cable it says which way packets go in the home's network (nb_net_eth.c).
if(CONFIG_ETH_USE_ESP32_EMAC OR CONFIG_ETH_USE_OPENETH OR CONFIG_NB_BOARD_MR5U)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ip4_route_src_hook")
endif()
# With IPv6, who sends us something is known from then on (nb_net_neighbors.c).
# Nothing of ours calls it, so the linker has to be told that it is wanted.
if(CONFIG_LWIP_HOOK_IP6_INPUT_CUSTOM)
    target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=lwip_hook_ip6_input" "-Wl,--undefined=__wrap_lwip_hook_ip6_input")
endif()
