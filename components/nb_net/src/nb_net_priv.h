// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nb_features.h"
#include "nb_net.h"

typedef struct {
    SemaphoreHandle_t lock;
    esp_netif_t *sta;
    esp_netif_t *ap;
    esp_netif_t *eth;             // NULL on a board without Ethernet
    uint8_t mac[6];
    char bridge_id[5];
    char ap_ssid[24];
    char display_name[24];
    char host[33];                // the bridge's name: its hostname
    char default_host[24];        // namibridge32-xxxx
    bool static_ip;               // a static address is set on the station
    bool static_eth;              // and on Ethernet
    esp_timer_handle_t ipv4_timer;
    bool fell_back;               // a join failed and the saved network is being rejoined
    bool on_saved;                // the station is set to the saved network: keep reconnecting
    volatile bool switching;      // the station is being set to another network
    volatile bool linked;         // the station is on a network, with an address or not yet
    bool unset;                   // it couldn't be set back to the saved network yet

    bool setup_done;
    bool ap_on;
    int64_t ap_off_at_us;
    esp_timer_handle_t ap_timer;

    bool joining;
    int attempts;
    nb_wifi_phase_t phase;
    nb_wifi_error_t error;
    char join_ssid[33];
    char join_pass[65];
    bool got_ip;                  // the station has an address
    bool eth_link;
    bool eth_ip;
    bool cable_only;              // Wi-Fi was left out at the start
    int64_t lost_since_us;
    uint32_t backoff_ms;
    unsigned misses;              // tries for the saved network since it was there
    uint8_t miss_reason;          // of the last of them, a wifi_err_reason_t, or 0: no address came
    bool leaving;                 // the link is left for lack of an address
    esp_timer_handle_t dhcp_timer;
    esp_timer_handle_t reconnect_timer;
    esp_timer_handle_t offline_timer;

    bool sntp_started;
    bool sntp_synced;

    struct {
        nb_net_listener_t cb;
        void *ctx;
    } listeners[4];
    int n_listeners;
} nb_net_t;

extern nb_net_t g_net;

void net_notify(void);
bool net_need_wifi(void);         // starts Wi-Fi if it was left out
void net_eth_start(void);
void net_up(void);   // an interface got an address
void net_lost(void); // an interface lost its address
void net_way_out(void); // names the interface for what is beyond the home's network
esp_netif_t *net_active(void); // the interface that carries the traffic, or NULL
void net_scan_done(void);
void net_dns_start(void);
void net_dns_stop(void);
void net_mdns_up(void);
void net_sntp_up(void);
void net_improv_on_result(bool ok);
void net_mdns_rename(const char *old_host);
void net_cfg_load(void);
void net_tz_load(void); // the stored time zone rule, or its offset
// Before joining `ssid`: its static address, or DHCP.
void net_ipv4_prepare(const char *ssid);
void net_ipv4_prepare_eth(void);
// A network other than `ssid` was saved: drop a static address of the old one.
void net_ipv4_forget_other(const char *ssid);

