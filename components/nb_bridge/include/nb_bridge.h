// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_bridge: ties the Zigbee network, the triggers, MQTT and the files
// together. It owns the task that talks to the radio and the lock that
// guards devices and triggers.
//
// The functions below take the lock themselves and are for the web server.
// Errors are stable codes for the page (docs/http-api.md), NULL when fine.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"
#include "nb_features.h"
#ifdef USE_THREAD
#include "zb_port.h"
#endif
#ifdef USE_HOME
#include "zb_home.h"
#endif

// After the files, the network and MQTT.
esp_err_t nb_bridge_start(void);
// Its task hasn't come round for two minutes: only a restart helps.
bool nb_bridge_stuck(void);
// Nobody pairs a device or draws the map, and the radio gets no new firmware.
bool nb_bridge_idle(void);
uint32_t nb_bridge_longest_ms(void); // how long it has done nothing else at most

// Long answers go out in parts, one device at a time: all of them at once
// would not fit in memory. False stops.
typedef bool (*nb_sink_t)(void *ctx, const char *text, size_t len);

cJSON *nb_bridge_zigbee_json(void);
// What Tasmota answers to one of its commands that only read the devices
// (ZbStatus1 to 3); NULL for any other, and while Zigbee is off.
cJSON *nb_bridge_ask(const char *command, const char *payload);
// {"on"} and {"repeater"}: both work at the next start; *restart: something
// changed, and one must follow. While Zigbee is off or strengthens another
// network, the devices stay in their file.
const char *nb_bridge_zigbee_set(const cJSON *body, bool *restart);
// As a repeater: {"do":"search"}, {"do":"join","pan"} one of several found,
// {"do":"leave"}, {"do":"test"} the way to the first hop, and {"do":"carry","on"}:
// whether it carries messages for the other network's bridge.
const char *nb_bridge_repeater(const cJSON *body);
// "repeater" or "coordinator", also while Zigbee is off.
const char *nb_bridge_role(void);
// What changed after revision `since`; everything when that is 0.
typedef enum {
    NB_LOOKS,       // for a page that is open: Yeelight lamps are asked more often
    NB_WAITED,      // for somebody who waits for news, day and night
    NB_NOT_WAITED,  // who would have waited, but there was no room; the answer says so
} nb_bridge_asked_t;
// As a repeater, whom it hears directly. False: it is on no network.
bool nb_bridge_near(nb_sink_t out, void *ctx);
// Asks the coordinator what they are called: {"host","password"}, or without
// them the one that knows this repeater. How it goes is in nb_bridge_zigbee_json().
const char *nb_bridge_near_names(const cJSON *body);
void nb_bridge_devices(uint32_t since, nb_bridge_asked_t how, nb_sink_t out, void *ctx);
// How far the list of devices has got, for those who wait: its revisions of
// now, below which everything is sent (`full`), of the last thing worth waking
// somebody for (`news`: not that a device was merely heard) and of the last press.
typedef struct {
    uint32_t rev, full, news, press;
} nb_bridge_news_t;
// f is called at the end of each turn of the bridge's task, some 50 times a
// second and without the lock. It must not wait for anything.
void nb_bridge_on_turn(void (*f)(const nb_bridge_news_t *news));
// live: of a scan that runs, what it has found so far.
void nb_bridge_map(nb_sink_t out, void *ctx, bool live);
const char *nb_bridge_map_scan(void);

const char *nb_bridge_permit(int seconds);
// {"name","eps":{"2":"…"},"mqtt":{…}}, whichever are to change (docs/http-api.md).
// wrong is an array, to which each name is added that is refused: {"ep","dev","at"}.
const char *nb_bridge_device_edit(const char *ieee, const cJSON *body, cJSON *wrong);
const char *nb_bridge_device_remove(const char *ieee);
const char *nb_bridge_device_interview(const char *ieee);
// What can be set on it (zb_net.h), USE_TUYA_SETTINGS. The JSON is NULL without such a device.
cJSON *nb_bridge_device_settings_json(const char *ieee);
const char *nb_bridge_device_settings_ask(const char *ieee, bool anew); // anew: also what there is, whatever is known of its kind
const char *nb_bridge_device_settings_set(const char *ieee, const cJSON *body);  // {"key","ep","value"}
// Reading one that sleeps (zb_net.h), USE_READ_LATER. The JSON is NULL without such a device.
cJSON *nb_bridge_device_reads_json(const char *ieee);
const char *nb_bridge_device_reads_begin(const char *ieee, const cJSON *body); // {"read":["Name",{"name","ep"},…],"often"}
const char *nb_bridge_device_reads_often(const char *ieee, bool on);
const char *nb_bridge_device_reads_end(const char *ieee);
// New firmware for it (zb_net.h), USE_DEVICE_UPDATES. begin has the image given back by drop().
cJSON *nb_bridge_device_fw_json(const char *ieee);
const char *nb_bridge_device_fw_ask(const char *ieee);
const char *nb_bridge_device_fw_check(const char *ieee);
const char *nb_bridge_device_fw_begin(const char *ieee, const uint8_t *image, size_t len, void (*drop)(void *image));
const char *nb_bridge_device_fw_stop(const char *ieee);
void nb_bridge_device_fw_drop(void);                    // the bridge itself is updated
const char *nb_bridge_device_command(const char *ieee, const cJSON *body);  // {"ep","cmd","v"} or {"ep","read":[…]}

// Bluetooth sensors and lamps. Before the network starts: whether it should do without
// Wi-Fi when a cable is there.
bool nb_bridge_bluetooth_wants_cable(void);
cJSON *nb_bridge_bluetooth_json(void);
cJSON *nb_bridge_bluetooth_around_json(void); // only with USE_BLUETOOTH_AROUND
const char *nb_bridge_bluetooth_set(const cJSON *body);     // {"on"}
const char *nb_bridge_bluetooth_keep(const cJSON *body);    // {"id"}
// Only with USE_BLUETOOTH_KEYS: a sensor's key, typed in, and all of them out
// of a Xiaomi account, signed in to by a code that is scanned.
const char *nb_bridge_bluetooth_key(const cJSON *body);     // {"id","key"}
const char *nb_bridge_mi_start(const cJSON *body);          // {"view","locale"}
cJSON *nb_bridge_mi_json(const char *view);                 // the code only for the page that started it
void nb_bridge_mi_stop(void);                               // or forget what it found
// Adding a lamp and whom one follows (docs/http-api.md); id: of a new one.
const char *nb_bridge_lamp(const cJSON *body, char id[17]);

// Yeelight lamps on the home's network (nb_yeelight.c). A search takes some four
// seconds: {} asks everybody, {"host"} one address. "bad_address"
const char *nb_bridge_yeelight_search(const cJSON *body);
cJSON *nb_bridge_yeelight_json(void);   // {"searching","found":[{"id","model","host","known"}]}
const char *nb_bridge_yeelight_keep(const char *id); // makes a found one a device. "no_device", "too_many_lamps", "memory"

// ZigRouters that reach a device over Wi-Fi when Zigbee doesn't (docs/wifi-backup.md).
cJSON *nb_bridge_relays_json(void);                 // those there are; NULL: not in this build
const char *nb_bridge_relay_test(const char *ieee); // whether the device's one reaches it; sends no command
cJSON *nb_bridge_relay_test_json(const char *ieee);
// An update is about to need memory.
void nb_bridge_bluetooth_make_room(void);

// Names read from a Tasmota Zigbee bridge: {"host","password"}. The answer
// tells how far that is and how many wait for their devices.
const char *nb_bridge_names_fetch(const cJSON *body);
// With list, also what those are called.
cJSON *nb_bridge_names_json(bool list);
const char *nb_bridge_names_forget(void);

// In place of a Tasmota Zigbee bridge, with its network and devices
// ("not_supported" where the build can't). Reading it takes a minute or two;
// taking over needs {"replace":true} when there are devices here, the old
// bridge switched off, and then a restart.
cJSON *nb_bridge_move_json(void);   // NULL: not supported
const char *nb_bridge_move_read(const cJSON *body); // {"host","password"}
// The same from a file of tools/tasmota_backup.py; more gives the next bytes.
const char *nb_bridge_move_file(int (*more)(void *ctx, char *buf, size_t max), void *ctx, size_t total);
const char *nb_bridge_move_forget(void);
const char *nb_bridge_move_take(const cJSON *body);

// New firmware for the radio, in pieces, on the caller's task. The first 16
// bytes are looked at before anything happens; they are written with the
// rest. end() is due once begin() returned NULL, whatever write() said;
// complete is false for an upload that was cut off.
const char *nb_bridge_radio_format(void);   // "gbl" (also .ota) or "hex"
const char *nb_bridge_radio_begin(const uint8_t *head, size_t n, size_t total);
const char *nb_bridge_radio_write(const uint8_t *data, size_t n);
const char *nb_bridge_radio_end(bool complete);

#ifdef USE_THREAD
// A second radio, which is nobody's here: nb_thread runs Thread on it.
const zb_port_t *nb_bridge_radio2(void);
// Its UART, closed, for somebody who opens it anew (OpenThread): returns which.
int nb_bridge_radio2_hand_over(int *tx, int *rx, int *rts, int *cts);
int nb_bridge_radio2_baud(bool *flow);  // at which it answered last
void nb_bridge_radio2_reset(bool hold); // into its firmware, or held in reset
int nb_bridge_zigbee_channel(void);     // of our own network, 0 without one
#endif

// The network with its keys: to keep, and to bring back here or on another
// bridge. Restoring leaves the present network.
cJSON *nb_bridge_backup_json(void);
const char *nb_bridge_restore(const cJSON *body);
const char *nb_bridge_new_network(void);

char *nb_bridge_rules_text(void); // JSON, with its "rev"; NULL when there is no room for it
const char *nb_bridge_rules_room(size_t bytes); // "memory" where a text that long can't go in
// doc is the bridge's from then on, also when it is refused; "changed" with a
// "rev" that isn't the current one any more.
const char *nb_bridge_rules_put(cJSON *doc, char *where, size_t where_len);
cJSON *nb_bridge_rules_status(void);
// Where the bridge is, {"lat","lon"}, a part of the triggers' document; and
// that with today's sunrise and sunset, in minutes after midnight.
const char *nb_bridge_place_put(const cJSON *place);
void nb_bridge_sun_json(cJSON *o);
const char *nb_bridge_rule_run(const char *id);

cJSON *nb_bridge_groups_json(void);
const char *nb_bridge_groups_put(const cJSON *doc);
const char *nb_bridge_group_command(const cJSON *body);     // {"id","cmd","v"}

cJSON *nb_bridge_drivers_json(void);
// On a file that can't be used, *line is where.
const char *nb_bridge_driver_put(const char *name, const char *text, size_t len, int *line);
const char *nb_bridge_driver_remove(const char *name);

// How many of everything there are, for usage statistics: each() gets every
// device that is in use, by "zigbee", "bluetooth" or "wifi", its kind, and what
// it says of its maker and model. Called with the lock held.
typedef struct {
    const char *zigbee;         // "online", "offline", "repeater", "off"
    char radio[32];             // its firmware
    bool bluetooth;
    int triggers, links, groups, circuits;
} nb_census_t;
typedef void (*nb_census_cb)(void *ctx, const char *via, const char *kind, const char *maker, const char *model);
void nb_bridge_census(nb_census_t *out, nb_census_cb each, void *ctx);

#ifdef USE_HOME
// The devices for HomeKit and Matter (nb_home). What is called back with the lock
// held may neither wait nor call the bridge, and nobody calls the bridge while a
// lock of theirs is taken that one of these wants.
typedef struct {
    char ieee[17];
    char name[ZB_NAME_MAX + 1];     // given by somebody, or ""
    char model[33], manuf[33];
    bool ready;                     // false: it is being asked what it is, and has no parts yet
    bool there;                     // it answers, as far as is known; of Zigbee's only while that is on
    bool zigbee;                    // it needs the Zigbee network
    int8_t battery;                 // zb_home_battery()
    const char *no;                 // zb_home_why_not(), without parts
    int16_t quiet;                  // days without a word, -1 while unknown
    uint8_t n;
    struct {
        zb_home_part_t is;
        zb_home_state_t state;
        char name[ZB_NAME_MAX + 1]; // the key's own, or ""
        bool both;                  // zb_key_both()
    } part[ZB_HOME_PARTS];
} nb_bridge_home_t;
// Each device that has changed after revision `since`, without the lock. *now: the
// revision to go on from. False: some may have been left out, so once more.
bool nb_bridge_home(zb_home_app_t app, uint32_t since, uint32_t *now, void (*each)(void *ctx, const nb_bridge_home_t *d), void *ctx);
bool nb_bridge_home_online(void);   // the Zigbee network can be used
// What somebody wants there. NULL, or why not, as nb_bridge_device_command().
const char *nb_bridge_home_light(const char *ieee, uint8_t ep, const zb_light_t *want);
const char *nb_bridge_home_cover(const char *ieee, uint8_t ep, int open);
// turn: after each turn of the bridge's task, without the lock, some 50 times a
// second. The other two with it: a key was pressed (zb_home_press()), a device is gone.
typedef struct {
    void (*turn)(uint32_t rev);
    void (*press)(const char *ieee, uint8_t ep, int press);
    void (*gone)(const char *ieee);
} nb_bridge_home_hooks_t;
void nb_bridge_home_hook(const nb_bridge_home_hooks_t *hooks);
#endif

// The last starts, [{"boot","at","why","version"}]; only with USE_RESTART_LOG.
cJSON *nb_bridge_restarts_json(void);

// Before a restart that is meant: the last values.
void nb_bridge_save(void);
// Leaves the Zigbee network and deletes the devices, triggers, groups and
// drivers. A restart must follow. True when Zigbee is off, so that the radio
// couldn't be told: nb_bridge_erased(), after the settings, makes it leave
// once it runs again.
bool nb_bridge_erase(void);
void nb_bridge_erased(void);
