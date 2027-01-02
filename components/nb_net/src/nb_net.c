// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wi-Fi: the station, the setup hotspot, scanning and joining.
//
// Joining classifies a failure as one of the three outcomes the setup page
// explains: wrong password, network not found, no IP address. During setup
// the hotspot stays up (AP+STA), so the page sees the outcome live. In
// AP+STA mode the hotspot follows the station's channel; the page survives
// the move by reconnecting and reading the status again.

#include "nb_net.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "nb_net_priv.h"
#include "nb_settings.h"
#include "lwip/etharp.h"
#include "lwip/ip4_addr.h"
#include "lwip/netif.h"

static const char *TAG = "wifi";

#define CABLE_GONE_US (15 * 1000 * 1000LL) // then Wi-Fi starts, if it was left out
#define WIFI_FIRST "wifi_first"     // the next start is not to wait for the cable

static void (*s_before_wifi)(void);

#define JOIN_ATTEMPTS 3
#define DHCP_TIMEOUT_US (20 * 1000 * 1000LL)
#define RELINK_US (30 * 1000 * 1000LL)      // on the saved network, but without an address
#define JOIN_TIMEOUT_US (60 * 1000 * 1000LL) // all attempts; no event tells of one that never began
#define LOST_HOTSPOT_AFTER_US (5 * 60 * 1000 * 1000LL)
#define OFFLINE_HOTSPOT_AFTER_US (90 * 1000 * 1000LL) // with no saved network and no cable
#define SETUP_HOTSPOT_AFTER_JOIN_S (30 * 60)
#define MAX_NETWORKS 24

nb_net_t g_net;

const char *nb_wifi_phase_name(nb_wifi_phase_t p)
{
    switch (p) {
    case NB_WIFI_JOINING:
        return "joining";
    case NB_WIFI_DHCP:
        return "dhcp";
    case NB_WIFI_JOINED:
        return "joined";
    case NB_WIFI_FAILED:
        return "failed";
    default:
        return "idle";
    }
}

const char *nb_wifi_error_name(nb_wifi_error_t e)
{
    switch (e) {
    case NB_WIFI_ERR_WRONG_PASSWORD:
        return "wrong_password";
    case NB_WIFI_ERR_NOT_FOUND:
        return "not_found";
    case NB_WIFI_ERR_NO_IP:
        return "no_ip";
    default:
        return NULL;
    }
}

const char *nb_net_rssi_level(int rssi)
{
    if (rssi == 0) {
        return "weak";
    }
    if (rssi >= -50) {
        return "excellent";
    }
    if (rssi >= -60) {
        return "good";
    }
    if (rssi >= -70) {
        return "fair";
    }
    return "weak";
}

void net_notify(void)
{
    for (int i = 0; i < g_net.n_listeners; i++) {
        g_net.listeners[i].cb(g_net.listeners[i].ctx);
    }
}

void nb_net_add_listener(nb_net_listener_t cb, void *ctx)
{
    if (g_net.n_listeners < 4) {
        g_net.listeners[g_net.n_listeners].ctx = ctx;
        g_net.listeners[g_net.n_listeners].cb = cb;
        g_net.n_listeners++;
    }
}

// ---- Names -------------------------------------------------------------------

const char *nb_net_bridge_id(void)
{
    return g_net.bridge_id;
}

const char *nb_net_hotspot_ssid(void)
{
    return g_net.ap_ssid;
}

const char *nb_net_display_name(void)
{
    return g_net.display_name;
}

void nb_net_base_mac(uint8_t mac[6])
{
    memcpy(mac, g_net.mac, 6);
}

// ---- Hotspot -------------------------------------------------------------------

static void ap_set_config(uint8_t channel)
{
    wifi_config_t ap = {0};
    size_t n = strlen(g_net.ap_ssid);
    memcpy(ap.ap.ssid, g_net.ap_ssid, n);
    ap.ap.ssid_len = (uint8_t)n;
    ap.ap.channel = channel ? channel : 1;
    // Open unless the build options give the hotspot a password.
    if (CONFIG_NB_HOTSPOT_PASSWORD[0]) {
        strlcpy((char *)ap.ap.password, CONFIG_NB_HOTSPOT_PASSWORD, sizeof(ap.ap.password));
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap.ap.authmode = WIFI_AUTH_OPEN;
    }
    ap.ap.max_connection = 4;
    ap.ap.beacon_interval = 100;
    esp_wifi_set_config(WIFI_IF_AP, &ap);
}

static void hotspot_start(void)
{
    if (g_net.ap_on) {
        return;
    }
    wifi_mode_t mode = WIFI_MODE_STA;
    esp_wifi_get_mode(&mode);
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    ap_set_config(0);
    // DHCP option 114 points captive-portal-aware phones at the page.
    static char uri[] = "http://192.168.4.1/";
    esp_netif_dhcps_stop(g_net.ap);
    esp_netif_dhcps_option(g_net.ap, ESP_NETIF_OP_SET, ESP_NETIF_CAPTIVEPORTAL_URI, uri, strlen(uri));
    esp_netif_dhcps_start(g_net.ap);
    g_net.ap_on = true;
    net_dns_start();
    ESP_LOGI(TAG, "Setup hotspot %s is on", g_net.ap_ssid);
    net_notify();
}

static void hotspot_stop(void)
{
    if (!g_net.ap_on) {
        return;
    }
    net_dns_stop();
    esp_wifi_set_mode(WIFI_MODE_STA);
    g_net.ap_on = false;
    g_net.ap_off_at_us = 0;
    ESP_LOGI(TAG, "Setup hotspot is off");
    net_notify();
}

bool nb_net_hotspot_on(void)
{
    return g_net.ap_on;
}

static void hotspot_timer_cb(void *arg)
{
    (void)arg;
    hotspot_stop();
}

void nb_net_hotspot_stop_after(uint32_t seconds)
{
    esp_timer_stop(g_net.ap_timer);
    if (!g_net.ap_on) {
        return;
    }
    if (seconds == 0) {
        hotspot_stop();
        return;
    }
    g_net.ap_off_at_us = esp_timer_get_time() + (int64_t)seconds * 1000000;
    esp_timer_start_once(g_net.ap_timer, (uint64_t)seconds * 1000000);
    ESP_LOGI(TAG, "Setup hotspot turns off in %lu s", (unsigned long)seconds);
}

int nb_net_hotspot_clients(void)
{
    wifi_sta_list_t l;
    return g_net.ap_on && esp_wifi_ap_get_sta_list(&l) == ESP_OK ? l.num : 0;
}

int nb_net_hotspot_off_in(void)
{
    if (!g_net.ap_on || !g_net.ap_off_at_us) {
        return -1;
    }
    int64_t left = (g_net.ap_off_at_us - esp_timer_get_time()) / 1000000;
    return left > 0 ? (int)left : 0;
}

bool nb_net_is_hotspot_client(uint32_t addr)
{
    if (!g_net.ap_on) {
        return false;
    }
    esp_netif_ip_info_t ip;
    if (esp_netif_get_ip_info(g_net.ap, &ip) != ESP_OK) {
        return false;
    }
    return (addr & ip.netmask.addr) == (ip.ip.addr & ip.netmask.addr);
}

// ---- Station ----------------------------------------------------------------------

static esp_err_t set_sta_config(const char *ssid, const char *password)
{
    wifi_config_t sta = {0};
    // A 32-byte SSID, and a password given as the 64-digit hex key, fill
    // their fields without a terminating zero.
    memcpy(sta.sta.ssid, ssid, strnlen(ssid, sizeof(sta.sta.ssid)));
    if (password) {
        memcpy(sta.sta.password, password, strnlen(password, sizeof(sta.sta.password)));
    }
    sta.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    // Each attempt begins with the strongest access point again. Without this
    // one that refuses the bridge is all it ever tries, however many there are.
    sta.sta.failure_retry_cnt = 1;
    sta.sta.threshold.authmode = WIFI_AUTH_OPEN;
    sta.sta.pmf_cfg.capable = true;
    sta.sta.pmf_cfg.required = false;
    return esp_wifi_set_config(WIFI_IF_STA, &sta);
}

// Leave the network and connect to another. The driver refuses new details
// while it is connecting, and would go on with the old ones, so the event of
// this leaving must not connect again (`switching`). It may also come later:
// see WIFI_EVENT_STA_DISCONNECTED.
static esp_err_t switch_sta(const char *ssid, const char *password)
{
    esp_err_t err = ESP_FAIL;
    g_net.switching = true;
    g_net.linked = false;
    for (int i = 0; i < 10; i++) {
        esp_wifi_disconnect();
        err = set_sta_config(ssid, password);
        if (err != ESP_ERR_WIFI_STATE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Setting the network failed: %s", esp_err_to_name(err));
    } else {
        net_ipv4_prepare(ssid);
        err = esp_wifi_connect();
        if (err == ESP_ERR_WIFI_CONN) {
            err = ESP_OK; // under way already
        }
    }
    g_net.switching = false;
    return err;
}

bool nb_net_saved_ssid(char *out, size_t len)
{
    return nb_settings_get_str("net", "ssid", out, len) && out[0];
}

// A passphrase of up to 63 characters, or the key itself as 64 hex digits.
static bool password_ok(const char *p)
{
    size_t n = p ? strlen(p) : 0;
    if (n <= 63) {
        return true;
    }
    if (n > 64) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (!isxdigit((unsigned char)p[i])) {
            return false;
        }
    }
    return true;
}

static void join_failed(nb_wifi_error_t err);

esp_err_t nb_net_join(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || !password_ok(password)) {
        return ESP_ERR_INVALID_ARG;
    }
    net_need_wifi();
    xSemaphoreTake(g_net.lock, portMAX_DELAY);
    strlcpy(g_net.join_ssid, ssid, sizeof(g_net.join_ssid));
    strlcpy(g_net.join_pass, password ? password : "", sizeof(g_net.join_pass));
    g_net.joining = true;
    g_net.on_saved = false;
    g_net.fell_back = false;
    g_net.attempts = 0;
    g_net.phase = NB_WIFI_JOINING;
    g_net.error = NB_WIFI_ERR_NONE;
    g_net.got_ip = false;
    xSemaphoreGive(g_net.lock);
    esp_timer_stop(g_net.dhcp_timer);
    ESP_LOGI(TAG, "Joining \"%s\"", ssid);
    esp_timer_stop(g_net.reconnect_timer);
    esp_timer_start_once(g_net.dhcp_timer, JOIN_TIMEOUT_US);
    if (switch_sta(ssid, password) != ESP_OK) {
        // Nothing was tried, so nothing may be saved as joined.
        join_failed(NB_WIFI_ERR_NOT_FOUND);
        return ESP_OK;
    }
    net_notify();
    return ESP_OK;
}

esp_err_t nb_net_change(const char *ssid, const char *password)
{
    if (!ssid || !ssid[0] || strlen(ssid) > 32 || !password_ok(password)) {
        return ESP_ERR_INVALID_ARG;
    }
    // The page may lose the bridge while it tries; the hotspot is the way
    // back if the old network can't be reached either.
    net_need_wifi();
    esp_timer_stop(g_net.ap_timer);
    g_net.ap_off_at_us = 0;
    hotspot_start();
    return nb_net_join(ssid, password);
}

nb_wifi_phase_t nb_net_phase(void)
{
    return g_net.phase;
}

nb_wifi_error_t nb_net_error(void)
{
    return g_net.error;
}

const char *nb_net_join_ssid(void)
{
    return g_net.join_ssid;
}

bool nb_net_current_ssid(char *out, size_t len)
{
    wifi_ap_record_t ap;
    if (!g_net.got_ip || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return false;
    }
    strlcpy(out, (const char *)ap.ssid, len);
    return true;
}

bool nb_net_connected(void)
{
    return g_net.got_ip || g_net.eth_ip;
}

void nb_net_trouble(char *out, size_t len)
{
    if (nb_net_connected()) {
        snprintf(out, len, "none");
    } else if (g_net.linked) {
        snprintf(out, len, "on Wi-Fi without an address, %u tries before", g_net.misses);
    } else if (g_net.misses && !g_net.miss_reason) {
        snprintf(out, len, "%u tries for Wi-Fi, the last without an address", g_net.misses);
    } else {
        snprintf(out, len, "%u tries for Wi-Fi, the last for reason %u", g_net.misses, g_net.miss_reason);
    }
}

bool nb_net_wifi_connected(void)
{
    return g_net.got_ip;
}

bool nb_net_wifi_wanted(void)
{
    return g_net.on_saved || g_net.phase == NB_WIFI_JOINING || g_net.phase == NB_WIFI_DHCP;
}

bool nb_net_eth_connected(void)
{
    return g_net.eth_ip;
}

esp_netif_t *nb_net_interface(void)
{
    return net_active();
}

esp_netif_t *net_active(void)
{
    return g_net.eth_ip ? g_net.eth : g_net.got_ip ? g_net.sta : NULL;
}

static bool netif_ip(esp_netif_t *netif, char *out, size_t len)
{
    esp_netif_ip_info_t ip;
    if (!netif || esp_netif_get_ip_info(netif, &ip) != ESP_OK || ip.ip.addr == 0) {
        if (len) {
            out[0] = '\0';
        }
        return false;
    }
    snprintf(out, len, IPSTR, IP2STR(&ip.ip));
    return true;
}

bool nb_net_ip(char *out, size_t len)
{
    return netif_ip(net_active(), out, len);
}

bool nb_net_wifi_ip(char *out, size_t len)
{
    return netif_ip(g_net.got_ip ? g_net.sta : NULL, out, len);
}

bool nb_net_own_ip(const char *ip)
{
    char own[16];
    return (netif_ip(g_net.got_ip ? g_net.sta : NULL, own, sizeof(own)) && strcmp(ip, own) == 0) ||
           (netif_ip(g_net.eth_ip ? g_net.eth : NULL, own, sizeof(own)) && strcmp(ip, own) == 0);
}

typedef struct {
    ip4_addr_t ip;
    bool near, known;
} who_t;

static esp_err_t look_up(void *arg)
{
    who_t *w = arg;
    struct netif *n;
    NETIF_FOREACH(n)
    {
        struct eth_addr *mac;
        const ip4_addr_t *ip;
        if (netif_is_up(n) && (n->flags & NETIF_FLAG_ETHARP) && !ip4_addr_isany(netif_ip4_addr(n)) &&
            ip4_addr_netcmp(&w->ip, netif_ip4_addr(n), netif_ip4_netmask(n))) {
            w->near = true;
            w->known |= etharp_find_addr(n, &w->ip, &mac, &ip) >= 0;
        }
    }
    return ESP_OK;
}

bool nb_net_knows(uint32_t addr)
{
    who_t w = {.ip.addr = addr};
    return esp_netif_tcpip_exec(look_up, &w) != ESP_OK || !w.near || w.known; // one behind a router has none here
}

int nb_net_rssi(void)
{
    wifi_ap_record_t ap;
    if (!g_net.got_ip || esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0;
    }
    return ap.rssi;
}

#if !CONFIG_NB_BOARD_EMULATOR // which has no Wi-Fi
static nb_wifi_error_t classify(uint8_t reason)
{
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
    case WIFI_REASON_BEACON_TIMEOUT:
        return NB_WIFI_ERR_NOT_FOUND;
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_MIC_FAILURE:
    case WIFI_REASON_802_1X_AUTH_FAILED:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_ASSOC_FAIL:
        return NB_WIFI_ERR_WRONG_PASSWORD;
    default:
        return NB_WIFI_ERR_NONE; // not decisive; try again
    }
}

#endif

// Connect to the saved network. Every failure to connect ends in an event
// that starts the timer again, except a call that failed itself.
static void connect_saved(void)
{
    if (esp_wifi_connect() != ESP_OK) {
        esp_timer_stop(g_net.reconnect_timer);
        esp_timer_start_once(g_net.reconnect_timer, 30 * 1000 * 1000);
    }
}

// Back to the network in the settings, and at it again when that fails.
static void rejoin_saved(const char *ssid, const char *pass)
{
    g_net.unset = switch_sta(ssid, pass) != ESP_OK;
    if (g_net.unset) {
        esp_timer_stop(g_net.reconnect_timer);
        esp_timer_start_once(g_net.reconnect_timer, 30 * 1000 * 1000);
    }
}

static void join_failed(nb_wifi_error_t err)
{
    xSemaphoreTake(g_net.lock, portMAX_DELAY);
    g_net.phase = NB_WIFI_FAILED;
    g_net.error = err;
    g_net.joining = false;
    xSemaphoreGive(g_net.lock);
    esp_timer_stop(g_net.dhcp_timer);
    ESP_LOGW(TAG, "Joining \"%s\" failed: %s", g_net.join_ssid, nb_wifi_error_name(err));
    net_improv_on_result(false);
    // Go back to the saved network, if there is one and it is another (or
    // the same one with its saved password, after Change Network).
    char saved[33], pass[65] = "";
    bool have = nb_net_saved_ssid(saved, sizeof(saved));
    if (have) {
        nb_settings_get_str("net", "pass", pass, sizeof(pass));
    }
    if (have) {
        ESP_LOGI(TAG, "Back to \"%s\"", saved);
        // The very same details failed: they worked once, so the network is
        // probably away, and joining it later isn't a failed change.
        g_net.fell_back = strcmp(saved, g_net.join_ssid) != 0 || strcmp(pass, g_net.join_pass) != 0;
        g_net.on_saved = true;
        if (!g_net.lost_since_us) {
            g_net.lost_since_us = esp_timer_get_time();
        }
        rejoin_saved(saved, pass);
    } else {
        esp_wifi_disconnect();
    }
    memset(pass, 0, sizeof(pass));
    // It was opened for the change; on a cable nothing else ends it.
    if (g_net.eth_ip && g_net.ap_on && g_net.setup_done && !g_net.ap_off_at_us) {
        nb_net_hotspot_stop_after(300);
    }
    net_notify();
}

static void dhcp_timer_cb(void *arg)
{
    (void)arg;
    if (g_net.joining && !g_net.got_ip) {
        join_failed(g_net.phase == NB_WIFI_DHCP ? NB_WIFI_ERR_NO_IP : NB_WIFI_ERR_NOT_FOUND);
    } else if (g_net.linked && !g_net.got_ip) {
        if (nb_net_hotspot_clients()) { // connecting would disturb who is there to change the network
            esp_timer_start_once(g_net.dhcp_timer, RELINK_US);
            return;
        }
        if (!g_net.misses || g_net.miss_reason || g_net.misses % 20 == 0) {
            ESP_LOGW(TAG, "On \"%s\", but without an address; connecting again", g_net.join_ssid);
        }
        // The event of this leaving connects again.
        g_net.leaving = true;
        esp_wifi_disconnect();
    }
}

static void reconnect_timer_cb(void *arg)
{
    (void)arg;
    if (g_net.got_ip || g_net.joining) {
        return;
    }
    if (!g_net.unset) {
        connect_saved();
        return;
    }
    char ssid[33], pass[65] = "";
    if (nb_net_saved_ssid(ssid, sizeof(ssid))) {
        nb_settings_get_str("net", "pass", pass, sizeof(pass));
        rejoin_saved(ssid, pass);
        memset(pass, 0, sizeof(pass));
    }
}

#if !CONFIG_NB_BOARD_EMULATOR // which has no Wi-Fi
static void save_network(void)
{
    cJSON *doc = nb_settings_load_obj("net");
    if (!doc) {
        return;
    }
    const char *old_ssid = nb_json_str(doc, "ssid", "");
    const char *old_pass = nb_json_str(doc, "pass", "");
    if (strcmp(old_ssid, g_net.join_ssid) != 0 || strcmp(old_pass, g_net.join_pass) != 0) {
        if (strcmp(old_ssid, g_net.join_ssid) != 0) {
            net_ipv4_forget_other(g_net.join_ssid);
            cJSON_Delete(doc);
            doc = nb_settings_load_obj("net");
            if (!doc) {
                return;
            }
        }
        nb_json_set_str(doc, "ssid", g_net.join_ssid);
        nb_json_set_str(doc, "pass", g_net.join_pass);
        nb_settings_save("net", doc);
    }
    cJSON_Delete(doc);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    switch (id) {
    case WIFI_EVENT_SCAN_DONE:
        net_scan_done();
        break;
    case WIFI_EVENT_STA_CONNECTED:
        // `lost_since_us` goes on until there is an address: a router that
        // gives none is as good as away.
        g_net.linked = true;
#if CONFIG_LWIP_IPV6
        esp_netif_create_ip6_linklocal(g_net.sta); // its others come from the router
#endif
        net_way_out(); // ESP-IDF's own handler comes before this one and has started DHCP
        if (!g_net.joining) {
            if (!esp_timer_is_active(g_net.offline_timer)) {
                esp_timer_start_once(g_net.offline_timer, LOST_HOTSPOT_AFTER_US);
            }
            esp_timer_stop(g_net.dhcp_timer);
            esp_timer_start_once(g_net.dhcp_timer, RELINK_US);
        } else {
            g_net.phase = NB_WIFI_DHCP;
            esp_timer_stop(g_net.dhcp_timer);
            esp_timer_start_once(g_net.dhcp_timer, DHCP_TIMEOUT_US);
            net_notify();
        }
        break;
    case WIFI_EVENT_STA_DISCONNECTED: {
        wifi_event_sta_disconnected_t *ev = data;
        bool had_ip = g_net.got_ip;
        const uint8_t reason = g_net.leaving ? 0 : ev->reason;
        g_net.leaving = false;
        g_net.got_ip = false;
        g_net.linked = false;
        if (g_net.switching) {
            break;
        }
        if (g_net.joining && g_net.phase == NB_WIFI_JOINING &&
            (ev->reason == WIFI_REASON_ASSOC_LEAVE || ev->reason == WIFI_REASON_STA_LEAVING)) {
            // Our own leaving of the network before, told late: no attempt.
            // The new one is under way, and then the driver refuses this.
            esp_wifi_connect();
            break;
        }
        if (g_net.joining) {
            nb_wifi_error_t err = classify(ev->reason);
            g_net.attempts++;
            ESP_LOGI(TAG, "Join attempt %d: reason %d", g_net.attempts, ev->reason);
            if (g_net.attempts >= JOIN_ATTEMPTS || (err == NB_WIFI_ERR_WRONG_PASSWORD && g_net.attempts >= 2)) {
                join_failed(err != NB_WIFI_ERR_NONE ? err : NB_WIFI_ERR_NOT_FOUND);
            } else {
                g_net.phase = NB_WIFI_JOINING;
                esp_timer_stop(g_net.dhcp_timer);
                esp_timer_start_once(g_net.dhcp_timer, JOIN_TIMEOUT_US);
                esp_wifi_connect();
            }
            break;
        }
        if (had_ip) {
            ESP_LOGW(TAG, "Disconnected from \"%s\" (reason %d)", g_net.join_ssid, ev->reason);
            g_net.lost_since_us = esp_timer_get_time();
            g_net.backoff_ms = 1000;
            if (g_net.eth_ip) {
                net_lost();
            }
            net_notify();
        }
        if (g_net.on_saved) {
            // The first, each new reason and every twentieth: a bridge that
            // finds no network has only this to tell why.
            if (!had_ip && (!g_net.misses++ || reason != g_net.miss_reason || g_net.misses % 20 == 0) && reason) {
                ESP_LOGW(TAG, "Not on \"%s\" yet, try %u: reason %d", g_net.join_ssid, g_net.misses, reason);
            }
            g_net.miss_reason = reason;
            // Keep trying the saved network with a growing pause, whatever
            // `phase` still says of a change that failed before.
            uint32_t ms = g_net.backoff_ms ? g_net.backoff_ms : 1000;
            g_net.backoff_ms = ms * 2 > 30000 ? 30000 : ms * 2;
            esp_timer_stop(g_net.reconnect_timer);
            esp_timer_start_once(g_net.reconnect_timer, (uint64_t)ms * 1000);
            // The network seems gone for good (router replaced, password
            // changed): bring the hotspot back so the bridge can be reached.
            if (g_net.lost_since_us && !g_net.ap_on && !g_net.eth_ip &&
                esp_timer_get_time() - g_net.lost_since_us > LOST_HOTSPOT_AFTER_US) {
                ESP_LOGW(TAG, "No network for 5 minutes; starting the setup hotspot");
                hotspot_start();
            }
        }
        break;
    }
    case WIFI_EVENT_AP_STACONNECTED:
        ESP_LOGI(TAG, "A device joined the setup hotspot");
        break;
    default:
        break;
    }
}

static void on_ip_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    (void)base;
    if (id != IP_EVENT_STA_GOT_IP) {
        if (id == IP_EVENT_STA_LOST_IP) {
            g_net.got_ip = false;
            if (!g_net.lost_since_us) {
                g_net.lost_since_us = esp_timer_get_time();
            }
            net_lost();
            net_notify();
            if (g_net.linked && !g_net.joining) {
                esp_timer_stop(g_net.dhcp_timer);
                esp_timer_start_once(g_net.dhcp_timer, RELINK_US);
            }
        }
        return;
    }
    // A static address is told as soon as it is set, with the network before
    // still up or with none: only one on a link says that joining worked.
    if (!g_net.linked) {
        return;
    }
    ip_event_got_ip_t *ev = data;
    esp_timer_stop(g_net.dhcp_timer);
    g_net.got_ip = true;
    g_net.on_saved = true;
    g_net.lost_since_us = 0;
    g_net.backoff_ms = 0;
    g_net.misses = 0;
    bool was_joining = g_net.joining;
    g_net.joining = false;
    if (g_net.fell_back) {
        // Back on the saved network after a failed change: the page still
        // reads why the new one failed (http-api.md, wifi/status).
        g_net.fell_back = false;
        nb_net_saved_ssid(g_net.join_ssid, sizeof(g_net.join_ssid));
    } else {
        g_net.phase = NB_WIFI_JOINED;
        g_net.error = NB_WIFI_ERR_NONE;
    }
    ESP_LOGI(TAG, "Connected to \"%s\", address " IPSTR, g_net.join_ssid, IP2STR(&ev->ip_info.ip));
    if (was_joining) {
        save_network();
    }
    net_improv_on_result(true);
    net_up();
    net_notify();
}
#endif

// ---- Either interface ----------------------------------------------------------

// The way out of the home's network, and the name servers, go with the interface
// that has an address. ESP-IDF's own choice goes by which one is up, and a cable
// is that without an address as well: with its IPv6 one alone, or when its lease
// has run out. Then nothing beyond the home was reached, though Wi-Fi was there.
// And whenever DHCP starts on any interface, or an address is set by hand, it
// empties the one list of name servers, whoever carries the traffic: named once
// more, that one brings its own back.
void net_way_out(void)
{
    esp_netif_t *n = net_active();
    if (n) {
        esp_netif_set_default_netif(n);
    }
}

void net_up(void)
{
    net_way_out();
    esp_timer_stop(g_net.offline_timer);
    net_mdns_up();
    net_sntp_up();
    // A hotspot that came back because the network was lost goes away
    // again once the network is back, unless setup still needs it.
    if (g_net.ap_on && g_net.setup_done && !g_net.ap_off_at_us) {
        nb_net_hotspot_stop_after(300);
    }
    // Setup continues on the home network; an open hotspot shouldn't stay
    // up for a setup that is never finished.
    if (g_net.ap_on && !g_net.setup_done && !g_net.ap_off_at_us) {
        nb_net_hotspot_stop_after(SETUP_HOTSPOT_AFTER_JOIN_S);
    }
}

// A bridge that lives on its cable alone has no station whose failures
// would bring the hotspot back, so a timer watches it.
void net_lost(void)
{
    net_way_out();
    if (!nb_net_connected()) {
        // LOST_IP comes some two minutes after the network went: the time that
        // has passed since then counts.
        if (g_net.cable_only || !esp_timer_is_active(g_net.offline_timer)) {
            esp_timer_stop(g_net.offline_timer);
            esp_timer_start_once(g_net.offline_timer, g_net.cable_only ? CABLE_GONE_US : OFFLINE_HOTSPOT_AFTER_US);
        }
    } else {
        net_mdns_up(); // the name now answers with the other address
    }
}

#ifdef USE_ETHERNET
static void need_wifi_task(void *arg);
#endif

static void offline_timer_cb(void *arg)
{
    (void)arg;
    if (nb_net_connected() || g_net.ap_on) {
        return;
    }
#ifdef USE_ETHERNET
    if (g_net.cable_only) {
        xTaskCreate(need_wifi_task, "need_wifi", 5120, NULL, 5, NULL);
        return;
    }
#endif
    ESP_LOGW(TAG, "No network; starting the setup hotspot");
    hotspot_start();
}

// ---- Life cycle -----------------------------------------------------------------------

static esp_err_t wifi_init(void)
{
#if CONFIG_NB_BOARD_EMULATOR
    return ESP_ERR_NOT_SUPPORTED;
#else
    g_net.sta = esp_netif_create_default_wifi_sta();
    g_net.ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(g_net.sta, g_net.host);

    // The network is kept in the bridge's own settings; Wi-Fi itself
    // stores nothing, so it starts even when NVS can't be read.
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    const esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi doesn't start: %s", esp_err_to_name(err));
        return err;
    }
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_ip_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_ip_event, NULL);
    return ESP_OK;
#endif
}

static esp_err_t wifi_start(void)
{
    char ssid[33] = "", pass[65] = "";
    const bool saved = nb_net_saved_ssid(ssid, sizeof(ssid));
    if (saved) {
        nb_settings_get_str("net", "pass", pass, sizeof(pass));
    }
    // A bridge set up on its cable alone needs no hotspot, until it finds
    // itself without a network.
    const bool hotspot = !g_net.setup_done || (!saved && !g_net.eth);
    esp_wifi_set_mode(hotspot ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    const esp_err_t err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start failed: %s", esp_err_to_name(err));
        memset(pass, 0, sizeof(pass));
        return err;
    }
    if (!saved && !hotspot) {
        esp_timer_start_once(g_net.offline_timer, OFFLINE_HOTSPOT_AFTER_US);
    }
    if (hotspot) {
        g_net.ap_on = false;
        hotspot_start();
    }
    if (saved) {
        strlcpy(g_net.join_ssid, ssid, sizeof(g_net.join_ssid));
        g_net.phase = NB_WIFI_IDLE;
        set_sta_config(ssid, pass);
        net_ipv4_prepare(ssid);
        ESP_LOGI(TAG, "Connecting to \"%s\"", ssid);
        g_net.lost_since_us = esp_timer_get_time();
        g_net.on_saved = true;
        connect_saved();
    } else {
        ESP_LOGI(TAG, "No Wi-Fi network saved");
    }
    memset(pass, 0, sizeof(pass));
    return ESP_OK;
}

#ifdef USE_ETHERNET
// Wi-Fi left out for Bluetooth is needed after all: the cable is gone, or
// someone looks for a network. Not from a timer or an event: it takes long.
bool net_need_wifi(void)
{
    static StaticSemaphore_t mem;
    static SemaphoreHandle_t once;
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    taskENTER_CRITICAL(&mux);
    if (!once) {
        once = xSemaphoreCreateMutexStatic(&mem);
    }
    taskEXIT_CRITICAL(&mux);
    xSemaphoreTake(once, portMAX_DELAY);
    if (g_net.cable_only) {
        ESP_LOGI(TAG, "Wi-Fi is needed after all");
        if (s_before_wifi) {
            s_before_wifi();
        }
        if (wifi_init() != ESP_OK || wifi_start() != ESP_OK) {
            // Most likely memory in pieces. The next start is with Wi-Fi.
            nb_sys_set_str(WIFI_FIRST, "1");
            nb_sys_set_restart_reason("wifi_needed");
            esp_restart();
        }
        g_net.cable_only = false;
    }
    xSemaphoreGive(once);
    return true;
}

static void need_wifi_task(void *arg)
{
    (void)arg;
    net_need_wifi();
    if (!nb_net_connected() && !g_net.ap_on && !g_net.join_ssid[0]) {
        hotspot_start();
    }
    vTaskDelete(NULL);
}

#else // it always runs

bool net_need_wifi(void)
{
    return true;
}

#endif

void nb_net_before_wifi(void (*cb)(void))
{
    s_before_wifi = cb;
}

bool nb_net_cable_only(void)
{
    return g_net.cable_only;
}

esp_err_t nb_net_init(void)
{
    g_net.lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    esp_read_mac(g_net.mac, ESP_MAC_WIFI_STA);
    snprintf(g_net.bridge_id, sizeof(g_net.bridge_id), "%02X%02X", g_net.mac[4], g_net.mac[5]);
    snprintf(g_net.ap_ssid, sizeof(g_net.ap_ssid), "NamiBridge32-%s", g_net.bridge_id);
    snprintf(g_net.display_name, sizeof(g_net.display_name), "NamiBridge32 %s", g_net.bridge_id);
    net_cfg_load();
    const esp_timer_create_args_t dhcp = {.callback = dhcp_timer_cb, .name = "nb_dhcp"};
    esp_timer_create(&dhcp, &g_net.dhcp_timer);
    const esp_timer_create_args_t ap = {.callback = hotspot_timer_cb, .name = "nb_ap"};
    esp_timer_create(&ap, &g_net.ap_timer);
    const esp_timer_create_args_t rc = {.callback = reconnect_timer_cb, .name = "nb_reconn"};
    esp_timer_create(&rc, &g_net.reconnect_timer);
    const esp_timer_create_args_t off = {.callback = offline_timer_cb, .name = "nb_offline"};
    esp_timer_create(&off, &g_net.offline_timer);

    net_tz_load();
    return ESP_OK;
}

#if defined(USE_ETHERNET) && !CONFIG_NB_BOARD_EMULATOR
// Whether the cable alone will do: it has a link within 4 seconds and an
// address within 10.
static bool cable_carries(void)
{
    char first[4] = "";
    if (nb_sys_get_str(WIFI_FIRST, first, sizeof(first)) && first[0] == '1') {
        nb_sys_set_str(WIFI_FIRST, "0");
        return false;
    }
    for (int ms = 0; g_net.eth && ms < 10000 && (g_net.eth_link || ms < 4000); ms += 100) {
        if (nb_net_eth_connected()) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    return false;
}
#endif

esp_err_t nb_net_start(bool setup_done, bool cable_alone)
{
    g_net.setup_done = setup_done;
    net_eth_start();
#if CONFIG_NB_BOARD_EMULATOR
    (void)cable_alone;
    return ESP_OK; // no Wi-Fi in the emulator
#else
#ifdef USE_ETHERNET
    if (setup_done && cable_alone && cable_carries()) {
        ESP_LOGI(TAG, "The cable carries the traffic; Wi-Fi stays off for Bluetooth");
        g_net.cable_only = true;
        return ESP_OK;
    }
#else
    (void)cable_alone;
#endif
    const esp_err_t err = wifi_init();
    return err != ESP_OK ? err : wifi_start();
#endif
}

void nb_net_setup_done(void)
{
    g_net.setup_done = true;
}

cJSON *nb_net_info_json(void)
{
    cJSON *o = cJSON_CreateObject();
    wifi_ap_record_t ap;
    bool have_ap = g_net.got_ip && esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
    if (have_ap) {
        cJSON_AddStringToObject(o, "ssid", (const char *)ap.ssid);
        cJSON_AddNumberToObject(o, "rssi", ap.rssi);
        cJSON_AddStringToObject(o, "rssi_level", nb_net_rssi_level(ap.rssi));
        cJSON_AddNumberToObject(o, "channel", ap.primary);
        char bssid[18];
        snprintf(bssid, sizeof(bssid), MACSTR, MAC2STR(ap.bssid));
        cJSON_AddStringToObject(o, "bssid", bssid);
    } else {
        cJSON_AddNullToObject(o, "ssid");
        cJSON_AddNullToObject(o, "rssi");
        cJSON_AddNullToObject(o, "rssi_level");
        cJSON_AddNullToObject(o, "channel");
        cJSON_AddNullToObject(o, "bssid");
    }
    char host[48];
    nb_net_hostname(host, sizeof(host));
    cJSON_AddStringToObject(o, "hostname", host);
    esp_netif_ip_info_t ip;
    esp_netif_t *active = net_active();
    cJSON_AddStringToObject(o, "route", active == NULL ? "none" : active == g_net.sta ? "wifi" : "ethernet");
    if (g_net.eth) {
        cJSON *e = cJSON_AddObjectToObject(o, "ethernet");
        cJSON_AddBoolToObject(e, "link", g_net.eth_link);
        char eip[16];
        if (g_net.eth_ip && netif_ip(g_net.eth, eip, sizeof(eip))) {
            cJSON_AddStringToObject(e, "ip", eip);
        } else {
            cJSON_AddNullToObject(e, "ip");
        }
    } else {
        cJSON_AddNullToObject(o, "ethernet"); // the board has none
    }
    char wip[16];
    if (nb_net_wifi_ip(wip, sizeof(wip))) {
        cJSON_AddStringToObject(o, "wifi_ip", wip);
    } else {
        cJSON_AddNullToObject(o, "wifi_ip");
    }
    if (active && esp_netif_get_ip_info(active, &ip) == ESP_OK) {
        char buf[16];
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip.ip));
        cJSON_AddStringToObject(o, "ip", buf);
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip.netmask));
        cJSON_AddStringToObject(o, "netmask", buf);
        snprintf(buf, sizeof(buf), IPSTR, IP2STR(&ip.gw));
        cJSON_AddStringToObject(o, "gateway", buf);
        esp_netif_dns_info_t dns;
        if (esp_netif_get_dns_info(active, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK) {
            snprintf(buf, sizeof(buf), IPSTR, IP2STR(&dns.ip.u_addr.ip4));
            cJSON_AddStringToObject(o, "dns", buf);
        } else {
            cJSON_AddNullToObject(o, "dns");
        }
    } else {
        cJSON_AddNullToObject(o, "ip");
        cJSON_AddNullToObject(o, "netmask");
        cJSON_AddNullToObject(o, "gateway");
        cJSON_AddNullToObject(o, "dns");
    }
    cJSON_AddBoolToObject(o, "hotspot", g_net.ap_on);
    return o;
}

// ---- Time ---------------------------------------------------------------------------

bool nb_net_time_synced(void)
{
    return time(NULL) > 1700000000;
}

void nb_net_set_time(int64_t epoch)
{
    if (g_net.sntp_synced || epoch < 1700000000) {
        return;
    }
    struct timeval tv = {.tv_sec = (time_t)epoch};
    settimeofday(&tv, NULL);
    ESP_LOGI("boot", "Clock set from the browser");
}

void nb_net_set_tz_offset(int minutes_east)
{
    if (minutes_east < -14 * 60 || minutes_east > 14 * 60) {
        return;
    }
    // POSIX TZ strings count west of UTC as positive.
    int m = -minutes_east;
    char tz[24];
    snprintf(tz, sizeof(tz), "UTC%c%d:%02d", m < 0 ? '-' : '+', abs(m) / 60, abs(m) % 60);
    setenv("TZ", tz, 1);
    tzset();
}
