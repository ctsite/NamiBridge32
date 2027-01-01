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

#ifdef NB_RADIO_RTS
// The firmware for this radio comes in two kinds: newer builds are fast and
// need RTS and CTS, what the board is sold with is neither.
static const struct {
    int baud;
    bool flow;
} LINES[] = {{460800, true}, {115200, false}};
#define N_LINES (sizeof(LINES) / sizeof(LINES[0]))
static size_t s_line;

static void line_set(int baud, bool flow)
{
    uart_set_hw_flow_ctrl(PORT, flow ? UART_HW_FLOWCTRL_CTS_RTS : UART_HW_FLOWCTRL_DISABLE, 100);
    if (!flow) {
        uart_set_rts(PORT, 1); // "go on", for whoever looks at it
    }
    uart_set_baudrate(PORT, (uint32_t)baud);
}

static void port_next_line(void *ctx)
{
    (void)ctx;
    const int was = LINES[s_line].baud;
    s_line = (s_line + 1) % N_LINES;
    ESP_LOGI("radio", "Nothing heard at %d baud, trying %d", was, LINES[s_line].baud);
}
#endif

static void port_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
#ifdef NB_RADIO_RTS
    // A radio that says "stop" and then nothing more must not hold up this task:
    // uart_write_bytes() would wait for it forever.
    while (n) {
        const int k = uart_tx_chars(PORT, (const char *)p, (uint32_t)n);
        if (k > 0) {
            p += k;
            n -= (size_t)k;
        }
        if (n && uart_wait_tx_done(PORT, pdMS_TO_TICKS(300)) != ESP_OK) {
            ESP_LOGW("radio", "The radio takes nothing");
            return; // no answer comes, and that leads to a reset
        }
    }
#elif HAS_UART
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
#ifdef NB_RADIO_RTS
    // Its bootloader has a speed of its own.
    line_set(bootloader ? 115200 : LINES[s_line].baud, !bootloader && LINES[s_line].flow);
#endif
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
                                .random = port_random, .log = port_log,
#ifdef NB_RADIO_RTS
                                .next_line = port_next_line,
#endif
    };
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
#ifdef NB_RADIO_RTS
        ESP_ERROR_CHECK(uart_set_pin(PORT, NB_RADIO_TX, NB_RADIO_RX, NB_RADIO_RTS, NB_RADIO_CTS));
#elif NB_RADIO_TX >= 0
        ESP_ERROR_CHECK(uart_set_pin(PORT, NB_RADIO_TX, NB_RADIO_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
#endif
    }
#endif
    return &P;
}
