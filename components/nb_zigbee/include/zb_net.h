// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Zigbee network as the rest of the firmware sees it: devices that join
// and introduce themselves, values that arrive, commands that go out.
//
// One task runs zb_net_poll() in a loop. Other tasks may call the functions
// below it while they hold the host's lock; none of them waits for the
// radio, they leave work for the task. Callbacks come from the task with the
// lock held.

#pragma once

#include "zb_dev.h"
#include "zb_radio.h"

typedef enum {
    ZB_EV_STATE,        // the radio's or the network's state changed
    ZB_EV_JOINED,       // a device is new, or came back
    ZB_EV_READY,        // it answered everything
    ZB_EV_CHANGED,      // something to be stored: address, model, battery...
    ZB_EV_LEFT,
    ZB_EV_REMOVED,      // taken off the list; the last look at it
    ZB_EV_NAMING,       // its name or address is about to change; ZB_EV_CHANGED when it has
    ZB_EV_PERMIT,       // joining opened or closed
    ZB_EV_MAP,          // the scan of the mesh moved on or ended
    ZB_EV_HEARD,        // when it was heard, how well, or not at all; nothing to store
} zb_event_t;

typedef struct {
    struct zb_dev *dev;                             // or NULL for a group
    uint8_t ep;                                     // 0: the first that fits
    uint16_t group;
} zb_target_t;

// ---- The way over Wi-Fi (USE_WIFI_BACKUP) ----
//
// One more way for a message in the mesh: a router beside the device sends it,
// and hands back what the device says, over the home's network (nb_relay.c,
// docs/wifi-backup.md).

#define ZB_RELAY_MAX 82         // bytes of a message it takes
#define ZB_RELAY_END_MS 30000   // the host has given an answer by then
#define ZB_RELAY_LATE_MS 10000  // a press that comes later than that is told to nobody

typedef struct {
    uint16_t id;                // for zb_net_relayed()
    const zb_dev_t *dev;        // only for the call, as are `by` and `data`
    const uint8_t *by;          // the router
    uint16_t profile, cluster;
    uint8_t ep, len;
    const uint8_t *data;
    uint32_t left_ms;           // for how long it may still go out
    bool tried;                 // Zigbee has just failed to deliver it; or else that way is closed for now
} zb_relay_ask_t;

typedef enum {
    ZB_RELAY_DELIVERED,         // the device confirmed it
    ZB_RELAY_LOST,              // it went out, or may have, and nobody confirmed it
    ZB_RELAY_NOT_NEAR,          // the device isn't around that router, so surely nothing went out;
    ZB_RELAY_UNSENT,            // nor here, since the router can't be asked,
    ZB_RELAY_LATER,             // or has too much to do: once more in a moment
} zb_relay_came_t;

// What a device said to the router.
typedef struct {
    const uint8_t *by;          // the router
    uint8_t ieee[8];            // all zero: the router doesn't know whose `node` is
    uint16_t node, profile, cluster;
    uint8_t ep, len;
    const uint8_t *data;
    uint32_t ago_ms;
} zb_relay_heard_t;

// What a router tells of itself on its cluster 0xFCA0.
typedef struct {
    const char *host;           // its name on the home's network, or NULL: not told
    bool has_ip, has_version, has_key;
    uint32_t ip;                // a.b.c.d is a << 24 | …; 0: it isn't on Wi-Fi
    uint8_t version;            // of the protocol; 0: it is switched off there, or
    bool old;                   // its firmware knows nothing of this
    uint8_t key;                // the status of its answer to zb_net_router_key()
} zb_router_told_t;

typedef struct {
    void *ctx;
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    int64_t (*utc)(void *ctx);          // 0 while unknown
    int32_t (*utc_offset)(void *ctx);   // seconds east
    // What a device said, as soon as it did. command: a press, not a value.
    void (*values)(void *ctx, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *values, bool command);
    // The message for tele/<bridge>/<device>/SENSOR, merged (docs/mqtt.md).
    void (*message)(void *ctx, zb_dev_t *d, uint8_t ep, const char *json);
    void (*event)(void *ctx, zb_event_t ev, zb_dev_t *d); // d may be NULL
    // Devices that aren't of this network (ble), or NULL: by name, for the
    // commands of zb_cmnd.h, and a command to one, as zb_net_command().
    zb_dev_t *(*find)(void *ctx, const char *name, uint8_t *ep);
    const char *(*command)(void *ctx, zb_dev_t *d, const char *name, const uint32_t v[3], int n);
    // Asked before a command goes out, to a device or a group. True: it is
    // taken care of, *why as zb_net_command() would answer. Without a name:
    // whether the target's Power is more than its own (ZbSwitch).
    bool (*route)(void *ctx, const zb_target_t *t, const char *name, const uint32_t v[3], int n, const char **why);
    // Asked before attributes of a device are read; power: its Power is among
    // them. True: it can't answer, or not over Zigbee, and what there is to
    // say of it was said, or will be.
    bool (*unheard)(void *ctx, zb_dev_t *d, bool power);
    // The answer to zb_net_groups_ask(), which goes nowhere else.
    void (*groups)(void *ctx, zb_dev_t *d, uint8_t ep, const uint16_t *ids, int n);
#ifdef USE_WIFI_BACKUP
    // Whether that router can be asked over Wi-Fi, as far as is known.
    bool (*relayed)(void *ctx, const uint8_t by[8]);
    // Has it sent. What came of it is told with zb_net_relayed(), never from in
    // here. False: too much is under way.
    bool (*relay)(void *ctx, const zb_relay_ask_t *a);
    void (*router)(void *ctx, zb_dev_t *d, const zb_router_told_t *t);
#endif
} zb_host_t;

void zb_net_start(const zb_radio_t *radio, const zb_port_t *port, const zb_host_t *host);
void zb_net_stop(void);
void zb_net_poll(uint32_t wait_ms);

// ---- With the lock held ----

zb_radio_state_t zb_net_state(void);
const uint8_t *zb_net_ieee(void);
const char *zb_net_version(void);
// The network the radio is on, keys included; false while it isn't on one.
bool zb_net_network(zb_network_t *out);
// What the radio didn't tell of the network it is still in (a reply got lost)
// is as it was: a key of zeros or a counter that starts anew would be the end
// of it, should it ever have to be brought back from the settings. Whether
// everything is known.
bool zb_net_fill(zb_network_t *n, const zb_network_t *was);
// Whether everybody can look this key up: what other software has as its
// default, and what makers test their boards with.
bool zb_net_key_public(const uint8_t key[ZB_KEY_LEN]);
// For when the radio is on none (ZB_RADIO_NO_NETWORK).
void zb_net_form_new(void);                         // a random one on the quietest channel
void zb_net_form(const zb_network_t *n, bool restore);
void zb_net_leave(void);
void zb_net_ping(const zb_dev_t *d);          // asks for a sign of life; it is heard then
void zb_net_restart_radio(void);                    // with a reset; the network is resumed
// Lends the radio's UART to somebody else, for an update of its firmware.
// It is free once zb_net_held() says so; zb_net_poll() does nothing then.
// Giving it back resets the radio. before is called first, from
// zb_net_poll(), while the radio still answers; it may be NULL.
void zb_net_hold(bool on, void (*before)(void));
bool zb_net_held(void);
// The devices' link keys, blocking for a few seconds: only in before. -1 when
// the radio can't tell.
int zb_net_links(zb_link_key_t *out, int max);

zb_dev_t *zb_net_devices(void);                     // a linked list
int zb_net_count(void);
bool zb_net_add(zb_dev_t *d);                       // takes a stored or imported one
zb_dev_t *zb_net_by_node(uint16_t node);
zb_dev_t *zb_net_by_ieee(const uint8_t ieee[8]);
// By the name of a device or an endpoint, by "0x1A2B" or by IEEE address.
// *ep is the named endpoint, or 0 when it was the device that matched.
zb_dev_t *zb_net_find(const char *what, uint8_t *ep);
void zb_net_remove(zb_dev_t *d);                    // tells it to leave, forgets it
void zb_net_interview(zb_dev_t *d);                 // again from the start
// In use from now on, the caller's: the uploaded ones, and our own for what
// those leave alone. Either may be NULL.
void zb_net_drivers(const zb_driver_t *list, const zb_driver_t *own);

void zb_net_permit(uint8_t seconds);                // 0 closes
int zb_net_permit_left(void);

// All of these queue a message and return NULL, or a stable code when they
// can't: "offline", "busy", "unknown_command", "unknown_attribute",
// "no_endpoint", "value".
const char *zb_net_frame(const zb_target_t *t, uint16_t cluster, uint16_t manuf, bool cluster_specific,
                         bool from_server, uint8_t cmd, const uint8_t *payload, uint8_t len);
// A command by Tasmota's name ("Power", "Dimmer", "ShutterClose").
const char *zb_net_command(const zb_target_t *t, const char *name, const uint32_t v[3], int n);
const char *zb_net_read(const zb_target_t *t, const char *const *names, int n);
const char *zb_net_write(const zb_target_t *t, const char *name, double value);
const char *zb_net_group_member(zb_dev_t *d, uint8_t ep, uint16_t group, bool add);
// Asks which groups an endpoint is in, after everything else that waits. One
// question at a time: a new one takes the place of the one before.
bool zb_net_groups_ask(zb_dev_t *d, uint8_t ep);
void zb_net_listen(uint16_t group);
// What the host knows of a device without it saying so (taken): told as a message
// of it, not to host.values(); keep: as its last values, too.
void zb_net_say(zb_dev_t *d, uint8_t ep, cJSON *values, bool keep);
bool zb_net_routed(const zb_target_t *t);           // host.route() without a name
#ifdef USE_WIFI_BACKUP
void zb_net_relayed(uint16_t id, zb_relay_came_t came);
void zb_net_relay_heard(const zb_relay_heard_t *h);
bool zb_net_router_is(const zb_dev_t *d);           // it has the cluster
bool zb_net_router_ask(zb_dev_t *d);                // host.router() gets the answers to these
bool zb_net_router_key(zb_dev_t *d, const uint8_t key[16]); // NULL: it is to forget it
#endif
// The first endpoint with this input cluster, else the first; 0 for none.
uint8_t zb_net_ep_for(zb_dev_t *d, uint16_t cluster);

// ---- What can be set on a device, most of them Tuya's (zb_tuya.c, USE_TUYA_SETTINGS) ----

bool zb_net_settings_can(const zb_dev_t *d);        // worth asking: some of them may have some
// Asks which it has and how they are, one device at a time. NULL, or a code:
// "not_supported", "offline". known: what another of its kind has said, or
// NULL; then it is only asked how they are.
const char *zb_net_settings_ask(zb_dev_t *d, const char *known);
// Maker, model and version, which devices alike share.
void zb_net_settings_kind(zb_dev_t *d, char *out, size_t len);
// Once the device asked last has said all it says, and only if that is news:
// {"<kind>":"<known>"} to be kept, else NULL.
cJSON *zb_net_settings_learned(void);
// {"state":"none"|"asking"|"ready"|"silent","items":[{"key","ep","value","busy","refused"}]};
// without a value while it is asked for (busy), or when it didn't say
cJSON *zb_net_settings_json(const zb_dev_t *d);
// One it has said; ep 0 for those of the whole device. "no_setting", "value", "offline".
const char *zb_net_settings_set(zb_dev_t *d, const char *key, uint8_t ep, uint32_t value);

// ---- Reading a device that sleeps (zb_reads.c, USE_READ_LATER) ----

// Asks at once, and then whenever it says something; often: every 6 seconds as well,
// for 5 minutes. It goes on until all is answered, for a day at the most, and
// begins anew when it is called again.
#define ZB_LATER_MAX 8
typedef struct {
    const char *name;   // of an attribute, or "0402/0000"
    uint8_t ep;         // 0: whichever has it
} zb_later_t;
const char *zb_net_later_begin(zb_dev_t *d, const zb_later_t *what, int n, bool often);
const char *zb_net_later_often(const zb_dev_t *d, bool on);
void zb_net_later_end(const zb_dev_t *d);
const char *zb_net_later_state(const zb_dev_t *d); // NULL: nobody wants anything of it
cJSON *zb_net_later_json(const zb_dev_t *d);

// ---- New firmware for a device (zb_ota.c, USE_DEVICE_UPDATES) ----

bool zb_net_ota_can(const zb_dev_t *d);
bool zb_net_ota_busy(void);             // one is on its way to a device
// Asks what it runs. NULL, or "not_supported", "offline", "busy".
const char *zb_net_ota_ask(zb_dev_t *d);
// Before the file is taken in: NULL, or "ask_first", "busy", "offline".
const char *zb_net_ota_check(const zb_dev_t *d);
// Reads the image where it is and gives it back by drop(), in any case and before
// this returns when it says why not. Also "not_ota_file", "other_device",
// "other_hardware", "not_newer_device".
const char *zb_net_ota_begin(zb_dev_t *d, const uint8_t *image, uint32_t len, void (*drop)(void *image));
const char *zb_net_ota_stop(zb_dev_t *d);   // "not_running"
void zb_net_ota_drop(void);                 // the bridge needs its memory, or restarts
// {"state":"none"|"asking"|"known"|"silent"|"offered"|"sending"|"installing"|"done"|"failed",
//  "manuf","type","version","hw","to","sent","size","left","stopping","why"}
cJSON *zb_net_ota_json(const zb_dev_t *d);

// ---- The map ----

typedef struct {
    uint16_t from, to;          // from hears to
    uint8_t lqi;
    uint8_t rel;                // of to: 0 parent, 1 child, 2 sibling, 3 none
} zb_link_t;

typedef struct {
    uint16_t from, to, via;
} zb_route_t;

typedef struct {
    bool running;
    int asked, total;           // routers
    int64_t at;                 // UTC of the end of the last scan, 0: never
    zb_link_t *links;
    int n_links;
    zb_route_t *routes;
    int n_routes;
    uint16_t *silent;           // routers that didn't answer
    int n_silent;
} zb_map_t;

bool zb_net_map_scan(void);     // false when it can't start now
const zb_map_t *zb_net_map(void);
const zb_map_t *zb_net_map_next(void); // what a scan has found so far, NULL when none runs
