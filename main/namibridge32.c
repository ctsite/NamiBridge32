// SPDX-License-Identifier: GPL-3.0-or-later
//
// Boot sequence: settings and logs first, then the network, the web UI
// and MQTT.

#include "sdkconfig.h"

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#if CONFIG_SPIRAM
#include "esp_private/esp_psram_extram.h"
#include "esp_psram.h"
#include "mbedtls/platform.h"
#endif
#include "esp_timer.h"
#include "nb_bridge.h"
#include "nb_button.h"
#include "nb_led.h"
#include "nb_fs.h"
#include "nb_home.h"
#include "nb_log.h"
#include "nb_mqtt.h"
#include "nb_net.h"
#include "nb_ota.h"
#include "nb_settings.h"
#include "nb_thread.h"
#include "nb_usage.h"
#include "nb_web.h"

static const char *TAG = "boot";

// Allocations that fail are counted where they happen and reported from
// a timer: logging inside the allocator could itself need memory.
#define MEM_CAPS (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)
static volatile uint32_t s_fail_count, s_fail_size;
static const char *volatile s_fail_where;
static uint32_t s_fail_reported;

static void on_alloc_failed(size_t size, uint32_t caps, const char *fn)
{
    (void)caps;
    s_fail_count++;
    s_fail_size = size;
    s_fail_where = fn;
}

static void look_after(void *arg)
{
    (void)arg;
    if (nb_bridge_stuck()) {
        // A restart in order would wait for the same.
        ESP_LOGE(TAG, "The bridge stands still");
        abort();
    }
    uint32_t n = s_fail_count;
    if (n != s_fail_reported) {
        ESP_LOGW(TAG, "Out of memory: %u allocations failed, the last of %u bytes in %s; %u bytes free, largest block %u",
                 (unsigned)(n - s_fail_reported), (unsigned)s_fail_size, s_fail_where ? s_fail_where : "?",
                 (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
        s_fail_reported = n;
    }
}

#if CONFIG_SPIRAM
#if CONFIG_SPIRAM_USE_MALLOC
#define PSRAM_FROM  CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL // what malloc() takes from it is larger than this
#define PSRAM_SPARE CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL // kept for those who need internal memory
#else // CONFIG_SPIRAM_USE_MEMMAP, which has neither
#define PSRAM_FROM  4096
#define PSRAM_SPARE (32 * 1024)
#endif

// Devices are hundreds of small pieces, which malloc() takes from the internal
// memory while there is any. Wi-Fi has no other.
static void *in_psram(size_t size)
{
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// A call over https takes some 30 KB while it lasts, half of what is free.
static void *tls_in_psram(size_t n, size_t size)
{
    return heap_caps_calloc_prefer(n, size, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}
#endif

// ESP-IDF has only asked the PSRAM for its id by now, as Tasmota does too. It
// joins the heap here, behind the guard of nb_ota_boot(): one that answers but
// doesn't hold what it is given must not take away the way back.
//
// On an ESP32-S3 the start of ESP-IDF has given it its addresses already
// (CONFIG_SPIRAM_BOOT_INIT): there flash and PSRAM share one table, and once
// anything of the flash was mapped, the PSRAM's addresses would be handed out
// a second time.
static void add_psram(void)
{
#if CONFIG_SPIRAM
#if CONFIG_SPIRAM_BOOT_INIT
    if (!esp_psram_is_initialized()) {
#else
    if (esp_psram_init() != ESP_OK) {
#endif
        ESP_LOGE(TAG, "No PSRAM found; going on without it");
#if !CONFIG_SPIRAM_MEMTEST // it writes over what has a fixed place there, so only before anything has
    } else if (!esp_psram_extram_test()) {
        ESP_LOGE(TAG, "The PSRAM fails its test; going on without it");
#endif
    } else if (esp_psram_extram_add_to_heap_allocator() == ESP_OK) {
        heap_caps_malloc_extmem_enable(PSRAM_FROM);
        esp_psram_extram_reserve_dma_pool(PSRAM_SPARE);
        // What joins the heap this late counts as 0 in the lowest free memory
        // ever, the 32 KB just set aside included, unless that begins anew.
        heap_caps_monitor_local_minimum_free_size_start();
        nb_log_to_psram();
        cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = in_psram, .free_fn = free});
        mbedtls_platform_set_calloc_free(tls_in_psram, free);
        ESP_LOGI(TAG, "%u KB of PSRAM", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    }
#endif
}

// An update ends in a restart.
static void before_update(void)
{
    nb_bridge_save();
    nb_bridge_device_fw_drop();
    nb_bridge_bluetooth_make_room();
}

static bool setup_done(void)
{
    cJSON *setup = nb_settings_load_obj("setup");
    bool done = setup && cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(setup, "done"));
    cJSON_Delete(setup);
    return done;
}

// The button hold cleared the admin password: the sessions it guarded
// end, and a static address that can't be reached gives way to DHCP.
static void on_button_reset(void)
{
    nb_web_end_sessions();
    nb_net_reset_ipv4();
}

static nb_led_wifi_t wifi_light(void)
{
    return nb_net_wifi_connected() ? NB_LED_WIFI_JOINED : nb_net_hotspot_on() ? NB_LED_WIFI_SETUP
           : nb_net_wifi_wanted() ? NB_LED_WIFI_JOINING : NB_LED_WIFI_UNUSED;
}

void app_main(void)
{
    nb_led_power();
    heap_caps_register_failed_alloc_callback(on_alloc_failed);
    nb_log_init();
    // Without readable settings the bridge still starts, as a new one, so
    // the web UI and serial flashing stay reachable.
    if (nb_settings_init() != ESP_OK) {
        ESP_LOGE(TAG, "Starting without stored settings");
    }
    ESP_LOGI(TAG, "NamiBridge32 %s on %s, start %u, restart reason %s", nb_ota_version(), nb_ota_chip_name(),
             (unsigned)nb_sys_boot_count(), nb_sys_restart_reason());
    nb_ota_boot();
    nb_sys_count_start();
    add_psram();
    if (nb_settings_from_tasmota()) {
        nb_ota_after_tasmota();
    }

    ESP_ERROR_CHECK(nb_net_init());
    nb_led_start(wifi_light);
    bool done = setup_done();
    ESP_ERROR_CHECK(nb_net_start(done, nb_bridge_bluetooth_wants_cable()));
    nb_net_improv_start(CONFIG_NB_FIRMWARE_NAME, nb_ota_version(), nb_ota_chip_name());
    // Without files the bridge still runs, and forgets its devices' names.
    nb_fs_init(!nb_ota_is_after_tasmota());
    ESP_ERROR_CHECK(nb_bridge_start());
    nb_ota_before(before_update);
    nb_ota_idle(nb_bridge_idle);
    ESP_ERROR_CHECK(nb_web_start());
    nb_mqtt_start();
    nb_button_start(on_button_reset);
    nb_ota_started();
    nb_usage_start();
    nb_thread_start();
    nb_home_start();
    ESP_LOGI(TAG, "Started; setup %s; %u bytes free, largest block %u", done ? "finished" : "not finished",
             (unsigned)heap_caps_get_free_size(MEM_CAPS), (unsigned)heap_caps_get_largest_free_block(MEM_CAPS));
    const esp_timer_create_args_t t = {.callback = look_after, .name = "nb_mem"};
    esp_timer_handle_t timer;
    if (esp_timer_create(&t, &timer) == ESP_OK) {
        esp_timer_start_periodic(timer, 10 * 1000 * 1000);
    }
}
