// SPDX-License-Identifier: GPL-3.0-or-later
//
// While this bridge is a repeater in another bridge's network, it can carry that
// one's messages as a ZigRouter does (docs/wifi-backup.md). What the packets mean
// is worked out in carry.c, and the radio is zb_router.c's; this has the socket,
// the key and the switch. All of it is in the bridge's task and needs no lock, but
// for what the page and the file want to know.
//
// The key is in here and in its file, never in a log or an answer. It belongs to
// the other network and is forgotten with it.

#include "nb_bridge_i.h"
#ifdef USE_WIFI_CARRIER

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "carry.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nb_fs.h"
#include "nb_net.h"
#include "zb_router.h"

#define FILE_NAME "carrier.json"
#define AGAIN_MS 60000
#define AT_ONCE 16              // packets in one turn

static const char *TAG = "carrier";

static struct {
    uint8_t key[RELAY_KEY], network[8];
    bool has_key, off;          // off: somebody switched it off
    bool unsaved, failed;
    uint32_t failed_ms;
    carry_status_t st;          // for the page
    // Of the bridge's task alone.
    int fd;                     // 0: none
    uint32_t fd_ms;
    uint8_t *packet;
    bool linked;
} s;

// ---- For carry.c ----------------------------------------------------------------------

static int64_t h_now(void)
{
    return esp_timer_get_time() / 1000;
}

static void h_random(uint8_t *out, size_t n)
{
    esp_fill_random(out, n);
}

static void h_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(ip);
    if (s.fd > 0) {
        sendto(s.fd, p, n, 0, (const struct sockaddr *)&a, sizeof(a)); // one that fails is like one that gets lost
    }
}

static void h_state(relay_state_t *out)
{
    zb_router_self_t me;
    zb_router_self(&me);
    memcpy(out->ieee, me.ieee, 8);
    out->node = me.node;
    out->online = me.online;
    out->dbm = nb_net_eth_connected() ? 0 : (int8_t)nb_net_rssi(); // 0: on a cable
    out->silent_s = me.silent_s < 0xFFFF ? (uint16_t)me.silent_s : 0xFFFF;
}

// ---- For zb_router.c ------------------------------------------------------------------

static void c_about(char host[ZB_CARRY_HOST], uint32_t *ip, uint8_t *version)
{
    char t[64] = "";
    nb_net_hostname(t, sizeof(t));
    t[strcspn(t, ".")] = 0;
    strlcpy(host, t, ZB_CARRY_HOST);
    char at[16] = "";
    struct in_addr a;
    *ip = nb_net_ip(at, sizeof(at)) && inet_aton(at, &a) ? ntohl(a.s_addr) : 0;
    *version = s.off ? 0 : RELAY_VERSION;
}

static const char *c_build(void)
{
    return esp_app_get_description()->version;
}

static void set_key(const uint8_t *key, const uint8_t *network)
{
    bridge_lock();
    s.has_key = key != NULL;
    memset(s.key, 0, sizeof(s.key));
    memset(s.network, 0, sizeof(s.network));
    if (key) {
        memcpy(s.key, key, sizeof(s.key));
        memcpy(s.network, network, sizeof(s.network));
    }
    s.unsaved = true;
    bridge_unlock();
    carry_key(key);
}

static uint8_t here[8];         // the network it is in, 0: not known

static uint8_t c_key(const uint8_t *key, uint8_t len)
{
    if (len && len != RELAY_KEY) {
        return 0x85;            // invalid field
    }
    if (len && s.off) {
        return 0x7E;            // not authorized
    }
    if (len && !zb_ieee_set(here)) {
        return 0x01;            // failure: whose key it is can't be told yet, and it comes again
    }
    if (len ? !s.has_key || memcmp(key, s.key, RELAY_KEY) || memcmp(here, s.network, 8) : s.has_key) {
        set_key(len ? key : NULL, here);
        ESP_LOGI(TAG, "%s", len ? "The other bridge has set up the way over Wi-Fi" : "The other bridge has ended the way over Wi-Fi");
    }
    return 0;
}

static void c_network(const uint8_t ext[8])
{
    memset(here, 0, sizeof(here));
    if (ext) {
        memcpy(here, ext, 8);
    }
    if (s.has_key && (!ext || memcmp(ext, s.network, 8))) {
        ESP_LOGI(TAG, "%s: the other bridge's key is forgotten", ext ? "Another network" : "No network any more");
        set_key(NULL, NULL);
    }
    near_network(ext);
}

void carrier_start(bool repeater)
{
    static const carry_host_t HOST = {.now_ms = h_now, .random = h_random, .write = h_write, .send = zb_router_send,
                                      .near = zb_router_near, .state = h_state, .hmac = relays_hmac};
    static const zb_carrier_t MINE = {.about = c_about, .ready = carry_ready, .key = c_key, .heard = carry_heard,
                                      .sent = carry_sent, .network = c_network, .build = c_build};
    char *text = nb_fs_read(FILE_NAME, 512, NULL);
    cJSON *doc = text ? cJSON_Parse(text) : NULL;
    s.off = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(doc, "off"));
    s.has_key = bridge_get_hex(doc, "key", s.key, sizeof(s.key)) && bridge_get_hex(doc, "network", s.network, sizeof(s.network));
    cJSON_Delete(doc);
    if (text) {
        memset(text, 0, strlen(text));
    }
    free(text);
    if (!repeater) {
        // Back in a network of its own: what the other one gave it goes.
        s.unsaved = s.has_key;
        s.has_key = false;
        memset(s.key, 0, sizeof(s.key));
        return;
    }
    s.packet = malloc(RELAY_PACKET + 1);
    if (!s.packet || !carry_begin(&HOST)) {
        ESP_LOGE(TAG, "No memory");
        return;
    }
    carry_switch(!s.off);
    carry_key(s.has_key ? s.key : NULL);
    zb_router_carrier(&MINE);
}

// ---- The socket -----------------------------------------------------------------------

static bool open_socket(void)
{
    if (!nb_net_connected()) {
        if (s.fd > 0) {
            close(s.fd);
            s.fd = 0;
        }
        return false;
    }
    if (s.fd > 0) {
        return true;
    }
    if (s.fd_ms && bridge_ms() - s.fd_ms < 1000) {
        return false;
    }
    s.fd_ms = bridge_ms() | 1;
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    const struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(RELAY_PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (fd <= 0) {
        return false;
    }
    if (bind(fd, (const struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return false;
    }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    s.fd = fd;
    return true;
}

void carrier_tick(void)
{
    if (!s.packet) {
        return;
    }
    bridge_lock();
    const bool off = s.off;
    bridge_unlock();
    carry_switch(!off);
    bool empty = !open_socket();
    for (int i = 0; !empty && i < AT_ONCE; i++) {
        struct sockaddr_in from;
        socklen_t len = sizeof(from);
        const int n = recvfrom(s.fd, s.packet, RELAY_PACKET + 1, 0, (struct sockaddr *)&from, &len);
        if (n < 0) {
            empty = true;
        } else {
            carry_packet(s.packet, (size_t)n, ntohl(from.sin_addr.s_addr), ntohs(from.sin_port));
        }
    }
    carry_tick(empty);
    carry_status_t st;
    carry_status(&st);
    if (st.linked != s.linked) {
        s.linked = st.linked;
        ESP_LOGI(TAG, "%s", st.linked ? "Linked with the other bridge" : "The link with the other bridge has ended");
    }
    bridge_lock();
    s.st = st;
    bridge_unlock();
}

// ---- With the bridge's lock held ------------------------------------------------------

uint32_t carrier_bridge(void)
{
    return s.st.bridge;
}

void carrier_json(cJSON *o)
{
    cJSON *c = cJSON_AddObjectToObject(o, "carrier");
    cJSON_AddBoolToObject(c, "on", !s.off);
    cJSON_AddBoolToObject(c, "key", s.has_key);
    cJSON_AddBoolToObject(c, "linked", s.st.linked);
    if (s.st.bridge) {
        const struct in_addr a = {.s_addr = htonl(s.st.bridge)};
        char t[16];
        cJSON_AddStringToObject(c, "bridge", inet_ntoa_r(a, t, sizeof(t)));
    }
    if (s.st.used) {
        cJSON_AddNumberToObject(c, "sent", s.st.sent);
        cJSON_AddNumberToObject(c, "failed", s.st.failed);
        cJSON_AddNumberToObject(c, "heard", s.st.heard);
        cJSON_AddNumberToObject(c, "used", s.st.used_s);
    }
}

void carrier_set(bool on)
{
    if (s.off == on) {
        s.off = !on;
        s.unsaved = true;
    }
}

bool carrier_due(void)
{
    return s.unsaved && (!s.failed || bridge_ms() - s.failed_ms >= AGAIN_MS);
}

// ---- Without it -----------------------------------------------------------------------

void carrier_save(void)
{
    char t[2 * RELAY_KEY + 1];
    bridge_lock();
    if (!s.unsaved) {
        bridge_unlock();
        return;
    }
    s.unsaved = false;
    cJSON *doc = cJSON_CreateObject();
    if (s.off) {
        cJSON_AddBoolToObject(doc, "off", true);
    }
    if (s.has_key) {
        for (int k = 0; k < RELAY_KEY; k++) {
            snprintf(t + 2 * k, 3, "%02X", s.key[k]);
        }
        cJSON_AddStringToObject(doc, "key", t);
        for (int k = 0; k < 8; k++) {
            snprintf(t + 2 * k, 3, "%02X", s.network[k]);
        }
        cJSON_AddStringToObject(doc, "network", t);
    }
    bridge_unlock();
    memset(t, 0, sizeof(t));
    char *text = cJSON_PrintUnformatted(doc);
    cJSON_Delete(doc);
    const bool ok = text && nb_fs_write(FILE_NAME, text, strlen(text)) == ESP_OK;
    if (text) {
        memset(text, 0, strlen(text));
    }
    cJSON_free(text);
    bridge_lock();
    s.failed = !ok;
    if (!ok) {
        ESP_LOGE(TAG, "The key couldn't be stored");
        s.unsaved = true;
        s.failed_ms = bridge_ms();
    }
    bridge_unlock();
}

#else

void carrier_start(bool repeater)
{
    (void)repeater;
}

void carrier_tick(void)
{
}

void carrier_json(cJSON *o)
{
    (void)o;
}

void carrier_set(bool on)
{
    (void)on;
}

bool carrier_due(void)
{
    return false;
}

void carrier_save(void)
{
}

#endif
