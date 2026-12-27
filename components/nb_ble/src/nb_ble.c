// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_BLUETOOTH

#include "nb_ble.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#ifdef USE_BLUETOOTH_KEYS
#include "aes/esp_aes.h"
#endif

static const char *TAG = "bluetooth";
static nb_ble_heard_t s_heard;
static nb_ble_lamp_t s_lamp;

// Who was heard this minute and in the last one: a bit for each address, so
// that a few of many fall together.
static uint32_t s_bits[8];
static int s_last_minute, s_minute;

static int minute_now(void)
{
    return (int)(esp_timer_get_time() / 60000000);
}

static int bits(void)
{
    int n = 0;
    for (int i = 0; i < 8; i++) {
        n += __builtin_popcount(s_bits[i]);
    }
    return n;
}

int nb_ble_around(void)
{
    const int away = minute_now() - s_minute, now = bits();
    return away > 1 ? 0 : away || now > s_last_minute ? now : s_last_minute;
}

static void count(const uint8_t mac[6])
{
    const int m = minute_now();
    if (m != s_minute) {
        s_last_minute = m == s_minute + 1 ? bits() : 0;
        memset(s_bits, 0, sizeof(s_bits));
        s_minute = m;
    }
    const uint8_t at = (uint8_t)((mac[5] * 31 + mac[4]) * 31 + mac[3]);
    s_bits[at >> 5] |= 1u << (at & 31);
}

#ifdef USE_BLUETOOTH_KEYS

void ble_aes(const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    esp_aes_context c;
    esp_aes_init(&c);
    esp_aes_setkey(&c, key, 128);
    esp_aes_crypt_ecb(&c, ESP_AES_ENCRYPT, in, out);
    esp_aes_free(&c);
}

#endif

#ifdef USE_BLUETOOTH_AROUND

#define NEAR_MS 60000

static nb_ble_near_t *s_near;   // made when somebody asks for the first time
static int s_n_near;
static SemaphoreHandle_t s_near_lock;
static volatile uint32_t s_asked_ms;
static volatile bool s_asked;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool looking(void)
{
    return s_asked && now_ms() - s_asked_ms < NB_BLE_LOOK_MS;
}

static void note(const uint8_t mac[6], int8_t rssi, bool fixed, const ble_who_t *who)
{
    if (!looking() || xSemaphoreTake(s_near_lock, 0) != pdTRUE) {
        return; // it says it again
    }
    const uint32_t t = now_ms();
    nb_ble_near_t *n = NULL, *worst = NULL;
    for (int i = 0; i < s_n_near && !n; i++) {
        nb_ble_near_t *x = &s_near[i];
        n = memcmp(x->mac, mac, 6) ? NULL : x;
        if (!worst || t - x->ms > NEAR_MS || (t - worst->ms <= NEAR_MS && x->rssi < worst->rssi)) {
            worst = x;
        }
    }
    if (n) {
        n->rssi = (int8_t)((3 * n->rssi + rssi) / 4);
    } else if (s_n_near < NB_BLE_AROUND || t - worst->ms > NEAR_MS || rssi > worst->rssi) {
        n = s_n_near < NB_BLE_AROUND ? &s_near[s_n_near++] : worst;
        memset(n, 0, sizeof(*n));
        memcpy(n->mac, mac, 6);
        n->rssi = rssi;
        n->fixed = fixed;
    }
    if (n) {
        // Said in several parts, and not always all of it.
        n->ms = t;
        n->who.company = who->company ? who->company : n->who.company;
        n->who.service = who->service ? who->service : n->who.service;
        n->who.product = who->product ? who->product : n->who.product;
        if (strlen(who->name) > strlen(n->who.name)) {
            memcpy(n->who.name, who->name, sizeof(n->who.name));
        }
    }
    xSemaphoreGive(s_near_lock);
}

int nb_ble_look(nb_ble_near_t *out, int max)
{
    if (!s_near) {
        s_near_lock = s_near_lock ? s_near_lock : xSemaphoreCreateMutex();
        s_near = s_near_lock ? heap_caps_calloc_prefer(NB_BLE_AROUND, sizeof(*s_near), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT) : NULL;
        if (!s_near) {
            return 0;
        }
    }
    const uint32_t t = now_ms();
    int n = 0;
    xSemaphoreTake(s_near_lock, portMAX_DELAY);
    if (!looking()) {
        s_n_near = 0;
    }
    for (int i = 0; i < s_n_near && n < max; i++) {
        if (t - s_near[i].ms <= NEAR_MS) {
            out[n++] = s_near[i];
        }
    }
    s_asked_ms = t;
    s_asked = true;
    xSemaphoreGive(s_near_lock);
    return n;
}

#endif // USE_BLUETOOTH_AROUND

static void received(const uint8_t mac[6], int8_t rssi, bool fixed, const uint8_t *data, size_t len)
{
    count(mac);
    ble_adv_t a;
    if (ble_adv_parse(&a, mac, rssi, data, len)) {
        s_heard(&a);
        return;
    }
#ifdef USE_BLUETOOTH_LAMPS
    lamp_sender_t from;
    lamp_light_t light;
    if (lamp_decode(data, len, &from, &light)) {
        s_lamp(&from, &light, rssi);
        return;
    }
#endif
#ifdef USE_BLUETOOTH_AROUND
    if (looking()) {
        ble_who_t who;
        ble_adv_who(&who, data, len);
        note(mac, rssi, fixed, &who);
    }
#else
    (void)fixed;
#endif
}

#if CONFIG_BT_NIMBLE_ENABLED

#include "esp_bt.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

// Fast enough for the lamps; 100 ms is what Bluetooth 4.2 asks for, and the
// fallback for a controller that insists.
#define FAST (LAMP_ADV_MS * 8 / 5)
#define SLOW 160

static bool s_running, s_released;
static volatile bool s_synced;
static uint8_t s_own;

static int on_gap(struct ble_gap_event *ev, void *arg)
{
    (void)arg;
    if (ev->type == BLE_GAP_EVENT_DISC) {
        uint8_t mac[6];
        for (int i = 0; i < 6; i++) {
            mac[i] = ev->disc.addr.val[5 - i];
        }
        // Of a random address the first two bits tell whether it stays.
        const bool fixed = ev->disc.addr.type == BLE_ADDR_PUBLIC || mac[0] >> 6 == 3;
        received(mac, ev->disc.rssi, fixed, ev->disc.data, ev->disc.length_data);
    }
    return 0;
}

#ifdef USE_BLUETOOTH_AROUND
static bool s_asks;             // the scan now running asks for answers

static int scan(void)
{
    s_asks = looking();
    // Passive, and half of the time: sensors repeat themselves.
    const struct ble_gap_disc_params p = {.itvl = 160, .window = 80, .passive = !s_asks, .filter_duplicates = 0};
    return ble_gap_disc(s_own, BLE_HS_FOREVER, &p, on_gap, NULL);
}

void nb_ble_tick(void)
{
    // While it sends there is no scan. Otherwise there always is one: should
    // it not start again after a change, the next turn tries once more.
    if (s_synced && !ble_gap_adv_active() && (s_asks != looking() || !ble_gap_disc_active())) {
        ble_gap_disc_cancel();
        const int rc = scan();
        if (rc) {
            ESP_LOGW(TAG, "Listening doesn't go on: %d", rc);
        }
    }
}
#else
static int scan(void)
{
    // Passive, and half of the time: sensors repeat themselves.
    const struct ble_gap_disc_params p = {.itvl = 160, .window = 80, .passive = 1, .filter_duplicates = 0};
    return ble_gap_disc(s_own, BLE_HS_FOREVER, &p, on_gap, NULL);
}
#endif

static void on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    rc = rc ? rc : ble_hs_id_infer_auto(0, &s_own);
    const bool synced = !rc;
    rc = rc ? rc : scan();
    s_synced = synced; // from here on others may start and end it, too
    if (rc) {
        ESP_LOGE(TAG, "Listening doesn't start: %d", rc);
    } else {
        ESP_LOGI(TAG, "Listening for sensors");
    }
}

static void on_reset(int reason)
{
    s_synced = false;
    ESP_LOGW(TAG, "The Bluetooth host starts again: %d", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t nb_ble_start(nb_ble_heard_t heard, nb_ble_lamp_t lamp)
{
    if (s_running || s_released) {
        return ESP_ERR_INVALID_STATE;
    }
    s_heard = heard;
    s_lamp = lamp;
    esp_bt_mem_release(ESP_BT_MODE_CLASSIC_BT);
    const esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth doesn't start: %s", esp_err_to_name(err));
        return err;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    s_running = true;
    return ESP_OK;
}

void nb_ble_release(void)
{
    if (s_released) {
        return;
    }
    s_released = true;
    s_synced = false;
    if (s_running) {
        s_running = false;
#ifdef USE_BLUETOOTH_LAMPS
        ble_gap_adv_stop();
#endif
        ble_gap_disc_cancel();
        if (nimble_port_stop() == 0) {
            nimble_port_deinit(); // the controller too
        }
        ESP_LOGI(TAG, "Bluetooth is off until the next restart");
    }
    const esp_err_t err = esp_bt_mem_release(ESP_BT_MODE_BTDM);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Bluetooth's memory isn't given back: %s", esp_err_to_name(err));
    }
}

bool nb_ble_ready(void)
{
    return s_synced;
}

#ifdef USE_BLUETOOTH_LAMPS

bool nb_ble_send(const uint8_t *adv, size_t len)
{
    static uint16_t itvl = FAST;
    if (!s_synced) {
        return false;
    }
    ble_gap_disc_cancel();
    int rc = ble_gap_adv_set_data(adv, (int)len);
    for (;;) {
        // It ends with nb_ble_quiet(): NimBLE's own limit needs a role that
        // isn't built in.
        const struct ble_gap_adv_params p = {.conn_mode = BLE_GAP_CONN_MODE_NON, .disc_mode = BLE_GAP_DISC_MODE_NON,
                                             .itvl_min = itvl, .itvl_max = itvl};
        rc = rc ? rc : ble_gap_adv_start(s_own, NULL, BLE_HS_FOREVER, &p, on_gap, NULL);
        if (!rc || itvl == SLOW) {
            break;
        }
        itvl = SLOW;
        rc = 0;
    }
    if (rc) {
        ESP_LOGW(TAG, "Sending doesn't start: %d", rc);
        scan();
    }
    return !rc;
}

void nb_ble_quiet(void)
{
    if (s_synced) {
        ble_gap_adv_stop();
        scan();
    }
}

#endif // USE_BLUETOOTH_LAMPS

#elif CONFIG_NB_BOARD_EMULATOR

// The emulator has no Bluetooth: advertisements come as UDP packets to port
// 5683, the address, the signal strength and the data. What is sent goes to
// the log.

#include <stdio.h>

#include "lwip/sockets.h"

static volatile bool s_on;

static void listen_task(void *arg)
{
    (void)arg;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    const struct sockaddr_in at = {.sin_family = AF_INET, .sin_port = htons(5683), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (fd < 0 || bind(fd, (const struct sockaddr *)&at, sizeof(at)) != 0) {
        ESP_LOGE(TAG, "No socket for advertisements");
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "Listening for sensors");
    for (;;) {
        uint8_t b[64];
        const int n = recv(fd, b, sizeof(b), 0);
        if (s_on && n > 7) {
            received(b, (int8_t)b[6], b[0] >> 6 != 1, b + 7, (size_t)n - 7);
        }
    }
}

esp_err_t nb_ble_start(nb_ble_heard_t heard, nb_ble_lamp_t lamp)
{
    s_heard = heard;
    s_lamp = lamp;
    s_on = true;
    return xTaskCreate(listen_task, "ble", 3072, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void nb_ble_release(void)
{
    s_on = false;
}

bool nb_ble_ready(void)
{
    return s_on;
}

void nb_ble_tick(void)
{
}

bool nb_ble_send(const uint8_t *adv, size_t len)
{
    char t[2 * LAMP_ADV_MAX + 1] = "";
    for (size_t i = 0; i < len && i < LAMP_ADV_MAX; i++) {
        sprintf(t + 2 * i, "%02X", adv[i]);
    }
    ESP_LOGI(TAG, "Sent %s", t);
    return s_on;
}

void nb_ble_quiet(void)
{
}

#endif // NimBLE or the emulator
#endif // USE_BLUETOOTH
