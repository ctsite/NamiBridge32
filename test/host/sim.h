// SPDX-License-Identifier: GPL-3.0-or-later
//
// Zigbee devices behind the simulated radio (fake_ncp.h). They answer what
// a joining device is asked, take commands, and keep what they were told
// for a test to look at.

#pragma once

#include "fake_ncp.h"

#define SIM_MAX 128
#define SIM_NEIGHBORS 10

typedef struct sim {
    uint16_t node;
    uint8_t ieee[8];
    bool router, silent, sleeping, deaf; // deaf: what it says arrives, and it answers nothing
    bool mum;                           // never says what it has: nothing of ZDO is answered
    const char *model, *manuf;
    uint8_t n_ep;
    struct {
        uint8_t id;
        uint16_t in[8], out[4];
        uint8_t power, level;
        uint16_t ct, hue;
        uint16_t groups[6];
    } ep[4];
    uint16_t neighbors[SIM_NEIGHBORS];  // the first one is the way to the coordinator
    uint8_t lqi[SIM_NEIGHBORS];
    int16_t temperature;                // 0.01 °C
    uint16_t humidity, watts, zone;     // 0.01 %, 0.1 W, zone status
    uint8_t battery;                    // 0.5 %
    uint16_t zone_type;
    // As real devices do; the tests of the core leave these off.
    bool tells;                         // reports what a command changed
    bool own_groups;                    // takes a group's commands only as a member
    // What of Tuya's settings it knows (zb_tuya.c); an attribute of 0 ends them.
    struct {
        uint8_t ep, type, value;
        uint16_t cluster, attr;
        bool stuck, mute;               // takes no other value; says nothing about it
        bool busy;                      // answers that it can't right now
        uint16_t manuf;                 // only asked by its maker's code; 0: anybody
    } own[8];
    // The data points of one that speaks Tuya's own protocol (zb_ts0601.c); a
    // number of 0 ends them.
    struct {
        uint8_t dp, type;
        uint32_t value;
    } points[10];
    int asked_points;
    // Its firmware, for zb_ota.c: it fetches a new one block by block. 0: it doesn't.
    struct {
        uint32_t version, to, size, at, sum;
        uint16_t manuf, type;
        bool page, refuse, stops, twice; // asks for whole pages first; finds it wrong; falls silent halfway; says twice that it is done
        int notified, aborted, none, blocks, big;
    } fw;
    // A ZigRouter's cluster of its own: where it is on Wi-Fi, and its key.
    struct {
        const char *host;               // NULL: it isn't one
        uint32_t ip;
        uint8_t version, refuses;       // 0xFF: older firmware; the status it answers a key with
        uint8_t key[16], len;
        int handed;
    } zr;
    // A router beside it that carries for the bridge (sim_carry(), sim_beside), and
    // what it reports there as well.
    bool closed;                        // nothing passes between it and us over Zigbee
    uint8_t tied_to[8];                 // the last one
    struct {
        uint8_t to[8], ep;
        uint16_t cluster;
    } tied[16];
    int n_tied, unbinds;
    int ties_max;                       // its table has room for so many, 0: 16
    uint8_t refuses_ties;               // the status it answers those with
    uint16_t late;                      // answers this many ms later, 0: at once
    // It hangs behind a key of a wall switch, and has power while that is on.
    uint16_t fed_node;                  // 0: always
    uint8_t fed_ep;
    uint16_t wakes;                     // announces itself this many ms later; 0: never does
    bool stays_off;                     // is off when its power comes back
    bool waking;
    uint32_t wake_at;
    // What it saw.
    int asked_own, wrote_own;
    int questions, binds, reports, commands, defaults, magic, enrolled, leaves, asked_groups;
    uint8_t cie[8];
    uint8_t last[64];
    uint8_t last_len;
    uint16_t last_cluster;
} sim_t;

extern sim_t sim[SIM_MAX];
extern int n_sim, sent_all, sent_groups;
extern uint16_t order[64];      // clusters in the order they went out
extern int n_order;
extern uint8_t permit_all;

// What a device says to the router beside it, and a message that router sends it.
extern void (*sim_beside)(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len);
extern const uint8_t *sim_beside_to; // whose binding that is about; NULL: it answers whoever asked
void sim_carry(sim_t *d, const zb_aps_out_t *m);
extern void (*sim_got)(sim_t *d, const zb_aps_out_t *m, bool carried); // each command, whichever way it came

void sim_clear(void);           // no devices, and the radio's messages go to them
sim_t *add_sim(uint16_t node, bool router, const char *manuf, const char *model);
void add_ep(sim_t *d, uint8_t id, const uint16_t *in, int n_in, const uint16_t *out, int n_out);
sim_t *a_switch(uint16_t node);
void sim_fw_query(sim_t *d);    // it asks by itself whether there is new firmware
void sim_join(sim_t *d);        // it was off the network, or new
// A frame from the device, in hex; to a group when that isn't 0.
void say(sim_t *d, uint8_t ep, uint16_t cluster, uint16_t group, const char *hex);
// All its data points from the given one on, or that alone.
void sim_points(sim_t *d, int from, bool all);
// Somebody presses the key of a wall switch.
void sim_press(sim_t *d, int e, bool on);
void sim_tick(void);            // lamps start up, with a clock of ncp's
// It reports an attribute as it is now.
void sim_report(sim_t *d, int e, uint16_t cluster, uint16_t attr);
