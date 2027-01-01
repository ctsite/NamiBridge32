// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ethernet, on boards that have it. It runs beside Wi-Fi and is the
// preferred route while it has an address: net_active() names it then, and the
// default route and the DNS servers go with that (net_way_out() in nb_net.c). That
// is for what is beyond the home's network; __wrap_ip4_route_src_hook() is for
// what is in it.

#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "nb_board.h"
#include "nb_net_priv.h"

#ifdef USE_ETHERNET

#include "driver/gpio.h"
#include "esp_eth.h"
#include "esp_netif_net_stack.h"
#include "freertos/task.h"
#include "lwip/ip4.h"
#include "lwip/netif.h"
#if CONFIG_NB_BOARD_EMULATOR
#include "esp_eth_mac_openeth.h"
#elif NB_ETH_W5500
#include "driver/spi_master.h"
#include "esp_eth_mac_w5500.h"
#include "esp_eth_phy_w5500.h"
#else
#include "esp_eth_phy_lan87xx.h"
#endif

static const char *TAG = "eth";

// The station's is 100 (ESP_NETIF_INHERENT_DEFAULT_WIFI_STA).
#define ETH_ROUTE_PRIO 150

// Cable and Wi-Fi are in the same network at home, and lwIP takes the first
// interface it finds for an address in there, which is the one that was added
// last: Wi-Fi. So the cable is named here for everything that doesn't say
// itself where it goes out, as the answers to a page do. In lwIP's task or with
// its lock held, for each packet and each new connection.
struct netif *__real_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest);
struct netif *__wrap_ip4_route_src_hook(const ip4_addr_t *src, const ip4_addr_t *dest)
{
    struct netif *n = __real_ip4_route_src_hook(src, dest);
    if (n || !src || !ip4_addr_isany(src) || !g_net.eth_ip) {
        return n;
    }
    struct netif *eth = esp_netif_get_netif_impl(g_net.eth);
    return eth && netif_is_up(eth) && netif_is_link_up(eth) && !ip4_addr_isany_val(*netif_ip4_addr(eth)) &&
           ip4_addr_net_eq(dest, netif_ip4_addr(eth), netif_ip4_netmask(eth)) ? eth : NULL;
}

static void on_eth_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    (void)data;
    switch (id) {
    case ETHERNET_EVENT_CONNECTED:
        g_net.eth_link = true;
#if CONFIG_LWIP_IPV6
        esp_netif_create_ip6_linklocal(g_net.eth);
#endif
        net_way_out(); // ESP-IDF's own handler comes before this one and has started DHCP
        ESP_LOGI(TAG, "Cable connected");
        net_notify();
        break;
    case ETHERNET_EVENT_DISCONNECTED:
    case ETHERNET_EVENT_STOP:
        if (g_net.eth_link) {
            ESP_LOGW(TAG, "Cable disconnected%s", g_net.got_ip ? "; Wi-Fi carries the traffic" : "");
        }
        g_net.eth_link = false;
        g_net.eth_ip = false;
        net_lost();
        net_notify();
        break;
    default:
        break;
    }
}

static void on_eth_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id == IP_EVENT_ETH_LOST_IP) {
        g_net.eth_ip = false;
        net_lost();
        net_notify();
        return;
    }
    const ip_event_got_ip_t *ev = data;
    g_net.eth_ip = true;
    ESP_LOGI(TAG, "Address " IPSTR "%s", IP2STR(&ev->ip_info.ip), g_net.got_ip ? "; preferred over Wi-Fi" : "");
    net_up();
    net_notify();
}

static esp_eth_mac_t *new_mac(void)
{
    eth_mac_config_t mac = ETH_MAC_DEFAULT_CONFIG();
#if CONFIG_NB_BOARD_EMULATOR
    return esp_eth_mac_new_openeth(&mac);
#elif NB_ETH_W5500
    // A chip of its own on SPI, which says by a pin that something came.
    const spi_bus_config_t bus = {
        .miso_io_num = NB_ETH_MISO, .mosi_io_num = NB_ETH_MOSI, .sclk_io_num = NB_ETH_SCLK, .quadwp_io_num = -1, .quadhd_io_num = -1,
    };
    spi_device_interface_config_t dev = {
        .mode = 0, .clock_speed_hz = 20 * 1000 * 1000, .queue_size = 20, .spics_io_num = NB_ETH_CS,
    };
    esp_err_t err = gpio_install_isr_service(0);
    if ((err != ESP_OK && err != ESP_ERR_INVALID_STATE) || spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) {
        return NULL;
    }
    eth_w5500_config_t w5500 = ETH_W5500_DEFAULT_CONFIG(SPI2_HOST, &dev);
    w5500.base.int_gpio_num = NB_ETH_INT;
    return esp_eth_mac_new_w5500(&w5500, &mac);
#else
    eth_esp32_emac_config_t emac = ETH_ESP32_EMAC_DEFAULT_CONFIG();
    emac.smi_gpio.mdc_num = NB_ETH_MDC;
    emac.smi_gpio.mdio_num = NB_ETH_MDIO;
    emac.clock_config.rmii.clock_mode = EMAC_CLK_OUT;
    emac.clock_config.rmii.clock_gpio = NB_ETH_CLK_OUT;
    return esp_eth_mac_new_esp32(&emac, &mac);
#endif
}

static esp_eth_phy_t *new_phy(void)
{
    eth_phy_config_t phy = ETH_PHY_DEFAULT_CONFIG();
    phy.reset_gpio_num = -1;
#if CONFIG_NB_BOARD_EMULATOR
    phy.phy_addr = 1;
    phy.autonego_timeout_ms = 100;
    return esp_eth_phy_new_generic(&phy);
#elif NB_ETH_W5500
    phy.reset_gpio_num = NB_ETH_RESET;
    return esp_eth_phy_new_w5500(&phy);
#else
    phy.phy_addr = NB_ETH_PHY_ADDR;
    return esp_eth_phy_new_lan87xx(&phy);
#endif
}

static void power_up(void)
{
#ifdef NB_ETH_POWER
    // The pin feeds the PHY's supply; a restart must not leave it half reset.
    gpio_config_t io = {.pin_bit_mask = 1ULL << NB_ETH_POWER, .mode = GPIO_MODE_OUTPUT};
    gpio_config(&io);
    gpio_set_level(NB_ETH_POWER, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(NB_ETH_POWER, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
#endif
}

// A board whose Ethernet doesn't start still runs over Wi-Fi.
void net_eth_start(void)
{
    power_up();
    esp_eth_mac_t *mac = new_mac();
    esp_eth_phy_t *phy = new_phy();
    esp_eth_handle_t eth = NULL;
    esp_eth_config_t cfg = ETH_DEFAULT_CONFIG(mac, phy);
    esp_err_t err = mac && phy ? esp_eth_driver_install(&cfg, &eth) : ESP_ERR_NO_MEM;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ethernet doesn't start: %s", esp_err_to_name(err));
        if (phy) {
            phy->del(phy);
        }
        if (mac) {
            mac->del(mac);
        }
        return;
    }
    uint8_t addr[6];
    esp_read_mac(addr, ESP_MAC_ETH);
    esp_eth_ioctl(eth, ETH_CMD_S_MAC_ADDR, addr);

    esp_netif_inherent_config_t base = ESP_NETIF_INHERENT_DEFAULT_ETH();
    base.route_prio = ETH_ROUTE_PRIO;
    esp_netif_config_t nc = {.base = &base, .stack = ESP_NETIF_NETSTACK_DEFAULT_ETH};
    g_net.eth = esp_netif_new(&nc);
    if (!g_net.eth || esp_netif_attach(g_net.eth, esp_eth_new_netif_glue(eth)) != ESP_OK) {
        ESP_LOGE(TAG, "Ethernet has no network interface");
        return;
    }
    esp_netif_set_hostname(g_net.eth, g_net.host);
    esp_event_handler_register(ETH_EVENT, ESP_EVENT_ANY_ID, on_eth_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_GOT_IP, on_eth_ip, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_ETH_LOST_IP, on_eth_ip, NULL);
    net_ipv4_prepare_eth();
    err = esp_eth_start(eth);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ethernet doesn't start: %s", esp_err_to_name(err));
    }
}

#else // no USE_ETHERNET

void net_eth_start(void)
{
}

#endif
