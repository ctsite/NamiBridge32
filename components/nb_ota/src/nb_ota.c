// SPDX-License-Identifier: GPL-3.0-or-later
//
// Firmware updates (docs/http-api.md#firmware), downloaded from the
// project's release.json or uploaded from the page. A new image is written
// to the other OTA slot; ESP-IDF checks its signature against the project
// key before the boot slot changes (signed apps, checked on update), unless
// somebody switched that off for a version of their own. It
// then runs on trial: unless it reaches a network it knows within
// five minutes, the bootloader goes back to the previous one. With no
// release source (CONFIG_NB_OTA_URL empty), updates are only uploaded.

#include "nb_ota.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nb_fs.h"
#include "nb_net.h"
#include "nb_ota_rules.h"
#include "nb_ota_slot.h"
#include "nb_settings.h"
#include "nb_settings_doc.h"
#include "sdkconfig.h"

static const char *TAG = "ota";

#if CONFIG_NB_BOARD_EMULATOR
#define SELF_TEST_MS (40 * 1000)        // so that the test doesn't take minutes
#define FIRST_TRY_MS (15 * 1000)
#else
#define FIRST_TRY_MS (3 * 60 * 1000)
#define SELF_TEST_MS (8 * 60 * 1000)    // the hotspot opens after 5 minutes without a network
#endif
#define SELF_TEST_STACK 4096

// Which board an image is for. It stands right behind ESP-IDF's description,
// so it is known before anything is written. tools/release.py reads it too.
typedef struct {
    uint32_t magic;
    char build[16];
} build_desc_t;
#define BUILD_MAGIC 0x4E425244
static const volatile build_desc_t BUILD __attribute__((section(".rodata_custom_desc"), used)) = {BUILD_MAGIC, CONFIG_NB_OTA_BUILD};

#define DESC_AT (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))
#define HEADER_BYTES (DESC_AT + sizeof(esp_app_desc_t) + sizeof(build_desc_t))
// release.json lists the app images only, so it stays small.
#define CHECK_MAX_BODY (16 * 1024)
#define USER_AGENT "NamiBridge32"
#define SOURCE_MAX 200

// A release with a file for this build.
typedef struct {
    char version[32];
    char url[256];      // "": it has none
    size_t size;        // from release.json; 0 when it doesn't say
} release_t;

static struct {
    nb_ota_phase_t phase;
    int pct;
    char error[20];
    char version[32];
    bool busy;
    bool trial;
    char previous[32];
    nb_ota_listener_t listener;
    void *listener_ctx;

    // An image on its way in.
    bool begun;
    bool foreign;   // another firmware, by the person's own choice
    bool newer;     // only one newer than this is taken
    bool any;       // the project's signature isn't asked for
    size_t total;
    size_t written;
    uint8_t head[HEADER_BYTES];
    size_t head_len;

    // The last release check, under s_found: the web server's task and the
    // daily look both write it.
    release_t latest;
    unsigned source;    // another number for each source that was set
} s;
static portMUX_TYPE s_found = portMUX_INITIALIZER_UNLOCKED;

static release_t latest(void)
{
    portENTER_CRITICAL(&s_found);
    const release_t r = s.latest;
    portEXIT_CRITICAL(&s_found);
    return r;
}

static bool newer_than_this(const release_t *r)
{
    return r->url[0] && otar_version_compare(r->version, nb_ota_version()) > 0;
}

bool nb_ota_update(char *out, size_t len)
{
    const release_t r = latest();
    const bool there = newer_than_this(&r);
    strlcpy(out, there ? r.version : "", len);
    return there;
}

const char *nb_ota_build_name(void)
{
    return (const char *)BUILD.build;
}

const char *nb_ota_chip_name(void)
{
#if CONFIG_IDF_TARGET_ESP32
    return "ESP32";
#elif CONFIG_IDF_TARGET_ESP32S3
    return "ESP32-S3";
#elif CONFIG_IDF_TARGET_ESP32C6
    return "ESP32-C6";
#else
    return CONFIG_IDF_TARGET;
#endif
}

// The chip an image was built for, named as nb_ota_chip_name() names ours.
static const char *chip_name_for(uint16_t id)
{
    switch (id) {
    case ESP_CHIP_ID_ESP32:
        return "ESP32";
    case ESP_CHIP_ID_ESP32S2:
        return "ESP32-S2";
    case ESP_CHIP_ID_ESP32C3:
        return "ESP32-C3";
    case ESP_CHIP_ID_ESP32S3:
        return "ESP32-S3";
    case ESP_CHIP_ID_ESP32C6:
        return "ESP32-C6";
    case ESP_CHIP_ID_ESP32H2:
        return "ESP32-H2";
    default:
        return "unknown";
    }
}

const char *nb_ota_version(void)
{
    return esp_app_get_description()->version;
}

static const char *phase_name(nb_ota_phase_t p)
{
    static const char *names[] = {"idle", "download", "upload", "verify", "restart", "confirm", "done", "rejected"};
    return p <= NB_OTA_REJECTED ? names[p] : "idle";
}

void nb_ota_set_listener(nb_ota_listener_t cb, void *ctx)
{
    s.listener_ctx = ctx;
    s.listener = cb;
}

static void notify(void)
{
    if (s.listener) {
        s.listener(s.listener_ctx);
    }
}

static void set_phase(nb_ota_phase_t phase, const char *error)
{
    s.phase = phase;
    strlcpy(s.error, error ? error : "", sizeof(s.error));
    notify();
}

static void set_pct(size_t done, size_t total)
{
    int pct = total ? (int)((uint64_t)done * 100 / total) : -1;
    if (pct > 100) {
        pct = 100;
    }
    if (pct != s.pct) {
        s.pct = pct;
        if (pct % 2 == 0 || pct == 100) {
            notify();
        }
    }
}

bool nb_ota_busy(void)
{
    return s.busy;
}

cJSON *nb_ota_progress_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "phase", phase_name(s.phase));
    // A download whose size is unknown has no percentage (pct < 0).
    if ((s.phase == NB_OTA_DOWNLOAD || s.phase == NB_OTA_UPLOAD) && s.pct >= 0) {
        cJSON_AddNumberToObject(o, "pct", s.pct);
    } else {
        cJSON_AddNullToObject(o, "pct");
    }
    if (s.error[0]) {
        cJSON_AddStringToObject(o, "error", s.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    if (s.version[0]) {
        cJSON_AddStringToObject(o, "version", s.version);
    } else {
        cJSON_AddNullToObject(o, "version");
    }
    return o;
}

#define BETA_OFFERED (sizeof(CONFIG_NB_OTA_BETA_URL) > 1)

static const char *channel(void);
static const char *own_source(void);
static void source(char *out, size_t len);
static bool signed_only(void);

cJSON *nb_ota_firmware_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", nb_ota_version());
    cJSON_AddStringToObject(o, "slot", esp_ota_get_running_partition()->label);
    if (s.previous[0]) {
        cJSON_AddStringToObject(o, "previous", s.previous);
    } else {
        cJSON_AddNullToObject(o, "previous");
    }
    char url[SOURCE_MAX], name[96];
    source(url, sizeof(url));
    otar_source_name(url, name, sizeof(name));
    if (name[0]) {
        cJSON_AddStringToObject(o, "source", name);
    } else {
        cJSON_AddNullToObject(o, "source");  // upload only
    }
    cJSON_AddStringToObject(o, "chip", nb_ota_chip_name());
    cJSON_AddStringToObject(o, "build", nb_ota_build_name());
    cJSON_AddStringToObject(o, "layout", slot_layout());
    cJSON_AddNumberToObject(o, "room", (double)slot_room());
    cJSON_AddBoolToObject(o, "rescue", slot_has_rescue());
    cJSON_AddBoolToObject(o, "can_split", slot_can_split());
    cJSON_AddBoolToObject(o, "tasmota", slot_has_rescue() || nb_settings_had_tasmota());
    cJSON_AddStringToObject(o, "source_url", url);
    cJSON_AddStringToObject(o, "source_default", own_source());
    cJSON_AddStringToObject(o, "channel", channel());
    cJSON *offered = cJSON_AddArrayToObject(o, "channels");
    if (own_source()[0]) {
        cJSON_AddItemToArray(offered, cJSON_CreateString("stable"));
    }
    if (BETA_OFFERED) {
        cJSON_AddItemToArray(offered, cJSON_CreateString("beta"));
    }
    cJSON_AddBoolToObject(o, "signed_only", signed_only());
    cJSON_AddItemToObject(o, "ota", nb_ota_progress_json());
    return o;
}

static void restart_soon(void);

const char *nb_ota_rescue(void)
{
    if (s.busy) {
        return "busy";
    }
    if (!slot_has_rescue()) {
        return "no_rescue";
    }
    if (slot_select_rescue() != ESP_OK) {
        return "flash";
    }
    nb_ota_after_tasmota(); // whenever this version starts again
    ESP_LOGW(TAG, "Restarting into Tasmota's rescue system");
    restart_soon();
    return NULL;
}

const char *nb_ota_split(void)
{
    if (s.busy) {
        return "busy";
    }
    if (!slot_can_split()) {
        return "not_supported";
    }
    if (slot_split() != ESP_OK) {
        return "flash";
    }
    ESP_LOGW(TAG, "Restarting to change to two slots");
    nb_sys_set_restart_reason("update");
    s.busy = true;
    restart_soon();
    return NULL;
}

// ---- A version nobody can reach ------------------------------------------------
//
// Tasmota's bootloader may not know about trials, and a crash before the web
// server is up would leave no way in. After STARTS_MAX in a row that crashed,
// none of them a minute after its start, the other version runs, or Tasmota's
// rescue. A start that stands still is made a crash by a deadline. And since
// a version may run and yet have no network, a person gets the same by
// cutting the power that many times, each within 10 seconds.

#define STARTS_MAX 6
#define CRASH_WINDOW_US (60 * 1000000LL)
#define POWER_WINDOW_US (10 * 1000000LL)
#if CONFIG_NB_BOARD_EMULATOR
#define START_US (18 * 1000000LL)   // so that the test doesn't take minutes
#else
#define START_US (45 * 1000000LL)   // within the crash window, or it wouldn't count
#endif

static esp_timer_handle_t s_deadline;

// Whether this very build has had a network before. Tasmota's updater puts
// nothing on trial, and with one slot there is no trial at all; so a build
// that is new here has to find the network the bridge knows, or the way back
// is taken. Right after Tasmota it has to find one in any case: Tasmota had
// one. Afterwards a network that is gone is only that.
#define PROVED "proved"
#define AFTER_TASMOTA "tasmota"
#define GAVE_UP "gave_up"
#define SECOND_START "second"
#define SPLIT_TRIED "split"

static bool s_after_tasmota;

// How often this version has tried to make two slots of one (finish()). `more` are added to that.
#define TRIES_MAX 3
static int split_tries(int more)
{
    char id[17], was[32] = "", now[32];
    esp_app_get_elf_sha256(id, sizeof(id));
    const size_t n = strlen(id);
    nb_sys_get_str(SPLIT_TRIED, was, sizeof(was));
    const int tries = (strncmp(was, id, n) ? 0 : atoi(was + n)) + more;
    if (more) {
        snprintf(now, sizeof(now), "%s %d", id, tries);
        if (nb_sys_set_str(SPLIT_TRIED, now) != ESP_OK) {
            return TRIES_MAX + 1; // or it would never end
        }
    }
    return tries;
}

static bool proved(bool now)
{
    char id[17], was[17] = "";
    esp_app_get_elf_sha256(id, sizeof(id));
    if (now) {
        nb_sys_set_str(PROVED, id);
        s_after_tasmota = false;
        return true;
    }
    return nb_sys_get_str(PROVED, was, sizeof(was)) && !strcmp(was, id);
}

void nb_ota_after_tasmota(void)
{
    s_after_tasmota = true;
    nb_sys_set_str(PROVED, AFTER_TASMOTA);
}

bool nb_ota_is_after_tasmota(void)
{
    char was[17] = "";
    return s_after_tasmota || (nb_sys_get_str(PROVED, was, sizeof(was)) && !strcmp(was, AFTER_TASMOTA));
}

// The crashes of a version that nobody has reached yet add up, however long
// it ran before each.
static void calm(void *key)
{
    if (strcmp(key, "crashes") || proved(false)) {
        nb_sys_set_str(key, NULL);
    }
}

static void once(esp_timer_cb_t what, const char *arg, int64_t us, esp_timer_handle_t *timer)
{
    const esp_timer_create_args_t t = {.callback = what, .arg = (void *)arg, .name = "nb_start"};
    if (esp_timer_create(&t, timer) == ESP_OK) {
        esp_timer_start_once(*timer, us);
    }
}

// Counts starts of one kind; one of another kind, or running on, ends the row.
static bool too_many(const char *key, bool counts, int64_t window_us)
{
    char text[16] = "";
    nb_sys_get_str(key, text, sizeof(text));
    const int n = counts ? atoi(text) + 1 : 0;
    if (n == 0 || n >= STARTS_MAX) {
        if (text[0]) {
            nb_sys_set_str(key, NULL);
        }
        return n > 0;
    }
    snprintf(text, sizeof(text), "%d", n);
    nb_sys_set_str(key, text);
    esp_timer_handle_t timer;
    once(calm, key, window_us, &timer);
    return false;
}

// The version before this one, or Tasmota's rescue system. It may put this very
// version back, which then has to prove itself anew: what Tasmota stores can
// be the same as before.
static bool way_back(void)
{
    if (slot_select_other() == ESP_OK) {
        return true;
    }
    if (slot_select_rescue() != ESP_OK) {
        return false;
    }
    nb_ota_after_tasmota();
    return true;
}

static void start_guard(void)
{
    const esp_reset_reason_t why = esp_reset_reason();
#if CONFIG_NB_BOARD_EMULATOR
    // QEMU is started anew after a reset, which looks like power coming on.
    const bool crashed = why == ESP_RST_POWERON && !nb_sys_recorded_restart_reason()[0], power = false;
#else
    const bool power = why == ESP_RST_POWERON;
    const bool crashed = why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
                         why == ESP_RST_BROWNOUT;
#endif
    const bool crashes = too_many("crashes", crashed, CRASH_WINDOW_US);
    if (!too_many("power", power, POWER_WINDOW_US) && !crashes) {
        return;
    }
    ESP_LOGE(TAG, "Version %s %s %d times in a row", nb_ota_version(), crashes ? "crashed" : "lost its power", STARTS_MAX);
    if (way_back()) {
        nb_sys_set_restart_reason("rollback");
        esp_restart();
    }
}

static void start_too_long(void *arg)
{
    (void)arg;
    ESP_LOGE(TAG, "The start stands still");
    abort();
}

void nb_ota_boot(void)
{
    char note[128];
    if (nb_sys_get_str(GAVE_UP, note, sizeof(note)) && note[0]) {
        ESP_LOGW(TAG, "A start before this one found no network and went back, version %s", note);
        nb_sys_set_str(GAVE_UP, NULL);
    }
    start_guard();
    if (!slot_apply()) {
        split_tries(TRIES_MAX);
    }
    once(start_too_long, NULL, START_US, &s_deadline);
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        s.trial = true;
        s.phase = NB_OTA_CONFIRM;
        strlcpy(s.version, nb_ota_version(), sizeof(s.version));
        ESP_LOGI(TAG, "Version %s is on trial until its self-test passes", nb_ota_version());
    }
    const esp_partition_t *other = esp_ota_get_next_update_partition(NULL);
    esp_app_desc_t d;
    if (other && esp_ota_get_partition_description(other, &d) == ESP_OK) {
        esp_ota_img_states_t ost;
        if (esp_ota_get_state_partition(other, &ost) != ESP_OK ||
            (ost != ESP_OTA_IMG_INVALID && ost != ESP_OTA_IMG_ABORTED)) {
            strlcpy(s.previous, d.version, sizeof(s.previous));
        }
    }
}

static bool knows_network(void)
{
    char ssid[33];
    cJSON *setup = nb_settings_load_obj("setup");
    const bool done = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(setup, "done"));
    cJSON_Delete(setup);
    return done || nb_net_saved_ssid(ssid, sizeof(ssid));
}

// One start in many finds no network that is there, and with one slot the way
// back is Tasmota's rescue system, which somebody has to lead out of. So a new
// version starts once more before it gives up. Not one on trial: to the
// bootloader its next start is a failure.
static bool may_start_again(void)
{
    char ssid[33], mark[4];
    if (nb_sys_get_str(SECOND_START, mark, sizeof(mark)) && mark[0]) {
        nb_sys_set_str(SECOND_START, NULL);
        return false;
    }
    return !s.trial && nb_net_saved_ssid(ssid, sizeof(ssid));
}

static bool (*s_idle)(void); // see nb_ota_idle()

// ---- The end of an installation ------------------------------------------------
//
// Tasmota leaves a board with one slot, beside its rescue system. Once this
// version has shown that it runs here and finds the network, it makes two of
// them (slot_split()), which takes one more restart. When the power goes
// meanwhile, Tasmota's rescue system starts, and the version that is uploaded
// there tries again. Where it can't be done, that is so after every restart,
// and the Firmware page has it to be done by hand.

#if CONFIG_NB_BOARD_EMULATOR
const volatile bool nb_ota_finishes = false; // the tests that are about it set this in the image
#else
const volatile bool nb_ota_finishes = true;
#endif
#define TELL_S 5    // for a page that asks how the installation went
static bool s_to_finish;

static bool at_rest(const char *key)
{
    char n[16] = "";
    return !nb_sys_get_str(key, n, sizeof(n)) || !n[0];
}

bool nb_ota_finishing(void)
{
    return s_to_finish && nb_net_connected() && !nb_net_hotspot_clients();
}

static void finish(void)
{
    if (!s_to_finish) {
        return;
    }
    // Not under the hands of whoever is on the hotspot, pairs a device or
    // installs something, and not while the power goes off and on, or after
    // crashes: that may be the way out of this version.
    for (int quiet = 0; quiet < TELL_S; quiet++) {
        if (!nb_ota_finishing() || s.busy || (s_idle && !s_idle()) || !at_rest("power") || !at_rest("crashes")) {
            quiet = -1;
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    const char *why = split_tries(1) <= TRIES_MAX ? nb_ota_split() : "flash";
    if (why) {
        ESP_LOGW(TAG, "This board keeps its one slot: %s", why);
        s_to_finish = false;
    }
    ESP_LOGI(TAG, "%u bytes of stack left", (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void finish_task(void *arg)
{
    (void)arg;
    finish();
    vTaskDelete(NULL);
}

static void self_test_task(void *arg)
{
    (void)arg;
    // Once set up, the bridge has a network, by cable or Wi-Fi. A new one
    // has only its hotspot, or the network Tasmota was in.
    const bool need = nb_ota_is_after_tasmota() || knows_network();
    const bool again = need && may_start_again();
    int64_t deadline = esp_timer_get_time() / 1000 + (again ? FIRST_TRY_MS : SELF_TEST_MS);
    const int64_t last = deadline + 7 * SELF_TEST_MS; // also with a phone that never leaves
    ESP_LOGI(TAG, "Self-test: waiting for the network");
    while (esp_timer_get_time() / 1000 < deadline) {
        const bool there = nb_net_connected();
        if (!need || there) {
            if (there) {
                proved(true);
                if (esp_timer_get_time() > CRASH_WINDOW_US) {
                    calm("crashes");
                }
                nb_fs_init(true);
            }
            ESP_LOGI(TAG, "Self-test passed; version %s is kept (%u bytes of stack left)", nb_ota_version(),
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
            if (s.trial) {
                esp_ota_mark_app_valid_cancel_rollback();
                s.trial = false;
                set_phase(NB_OTA_DONE, NULL);
            }
            finish();
            vTaskDelete(NULL);
            return;
        }
        if (nb_net_hotspot_clients()) { // somebody is about to give it a network
            deadline = esp_timer_get_time() / 1000 + SELF_TEST_MS;
            deadline = deadline < last ? deadline : last;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }
    char why[80], note[128];
    nb_net_trouble(why, sizeof(why));
    if (again && nb_sys_set_str(SECOND_START, "1") == ESP_OK) {
        ESP_LOGW(TAG, "Self-test: no network yet (%s); starting once more", why);
        nb_sys_set_restart_reason("no_network");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
    }
    ESP_LOGE(TAG, "Self-test failed: no network (%s); going back to the previous version", why);
    if (s.trial || way_back()) {
        nb_sys_set_restart_reason("rollback");
        // The log is lost with the restart.
        snprintf(note, sizeof(note), "%s: %s", nb_ota_version(), why);
        nb_sys_set_str(GAVE_UP, note);
        vTaskDelay(pdMS_TO_TICKS(500));
        if (s.trial) {
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
        esp_restart();
    }
    ESP_LOGE(TAG, "There is none; staying with this one");
    nb_fs_init(true);
    vTaskDelete(NULL);
}

static void look_start(void);

void nb_ota_started(void)
{
    if (s_deadline) {
        esp_timer_stop(s_deadline);
        esp_timer_delete(s_deadline);
        s_deadline = NULL;
    }
    s_to_finish = nb_ota_finishes && slot_can_split() && split_tries(0) < TRIES_MAX;
    if (s.trial || (!proved(false) && (nb_ota_is_after_tasmota() || knows_network()))) {
        xTaskCreate(self_test_task, "nb_selftest", SELF_TEST_STACK, NULL, 3, NULL);
    } else if (s_to_finish) {
        xTaskCreate(finish_task, "nb_finish", SELF_TEST_STACK, NULL, 3, NULL);
    }
    look_start();
}

static void (*s_before)(void);

static void restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(1500));
    if (s_before) {
        s_before(); // again: what changed while the image came in
    }
    esp_restart();
}

static void restart_soon(void)
{
    set_phase(NB_OTA_RESTART, NULL);
    if (xTaskCreate(restart_task, "nb_ota_rst", 4096, NULL, 5, NULL) != pdPASS) {
        esp_restart();
    }
}

// An image ESP-IDF refused after it was written: tell an unsigned one from
// one whose signature doesn't match.
static const char *refusal(void)
{
    if (s.any) {
        return "damaged"; // it would have done without a signature
    }
    return slot_signed() ? "bad_signature" : "unsigned";
}

// ---- Upload ------------------------------------------------------------------------------

void nb_ota_before(void (*cb)(void))
{
    s_before = cb;
}

static esp_err_t begin(size_t size, bool foreign, bool newer, nb_ota_phase_t phase, char *err, size_t err_len)
{
    if (s.busy) {
        strlcpy(err, "busy", err_len);
        return ESP_ERR_INVALID_STATE;
    }
    if (size < HEADER_BYTES) {
        strlcpy(err, "not_firmware", err_len);
        return ESP_ERR_INVALID_SIZE;
    }
    const bool any = !signed_only();
    esp_err_t e = slot_begin(size, foreign, any);
    if (e != ESP_OK) {
        strlcpy(err, e == ESP_ERR_INVALID_SIZE ? "too_large" : "no_slot", err_len);
        return e;
    }
    s.busy = true;
    s.begun = false;
    s.total = size;
    s.written = 0;
    s.head_len = 0;
    s.pct = 0;
    s.foreign = foreign;
    s.newer = newer;
    s.any = any;
    s.version[0] = '\0';
    ESP_LOGI(TAG, "Image of %u bytes coming in", (unsigned)size);
    set_phase(phase, NULL);
    return ESP_OK;
}

esp_err_t nb_ota_upload_begin(size_t size, bool foreign, char *err, size_t err_len)
{
    if (s_before && !s.busy) {
        s_before();
    }
    return begin(size, foreign, false, NB_OTA_UPLOAD, err, err_len);
}

static esp_err_t reject(char *err, size_t err_len, const char *code, const char *detail)
{
    if (detail) {
        snprintf(err, err_len, "%s %s", code, detail);
    } else {
        strlcpy(err, code, err_len);
    }
    ESP_LOGW(TAG, "Image rejected: %s", err);
    set_phase(NB_OTA_REJECTED, code);
    return ESP_FAIL;
}

static esp_err_t check_head(char *err, size_t err_len)
{
    const esp_image_header_t *h = (const esp_image_header_t *)s.head;
    const esp_app_desc_t *d = (const esp_app_desc_t *)(s.head + DESC_AT);
    if (h->magic != ESP_IMAGE_HEADER_MAGIC || h->segment_count > ESP_IMAGE_MAX_SEGMENTS || d->magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return reject(err, err_len, "not_firmware", NULL);
    }
    if (h->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        return reject(err, err_len, "wrong_chip", chip_name_for(h->chip_id));
    }
    if (s.foreign) {
        snprintf(s.version, sizeof(s.version), "%.31s", d->version);
        ESP_LOGW(TAG, "Image is another firmware: %.31s %.31s", d->project_name, d->version);
        return ESP_OK;
    }
    if (strncmp(d->project_name, "namibridge32", sizeof(d->project_name)) != 0) {
        return reject(err, err_len, "not_firmware", NULL);
    }
    if (s.newer && otar_version_compare(d->version, nb_ota_version()) <= 0) {
        // An older image offered as an update is refused, so a server
        // can't push a bridge back. An uploaded file can.
        return reject(err, err_len, "not_newer", NULL);
    }
    // The boards differ in their pins only, so nothing else would tell.
    build_desc_t b;
    memcpy(&b, s.head + DESC_AT + sizeof(esp_app_desc_t), sizeof(b));
    b.build[sizeof(b.build) - 1] = 0;
    if (b.magic != BUILD_MAGIC || strcmp(b.build, nb_ota_build_name()) != 0) {
        return reject(err, err_len, "wrong_build", b.magic == BUILD_MAGIC ? b.build : "unknown");
    }
    strlcpy(s.version, d->version, sizeof(s.version));
    ESP_LOGI(TAG, "Image is version %s for %s", s.version, nb_ota_chip_name());
    notify();
    return ESP_OK;
}

esp_err_t nb_ota_upload_write(const void *data, size_t len, char *err, size_t err_len)
{
    if (!s.busy || (s.phase != NB_OTA_UPLOAD && s.phase != NB_OTA_DOWNLOAD)) {
        strlcpy(err, "busy", err_len);
        return ESP_ERR_INVALID_STATE;
    }
    const uint8_t *p = data;
    if (!s.begun) {
        size_t take = HEADER_BYTES - s.head_len;
        if (take > len) {
            take = len;
        }
        memcpy(s.head + s.head_len, p, take);
        s.head_len += take;
        p += take;
        len -= take;
        if (s.head_len < HEADER_BYTES) {
            return ESP_OK;
        }
        if (check_head(err, err_len) != ESP_OK) {
            return ESP_FAIL;
        }
        s.begun = true;
        if (slot_write(s.head, HEADER_BYTES) != ESP_OK) {
            return reject(err, err_len, "flash", NULL);
        }
        s.written = HEADER_BYTES;
    }
    if (len && slot_write(p, len) != ESP_OK) {
        return reject(err, err_len, "flash", NULL);
    }
    s.written += len;
    set_pct(s.written, s.total);
    return ESP_OK;
}

void nb_ota_upload_abort(void)
{
    s.begun = false;
    s.busy = false;
    if (s.phase == NB_OTA_UPLOAD || s.phase == NB_OTA_DOWNLOAD) {
        set_phase(NB_OTA_IDLE, NULL);
    }
}

esp_err_t nb_ota_upload_end(char *err, size_t err_len)
{
    if (!s.begun || s.written != s.total) {
        nb_ota_upload_abort();
        strlcpy(err, "not_firmware", err_len);
        return ESP_FAIL;
    }
    set_phase(NB_OTA_VERIFY, NULL);
    s.begun = false;
    esp_err_t e = slot_end();
    if (e != ESP_OK) {
        const char *why = s.foreign ? "not_firmware" : e == ESP_ERR_OTA_VALIDATE_FAILED ? refusal() : "flash";
        slot_drop();
        s.busy = false;
        return reject(err, err_len, why, NULL);
    }
    if (s.foreign) {
        nb_ota_after_tasmota();
    }
    ESP_LOGI(TAG, "%s; restarting into %s", s.foreign || s.any ? "Checked" : "Signature checked", s.version);
    nb_sys_set_restart_reason("update");
    restart_soon();
    return ESP_OK;
}


// ---- Releases --------------------------------------------------------------------------
//
// The bridge reads CONFIG_NB_OTA_URL, or CONFIG_NB_OTA_BETA_URL while the
// channel is Beta, a release in the shape of GitHub's
// API cut to what it needs: tag_name, body and assets (name,
// browser_download_url, size), or the address set on the page. tools/release.py
// writes that file (docs/firmware-update.md). Images are verified against the signing key
// whatever the server, unless somebody switched that off, so plain http works
// when the URL itself is http.

static bool is_https(const char *url)
{
    return strncasecmp(url, "https://", 8) == 0;
}

static void log_heap(const char *when)
{
    ESP_LOGI(TAG, "%s: %u bytes free, largest block %u, lowest ever %u", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
}

typedef struct {
    char *buf;
    size_t len;
    size_t cap;
} body_t;

static esp_err_t on_http(esp_http_client_event_t *ev)
{
    body_t *b = ev->user_data;
    if (!b) {
        return ESP_OK;
    }
    if (ev->event_id == HTTP_EVENT_HEADERS_SENT) {
        // A new request, such as the next hop of a redirect: only the last
        // answer's body counts.
        b->len = 0;
    } else if (ev->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(ev->client) == 200) {
        size_t need = b->len + ev->data_len + 1;
        if (need > CHECK_MAX_BODY) {
            return ESP_FAIL;
        }
        if (need > b->cap) {
            size_t cap = b->cap ? b->cap : 2048;
            while (cap < need) {
                cap *= 2;
            }
            cap = cap > CHECK_MAX_BODY ? CHECK_MAX_BODY : cap;
            char *nb = realloc(b->buf, cap);
            if (!nb) {
                return ESP_FAIL;
            }
            b->buf = nb;
            b->cap = cap;
        }
        memcpy(b->buf + b->len, ev->data, ev->data_len);
        b->len += ev->data_len;
        b->buf[b->len] = '\0';
    }
    return ESP_OK;
}

static void add_note(const char *line, void *ctx)
{
    cJSON_AddItemToArray((cJSON *)ctx, cJSON_CreateString(line));
}

// The channel is kept as it was chosen: a build without a beta source goes by
// the releases, and a later one with it by the choice again.
static const char *channel(void)
{
    char v[12] = "";
    nb_settings_get_str("update", "channel", v, sizeof(v));
    return otar_channel(v, BETA_OFFERED);
}

static const char *own_source(void)
{
    return strcmp(channel(), "beta") == 0 ? CONFIG_NB_OTA_BETA_URL : CONFIG_NB_OTA_URL;
}

static void look_in(int64_t us);
#define SECOND_US 1000000LL

// What the last check found was somewhere else.
static void other_source(void)
{
    portENTER_CRITICAL(&s_found);
    s.latest = (release_t){0};
    s.source++;
    portEXIT_CRITICAL(&s_found);
    look_in(3 * SECOND_US);
}

const char *nb_ota_set_channel(const char *id)
{
    if (!otar_channel_offered(id, BETA_OFFERED)) {
        return "bad_channel";
    }
    if (s.busy) {
        return "busy";
    }
    cJSON *doc = nb_settings_load_obj("update");
    if (!doc) {
        return "storage";
    }
    nb_json_set_str(doc, "channel", id);
    esp_err_t err = nb_settings_save("update", doc);
    cJSON_Delete(doc);
    other_source();
    return err == ESP_OK ? NULL : "storage";
}

// The release source: the one set on the Firmware page, or the build's own.
static void source(char *out, size_t len)
{
    if (!nb_settings_get_str("update", "url", out, len) || !out[0]) {
        strlcpy(out, own_source(), len);
    }
}

const char *nb_ota_set_source(const char *url)
{
    if (!url || strlen(url) >= SOURCE_MAX ||
        (url[0] && !is_https(url) && strncasecmp(url, "http://", 7) != 0)) {
        return "url";
    }
    cJSON *doc = nb_settings_load_obj("update");
    if (!doc) {
        return "storage";
    }
    // The build's own isn't stored: should it move one day, a later version
    // brings the new address along.
    nb_json_set_str(doc, "url", strcmp(url, own_source()) ? url : "");
    esp_err_t err = nb_settings_save("update", doc);
    cJSON_Delete(doc);
    other_source();
    return err == ESP_OK ? NULL : "storage";
}

#if CONFIG_NB_OTA_SIGNED_ONLY
#define SIGNED_ONLY true
#else
#define SIGNED_ONLY false       // a build with an update server of its own
#endif

// Only what differs from this build's default is stored.
static bool signed_only(void)
{
    cJSON *doc = nb_settings_load_obj("update");
    const cJSON *any = cJSON_GetObjectItemCaseSensitive(doc, "any");
    const bool only = cJSON_IsBool(any) ? cJSON_IsFalse(any) : SIGNED_ONLY;
    cJSON_Delete(doc);
    return only;
}

bool nb_ota_set_signed_only(bool on)
{
    cJSON *doc = nb_settings_load_obj("update");
    if (!doc) {
        return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(doc, "any");
    if (on != SIGNED_ONLY) {
        cJSON_AddBoolToObject(doc, "any", !on);
    }
    const esp_err_t err = nb_settings_save("update", doc);
    cJSON_Delete(doc);
    if (err == ESP_OK) {
        ESP_LOGW(TAG, "Versions without the project's signature are %s", on ? "refused" : "installed as well");
    }
    return err == ESP_OK;
}

static esp_err_t check(cJSON **result)
{
    *result = NULL;
    char url[SOURCE_MAX];
    portENTER_CRITICAL(&s_found);
    const unsigned asked = s.source;
    portEXIT_CRITICAL(&s_found);
    source(url, sizeof(url));
    if (!url[0]) {
        return ESP_ERR_NOT_SUPPORTED;  // no release source: upload only
    }
    if (!nb_net_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    body_t b = {0};
    esp_http_client_config_t cfg = {
        .url = url,
        .event_handler = on_http,
        .user_data = &b,
        .timeout_ms = 10000,
        .buffer_size = 2048,
        .max_redirection_count = 4,
        .user_agent = USER_AGENT,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    log_heap("Release check");
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) {
        ESP_LOGW(TAG, "Release check failed: no memory");
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_header(c, "Accept", "application/json, */*;q=0.5");
    esp_err_t err = esp_http_client_perform(c);
    int status = esp_http_client_get_status_code(c);
    esp_http_client_cleanup(c);
    log_heap("Release check done");
    if (err != ESP_OK || status != 200 || !b.len) {
        ESP_LOGW(TAG, "Release check failed: %s, HTTP %d", esp_err_to_name(err), status);
        free(b.buf);
        return ESP_FAIL;
    }
    cJSON *rel = cJSON_Parse(b.buf);
    free(b.buf);
    if (!rel) {
        ESP_LOGW(TAG, "Release check: unreadable answer");
        return ESP_FAIL;
    }
    release_t r = {0};
    strlcpy(r.version, otar_tag_version(nb_json_str(rel, "tag_name", "")), sizeof(r.version));
    // The whole name must match: a release has a file for each board.
    char want[96];
    bool named = otar_asset_name(want, sizeof(want), r.version, nb_ota_build_name());
    const cJSON *a;
    cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(rel, "assets"))
    {
        const char *img = nb_json_str(a, "browser_download_url", "");
        // An image comes over https, or over http only when the release
        // URL itself is http.
        bool scheme_ok = is_https(img) || (!is_https(url) && strncasecmp(img, "http://", 7) == 0);
        if (named && strcmp(nb_json_str(a, "name", ""), want) == 0 && scheme_ok && strlen(img) < sizeof(r.url)) {
            strlcpy(r.url, img, sizeof(r.url));
            double size = nb_json_num(a, "size", 0);
            r.size = size > 0 && size < 16 * 1024 * 1024 ? (size_t)size : 0;
        }
    }
    portENTER_CRITICAL(&s_found);
    const bool same = asked == s.source;
    if (same) {
        s.latest = r;
    }
    portEXIT_CRITICAL(&s_found);
    if (!same) {
        cJSON_Delete(rel);
        return ESP_FAIL; // another source was set meanwhile
    }
    const bool newer = otar_version_compare(r.version, nb_ota_version()) > 0;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "latest", r.version);
    cJSON_AddBoolToObject(o, "available", newer && r.url[0]);
    cJSON *notes = cJSON_AddArrayToObject(o, "notes");
    otar_bullets(nb_json_str(rel, "body", ""), 12, 200, add_note, notes);
    cJSON_Delete(rel);
    ESP_LOGI(TAG, "Latest release %s%s%s", r.version, newer ? ", newer than this version" : "",
             newer && !r.url[0] ? ", but it has no file for this build" : "");
    *result = o;
    return ESP_OK;
}

// ---- Looking by itself -------------------------------------------------------------------
//
// Once a day the bridge asks its source, so that every page can say that
// there is a newer version. Nothing is installed by that, and nothing stored.

#if CONFIG_NB_BOARD_EMULATOR            // so that the test doesn't take a day
#define LOOK_FIRST SECOND_US
#define LOOK_DAILY SECOND_US
#define LOOK_AGAIN SECOND_US
#define LOOK_LATER SECOND_US
#else
#define MINUTE_US (60 * SECOND_US)
// After a power cut not all bridges ask in the same moment.
#define LOOK_FIRST ((5 + (int64_t)(esp_random() % 16)) * MINUTE_US)
#define LOOK_DAILY (24 * 60 * MINUTE_US)
#define LOOK_AGAIN (60 * MINUTE_US)     // nobody answered
#define LOOK_LATER (10 * MINUTE_US)     // it isn't the moment
#endif

// One check at a time: TLS takes some 40 KB. Not a mutex: FreeRTOS takes the
// priority a task has inherited back only once it holds no mutex at all, so
// with one held throughout, the whole check went on at the network's and the
// bridge's task stood still for 3 seconds.
static SemaphoreHandle_t s_one;
static esp_timer_handle_t s_look;

void nb_ota_idle(bool (*cb)(void))
{
    s_idle = cb;
}

static void look_in(int64_t us)
{
    if (s_look) {
        esp_timer_stop(s_look);
        esp_timer_start_once(s_look, (uint64_t)us);
    }
}

esp_err_t nb_ota_check(cJSON **result)
{
    if (s_one) {
        xSemaphoreTake(s_one, portMAX_DELAY);
    }
#if CONFIG_NB_BOARD_EMULATOR
    const UBaseType_t own = uxTaskPriorityGet(NULL);
#endif
    const esp_err_t err = check(result);
#if CONFIG_NB_BOARD_EMULATOR
    if (uxTaskPriorityGet(NULL) != own) { // the tests look for this
        ESP_LOGW(TAG, "The check went on at priority %u", (unsigned)uxTaskPriorityGet(NULL));
    }
#endif
    if (s_one) {
        xSemaphoreGive(s_one);
    }
    if (err == ESP_OK) {
        look_in(LOOK_DAILY); // whoever asked, that was today's
    }
    return err;
}

bool nb_ota_turn(uint32_t wait_ms)
{
    return s_one && xSemaphoreTake(s_one, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}

void nb_ota_turn_end(void)
{
    xSemaphoreGive(s_one);
}

const char *nb_ota_channel(void)
{
    return channel();
}

const char *nb_ota_layout(void)
{
    return slot_layout();
}

int nb_ota_official(void)
{
    return slot_official();
}

#if CONFIG_NB_BOARD_EMULATOR
void nb_ota_source(char *out, size_t len)
{
    source(out, len);
}
#endif

bool nb_ota_good_moment(void)
{
    // Without PSRAM TLS lives in the internal memory, beside the radios.
    const size_t need = heap_caps_get_total_size(MALLOC_CAP_SPIRAM) ? 40 * 1024 : 72 * 1024;
    return nb_net_connected() && !s.busy && !s.trial &&
           heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= need && (!s_idle || s_idle());
}

static void look_task(void *arg)
{
    (void)arg;
    char url[SOURCE_MAX];
    source(url, sizeof(url));
#if CONFIG_NB_BOARD_EMULATOR
    if (strcmp(url, own_source()) == 0) {
        url[0] = 0; // no test asks the project's own site
    }
#endif
    if (!url[0]) {
        // Uploads only. Another source begins this anew.
    } else if (!nb_ota_good_moment()) {
        look_in(LOOK_LATER);
    } else {
        cJSON *r = NULL;
        if (nb_ota_check(&r) != ESP_OK) {
            look_in(LOOK_AGAIN);
        }
        cJSON_Delete(r);
        ESP_LOGI(TAG, "Looked for a new version (%u bytes of stack left)", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
    vTaskDelete(NULL);
}

static void look(void *arg)
{
    (void)arg;
    // As much as the web server's task has for the same: a crash that comes
    // minutes after the start would bring no older version back.
    if (xTaskCreate(look_task, "nb_ota_look", 10240, NULL, 2, NULL) != pdPASS) {
        look_in(LOOK_LATER);
    }
}

static void look_start(void)
{
    s_one = xSemaphoreCreateBinary();
    if (s_one) {
        xSemaphoreGive(s_one);
    }
    const esp_timer_create_args_t t = {.callback = look, .name = "nb_ota_look"};
    if (s_one && esp_timer_create(&t, &s_look) == ESP_OK) {
        look_in(LOOK_FIRST);
    }
}

// Opens the image, through redirects. Its length, or less than 1.
static int64_t open_image(esp_http_client_handle_t c)
{
    for (int hop = 0; hop < 5; hop++) {
        if (esp_http_client_open(c, 0) != ESP_OK) {
            return -1;
        }
        int64_t len = esp_http_client_fetch_headers(c);
        int status = esp_http_client_get_status_code(c);
        if (status == 200) {
            return len > 0 ? len : (int64_t)latest().size;
        }
        if (status < 301 || status > 308 || esp_http_client_set_redirection(c) != ESP_OK) {
            ESP_LOGW(TAG, "Download: HTTP %d", status);
            return -1;
        }
        esp_http_client_close(c);
    }
    return -1;
}

// arg: the image's URL, the task's own copy.
static void download_task(void *arg)
{
    char *url = arg;
    esp_http_client_config_t http = {
        .url = url,
        .timeout_ms = 15000,
        .buffer_size = 4096,
        .buffer_size_tx = 2048,
        .keep_alive_enable = true,
        .user_agent = USER_AGENT,
        .crt_bundle_attach = esp_crt_bundle_attach,
    };
    char err[48] = "download_failed";
    if (s_before) {
        s_before();
    }
    log_heap("Download");
    esp_http_client_handle_t c = esp_http_client_init(&http);
    char *buf = malloc(4096);
    int64_t len = c && buf ? open_image(c) : -1;
    s.busy = false; // begin() takes it
    bool ok = len > 0 && begin((size_t)len, false, true, NB_OTA_DOWNLOAD, err, sizeof(err)) == ESP_OK;
    const bool begun = ok;
    while (ok && s.written < s.total) {
        int n = esp_http_client_read(c, buf, 4096);
        if (n <= 0) {
            strlcpy(err, "download_failed", sizeof(err));
            ok = false;
        } else {
            ok = nb_ota_upload_write(buf, (size_t)n, err, sizeof(err)) == ESP_OK;
        }
    }
    esp_http_client_cleanup(c);
    free(buf);
    log_heap("Download done");
    if (ok) {
        ok = nb_ota_upload_end(err, sizeof(err)) == ESP_OK;
    } else if (begun) {
        nb_ota_upload_abort();
    }
    if (!ok) {
        ESP_LOGW(TAG, "Install failed: %s", err);
        err[strcspn(err, " ")] = 0;
        set_phase(NB_OTA_REJECTED, err);
        s.busy = false;
    }
    free(url);
    vTaskDelete(NULL);
}

esp_err_t nb_ota_install_latest(void)
{
    if (s.busy) {
        return ESP_ERR_INVALID_STATE;
    }
    release_t r = latest();
    if (!newer_than_this(&r)) {
        cJSON *o = NULL;
        esp_err_t err = nb_ota_check(&o);
        cJSON_Delete(o);
        r = latest();
        if (err != ESP_OK || !r.url[0]) {
            return ESP_ERR_NOT_FOUND;
        }
    }
    s.busy = true;
    s.pct = r.size ? 0 : -1;
    strlcpy(s.version, r.version, sizeof(s.version));
    set_phase(NB_OTA_DOWNLOAD, NULL);
    ESP_LOGI(TAG, "Downloading version %s", r.version);
    char *url = strdup(r.url);
    if (!url || xTaskCreate(download_task, "nb_ota_dl", 8192, url, 4, NULL) != pdPASS) {
        free(url);
        s.busy = false;
        set_phase(NB_OTA_IDLE, NULL);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
