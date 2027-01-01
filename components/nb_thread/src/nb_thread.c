// SPDX-License-Identifier: GPL-3.0-or-later
//
// OpenThread is ESP-IDF's, and so is the border router. What is here starts and
// stops them, keeps them away from a radio that doesn't answer, and tells the
// page. Everything that takes time happens in a task of its own.

#include "nb_thread.h"

#ifdef USE_THREAD

#include <stdatomic.h>
#include <string.h>

#include "driver/uart.h"
#include "esp_attr.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_openthread.h"
#include "esp_openthread_border_router.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_spinel.h"
#include "esp_openthread_types.h"
#include "esp_timer.h"
#include "esp_vfs.h"
#include "esp_vfs_eventfd.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/ip.h"
#include "nb_bridge.h"
#include "nb_net.h"
#include "nb_settings.h"
#include "openthread/border_router.h"
#include "openthread/border_routing.h"
#include "openthread/dataset.h"
#include "openthread/dataset_ftd.h"
#include "openthread/ip6.h"
#include "openthread/link.h"
#include "openthread/netdata.h"
#include "openthread/srp_server.h"
#include "openthread/thread.h"
#include "openthread/thread_ftd.h"
#include "rcp.h"
#include "zb_xmodem.h"

static const char *TAG = "thread";

#define STEADY_MS (10 * 60 * 1000)      // so long without a fault, and the faults before are forgotten
#define FAULTS_MAX 3
#define BORDER_AGAIN_MS 30000           // doubled each time, up to 16 minutes: Thread is down for a moment at each try
#define AFTER_START_US (40 * 1000000LL) // Bluetooth first: a crash within its 30 seconds counts as its own

typedef enum { T_OFF, T_STARTING, T_NO_FIRMWARE, T_OLD_FIRMWARE, T_NEW_FIRMWARE, T_FAILED, T_RUNNING, T_UPDATING } state_t;

static struct {
    SemaphoreHandle_t radio; // whoever is at the radio has it: OpenThread, a look, an update
    TaskHandle_t task;
    volatile state_t state;
    volatile bool on, running;
    bool begun;             // OpenThread's event descriptors are there
    bool border;            // the border router is up, on this interface:
    esp_netif_t *via;
    unsigned border_fails;  // how often in a row it didn't start
    uint32_t border_ms;     // when it was last tried
    esp_netif_t *tried;     // and where
    SemaphoreHandle_t quiet; // its queue is empty
    SemaphoreHandle_t there; // whoever reads from OpenThread has it, and its end waits for that
    uint32_t since_ms;
    rcp_info_t rcp;
    zb_xmodem_t x;
    size_t done;
    // What somebody asks for is done by the task, which alone changes anything.
    SemaphoreHandle_t one, answered;
    volatile enum { J_NONE, J_SET, J_NEW } job;
    otOperationalDatasetTlvs set;
    const char *why;
} s = {.state = T_OFF};

// OpenThread ends the whole program when its radio is lost for good. Zigbee must
// not suffer from that more than a few times, so it is counted across restarts;
// taking the power away begins anew.
#define MARK 0x7E5A17ED
static RTC_NOINIT_ATTR struct {
    uint32_t mark;
    uint32_t faults;        // starts in a row that ended in a crash with Thread on
    uint32_t running;       // MARK while it runs
} s_kept;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// Its instance, messages and tables: hundreds of KB of room there, and the other
// radios need the internal memory.
uint32_t __wrap_esp_openthread_get_alloc_caps(void)
{
    return MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
}

// ESP-IDF opens the radio's line anew when it is lost, and knows nothing of the
// two wires that say "wait".
static struct {
    int uart, rts, cts;
} s_line = {.uart = -1};

esp_err_t __real__uart_set_pin6(uart_port_t uart, int tx, int rx, int rts, int cts, int dtr, int dsr);
esp_err_t __wrap__uart_set_pin6(uart_port_t uart, int tx, int rx, int rts, int cts, int dtr, int dsr)
{
    if (uart == s_line.uart && rts == UART_PIN_NO_CHANGE && cts == UART_PIN_NO_CHANGE) {
        rts = s_line.rts;
        cts = s_line.cts;
    }
    return __real__uart_set_pin6(uart, tx, rx, rts, cts, dtr, dsr);
}

// The radio's interrupt comes while the flash is written, too, and then nothing
// may run from there. ESP-IDF's own way to a task that waits for a socket as
// well, as while a device's question for a name is under way, leads through the
// flash. Both kinds are plain semaphores.
void IRAM_ATTR __wrap_esp_vfs_select_triggered_isr(esp_vfs_select_sem_t sem, BaseType_t *woken)
{
    xSemaphoreGiveFromISR((SemaphoreHandle_t)sem.sem, woken);
}

// ---- The network --------------------------------------------------------------

// Away from our own Zigbee, and from where Wi-Fi's usual channels are.
static uint8_t quiet_channel(void)
{
    static const uint8_t CH[] = {25, 15, 20};
    const int zigbee = nb_bridge_zigbee_channel();
    for (size_t i = 0; i < sizeof(CH); i++) {
        if (!zigbee || CH[i] - zigbee >= 5 || zigbee - CH[i] >= 5) {
            return CH[i];
        }
    }
    return CH[0];
}

static bool dataset_new(otInstance *ot)
{
    otOperationalDataset d;
    if (otDatasetCreateNewNetwork(ot, &d) != OT_ERROR_NONE) { // keys and ids at random
        return false;
    }
    d.mActiveTimestamp.mSeconds = 1;
    d.mActiveTimestamp.mTicks = 0;
    d.mActiveTimestamp.mAuthoritative = false;
    d.mComponents.mIsActiveTimestampPresent = true;
    d.mChannel = quiet_channel();
    d.mComponents.mIsChannelPresent = true;
    snprintf(d.mNetworkName.m8, sizeof(d.mNetworkName.m8), "Nami-%s", nb_net_bridge_id());
    d.mComponents.mIsNetworkNamePresent = true;
    ESP_LOGI(TAG, "A new Thread network, %s on channel %u", d.mNetworkName.m8, (unsigned)d.mChannel);
    return otDatasetSetActive(ot, &d) == OT_ERROR_NONE;
}

static void enable(otInstance *ot, bool on)
{
    if (on) {
        otIp6SetEnabled(ot, true);
        otThreadSetEnabled(ot, true);
    } else {
        otThreadSetEnabled(ot, false);
        otIp6SetEnabled(ot, false);
    }
}

// ---- Starting and stopping ------------------------------------------------------

static void rcp_lost(void)
{
    ESP_LOGW(TAG, "The second radio doesn't answer: a reset");
    nb_bridge_radio2_reset(false);
    vTaskDelay(pdMS_TO_TICKS(500));
}

static void rcp_unfit(void)
{
    ESP_LOGE(TAG, "The second radio's firmware doesn't suit this version");
}

static bool look(void)
{
    const zb_port_t *p = nb_bridge_radio2();
    rcp_info_t r;
    const bool there = rcp_ask(p, &r);
    s.rcp = r;
    const rcp_fit_t fit = rcp_fit(&r);
    s.state = !there || fit == RCP_OTHER ? T_NO_FIRMWARE : fit == RCP_TOO_OLD ? T_OLD_FIRMWARE : fit == RCP_TOO_NEW ? T_NEW_FIRMWARE : T_STARTING;
    return s.state == T_STARTING;
}

static bool begin(void)
{
    if (!s.begun) {
        const esp_vfs_eventfd_config_t fds = {.max_fds = 4}; // its interface, its queue, the border router
        s.begun = esp_vfs_eventfd_register(&fds) == ESP_OK;
    }
    static esp_openthread_config_t c;
    bool flow;
    const int baud = nb_bridge_radio2_baud(&flow);
    int tx, rx;
    const int uart = nb_bridge_radio2_hand_over(&tx, &rx, &s_line.rts, &s_line.cts);
    s_line.uart = uart;
    c = (esp_openthread_config_t){
        .netif_config = ESP_NETIF_DEFAULT_OPENTHREAD(),
        .platform_config = {
            .radio_config = {
                .radio_mode = RADIO_MODE_UART_RCP,
                .radio_uart_config = {
                    .port = uart, .tx_pin = tx, .rx_pin = rx,
                    .uart_config = {.baud_rate = baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
                                    .stop_bits = UART_STOP_BITS_1, .source_clk = UART_SCLK_DEFAULT, .rx_flow_ctrl_thresh = 100,
                                    .flow_ctrl = flow ? UART_HW_FLOWCTRL_CTS_RTS : UART_HW_FLOWCTRL_DISABLE},
                },
            },
            .host_config = {.host_connection_mode = HOST_CONNECTION_MODE_NONE},
            .port_config = {.storage_partition_name = "nvs", .netif_queue_size = 10, .task_queue_size = 10},
        },
    };
    esp_openthread_register_rcp_failure_handler(rcp_lost);
    esp_openthread_set_coprocessor_reset_failure_callback(rcp_lost);
    esp_openthread_set_compatibility_error_callback(rcp_unfit);
    if (esp_openthread_start(&c) != ESP_OK) {
        return false;
    }
    s.running = true;
    return true;
}

// What comes from the home's network waits in OpenThread's queue, and a message
// that is still in there when the border router ends crashes the bridge: its
// interface is gone by then. So nothing more goes in, and what is there is done
// first. Who is refused throws the message away, but for UDP's, which would
// lose its memory and does no harm: that is let in. And the border router's own
// word that the interface has changed, which comes with nothing and often
// outside of any packet, may not be refused, or it ends the program. It isn't
// passed on: the border router ends, and a new one looks for itself.
static volatile bool s_hush;
static TaskHandle_t s_network;

esp_err_t __real_esp_openthread_task_queue_post(void (*task)(void *), void *arg);
esp_err_t IRAM_ATTR __wrap_esp_openthread_task_queue_post(void (*task)(void *), void *arg)
{
    if (s_hush && xPortCanYield() && xTaskGetCurrentTaskHandle() == s_network) {
        if (!arg) {
            return ESP_OK;
        }
        if (!(ip4_current_header() || ip6_current_header()) || ip_current_header_proto() != IP_PROTO_UDP) {
            return ESP_ERR_INVALID_STATE;
        }
    }
    return __real_esp_openthread_task_queue_post(task, arg);
}

static void all_done(void *arg)
{
    xSemaphoreGive((SemaphoreHandle_t)arg);
}

// In the network's own task, where the messages come from, so that none of them
// is on its way in meanwhile.
static esp_err_t hush(void *arg)
{
    s_network = xTaskGetCurrentTaskHandle();
    s_hush = true;
    return __real_esp_openthread_task_queue_post(all_done, arg);
}

// Without OpenThread's lock: its own task has to come to the end of the queue.
static void quiet(void)
{
    xSemaphoreTake(s.quiet, 0);
    if (esp_netif_tcpip_exec(hush, s.quiet) != ESP_OK || xSemaphoreTake(s.quiet, pdMS_TO_TICKS(5000)) != pdTRUE) {
        ESP_LOGW(TAG, "OpenThread's queue didn't empty");
    }
}

// Between which networks it routes is settled when the border router starts.
static void border(esp_netif_t *via)
{
    if (s.border) {
        quiet();
    }
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    enable(ot, false);
    if (s.border) {
        esp_openthread_border_router_deinit();
        s.border = false;
        s_hush = false;
    }
    if (via) {
        esp_openthread_set_backbone_netif(via);
        const esp_err_t err = esp_openthread_border_router_init();
        s.border = err == ESP_OK;
        ESP_LOG_LEVEL(err == ESP_OK ? ESP_LOG_INFO : ESP_LOG_ERROR, TAG, "Border router on %s: %s", esp_netif_get_desc(via),
                      esp_err_to_name(err));
        if (err != ESP_OK) { // whatever of it began, and another try later
            esp_openthread_lock_release();
            quiet();
            esp_openthread_lock_acquire(portMAX_DELAY);
            esp_openthread_border_router_deinit();
            s_hush = false;
        }
        if (!otDatasetIsCommissioned(ot)) {
            dataset_new(ot);
        }
        enable(ot, true);
    }
    s.via = s.border ? via : NULL;
    s.border_fails = via && !s.border ? s.border_fails + 1 : 0;
    s.border_ms = now_ms();
    s.tried = via;
    esp_openthread_lock_release();
}

static bool border_due(const esp_netif_t *via)
{
    const unsigned more = s.border_fails > 5 ? 5 : s.border_fails ? s.border_fails - 1 : 0;
    return via != s.via && (!s.border_fails || via != s.tried || now_ms() - s.border_ms >= (uint32_t)BORDER_AGAIN_MS << more);
}

static const char *replace(const otOperationalDatasetTlvs *t)
{
    esp_openthread_lock_acquire(portMAX_DELAY);
    otInstance *ot = esp_openthread_get_instance();
    enable(ot, false);
    const bool ok = t ? otDatasetSetActiveTlvs(ot, t) == OT_ERROR_NONE : dataset_new(ot);
    enable(ot, true);
    esp_openthread_lock_release();
    return ok ? NULL : "storage";
}

static void job(void)
{
    if (s.job == J_NONE) {
        return;
    }
    if (s.state != T_RUNNING) {
        s.why = "thread_offline";
    } else {
        s.why = replace(s.job == J_SET ? &s.set : NULL);
    }
    memset(&s.set, 0, sizeof(s.set));
    xSemaphoreGive(s.answered); // first, or the next one could take it for its own
    s.job = J_NONE;
}

static const char *ask(int what, const otOperationalDatasetTlvs *t)
{
    if (s.state != T_RUNNING) {
        return "thread_offline";
    }
    if (xSemaphoreTake(s.one, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return "busy";
    }
    const char *why = "busy";
    if (s.job == J_NONE) { // or one that took too long is still at it
        xSemaphoreTake(s.answered, 0);
        if (t) {
            s.set = *t;
        }
        s.job = what;
        xTaskNotifyGive(s.task);
        why = xSemaphoreTake(s.answered, pdMS_TO_TICKS(15000)) == pdTRUE ? s.why : "busy";
    }
    xSemaphoreGive(s.one);
    return why;
}

static void end(void)
{
    xSemaphoreTake(s.there, portMAX_DELAY);
    s.state = T_OFF;
    xSemaphoreGive(s.there);
    border(NULL);
    esp_openthread_lock_acquire(portMAX_DELAY);
    enable(esp_openthread_get_instance(), false);
    esp_openthread_lock_release();
    const esp_err_t err = esp_openthread_stop();
    ESP_LOGI(TAG, "Stopped: %s", esp_err_to_name(err));
    s.running = false;
}

static void thread_task(void *arg)
{
    (void)arg;
    for (;;) {
        const bool want = s.on && s_kept.faults < FAULTS_MAX;
        if (want && !s.running && s.state != T_UPDATING && nb_net_connected() && esp_timer_get_time() > AFTER_START_US &&
            xSemaphoreTake(s.radio, 0) == pdTRUE) {
            s.state = T_STARTING;
            s_kept.running = MARK;
            s.since_ms = now_ms();
            const bool there = look();
            if (there && begin()) {
                s.state = T_RUNNING;
                ESP_LOGI(TAG, "Thread runs; %u bytes of internal memory free",
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            } else {
                if (there) {
                    ESP_LOGE(TAG, "No memory for Thread");
                    s.state = T_FAILED;
                }
                s_kept.running = 0;
                s.on = false; // until a new firmware or somebody asks
                nb_bridge_radio2_reset(true);
                xSemaphoreGive(s.radio);
            }
        }
        if (s.running) {
            esp_netif_t *const now = nb_net_interface(), *const via = now ? now : s.via; // what is lost may come back
            if (!want) {
                end();
                nb_bridge_radio2_reset(true);
                s_kept.running = 0;
                xSemaphoreGive(s.radio);
            } else if (border_due(via)) {
                border(via);
            } else if (s_kept.faults && now_ms() - s.since_ms > STEADY_MS) {
                s_kept.faults = 0;
            }
        }
        job();
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
    }
}

static bool stored(void)
{
    cJSON *doc = nb_settings_load_obj("thread");
    const bool on = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(doc, "on"));
    cJSON_Delete(doc);
    return on;
}

void nb_thread_start(void)
{
    const char *why = nb_sys_restart_reason();
    const bool crash = !strcmp(why, "crash") || !strcmp(why, "watchdog");
    if (s_kept.mark != MARK || !crash) {
        s_kept.faults = 0;
    } else if (s_kept.running == MARK) {
        s_kept.faults++;
    }
    s_kept.mark = MARK;
    s_kept.running = 0;
    s.on = stored();
    if (s.on && s_kept.faults >= FAULTS_MAX) {
        ESP_LOGE(TAG, "Thread stays off: the bridge crashed with it %u times in a row", (unsigned)s_kept.faults);
        s.state = T_FAILED;
    } else if (s.on) {
        s.state = T_STARTING;
    }
    s.radio = xSemaphoreCreateBinary(); // given back by another task than took it
    s.one = xSemaphoreCreateBinary();
    s.answered = xSemaphoreCreateBinary();
    s.there = xSemaphoreCreateBinary();
    s.quiet = xSemaphoreCreateBinary();
    if (s.radio && s.one && s.answered && s.there && s.quiet) {
        xSemaphoreGive(s.there);
        xSemaphoreGive(s.radio);
        xSemaphoreGive(s.one);
        xTaskCreate(thread_task, "thread_ctl", 7168, NULL, 3, &s.task);
    }
}

const char *nb_thread_switch(bool on)
{
    if (!s.task) {
        return "memory";
    }
    if (s.state == T_UPDATING) {
        return "busy";
    }
    cJSON *doc = nb_settings_load_obj("thread");
    doc = doc ? doc : cJSON_CreateObject();
    cJSON_DeleteItemFromObjectCaseSensitive(doc, "on");
    cJSON_AddBoolToObject(doc, "on", on);
    const esp_err_t err = nb_settings_save("thread", doc);
    cJSON_Delete(doc);
    if (err != ESP_OK) {
        return "storage";
    }
    s_kept.faults = 0;
    if (on && !s.running) {
        s.state = T_STARTING;
    } else if (!on && !s.running) {
        s.state = T_OFF;
    }
    s.on = on;
    xTaskNotifyGive(s.task);
    return NULL;
}

// ---- What there is --------------------------------------------------------------

static void add_hex(cJSON *o, const char *key, const uint8_t *p, size_t n)
{
    char t[2 * OT_OPERATIONAL_DATASET_MAX_LENGTH + 1];
    for (size_t i = 0; i < n; i++) {
        snprintf(t + 2 * i, 3, "%02x", p[i]);
    }
    t[2 * n] = '\0';
    cJSON_AddStringToObject(o, key, t);
}

static void add_prefix(cJSON *o, const char *key, otError err, const otIp6Prefix *p)
{
    char t[OT_IP6_PREFIX_STRING_SIZE];
    if (err == OT_ERROR_NONE) {
        otIp6PrefixToString(p, t, sizeof(t));
        cJSON_AddStringToObject(o, key, t);
    }
}

// Its instance is there from a true of this until leave().
static bool enter(void)
{
    if (s.state != T_RUNNING || xSemaphoreTake(s.there, pdMS_TO_TICKS(2000)) != pdTRUE) {
        return false;
    }
    if (s.state == T_RUNNING && esp_openthread_lock_acquire(pdMS_TO_TICKS(2000))) {
        return true;
    }
    xSemaphoreGive(s.there);
    return false;
}

static void leave(void)
{
    esp_openthread_lock_release();
    xSemaphoreGive(s.there);
}

cJSON *nb_thread_json(void)
{
    static const char *const STATES[] = {"off", "starting", "no_firmware", "old_firmware", "new_firmware", "failed", "running", "updating"};
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "on", s.on);
    cJSON_AddStringToObject(o, "state", STATES[s.state]);
    if (s.rcp.version[0]) {
        cJSON_AddStringToObject(o, "firmware", s.rcp.version);
    }
    if (s.state == T_FAILED) {
        cJSON_AddStringToObject(o, "error", s_kept.faults >= FAULTS_MAX ? "crashes" : "memory");
    }
    if (!enter()) {
        return o;
    }
    otInstance *ot = esp_openthread_get_instance();
    otOperationalDataset d;
    cJSON_AddStringToObject(o, "role", otThreadDeviceRoleToString(otThreadGetDeviceRole(ot)));
    if (otDatasetGetActive(ot, &d) == OT_ERROR_NONE) {
        cJSON_AddStringToObject(o, "name", d.mNetworkName.m8);
        cJSON_AddNumberToObject(o, "channel", d.mChannel);
        char pan[8];
        snprintf(pan, sizeof(pan), "0x%04X", d.mPanId);
        cJSON_AddStringToObject(o, "pan", pan);
    }
    int routers = 0, children = 0, devices = 0;
    for (uint8_t i = 0; i <= otThreadGetMaxRouterId(ot); i++) {
        otRouterInfo r;
        routers += otThreadGetRouterInfo(ot, i, &r) == OT_ERROR_NONE && r.mAllocated;
    }
    for (uint16_t i = 0; i < otThreadGetMaxAllowedChildren(ot); i++) {
        otChildInfo c;
        children += otThreadGetChildInfoByIndex(ot, i, &c) == OT_ERROR_NONE;
    }
    // Each device tells the border router what it offers.
    for (const otSrpServerHost *h = NULL; (h = otSrpServerGetNextHost(ot, h));) {
        devices += !otSrpServerHostIsDeleted(h);
    }
    cJSON_AddNumberToObject(o, "routers", routers);
    cJSON_AddNumberToObject(o, "children", children);
    cJSON_AddNumberToObject(o, "devices", devices);
    if (s.via) {
        cJSON_AddStringToObject(o, "via", !strcmp(esp_netif_get_desc(s.via), "eth") ? "ethernet" : "wifi");
    }
    otIp6Prefix p;
    add_prefix(o, "on_link", otBorderRoutingGetOnLinkPrefix(ot, &p), &p);
    if (otBorderRoutingGetOmrPrefix(ot, &p) == OT_ERROR_NONE) {
        add_prefix(o, "omr", OT_ERROR_NONE, &p);
        // Its own address there, which the home's network reaches through the
        // border router as it does a device's.
        for (const otNetifAddress *a = otIp6GetUnicastAddresses(ot); a; a = a->mNext) {
            char text[OT_IP6_ADDRESS_STRING_SIZE];
            if (a->mValid && otIp6PrefixMatch(&a->mAddress, &p.mPrefix) >= p.mLength) {
                otIp6AddressToString(&a->mAddress, text, sizeof(text));
                cJSON_AddStringToObject(o, "address", text);
                break;
            }
        }
    }
    cJSON_AddNumberToObject(o, "others", otBorderRoutingCountPeerBrs(ot, NULL));
    leave();
    return o;
}

cJSON *nb_thread_network_json(void)
{
    if (!enter()) {
        return NULL;
    }
    otOperationalDatasetTlvs t;
    const bool ok = otDatasetGetActiveTlvs(esp_openthread_get_instance(), &t) == OT_ERROR_NONE;
    leave();
    cJSON *o = ok ? cJSON_CreateObject() : NULL;
    if (o) {
        add_hex(o, "dataset", t.mTlvs, t.mLength);
    }
    memset(&t, 0, sizeof(t));
    return o;
}

static int digit(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

const char *nb_thread_network_set(const char *hex)
{
    otOperationalDatasetTlvs t = {0};
    const size_t n = strlen(hex);
    if (!n || n % 2 || n / 2 > sizeof(t.mTlvs)) {
        return "bad_dataset";
    }
    for (size_t i = 0; i < n; i += 2) {
        const int a = digit(hex[i]), b = digit(hex[i + 1]);
        if (a < 0 || b < 0) {
            return "bad_dataset";
        }
        t.mTlvs[i / 2] = (uint8_t)(a << 4 | b);
    }
    t.mLength = (uint8_t)(n / 2);
    // All that makes a network, an active dataset: of what is missing OpenThread
    // would keep the former network's.
    const char *why = otDatasetIsValid(&t, true) ? ask(J_SET, &t) : "bad_dataset";
    memset(&t, 0, sizeof(t));
    return why;
}

const char *nb_thread_network_new(void)
{
    return ask(J_NEW, NULL);
}

// ---- The radio's firmware ---------------------------------------------------------

static bool s_was_on;

static void back(void)
{
    const bool there = look();
    nb_bridge_radio2_reset(true);
    if (there) {
        s_kept.faults = 0;
        s.state = s_was_on ? T_STARTING : T_OFF;
        s.on = s_was_on;
    }
    xSemaphoreGive(s.radio);
    xTaskNotifyGive(s.task);
}

const char *nb_thread_radio_begin(const uint8_t *head, size_t n, size_t total)
{
    const char *why = zb_gbl_check(head, n, total, ZB_GBL_THREAD);
    if (why) {
        return why;
    }
    if (!s.task || s.state == T_UPDATING) {
        return "busy";
    }
    s_was_on = stored(); // a radio that didn't answer has switched it off for the moment only
    const bool on = s.on;
    s.on = false; // the task lets go of the radio
    xTaskNotifyGive(s.task);
    if (xSemaphoreTake(s.radio, pdMS_TO_TICKS(20000)) != pdTRUE) {
        s.on = on;
        return "busy";
    }
    s.state = T_UPDATING;
    ESP_LOGW(TAG, "Updating the second radio's firmware: %u bytes", (unsigned)total);
    s.done = 0;
    why = zb_xmodem_begin(&s.x, nb_bridge_radio2());
    if (why) { // its bootloader doesn't answer: what was there still is
        back();
    }
    return why;
}

const char *nb_thread_radio_write(const uint8_t *data, size_t n)
{
    s.done += n;
    return zb_xmodem_write(&s.x, data, n);
}

const char *nb_thread_radio_end(bool complete)
{
    const char *why = NULL;
    if (complete) {
        why = zb_xmodem_end(&s.x);
    } else {
        zb_xmodem_cancel(&s.x);
    }
    if (complete && !why) {
        ESP_LOGW(TAG, "The second radio took the new firmware");
    } else {
        ESP_LOGE(TAG, "The second radio's update stopped after %u bytes; it waits in its bootloader for another try",
                 (unsigned)s.done);
    }
    back();
    return why;
}

#endif // USE_THREAD
