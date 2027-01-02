// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_net: Ethernet and Wi-Fi in AP+STA mode, the setup hotspot and its captive DNS,
// scanning, joining with the failure classified, mDNS, SNTP, and Improv
// Wi-Fi on the serial port.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NB_WIFI_IDLE = 0,
    NB_WIFI_JOINING,   // associating and checking the password
    NB_WIFI_DHCP,      // associated, waiting for an address
    NB_WIFI_JOINED,
    NB_WIFI_FAILED,
} nb_wifi_phase_t;

typedef enum {
    NB_WIFI_ERR_NONE = 0,
    NB_WIFI_ERR_WRONG_PASSWORD,
    NB_WIFI_ERR_NOT_FOUND,
    NB_WIFI_ERR_NO_IP,
} nb_wifi_error_t;

const char *nb_wifi_phase_name(nb_wifi_phase_t p); // "idle", "joining", ...
const char *nb_wifi_error_name(nb_wifi_error_t e); // NULL for none, "wrong_password", ...

// Prepare the network interfaces, and work out the bridge ID from the base MAC.
esp_err_t nb_net_init(void);

// Join the saved network, or start the setup hotspot when there is none.
// While setup is not finished the hotspot stays up as well. With cable_alone
// a bridge that is set up and has a working cable leaves Wi-Fi out, to have
// the memory for Bluetooth; it starts later if the cable goes.
esp_err_t nb_net_start(bool setup_done, bool cable_alone);
bool nb_net_cable_only(void);
void nb_net_before_wifi(void (*cb)(void)); // called when it starts later

// Names. The bridge ID is the last 4 hex digits of the base (station) MAC.
const char *nb_net_bridge_id(void);       // "7F3A"
const char *nb_net_hotspot_ssid(void);    // "NamiBridge32-7F3A"
const char *nb_net_display_name(void);    // "NamiBridge32 7F3A"
void nb_net_hostname(char *out, size_t len); // the name mDNS really got, with ".local"
void nb_net_base_mac(uint8_t mac[6]);

// Scanning (on the hotspot during setup).
esp_err_t nb_net_scan_start(void);
cJSON *nb_net_scan_json(void);            // {"scanning", "networks": [...]}

// Join a network. Asynchronous: follow nb_net_phase(). The network is
// saved once the bridge has an address.
esp_err_t nb_net_join(const char *ssid, const char *password);
nb_wifi_phase_t nb_net_phase(void);
nb_wifi_error_t nb_net_error(void);
const char *nb_net_join_ssid(void);       // the network being joined or joined
bool nb_net_current_ssid(char *out, size_t len); // the network the station is on now

bool nb_net_connected(void);              // Ethernet or Wi-Fi has an address
void nb_net_trouble(char *out, size_t len); // why it has none, for a log line
bool nb_net_wifi_connected(void);
bool nb_net_wifi_wanted(void);            // it is being joined, or is joined again when it is lost
bool nb_net_eth_connected(void);          // and is then the preferred route
// The bridge's address on the interface that carries its traffic.
// The interface that counts now: the cable while it has an address, or Wi-Fi.
struct esp_netif_obj *nb_net_interface(void);
bool nb_net_ip(char *out, size_t len);
bool nb_net_wifi_ip(char *out, size_t len);
// Whether `ip` is one of the bridge's own addresses.
bool nb_net_own_ip(const char *ip);
// Whether the bridge has the hardware address of a host in its own network
// (network byte order). What is sent to one without waits until it answers a
// broadcast. Not with a lock held: the network's task is asked.
bool nb_net_knows(uint32_t addr);
int nb_net_rssi(void);                    // 0 when not connected
const char *nb_net_rssi_level(int rssi);  // "excellent", "good", "fair", "weak"
bool nb_net_saved_ssid(char *out, size_t len);

// The network group of Bridge information (http-api.md, /api/bridge).
cJSON *nb_net_info_json(void);

// The bridge's name and IPv4 settings (http-api.md#network).
cJSON *nb_net_network_json(void);
// NULL: the default, namibridge32-xxxx. ESP_ERR_INVALID_ARG for a bad name.
esp_err_t nb_net_set_hostname(const char *name);
bool nb_net_hostname_valid(const char *name);
// {"mode": "dhcp"} or {"mode": "static", "ip", "netmask", "gateway", "dns"}.
// Saved for the current network and applied about a second later.
// ESP_ERR_INVALID_ARG for addresses that don't make a subnet.
esp_err_t nb_net_set_ipv4(const cJSON *ipv4);
// Back to DHCP (the button hold).
void nb_net_reset_ipv4(void);
// Change Network after setup: turn the hotspot on and join `ssid`; the saved
// network stays saved until the new one has an address.
esp_err_t nb_net_change(const char *ssid, const char *password);

// The setup hotspot.
bool nb_net_hotspot_on(void);
void nb_net_hotspot_stop_after(uint32_t seconds);
int nb_net_hotspot_clients(void);         // devices on it now
int nb_net_hotspot_off_in(void);          // seconds until it turns off, -1 when not scheduled
// Whether an IPv4 address (network byte order) belongs to a hotspot client.
bool nb_net_is_hotspot_client(uint32_t addr);

// Time: SNTP once joined; the browser's clock until then.
bool nb_net_time_synced(void);
void nb_net_set_time(int64_t epoch);
void nb_net_set_tz_offset(int minutes_east); // applied to log times and "errors today"
int nb_net_tz_offset_now(void);              // the current UTC offset in minutes east
// The time zone (http-api.md#time-zone), kept in the "ui" document.
cJSON *nb_net_timezone_json(void);
// From the settings page: `automatic`, or a zone `name` and its POSIX `rule`.
esp_err_t nb_net_set_timezone(bool automatic, const char *name, const char *rule);
// From the browser (PUT /api/time): taken only while the time zone is
// automatic. `rule` and `name` may be NULL (an offset alone).
void nb_net_browser_timezone(int offset_min, const char *name, const char *rule);

// Something changed (phase, connection, hotspot). Called from the event task.
typedef void (*nb_net_listener_t)(void *ctx);
void nb_net_add_listener(nb_net_listener_t cb, void *ctx);

// Setup has finished: the hotspot now only returns when the network is lost.
void nb_net_setup_done(void);

// mDNS. Something else that names the responder's host calls
// nb_net_mdns_refresh() afterwards to put the bridge's name back, or
// nb_net_mdns_delegate() to have the bridge's name answered as an extra
// (delegated) host name with the bridge's address.
void nb_net_mdns_refresh(void);
void nb_net_mdns_delegate(void);

// Improv Wi-Fi over the serial console, in builds with USE_IMPROV.
void nb_net_improv_start(const char *firmware_name, const char *firmware_version, const char *chip);

#ifdef __cplusplus
}
#endif
