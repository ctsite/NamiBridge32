// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_led.h"

#include "nb_board.h"
#include "sdkconfig.h"

#if CONFIG_IDF_TARGET_ESP32S3 // the board with lights, and its emulator (CMakeLists.txt)

#include "esp_private/wifi.h"

// What went out by Wi-Fi as a station. lwIP hands over every packet here.
static volatile uint32_t s_sent;

int __real_esp_wifi_internal_tx(wifi_interface_t ifx, void *buffer, uint16_t len);
int __wrap_esp_wifi_internal_tx(wifi_interface_t ifx, void *buffer, uint16_t len)
{
    s_sent += ifx == WIFI_IF_STA;
    return __real_esp_wifi_internal_tx(ifx, buffer, len);
}

esp_err_t __real_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buffer, size_t len, void *netstack_buf);
esp_err_t __wrap_esp_wifi_internal_tx_by_ref(wifi_interface_t ifx, void *buffer, size_t len, void *netstack_buf)
{
    s_sent += ifx == WIFI_IF_STA;
    return __real_esp_wifi_internal_tx_by_ref(ifx, buffer, len, netstack_buf);
}

#endif

#if defined(NB_LED_POWER) && defined(NB_LED_WIFI)

#include "driver/gpio.h"
#include "esp_timer.h"

static nb_led_wifi_t (*s_wifi)(void);
static nb_led_wifi_t s_is;
static uint32_t s_ms; // in this state
static nb_led_winks_t s_winks;

static void light(int pin, bool on)
{
    gpio_set_level(pin, on);
}

static bool output(int pin, bool on)
{
    light(pin, on); // before it is an output, or it would flash
    return gpio_config(&(gpio_config_t){.pin_bit_mask = 1ULL << pin, .mode = GPIO_MODE_OUTPUT}) == ESP_OK;
}

static void tick(void *arg)
{
    (void)arg;
    const nb_led_wifi_t is = s_wifi();
    s_ms = is == s_is ? s_ms + NB_LED_TICK_MS : 0;
    s_is = is;
    const bool dark = nb_led_winks(&s_winks, s_sent);
    light(NB_LED_WIFI, nb_led_wifi_lit(is, s_ms) && !(dark && is == NB_LED_WIFI_JOINED));
}

void nb_led_power(void)
{
    output(NB_LED_POWER, true);
}

void nb_led_start(nb_led_wifi_t (*wifi)(void))
{
    s_wifi = wifi;
    s_is = wifi();
    const esp_timer_create_args_t t = {.callback = tick, .name = "nb_led"};
    esp_timer_handle_t timer;
    if (output(NB_LED_WIFI, nb_led_wifi_lit(s_is, 0)) && esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, NB_LED_TICK_MS * 1000);
    }
}

#else // no lights

void nb_led_power(void)
{
}

void nb_led_start(nb_led_wifi_t (*wifi)(void))
{
    (void)wifi;
}

#endif
