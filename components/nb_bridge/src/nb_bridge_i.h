// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "ble_adv.h"
#include "lamp_codec.h"
#include "nb_bridge.h"
#include "nb_features.h"
#include "zb_net.h"

const zb_port_t *radio_port(void);
void radio_sleep(void);             // held in reset until the next one

void bridge_lock(void);
void bridge_unlock(void);
// A device is not what it was: the page asks for it again, and it is stored.
void bridge_touch(zb_dev_t *d);
void bridge_shown(zb_dev_t *d);     // only the page
void bridge_heard(zb_dev_t *d);     // the same, but it may only be when it was heard, and how well
uint32_t bridge_ms(void);
int64_t bridge_utc(void);           // 0 while unknown
bool bridge_free_name(const char *name);
bool bridge_zigbee_on(void);        // the switch, as it was at the start
const char *bridge_resting(void);   // why the network can't do something, or NULL
void bridge_network_put(cJSON *o, const zb_network_t *n);
bool bridge_network_get(const cJSON *o, zb_network_t *n);
bool bridge_get_hex(const cJSON *o, const char *key, uint8_t *p, size_t n);
// What a device says, as the Zigbee network tells it.
void bridge_values(zb_dev_t *d, uint8_t ep, const cJSON *values, bool command);
void bridge_message(zb_dev_t *d, uint8_t ep, const char *json);

// Requests that leave the house by themselves, one after the other on a task
// of their own. Dropped, with a line in the log, when too many wait.
void out_start(void);
void out_web(const char *url, bool any_cert);
void out_yeelight(const char *host, const char *what, int bright); // bright: percent for "on", 0 as it was

// Values alone on a topic of their own (nb_topics.c); with the lock held.
void topics_alone(const zb_dev_t *d, const cJSON *values);
void topics_message(zb_dev_t *d, uint8_t ep, const char *json); // the whole one
const char *topics_check(const cJSON *mqtt); // NULL, or a code
void topics_set(zb_dev_t *d, const cJSON *mqtt); // between the next two
// Around whatever changes a device's names or address, or removes it: what the
// server keeps of it goes where it belongs.
typedef struct {
    cJSON *topics, *mqtt;
    char level[80];
} topics_was_t;
topics_was_t topics_was(zb_dev_t *d);
void topics_now(topics_was_t *was, zb_dev_t *d); // NULL: it is gone
void topics_drop(topics_was_t *was);        // nothing came of it
void topics_tick(void);

// The devices for Home Assistant (nb_ha.c); with the lock held.
void ha_tick(void);
void ha_gone(const zb_dev_t *d);    // before it goes
void ha_leave(void);                // all settings are being erased
void ha_press(const zb_dev_t *d, uint8_t ep, const char *press, double amount);
// cmnd/<topic>/<ieee>_<endpoint>. False when the command is another one.
bool ha_command(const char *command, const char *payload, const char **why);

// Lamps that a wall switch cuts off from power (nb_circuits.c); with the lock held.
#ifdef USE_CIRCUITS
// As zb_host_t.route.
bool circuits_route(void *ctx, const zb_target_t *t, const char *name, const uint32_t v[3], int n, const char **why);
// As zb_host_t.unheard.
bool circuits_unheard(void *ctx, zb_dev_t *d, bool power);
#else
#define circuits_route NULL
#endif
// Before the triggers hear them; hops: what nb_rules_answers() said.
void circuits_values(zb_dev_t *d, uint8_t ep, const cJSON *values, uint8_t hops);
void circuits_tick(void);
bool circuits_dark(const zb_dev_t *d);              // without power, or it is starting: nothing to ask it
bool circuits_hears(zb_dev_t *l);                   // a Bluetooth lamp, its app or remote
void circuits_json(const zb_dev_t *d, cJSON *o);    // for the page
// "fed" and "others" of a PATCH, each NULL when it isn't in there. NULL, or a code.
const char *circuits_check(const zb_dev_t *d, const cJSON *fed, const cJSON *others);
void circuits_set(zb_dev_t *d, const cJSON *fed, const cJSON *others);

// The last starts (nb_restarts.c); with the lock held.
#define RESTARTS_FILE "restarts.json"
void restarts_note(void);
char *restarts_due(void);               // what has to be written now, or NULL
void restarts_write(char *text);        // that, without the lock

// What kinds of devices can be set to do (nb_kinds.c), USE_TUYA_SETTINGS; without the lock.
char *kinds_find(const char *kind);     // for zb_net_settings_ask(), to be freed; or NULL
void kinds_put(cJSON *news);            // {"<kind>":"…"}, or null to forget it; takes it

// Groups (nb_groups.c); with the lock held.
void groups_load(void);
// resting: why no device can be told, or NULL. Names change all the same.
const char *groups_put(const cJSON *doc, const char *resting); // groups_save() after it
bool groups_due(void);
const char *groups_save(void);  // without the lock
cJSON *groups_json(void);
int groups_count(void);
bool groups_known(uint16_t id);
bool groups_has(uint16_t id, const uint8_t ieee[8], uint8_t ep); // by our own list
void groups_tick(void);
void groups_device_ready(zb_dev_t *d);
void groups_found(zb_dev_t *d, uint8_t ep, const uint16_t *ids, int n); // it says that it is in these

// A Tasmota bridge, asked over its web server (nb_tas_client.c).
typedef struct {
    char host[72], password[68];
    bool file; // its answers were uploaded instead (nb_move.c)
    int ms;    // how long to wait for it, 0: as long as Tasmota may take
} tas_from_t;
const char *tas_from(const cJSON *body, tas_from_t **out); // {"host","password"}; to be freed
// NULL and why ("no_answer": nobody there, "no_reply", "password", "not_tasmota", "memory"), or a text
// to be freed.
char *tas_get(const tas_from_t *f, const char *path, const char **why);
cJSON *tas_ask(const tas_from_t *f, const char *command, const char **why);

// Another bridge's network and devices (nb_move.c), and the link keys of our
// own while the radio has none, before and after its firmware is changed.
void move_load(void);
void links_load(void);              // from their file, without the lock
void links_give(zb_network_t *n);   // for zb_net_form(), with it; valid until links_done()
void links_done(void);
void links_read(void);              // out of the radio, in its task
void links_keep(void);              // what links_read() found
void links_forget(void);
// Puts the network in place of ours, unless it is the same, from the next start on: the files of
// before are gone, and nothing is stored any more until then.
bool bridge_take_over(const zb_network_t *n, bool (*files)(void), const char *after);
int bridge_own(void);                // its Zigbee devices, also while they rest
bool bridge_devices_from(const char *file);
bool bridge_is_in(const zb_network_t *n); // no device has to be paired again for it; with the lock held

// Names from another bridge (nb_names.c); with the lock held.
void names_load(void);
void names_device_ready(zb_dev_t *d);
bool names_due(void);
void names_save(void); // without the lock

// As a repeater, what the devices of that network are called (nb_near.c).
void near_start(bool repeater);         // before the radio
void near_network(const uint8_t ext[8]); // it is in this one; NULL: in none
void near_json(cJSON *o);               // these three with the lock held
bool near_name(uint16_t node, char *out, size_t size); // false: not in the list; "": without a name
bool near_due(void);
void near_save(void);                   // and this without
// Whom it hears, and who it is; false: on no network. With the lock held.
int bridge_neighbors(uint16_t *node, int max);
bool bridge_self(uint8_t ieee[8], uint16_t *node);
uint32_t carrier_bridge(void);          // the coordinator's address, 0: not linked over Wi-Fi

// ZigRouters that reach a device when Zigbee doesn't (nb_relay.c). The first
// ones with the lock held.
#define RELAYS_FILE "relays.json"
#ifdef USE_WIFI_BACKUP
bool relays_there(void *ctx, const uint8_t by[8]);                // as zb_host_t.relayed
bool relays_send(void *ctx, const zb_relay_ask_t *a);            // as zb_host_t.relay
void relays_told(void *ctx, zb_dev_t *d, const zb_router_told_t *t); // as zb_host_t.router
#endif
// "relay" of a PATCH, NULL when it isn't in there. NULL, or a code.
const char *relays_check(const zb_dev_t *d, const cJSON *relay);
void relays_set(zb_dev_t *d, const cJSON *relay);
void relays_gone(const zb_dev_t *gone); // before it goes
void relays_json(const zb_dev_t *d, cJSON *o); // for the page
void relays_load(void);                 // once the devices are there
void relays_tick(void);
bool relays_due(void);
void relays_save(void);                 // without the lock
void relays_poll(void);                 // and so this
bool relays_hmac(const uint8_t key[16], const void *text, size_t len, uint8_t mac[32]);

// nb_carry.c: the other end of it, while this bridge is a repeater
void carrier_start(bool repeater);      // before the radio
void carrier_tick(void);                // of the bridge's task, without the lock
void carrier_json(cJSON *o);            // these three with it
void carrier_set(bool on);
bool carrier_due(void);
void carrier_save(void);                // and this without

// Bluetooth sensors, and lamps among them (nb_sensors.c); with the lock held.
void sensors_start(void);
void sensors_tick(void);
int sensors_count(void);
zb_dev_t *sensors_at(int i);
zb_dev_t *sensors_by_ieee(const uint8_t ieee[8]);
zb_dev_t *sensors_find(const char *name, uint8_t *ep); // as zb_net_find()
bool sensors_add(zb_dev_t *d);
void sensors_remove(zb_dev_t *d);
void sensors_name(zb_dev_t *d, const char *name);
void sensors_message(zb_dev_t *d, uint8_t ep, const cJSON *values);
bool sensors_asked(zb_dev_t *d); // how it is: a lamp says so by MQTT; false: nothing that could be asked
const char *sensors_locked(const zb_dev_t *d); // NULL: it can be read; else what its key is, "none" or "wrong"

bool sensors_listening(void);
bool sensors_unlock(const uint8_t mac[6]); // tries its key on what was heard last

// Keys of encrypted Bluetooth sensors (nb_keys.c); with the lock held.
#define KEYS_FILE "ble_keys.json"
#ifdef USE_BLUETOOTH_KEYS
void keys_load(bool (*known)(const uint8_t mac[6]));
void keys_save(void);               // without the lock
void keys_tick(void);
// Reads what a sensor said. A new key that fits stays with the device it is of.
bool keys_open(ble_adv_t *a, zb_dev_t *of);
bool keys_offer(const uint8_t mac[6], const uint8_t key[BLE_KEY], const char *name); // for an hour
void keys_keep(const uint8_t mac[6]);
void keys_withdraw(const uint8_t mac[6]);   // an offered one
void keys_remove(const uint8_t mac[6]);     // the one of a device that goes
void keys_forget(void);             // those that were offered
const char *keys_state(const uint8_t mac[6]); // of one that can't be read: "none" or "wrong"
cJSON *keys_waiting(void);          // [{"id","name"}]
void mi_cloud_stop(void);           // nb_mi_cloud.c
#endif

// Bluetooth lamps (nb_lamps.c): those of the devices above with `lamp` set;
// with the lock held.
bool lamps_start(void);
void lamps_tick(void);
bool lamps_add(zb_dev_t *d);
void lamps_remove(const zb_dev_t *d);
int lamps_left(void);
int lamps_follows(const zb_dev_t *d);
// As zb_net_command(); for a sensor "receive_only".
const char *lamps_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n);
void lamps_cut(const zb_dev_t *d);          // its power is gone, and with it what waited to be sent
void lamps_again(const zb_dev_t *d);        // sends it all it is to be
// Lamps on the home's network (nb_yeelight.c): those of the devices above with
// `lan` set. The first ones with the lock held, yeelights_poll() without it.
bool yeelights_add(zb_dev_t *d);
void yeelights_remove(const zb_dev_t *d);
void yeelights_looked(void);        // a page wants to know how they are
void yeelights_tick(void);
void yeelights_ask(const zb_dev_t *d); // it says how it is by MQTT, once it has answered
const char *yeelights_command(zb_dev_t *d, const char *cmd, const uint32_t v[3], int n);
// As out_yeelight(), for those at that address.
void yeelights_host(const char *host, const char *what, int bright, bool *taken);
void yeelights_poll(void);
// On Bluetooth's task, without the lock.
void lamps_on_heard(const lamp_sender_t *from, const lamp_light_t *light, int8_t rssi);
