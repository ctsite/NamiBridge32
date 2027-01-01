// SPDX-License-Identifier: GPL-3.0-or-later
//
// The bridge's own network settings (http-api.md#network): its name, which
// is its hostname for mDNS and DHCP, and a static IPv4 address, kept in the
// "net" document next to the Wi-Fi network. Also the time zone rule.
//
// A static address belongs to the network it was saved on ("ssid" in
// "ipv4"): it is set before joining that network, and joining another one
// returns to DHCP. esp_netif keeps a static address across reconnects and
// announces it on each one, so it is set once per join.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif.h"
#include "nb_net_priv.h"
#include "nb_net_rules.h"
#include "nb_settings.h"
#include "lwip/ip4_addr.h"

static const char *TAG = "wifi";

// The page sets the address of the interface that carries the traffic, so
// each interface keeps its own.
#define KEY_WIFI "ipv4"
#define KEY_ETH "ipv4_eth"

#define APPLY_DELAY_US (1000 * 1000) // the reply goes out before the address changes

// ---- Name ----------------------------------------------------------------------

void net_cfg_load(void)
{
    snprintf(g_net.default_host, sizeof(g_net.default_host), "namibridge32-%02x%02x", g_net.mac[4], g_net.mac[5]);
    char host[48] = "", norm[NETR_HOST_MAX + 1];
    if (nb_settings_get_str("net", "host", host, sizeof(host)) && netr_hostname(host, norm)) {
        strlcpy(g_net.host, norm, sizeof(g_net.host));
    } else {
        strlcpy(g_net.host, g_net.default_host, sizeof(g_net.host));
    }
}

esp_err_t nb_net_set_hostname(const char *name)
{
    char norm[NETR_HOST_MAX + 1];
    if (name && !netr_hostname(name, norm)) {
        return ESP_ERR_INVALID_ARG;
    }
    const char *host = name ? norm : g_net.default_host;
    cJSON *doc = nb_settings_load_obj("net");
    if (!doc) {
        return ESP_ERR_NO_MEM;
    }
    // The default is stored as no name, so it follows the bridge ID.
    nb_json_set_str(doc, "host", strcmp(host, g_net.default_host) == 0 ? NULL : host);
    esp_err_t err = nb_settings_save("net", doc);
    cJSON_Delete(doc);
    if (err != ESP_OK) {
        return err;
    }
    if (strcmp(host, g_net.host) == 0) {
        return ESP_OK;
    }
    char old[sizeof(g_net.host)];
    strlcpy(old, g_net.host, sizeof(old));
    strlcpy(g_net.host, host, sizeof(g_net.host));
    // DHCP sends it at the next renewal; mDNS answers to it at once.
    if (g_net.sta) {
        esp_netif_set_hostname(g_net.sta, g_net.host);
    }
    if (g_net.eth) {
        esp_netif_set_hostname(g_net.eth, g_net.host);
    }
    net_mdns_rename(old);
    ESP_LOGI(TAG, "Bridge name is now %s", g_net.host);
    net_notify();
    return ESP_OK;
}

// ---- IPv4 ----------------------------------------------------------------------

static void ip_str(uint32_t host_order, char *out, size_t len)
{
    snprintf(out, len, "%u.%u.%u.%u", (unsigned)(host_order >> 24), (unsigned)(host_order >> 16 & 255),
             (unsigned)(host_order >> 8 & 255), (unsigned)(host_order & 255));
}

// The static address saved for `ssid`, if any; for the cable when it is NULL.
static bool load_static(const char *ssid, esp_netif_ip_info_t *info, uint32_t *dns)
{
    cJSON *doc = nb_settings_load("net");
    const cJSON *v4 = doc ? cJSON_GetObjectItemCaseSensitive(doc, ssid ? KEY_WIFI : KEY_ETH) : NULL;
    uint32_t ip, mask, gw, d = 0;
    bool ok = cJSON_IsObject(v4) && strcmp(nb_json_str(v4, "mode", ""), "static") == 0 &&
              (!ssid || (ssid[0] && strcmp(nb_json_str(v4, "ssid", ""), ssid) == 0)) && netr_ipv4(nb_json_str(v4, "ip", ""), &ip) &&
              netr_ipv4(nb_json_str(v4, "netmask", ""), &mask) && netr_ipv4(nb_json_str(v4, "gateway", ""), &gw) &&
              (!nb_json_str(v4, "dns", "")[0] || netr_ipv4(nb_json_str(v4, "dns", ""), &d)) &&
              netr_static_ok(ip, mask, gw, d);
    cJSON_Delete(doc);
    if (ok) {
        info->ip.addr = htonl(ip);
        info->netmask.addr = htonl(mask);
        info->gw.addr = htonl(gw);
        *dns = htonl(d ? d : gw);
    }
    return ok;
}

static void prepare(esp_netif_t *netif, const char *ssid, bool *is_static)
{
    if (!netif) {
        return;
    }
    esp_netif_ip_info_t info;
    uint32_t dns;
    if (load_static(ssid, &info, &dns)) {
        esp_err_t err = esp_netif_dhcpc_stop(netif);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) {
            ESP_LOGW(TAG, "Static address: DHCP didn't stop: %s", esp_err_to_name(err));
        }
        esp_netif_set_ip_info(netif, &info);
        esp_netif_dns_info_t d = {0};
        d.ip.type = ESP_IPADDR_TYPE_V4;
        d.ip.u_addr.ip4.addr = dns;
        esp_netif_set_dns_info(netif, ESP_NETIF_DNS_MAIN, &d);
        if (!*is_static) {
            ESP_LOGI(TAG, "Static address " IPSTR, IP2STR(&info.ip));
        }
        *is_static = true;
    } else if (*is_static) {
        *is_static = false;
        esp_err_t err = esp_netif_dhcpc_start(netif);
        if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) {
            ESP_LOGW(TAG, "DHCP didn't start: %s", esp_err_to_name(err));
        }
        ESP_LOGI(TAG, "Address from DHCP");
    } else {
        return;
    }
    net_way_out();
}

void net_ipv4_prepare(const char *ssid)
{
    prepare(g_net.sta, ssid, &g_net.static_ip);
}

void net_ipv4_prepare_eth(void)
{
    prepare(g_net.eth, NULL, &g_net.static_eth);
}

// The new settings apply a moment after the reply, on the network the
// bridge is on.
static void apply_cb(void *arg)
{
    (void)arg;
    net_ipv4_prepare(g_net.join_ssid);
    net_ipv4_prepare_eth();
    net_mdns_up();
    net_notify();
}

static void apply_later(void)
{
    if (!g_net.ipv4_timer) {
        const esp_timer_create_args_t t = {.callback = apply_cb, .name = "nb_ipv4"};
        if (esp_timer_create(&t, &g_net.ipv4_timer) != ESP_OK) {
            return;
        }
    }
    esp_timer_stop(g_net.ipv4_timer);
    esp_timer_start_once(g_net.ipv4_timer, APPLY_DELAY_US);
}

esp_err_t nb_net_set_ipv4(const cJSON *v4)
{
    const char *mode = nb_json_str(v4, "mode", "");
    cJSON *doc = nb_settings_load_obj("net");
    if (!doc) {
        return ESP_ERR_NO_MEM;
    }
    const char *key = g_net.eth_ip ? KEY_ETH : KEY_WIFI;
    if (strcmp(mode, "dhcp") == 0) {
        cJSON_DeleteItemFromObjectCaseSensitive(doc, key);
    } else if (strcmp(mode, "static") == 0) {
        uint32_t ip, mask, gw, dns = 0;
        const char *d = nb_json_str(v4, "dns", "");
        if (!netr_ipv4(nb_json_str(v4, "ip", ""), &ip) || !netr_ipv4(nb_json_str(v4, "netmask", ""), &mask) ||
            !netr_ipv4(nb_json_str(v4, "gateway", ""), &gw) || (d[0] && !netr_ipv4(d, &dns)) ||
            !netr_static_ok(ip, mask, gw, dns)) {
            cJSON_Delete(doc);
            return ESP_ERR_INVALID_ARG;
        }
        // The network it belongs to: the one the bridge is on now.
        char ssid[33] = "";
        if (!nb_net_current_ssid(ssid, sizeof(ssid))) {
            strlcpy(ssid, g_net.join_ssid, sizeof(ssid));
        }
        cJSON *o = cJSON_CreateObject();
        char buf[16];
        nb_json_set_str(o, "mode", "static");
        ip_str(ip, buf, sizeof(buf));
        nb_json_set_str(o, "ip", buf);
        ip_str(mask, buf, sizeof(buf));
        nb_json_set_str(o, "netmask", buf);
        ip_str(gw, buf, sizeof(buf));
        nb_json_set_str(o, "gateway", buf);
        if (dns) {
            ip_str(dns, buf, sizeof(buf));
        } else {
            buf[0] = '\0';
        }
        nb_json_set_str(o, "dns", buf);
        nb_json_set_str(o, "ssid", ssid);
        nb_json_set_item(doc, key, o);
    } else {
        cJSON_Delete(doc);
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = nb_settings_save("net", doc);
    cJSON_Delete(doc);
    if (err == ESP_OK) {
        apply_later();
    }
    return err;
}

void nb_net_reset_ipv4(void)
{
    cJSON *doc = nb_settings_load("net");
    if (doc && (cJSON_GetObjectItemCaseSensitive(doc, KEY_WIFI) || cJSON_GetObjectItemCaseSensitive(doc, KEY_ETH))) {
        cJSON_DeleteItemFromObjectCaseSensitive(doc, KEY_WIFI);
        cJSON_DeleteItemFromObjectCaseSensitive(doc, KEY_ETH);
        nb_settings_save("net", doc);
        ESP_LOGW(TAG, "IP address settings back to automatic (DHCP)");
        apply_later();
    }
    cJSON_Delete(doc);
}

void net_ipv4_forget_other(const char *ssid)
{
    cJSON *doc = nb_settings_load("net");
    const cJSON *v4 = doc ? cJSON_GetObjectItemCaseSensitive(doc, "ipv4") : NULL;
    if (v4 && strcmp(nb_json_str(v4, "ssid", ""), ssid) != 0) {
        // It wouldn't fit the new network.
        cJSON_DeleteItemFromObjectCaseSensitive(doc, "ipv4");
        nb_settings_save("net", doc);
        ESP_LOGI(TAG, "Static address dropped: it belongs to another network");
    }
    cJSON_Delete(doc);
}

cJSON *nb_net_network_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "hostname", g_net.host);
    cJSON_AddStringToObject(o, "default_hostname", g_net.default_host);
    cJSON *doc = nb_settings_load("net");
    const cJSON *v4 = doc ? cJSON_GetObjectItemCaseSensitive(doc, g_net.eth_ip ? KEY_ETH : KEY_WIFI) : NULL;
    bool st = cJSON_IsObject(v4) && strcmp(nb_json_str(v4, "mode", ""), "static") == 0;
    cJSON *s = cJSON_AddObjectToObject(o, "ipv4");
    cJSON_AddStringToObject(s, "mode", st ? "static" : "dhcp");
    static const char *const keys[] = {"ip", "netmask", "gateway", "dns"};
    for (int i = 0; i < 4; i++) {
        cJSON_AddStringToObject(s, keys[i], st ? nb_json_str(v4, keys[i], "") : "");
    }
    cJSON_Delete(doc);
    cJSON *info = nb_net_info_json();
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(info, "ip"))) {
        cJSON *cur = cJSON_AddObjectToObject(o, "current");
        for (int i = 0; i < 4; i++) {
            const char *v = nb_json_str(info, keys[i], "");
            cJSON_AddStringToObject(cur, keys[i], v);
        }
    } else {
        cJSON_AddNullToObject(o, "current");
    }
    cJSON_Delete(info);
    return o;
}

// ---- Time zone ------------------------------------------------------------------

#define DEFAULT_TZ_RULE "CST-8"

static void apply_rule(const char *rule)
{
    setenv("TZ", rule, 1);
    tzset();
}

void net_tz_load(void)
{
    cJSON *ui = nb_settings_load("ui");
    const char *rule = nb_json_str(ui, "tz_rule", "");
    const cJSON *off = ui ? cJSON_GetObjectItemCaseSensitive(ui, "tz") : NULL;
    if (netr_tz_rule(rule)) {
        apply_rule(rule);
    } else if (cJSON_IsNumber(off)) {
        nb_net_set_tz_offset(off->valueint);
    } else {
        // Taiwan's time until a browser or the settings page says otherwise.
        apply_rule(DEFAULT_TZ_RULE);
    }
    cJSON_Delete(ui);
}

// Stores the zone with "tz", the offset now, for versions that read only that.
static esp_err_t save_tz(int automatic, const char *name, const char *rule)
{
    cJSON *ui = nb_settings_load_obj("ui");
    if (!ui) {
        return ESP_ERR_NO_MEM;
    }
    if (automatic >= 0) {
        nb_json_set_bool(ui, "tz_auto", automatic);
    }
    if (rule) {
        nb_json_set_str(ui, "tz_rule", rule);
        nb_json_set_str(ui, "tz_name", name && netr_tz_name(name) ? name : "");
    } else {
        cJSON_DeleteItemFromObjectCaseSensitive(ui, "tz_rule");
        cJSON_DeleteItemFromObjectCaseSensitive(ui, "tz_name");
    }
    nb_json_set_num(ui, "tz", nb_net_tz_offset_now());
    esp_err_t err = nb_settings_save("ui", ui);
    cJSON_Delete(ui);
    return err;
}

bool nb_net_hostname_valid(const char *name)
{
    char norm[NETR_HOST_MAX + 1];
    return netr_hostname(name, norm);
}

cJSON *nb_net_timezone_json(void)
{
    cJSON *ui = nb_settings_load("ui");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "auto", nb_json_bool(ui, "tz_auto", true));
    cJSON_AddStringToObject(o, "name", nb_json_str(ui, "tz_name", ""));
    cJSON_AddStringToObject(o, "rule", nb_json_str(ui, "tz_rule", ""));
    cJSON_AddNumberToObject(o, "offset_min", nb_net_tz_offset_now());
    cJSON_Delete(ui);
    int64_t at;
    int offset;
    if (nb_net_time_synced()) {
        cJSON_AddNumberToObject(o, "now", (double)time(NULL));
        if (netr_tz_change(time(NULL), &at, &offset)) {
            cJSON *c = cJSON_AddObjectToObject(o, "change");
            cJSON_AddNumberToObject(c, "at", (double)at);
            cJSON_AddNumberToObject(c, "offset_min", offset);
        }
    }
    return o;
}

esp_err_t nb_net_set_timezone(bool automatic, const char *name, const char *rule)
{
    if (automatic) {
        // The next browser to open the pages sends its own zone.
        cJSON *ui = nb_settings_load("ui");
        char name_now[48], rule_now[64];
        strlcpy(name_now, nb_json_str(ui, "tz_name", ""), sizeof(name_now));
        strlcpy(rule_now, nb_json_str(ui, "tz_rule", ""), sizeof(rule_now));
        cJSON_Delete(ui);
        return save_tz(1, name_now, rule_now[0] ? rule_now : NULL);
    }
    if (!netr_tz_rule(rule) || (name && name[0] && !netr_tz_name(name))) {
        return ESP_ERR_INVALID_ARG;
    }
    apply_rule(rule);
    ESP_LOGI(TAG, "Time zone %s", name && name[0] ? name : rule);
    return save_tz(0, name, rule);
}

void nb_net_browser_timezone(int offset_min, const char *name, const char *rule)
{
    cJSON *ui = nb_settings_load("ui");
    bool automatic = nb_json_bool(ui, "tz_auto", true);
    bool same = rule ? strcmp(nb_json_str(ui, "tz_rule", ""), rule) == 0
                     : nb_json_num(ui, "tz", 100000) == offset_min && !nb_json_str(ui, "tz_rule", "")[0];
    cJSON_Delete(ui);
    if (!automatic) {
        return;
    }
    if (rule && netr_tz_rule(rule)) {
        apply_rule(rule);
    } else if (offset_min >= -14 * 60 && offset_min <= 14 * 60) {
        rule = NULL;
        nb_net_set_tz_offset(offset_min);
    } else {
        return;
    }
    if (!same) {
        save_tz(-1, name, rule);
    }
}

int nb_net_tz_offset_now(void)
{
    return netr_tz_offset(time(NULL));
}
