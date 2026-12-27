// SPDX-License-Identifier: GPL-3.0-or-later
//
// The radio's UART and pins.

#include "nb_bridge_i.h"

#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nb_board.h"

#define PORT UART_NUM_1
// The emulator's UART needs no pins; tools/emulator.py puts a simulated
// radio there, or nothing.
#define HAS_UART (NB_RADIO_TX >= 0 || CONFIG_NB_BOARD_EMULATOR)

static void port_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
#if HAS_UART
    uart_write_bytes(PORT, p, n);
#else
    (void)p;
    (void)n;
#endif
}

static size_t port_read(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    (void)ctx;
#if HAS_UART
    // Wait for the first byte only, then take what is there.
    int n = uart_read_bytes(PORT, p, 1, ms ? pdMS_TO_TICKS(ms) + 1 : 0);
    if (n < 1) {
        return 0;
    }
    size_t more = 0;
    uart_get_buffered_data_len(PORT, &more);
    if (more > max - 1) {
        more = max - 1;
    }
    int m = more ? uart_read_bytes(PORT, p + 1, more, 0) : 0;
    return (size_t)(1 + (m > 0 ? m : 0));
#else
    (void)p;
    (void)max;
    vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
    return 0;
#endif
}

static void port_reset(void *ctx, bool bootloader)
{
    (void)ctx;
#if NB_RADIO_RESET >= 0
    gpio_set_level(NB_RADIO_BOOT, bootloader ? 0 : 1);
    gpio_set_level(NB_RADIO_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    uart_flush_input(PORT);
    gpio_set_level(NB_RADIO_RESET, 1);
    if (bootloader) {
        vTaskDelay(pdMS_TO_TICKS(200)); // it looks at the pin while it starts
        gpio_set_level(NB_RADIO_BOOT, 1);
    }
#else
    (void)bootloader;
#endif
}

static uint32_t port_now(void *ctx)
{
    (void)ctx;
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void port_random(void *ctx, uint8_t *p, size_t n)
{
    (void)ctx;
    esp_fill_random(p, n);
}

static void port_log(void *ctx, char level, const char *tag, const char *msg)
{
    (void)ctx;
    switch (level) {
    case 'E':
        ESP_LOGE(tag, "%s", msg);
        break;
    case 'W':
        ESP_LOGW(tag, "%s", msg);
        break;
    case 'I':
        ESP_LOGI(tag, "%s", msg);
        break;
    default:
        ESP_LOGD(tag, "%s", msg);
        break;
    }
}

void radio_sleep(void)
{
    radio_port();
#if NB_RADIO_RESET >= 0
    gpio_set_level(NB_RADIO_RESET, 0);
#endif
}

const zb_port_t *radio_port(void)
{
    static const zb_port_t P = {.write = port_write, .read = port_read, .reset = port_reset, .now_ms = port_now,
                                .random = port_random, .log = port_log};
#if HAS_UART
    static bool ready;
    if (!ready) {
        ready = true;
#if NB_RADIO_RESET >= 0
        const gpio_config_t pins = {
            .pin_bit_mask = 1ULL << NB_RADIO_RESET | 1ULL << NB_RADIO_BOOT,
            .mode = GPIO_MODE_OUTPUT, // driven both ways, as Tasmota and ESPHome do
        };
        gpio_set_level(NB_RADIO_RESET, 1);
        gpio_set_level(NB_RADIO_BOOT, 1);
        ESP_ERROR_CHECK(gpio_config(&pins));
#endif
#ifdef NB_RADIO2_RESET
        const gpio_config_t other = {.pin_bit_mask = 1ULL << NB_RADIO2_RESET, .mode = GPIO_MODE_OUTPUT};
        gpio_set_level(NB_RADIO2_RESET, 0);
        ESP_ERROR_CHECK(gpio_config(&other));
#endif
        const uart_config_t uart = {
            .baud_rate = 115200,
            .data_bits = UART_DATA_8_BITS,
            .parity = UART_PARITY_DISABLE,
            .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
            .source_clk = UART_SCLK_DEFAULT,
        };
        ESP_ERROR_CHECK(uart_driver_install(PORT, 4096, 0, 0, NULL, 0));
        ESP_ERROR_CHECK(uart_param_config(PORT, &uart));
#if NB_RADIO_TX >= 0
        ESP_ERROR_CHECK(uart_set_pin(PORT, NB_RADIO_TX, NB_RADIO_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#endif
    }
#endif
    return &P;
}
