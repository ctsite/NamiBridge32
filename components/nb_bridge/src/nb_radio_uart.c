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

// The emulator's UART needs no pins; tools/emulator.py puts a simulated
// radio there, or nothing.
#define HAS_UART (NB_RADIO_TX >= 0 || CONFIG_NB_BOARD_EMULATOR)

// What a radio hangs on. The port's ctx is one of these, or NULL for the first.
typedef struct {
    uart_port_t uart;
    int8_t tx, rx, rts, cts, reset, boot;
    uint8_t line; // of LINES
    bool open;
} wires_t;

static wires_t s_wires = {.uart = UART_NUM_1, .tx = NB_RADIO_TX, .rx = NB_RADIO_RX, .reset = NB_RADIO_RESET, .boot = NB_RADIO_BOOT,
#ifdef NB_RADIO_RTS
                          .rts = NB_RADIO_RTS, .cts = NB_RADIO_CTS};
#else
                          .rts = -1, .cts = -1};
#endif

static wires_t *of(void *ctx)
{
    return ctx ? ctx : &s_wires;
}

#ifdef NB_RADIO_RTS
// The firmware for these radios comes in two kinds: newer builds are fast and
// need RTS and CTS, what the board is sold with is neither.
static const struct {
    int baud;
    bool flow;
} LINES[] = {{460800, true}, {115200, false}};
#define N_LINES (sizeof(LINES) / sizeof(LINES[0]))

static void line_set(const wires_t *w, int baud, bool flow)
{
    uart_set_hw_flow_ctrl(w->uart, flow ? UART_HW_FLOWCTRL_CTS_RTS : UART_HW_FLOWCTRL_DISABLE, 100);
    if (!flow) {
        uart_set_rts(w->uart, 1); // "go on": the bootloader says nothing otherwise
    }
    uart_set_baudrate(w->uart, (uint32_t)baud);
}

static void port_next_line(void *ctx)
{
    wires_t *w = of(ctx);
    const int was = LINES[w->line].baud;
    w->line = (uint8_t)((w->line + 1) % N_LINES);
    ESP_LOGI("radio", "Nothing heard at %d baud, trying %d", was, LINES[w->line].baud);
}
#endif

static void port_write(void *ctx, const uint8_t *p, size_t n)
{
    const wires_t *w = of(ctx);
#ifdef NB_RADIO_RTS
    // A radio that says "stop" and then nothing more must not hold up this task:
    // uart_write_bytes() would wait for it forever.
    while (n) {
        const int k = uart_tx_chars(w->uart, (const char *)p, (uint32_t)n);
        if (k > 0) {
            p += k;
            n -= (size_t)k;
        }
        if (n && uart_wait_tx_done(w->uart, pdMS_TO_TICKS(300)) != ESP_OK) {
            ESP_LOGW("radio", "The radio takes nothing");
            return; // no answer comes, and that leads to a reset
        }
    }
#elif HAS_UART
    uart_write_bytes(w->uart, p, n);
#else
    (void)w;
    (void)p;
    (void)n;
#endif
}

static size_t port_read(void *ctx, uint8_t *p, size_t max, uint32_t ms)
{
    const wires_t *w = of(ctx);
#if HAS_UART
    // Wait for the first byte only, then take what is there.
    int n = uart_read_bytes(w->uart, p, 1, ms ? pdMS_TO_TICKS(ms) + 1 : 0);
    if (n < 1) {
        return 0;
    }
    size_t more = 0;
    uart_get_buffered_data_len(w->uart, &more);
    if (more > max - 1) {
        more = max - 1;
    }
    int m = more ? uart_read_bytes(w->uart, p + 1, more, 0) : 0;
    return (size_t)(1 + (m > 0 ? m : 0));
#else
    (void)w;
    (void)p;
    (void)max;
    vTaskDelay(pdMS_TO_TICKS(ms ? ms : 1));
    return 0;
#endif
}

static void port_reset(void *ctx, bool bootloader)
{
    const wires_t *w = of(ctx);
    if (w->reset < 0) {
        return;
    }
    gpio_set_level(w->boot, bootloader ? 0 : 1);
    gpio_set_level(w->reset, 0);
#ifdef NB_RADIO_RTS
    // Its bootloader has a speed of its own.
    line_set(w, bootloader ? 115200 : LINES[w->line].baud, !bootloader && LINES[w->line].flow);
#endif
    vTaskDelay(pdMS_TO_TICKS(20));
    uart_flush_input(w->uart);
    gpio_set_level(w->reset, 1);
    if (bootloader) {
        vTaskDelay(pdMS_TO_TICKS(200)); // it looks at the pin while it starts
        gpio_set_level(w->boot, 1);
    }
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

static void wires_open(wires_t *w)
{
#if HAS_UART
    if (w->open) {
        return;
    }
    w->open = true;
    const uart_config_t uart = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(w->uart, 4096, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(w->uart, &uart));
    if (w->tx >= 0) {
        ESP_ERROR_CHECK(uart_set_pin(w->uart, w->tx, w->rx, w->rts, w->cts)); // -1 is none
    }
#else
    (void)w;
#endif
}

// Driven both ways, as Tasmota and ESPHome do.
static void pins_out(const wires_t *w, bool on)
{
    if (w->reset >= 0) {
        gpio_set_level(w->reset, on);
        gpio_set_level(w->boot, 1);
        const gpio_config_t pins = {.pin_bit_mask = 1ULL << w->reset | 1ULL << w->boot, .mode = GPIO_MODE_OUTPUT};
        ESP_ERROR_CHECK(gpio_config(&pins));
    }
}

static const zb_port_t PORT = {.write = port_write, .read = port_read, .reset = port_reset, .now_ms = port_now,
                               .random = port_random, .log = port_log,
#ifdef NB_RADIO_RTS
                               .next_line = port_next_line,
#endif
};

void radio_sleep(void)
{
    radio_port();
#if NB_RADIO_RESET >= 0
    gpio_set_level(NB_RADIO_RESET, 0);
#endif
}

const zb_port_t *radio_port(void)
{
    if (!s_wires.open) {
        pins_out(&s_wires, true);
#ifdef NB_RADIO2_RESET
        // Nobody has asked for the other one yet (nb_bridge_radio2()), and out of
        // reset it might send beside this one.
        static const wires_t OTHER = {.reset = NB_RADIO2_RESET, .boot = NB_RADIO2_BOOT};
        pins_out(&OTHER, false);
#endif
        wires_open(&s_wires);
        s_wires.open = true;
    }
    return &PORT;
}

#ifdef USE_THREAD
static wires_t s_wires2 = {.uart = UART_NUM_2, .tx = NB_RADIO2_TX, .rx = NB_RADIO2_RX, .rts = NB_RADIO2_RTS, .cts = NB_RADIO2_CTS,
                           .reset = NB_RADIO2_RESET, .boot = NB_RADIO2_BOOT};

const zb_port_t *nb_bridge_radio2(void)
{
    static zb_port_t port;
    port = PORT;
    port.ctx = &s_wires2;
    wires_open(&s_wires2);
    return &port;
}

int nb_bridge_radio2_hand_over(int *tx, int *rx)
{
    if (s_wires2.open) {
        s_wires2.open = false;
        ESP_ERROR_CHECK(uart_driver_delete(s_wires2.uart)); // which lets go of all four
    }
    // Who takes it knows nothing of these two.
    ESP_ERROR_CHECK(uart_set_pin(s_wires2.uart, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE, s_wires2.rts, s_wires2.cts));
    *tx = s_wires2.tx;
    *rx = s_wires2.rx;
    return s_wires2.uart;
}

int nb_bridge_radio2_baud(bool *flow)
{
    *flow = LINES[s_wires2.line].flow;
    return LINES[s_wires2.line].baud;
}

void nb_bridge_radio2_reset(bool hold)
{
    gpio_set_level(s_wires2.boot, 1);
    gpio_set_level(s_wires2.reset, 0);
    if (!hold) {
        vTaskDelay(pdMS_TO_TICKS(20));
        gpio_set_level(s_wires2.reset, 1);
    }
}
#endif
