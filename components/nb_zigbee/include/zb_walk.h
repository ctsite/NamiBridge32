// SPDX-License-Identifier: GPL-3.0-or-later
//
// The map of a network that isn't the bridge's own, drawn by a router in it
// (zb_router.c). It asks the coordinator, and every router that turns up, whom
// they hear (Mgmt_Lqi), and the routers by whom they reach the coordinator
// (Mgmt_Rtg). None of that changes anything. It runs only when somebody wants
// to look at it.
//
// All of it is called on the radio's task but zb_walk().

#pragma once

#include "zb_net.h"

typedef struct {
    uint16_t node;
    uint8_t type;       // 0 the coordinator, 1 a router, 2 at the end of a way, 3 nobody said
    uint8_t ask;        // the walk's own
} zb_walk_node_t;

typedef struct {
    zb_map_t map;       // its routes are those to the coordinator only
    zb_walk_node_t *nodes; // whoever is in it, this router first
    int n_nodes;
} zb_walk_t;

// What zb_walk() shows changes with this lock held. utc: 0 while the clock isn't set.
void zb_walk_host(void (*lock)(void), void (*unlock)(void), int64_t (*utc)(void));

// Begins with what this router knows itself: whom it hears, and its next step to
// the coordinator (0xFFFF: not known). False: not now, or no memory.
bool zb_walk_start(uint16_t self, uint16_t hop, const zb_neighbor_t *near, int n, uint32_t now);
// ask sends a ZDO request over as many steps as it takes.
void zb_walk_tick(uint32_t now, bool (*ask)(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len));
void zb_walk_told(const zb_aps_in_t *in);
void zb_walk_stop(void);    // the one that runs comes to nothing
void zb_walk_drop(void);    // and the last one is forgotten: it was another network

// With the lock held. next: what has been found so far, NULL when none runs; else
// the last whole one, empty when there is none.
const zb_walk_t *zb_walk(bool next);
