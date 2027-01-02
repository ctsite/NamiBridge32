// SPDX-License-Identifier: GPL-3.0-or-later
//
// The devices of the network: who they are, what the user calls them and
// their endpoints, and what they last said.

#pragma once

#include "nb_features.h"
#include "zb_attr.h"

#define ZB_EP_MAX 8
#define ZB_DEV_MAX 128
#define ZB_NAME_MAX 64          // bytes of UTF-8, without the end

typedef enum { ZB_TYPE_UNKNOWN, ZB_TYPE_ROUTER, ZB_TYPE_END } zb_type_t;

typedef struct {
    uint8_t id;
    uint16_t profile, device;
    uint8_t n_in, n_out;
    uint16_t *clusters;         // the inputs, then the outputs
    char *name;                 // given by somebody, or NULL
    cJSON *values;              // last known: {"Power":1,"Dimmer":125}
} zb_ep_t;

// Where the questions to a new device stand (zb_interview.c).
typedef struct {
    uint8_t stage;              // 0: nothing asked yet
    uint8_t ep, step;
    uint8_t tries, rounds;
    bool waiting, stalled;
    uint8_t absent;             // a bit for each of ep[] that the device no longer speaks of
    uint32_t due_ms;
} zb_iv_t;

#ifdef USE_CIRCUITS
// What a lamp gets its power through (nb_circuits.c, docs/circuits.md).
typedef struct {
    uint8_t dev[8], ep;         // the key of a wall switch; ep 0: one the bridge knows nothing of

    // Not stored:
    enum { CI_LIVE, CI_DARK, CI_WAKING } state;
    int8_t key;                 // the key's Power, -1 while unknown
    int8_t want;                // how it is to be when it wakes: 0, or 1 as ever
    bool asked;                 // for a sign of life
    bool past;                  // the last it said before its power went must have come in
    bool tell;                  // that it is off, to MQTT
    bool rising;                // its key was told to be on, at rise_ms
    bool again;                 // a Bluetooth lamp: to be told once more
    uint8_t tries;              // how often the key was asked how it is
    uint8_t hops;               // commands that led to the state it is in
    uint32_t since_ms;          // of the state; while the key is unknown, when it was asked
    uint32_t mark_ms;           // heard_ms then: another one is a word of it since
    uint32_t rise_ms;
    uint8_t held_ep;
    int16_t held[2];            // brightness and white it waits for, -1: none
    int16_t asked_for[2];       // what it was told as one of the circuit, at asked_ms
    int16_t told[2];            // what was said of the circuit last
    uint32_t asked_ms;
} zb_fed_t;
#endif

#ifdef USE_WIFI_BACKUP
// The router beside a device that is asked over Wi-Fi when Zigbee doesn't reach it.
typedef struct {
    uint8_t by[8];
    bool no_reports;            // it is left alone: nothing asks it to report to that router (zb_ties.c)

    // Not stored:
    bool lost;                  // Zigbee didn't deliver the last message; until it is heard again
    bool reached;               // the router did, since then
    uint32_t lost_ms;           // when Zigbee was last tried
    uint32_t said_ms;           // when the router last handed over something it said
#ifdef USE_WIFI_BACKUP_FIRST
    bool first;                 // asked before Zigbee is, for a trial
#endif
    uint8_t sure;               // a bit for each of ep[] that told its Power since its last command
} zb_way_t;

#define ZB_TIES_MAX 8

// A router it reports to besides us (zb_ties.c), as long as a binding may be left.
// More than one, when another was chosen before the bindings to the last were undone.
typedef struct zb_tie {
    struct zb_tie *next;
    uint8_t by[8];
    bool done;                  // all are made

    // Not stored:
    bool undoing, rests;
    bool unasked;               // none was asked for yet, so none is there
    bool lost;                  // Zigbee didn't deliver the last question about one
    bool there;                 // the router was, when the rest began
    uint8_t tries, refused, rested; // the last: times in a row
    uint16_t step;
    uint32_t ms;
} zb_tie_t;
#endif

#ifdef USE_HA_DISCOVERY
// What Home Assistant was told of it (nb_ha.c): numbers made of the messages.
typedef struct {
    uint16_t round;             // of telling everything; 0: nothing yet
    uint32_t rev, shape, state[ZB_EP_MAX];
    uint8_t ep[ZB_EP_MAX];      // whose state is on the server, 0: none
    int8_t there;               // -1 while untold
    bool waits;                 // there was no room for its config
    uint32_t tried_ms;
} zb_ha_told_t;
#endif

typedef struct zb_dev {
    struct zb_dev *next;
    uint8_t ieee[8];            // little-endian, as on the air
    uint16_t node;              // 0xFFFF while unknown
    zb_type_t type;
    bool sleepy;                // its radio is off between polls
    bool ready;                 // interviewed
    bool known;                 // it was, once: what it can do stays while it is read anew
    bool ble;                   // not of this network: a Bluetooth sensor or lamp, or one of `lan`
    cJSON *lamp;                // what its host keeps about a Bluetooth lamp
    char *lan;                  // the address of a lamp on the home's network, or NULL
    cJSON *mqtt;                // how its values are published, or NULL (nb_topics.c)
#ifdef USE_CIRCUITS
    zb_fed_t *fed;              // NULL: it always has power
    uint8_t others[ZB_EP_MAX];  // a switch's keys that ordinary bulbs hang on, too; 0: no more
#endif
#ifdef USE_WIFI_BACKUP
    zb_way_t *way;              // NULL: Zigbee alone
    zb_tie_t *tie;              // or NULL
#endif
    char *name;                 // given by somebody, or NULL
    char model[33], manuf[33];
    uint16_t manuf_code;
    uint16_t zone_type;         // IAS, 0xFFFF
    uint16_t ac[6];
    zb_ep_t ep[ZB_EP_MAX];
    uint8_t n_ep;
    int16_t battery;            // percent, -1
    int64_t battery_at;         // UTC, 0
    int64_t seen;               // UTC, 0
    uint8_t lqi;
    int8_t rssi;
    bool failed;                // the last message to it didn't arrive

    // Not stored:
    bool heard;                 // since the bridge started
    uint32_t heard_ms;
    zb_report_t report;
    zb_iv_t iv;
    uint16_t paired_again;      // how often it joined though it was here already
    bool told_failed;           // the host's: what who waits for news knows of `failed`
    uint8_t last_seq, last_ep;  // of its last command, to drop repeats
    uint16_t last_cluster;
    uint32_t last_ms;
    bool last_any;
    uint32_t battery_asked_ms;
    bool battery_asked;
    uint8_t groups_told;        // a bit for each of ep[] that said which groups it is in
    uint8_t vacant_ep;          // its occupancy ends at vacant_ms; 0: no
    uint32_t vacant_ms;
    uint32_t rev;               // the host's
#ifdef USE_HA_DISCOVERY
    zb_ha_told_t ha;
#endif
} zb_dev_t;

zb_dev_t *zb_dev_new(const uint8_t ieee[8]);
void zb_dev_free(zb_dev_t *d);
zb_ep_t *zb_dev_ep(zb_dev_t *d, uint8_t id);        // NULL when it has none
zb_ep_t *zb_dev_add_ep(zb_dev_t *d, uint8_t id);    // or finds it
bool zb_ep_has(const zb_ep_t *e, uint16_t cluster, bool out);
void zb_ep_set_clusters(zb_ep_t *e, const uint16_t *in, uint8_t n_in, const uint16_t *out, uint8_t n_out);
void zb_dev_forget_ep(zb_dev_t *d, int i);          // ep[i], but not its name
// Gives a remote an endpoint for each key that it doesn't have one for
// (zb_attr_keys()). Nothing may be sent to those.
void zb_dev_shape_keys(zb_dev_t *d);
// What it is to whoever uses it: "lamp", "switch", "door"…, one of KINDS[] in
// zb_dev.c, as the page has it; "other" also for one that hasn't said yet.
const char *zb_dev_kind(const zb_dev_t *d);
// Whether it is a key of a remote: it says that it was pressed, and nobody sends
// it a command.
bool zb_dev_only_tells(const zb_dev_t *d, uint8_t ep);
// The endpoint's name, else the device's, else NULL.
const char *zb_dev_ep_name(zb_dev_t *d, uint8_t ep);
// NULL or "" removes it. False for one that is too long or not UTF-8.
bool zb_name_set(char **slot, const char *name);
bool zb_name_valid(const char *name);

#ifdef USE_CIRCUITS
// dev NULL: a switch the bridge knows nothing of. False without memory.
bool zb_dev_feed(zb_dev_t *d, const uint8_t dev[8], uint8_t ep);
void zb_dev_others(zb_dev_t *d, const cJSON *list); // numbers of endpoints
#endif

#ifdef USE_WIFI_BACKUP
bool zb_dev_way(zb_dev_t *d, const uint8_t by[8]); // NULL: none. False without memory
zb_tie_t *zb_dev_tied(const zb_dev_t *d, const uint8_t by[8]); // or NULL
zb_tie_t *zb_dev_tie(zb_dev_t *d, const uint8_t by[8]);        // the one there is, or a new one. NULL when there is no room
void zb_dev_untie(zb_dev_t *d, const uint8_t by[8]);
#endif

// Keeps what a report said as the endpoint's last values.
void zb_dev_keep(zb_dev_t *d, uint8_t ep, const cJSON *values);
// "Power" of endpoint ep, or NULL.
const cJSON *zb_dev_value(zb_dev_t *d, uint8_t ep, const char *name);

void zb_ieee_text(char out[17], const uint8_t ieee[8]); // "00124B00DEADBEEF"
bool zb_ieee_parse(uint8_t out[8], const char *text);   // with or without 0x

// What is kept across restarts. Unknown members of a stored device are the
// caller's to keep.
cJSON *zb_dev_json(zb_dev_t *d, bool values);
zb_dev_t *zb_dev_from_json(const cJSON *o);
