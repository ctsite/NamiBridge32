// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the coordinator (zb_radio_ezsp.c) and the router (zb_router.c) share
// of an EFR32's NCP: the link with its resets and retries, and the commands.
// Only one of them runs at a time.

#pragma once

#include "zb_ezsp.h"
#include "zb_radio.h"

enum {
    CMD_ADD_ENDPOINT = 0x0002,
    CMD_SET_CONCENTRATOR = 0x0010,
    CMD_SET_MANUFACTURER = 0x0015,
    CMD_NETWORK_INIT = 0x0017,
    CMD_NETWORK_STATE = 0x0018,
    CB_STACK_STATUS = 0x0019,
    CMD_START_SCAN = 0x001A,
    CB_NETWORK_FOUND = 0x001B,
    CB_SCAN_COMPLETE = 0x001C,
    CMD_FORM = 0x001E,
    CMD_JOIN = 0x001F,
    CMD_LEAVE = 0x0020,
    CMD_PERMIT = 0x0022,
    CB_TC_JOIN = 0x0024,
    CMD_GET_EUI64 = 0x0026,
    CMD_GET_NODE_ID = 0x0027,
    CMD_GET_NETWORK = 0x0028,
    CMD_PARENT_CHILD = 0x0029,
    CMD_UNICAST = 0x0034,
    CMD_BROADCAST = 0x0036,
    CMD_MULTICAST = 0x0038,
    CB_MESSAGE_SENT = 0x003F,
    CB_INCOMING = 0x0045,
    CB_ENERGY = 0x0048,
    CMD_GET_CHILD = 0x004A,
    CMD_SET_CONFIG = 0x0053,
    CMD_SET_POLICY = 0x0055,
    CMD_ROUTE_DISCOVERY = 0x005A,
    CMD_SET_MULTICAST = 0x0064,
    CMD_SET_SECURITY = 0x0068,
    CMD_GET_NEIGHBOR = 0x0079,
    CMD_NEIGHBOR_COUNT = 0x007A,
    CMD_GET_ROUTE = 0x007B,
    CMD_SET_POWER = 0x0099,
    CMD_SET_VALUE = 0x00AB,
    CMD_CLEAR_KEYS = 0x00B1,
    CMD_IMPORT_TRANSIENT_KEY = 0x0111,
    CMD_EXPORT_KEY = 0x0114,
    CMD_NETWORK_KEY_INFO = 0x0116,
};

// sl_status_t values.
#define ST_OK 0x00u
#define ST_NETWORK_UP 0x15u
#define ST_NETWORK_DOWN 0x16u
#define ST_NOT_JOINED 0x17u

#define EZ_TX_POWER 20 // dBm, the most an EFR32MG21A020 has
#define EZ_CHANNELS 0x07FFF800u
extern const uint8_t EZ_WELL_KNOWN_KEY[ZB_KEY_LEN];

// A command being built: ARGS(w, 64); zb_w8(&w, ...); ez_cmd(ID, &w).
#define ARGS(w, n) uint8_t w##_b[n]; zb_wr_t w = zb_wr(w##_b, n)

// What does the coordinator's part when it isn't one. begin() is called after
// every reset, event() with every callback but messages, tick() after them.
typedef struct {
    void (*begin)(void);
    void (*event)(uint16_t id, zb_rd_t *r);
    void (*tick)(void);
} ez_role_t;

void ez_start_as(const ez_role_t *role, const zb_port_t *port, const zb_radio_events_t *ev);
void ez_enter(zb_radio_state_t st);
void ez_configure(void);    // all but endpoints and policies
void ez_up(void);           // on a network: full power

// Sends a command whose reply starts with a 32-bit status, and returns it.
uint32_t ez_cmd(uint16_t id, const zb_wr_t *w);
bool ez_ask(uint16_t id);   // one without a status
zb_rd_t *ez_reply(void);    // what is left of the reply
bool ez_expect(const char *what, uint32_t status); // logs what isn't OK
uint32_t ez_value(uint8_t id, uint32_t v, uint8_t len);
void ez_endpoint(uint8_t ep, uint16_t profile, uint16_t device, const uint16_t *in, uint8_t n_in, const uint16_t *out,
                 uint8_t n_out);
bool ez_get_network(uint8_t *node_type, zb_network_t *n); // without its keys
