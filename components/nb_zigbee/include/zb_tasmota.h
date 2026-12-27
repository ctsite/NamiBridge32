// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a Tasmota Zigbee bridge tells about its network and its devices, so
// that this one can take its place without pairing anything again. Only text
// in and structures out; nb_move.c does the asking.
//
// Most of it are commands' answers. Two things only the radio knows, the
// devices' link keys and how far the frame counter is. Tasmota passes a
// request on to a CC2652 (ZbZNPSend) and writes the reply to its log.

#pragma once

#include "cJSON.h"
#include "zb_radio.h"

// {"Channel","PanID","ExtPanID","KeyL","KeyH"} of ZbConfig.
bool zb_tas_network(const cJSON *config, zb_network_t *out);
// The coordinator's address, of ZbStatus0.
bool zb_tas_address(const cJSON *status, uint8_t ieee[8]);
// One device of ZbStatus3 as zb_dev_from_json() takes it, NULL when it has no
// address.
cJSON *zb_tas_device(const cJSON *z);

// Requests to the radio, in hex: an NV item, an entry of a table.
#define ZB_TAS_REQ 24
void zb_tas_ask_nv(char out[ZB_TAS_REQ], uint16_t id);
void zb_tas_ask_entry(char out[ZB_TAS_REQ], uint16_t table, uint16_t entry, uint8_t len);
#define ZB_TAS_NIB 0x0021
#define ZB_TAS_KEY 0x003A
#define ZB_TAS_SEED 0x0101
#define ZB_TAS_LINKS 0x0004         // a table; its entries:
#define ZB_TAS_LINK_LEN 20
#define ZB_TAS_COUNTERS 0x0007      // another
#define ZB_TAS_COUNTER_LEN 12
#define ZB_TAS_COUNTER_N 5

// The log since `from` is /cs?c2=<from>. False: that isn't such a log.
bool zb_tas_log_next(const char *log, uint32_t *next);
// The reply to such a request, if it is in there. The data's length, 0 when
// there is no such item, -1 when no reply is there.
int zb_tas_reply(const char *log, bool entry, uint8_t *out, int max);

// The device's key from its entry and the radio's seed. False: an empty one.
bool zb_tas_link(const uint8_t seed[ZB_KEY_LEN], const uint8_t e[ZB_TAS_LINK_LEN], zb_link_key_t *out);
// Entry of ZB_TAS_COUNTERS: the counter, if it is this network's.
bool zb_tas_counter(const uint8_t e[ZB_TAS_COUNTER_LEN], const uint8_t ext_pan[8], uint32_t *out);
// The NIB: what ZbConfig doesn't tell. False when it belongs to another
// network than n.
bool zb_tas_nib(const uint8_t *nib, int len, zb_network_t *n);
