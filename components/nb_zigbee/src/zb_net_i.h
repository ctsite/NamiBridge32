// SPDX-License-Identifier: GPL-3.0-or-later
//
// What zb_net.c, zb_interview.c, zb_tuya.c, zb_ota.c and zb_map.c share. All of it runs with the
// host's lock held.

#pragma once

#include "nb_features.h"
#include "zb_net.h"

enum {
    ZDO_NWK_REQ = 0x0000,
    ZDO_IEEE_REQ = 0x0001,
    ZDO_NODE_DESC = 0x0002,
    ZDO_SIMPLE_DESC = 0x0004,
    ZDO_ACTIVE_EP = 0x0005,
    ZDO_ANNOUNCE = 0x0013,
    ZDO_BIND = 0x0021,
    ZDO_UNBIND = 0x0022,
    ZDO_MGMT_LQI = 0x0031,
    ZDO_MGMT_RTG = 0x0032,
    ZDO_MGMT_LEAVE = 0x0034,
    ZDO_MGMT_PERMIT = 0x0036,
    ZDO_RSP = 0x8000,
};

// Sent in this order. Q_ASK: attributes somebody reads.
typedef enum { Q_USER, Q_REPLY, Q_ASK, Q_BACKGROUND } zb_prio_t;

uint32_t zn_now(void);
// Only for a due time that is looked at all the while: 24.9 days after it, it
// seems to be still to come. For what may have been long ago, or never, keep
// when it was and ask zn_since().
bool zn_after(uint32_t now, uint32_t due);
uint32_t zn_since(uint32_t then);
void zn_log(char level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void zn_event(zb_event_t ev, zb_dev_t *d);
zb_dev_t *zn_other(const char *what, uint8_t *ep);          // the host's, not of this network
const uint8_t *zn_my_ieee(void);
int64_t zn_utc(void);

// Queues a message; false when the queue is full.
bool zn_send(zb_prio_t prio, zb_to_t to, uint16_t dst, uint16_t profile, uint16_t cluster, uint8_t src_ep,
             uint8_t dst_ep, const uint8_t *data, uint8_t len);
bool zn_zdo(uint16_t node, uint16_t cluster, zb_wr_t *w); // w[0] gets the sequence number
bool zn_zcl(zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, bool specific, uint8_t cmd,
            const uint8_t *payload, uint8_t len);
// With a manufacturer's code, for what only its devices know.
bool zn_zcl_as(uint16_t manuf, zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, bool specific,
               uint8_t cmd, const uint8_t *payload, uint8_t len);
uint8_t zn_seq(void);                                       // the last of either's

// zb_interview.c
void iv_begin(zb_dev_t *d, uint32_t delay_ms);              // from the start
void iv_announced(zb_dev_t *d);                             // it is on the network now
void iv_heard(zb_dev_t *d);                                 // it is awake
void iv_zdo(zb_dev_t *d, uint16_t cluster, zb_rd_t *r);     // an answer, after the sequence number
void iv_zcl(zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r);
void iv_tick(zb_dev_t *list);
uint16_t iv_bound(int i);                                   // the clusters it binds to us, 0 after the last

#ifdef USE_TUYA_DEVICES
bool zn_point(zb_dev_t *d, uint8_t dp, uint8_t type, uint32_t v); // sets a data point
#endif

// zb_tuya.c
#ifdef USE_TUYA_SETTINGS
bool ty_told(const zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r); // an answer to it, told nobody else
void ty_tick(void);
#else
static inline bool ty_told(const zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    (void)d, (void)in, (void)h, (void)r;
    return false;
}
static inline void ty_tick(void) {}
#endif

// zb_ota.c
#ifdef USE_DEVICE_UPDATES
bool ot_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r); // answered there
void ot_tick(void);
bool zn_put(zb_prio_t prio, const zb_dev_t *d, uint8_t ep, uint16_t cluster, zcl_hdr_t *h, const uint8_t *payload, uint8_t len);
void zn_answer(const zb_aps_in_t *in, const zcl_hdr_t *h, const zb_wr_t *w);
#else
static inline bool ot_told(zb_dev_t *d, const zb_aps_in_t *in, const zcl_hdr_t *h, zb_rd_t r)
{
    (void)d, (void)in, (void)h, (void)r;
    return false;
}
static inline void ot_tick(void) {}
#endif

// zb_reads.c
void zn_probe(uint8_t flight);                              // what is queued now is one of its questions; 0: no more
void zn_about(const zb_dev_t *d, zb_from_t *out);
#ifdef USE_READ_LATER
void rd_sent(uint8_t flight, bool landed);
void rd_zcl(const zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r);
void rd_values(const zb_dev_t *d, uint8_t ep, const cJSON *values);
void rd_tick(void);
void rd_reset(void);
#else
static inline void rd_sent(uint8_t flight, bool landed)
{
    (void)flight, (void)landed;
}
static inline void rd_zcl(const zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, zb_rd_t r)
{
    (void)d, (void)ep, (void)cluster, (void)h, (void)r;
}
static inline void rd_values(const zb_dev_t *d, uint8_t ep, const cJSON *values)
{
    (void)d, (void)ep, (void)values;
}
static inline void rd_tick(void) {}
static inline void rd_reset(void) {}
#endif

// zb_ties.c
#ifdef USE_WIFI_BACKUP
void tie_tick(zb_dev_t *list);
void tie_anew(zb_dev_t *d);                                 // it may have forgotten its bindings
void tie_reset(void);
bool tie_told(zb_dev_t *d, uint16_t cluster, uint8_t seq, uint8_t status); // true: that was its answer
bool zn_carried(uint16_t cluster);                          // another router takes it over Wi-Fi
bool zn_relay_there(const zb_dev_t *d, const uint8_t by[8]); // it can, for this device
void zn_read_state(const zb_dev_t *d);                      // what may have changed without a word
#else
static inline void tie_anew(zb_dev_t *d)
{
    (void)d;
}
static inline bool tie_told(zb_dev_t *d, uint16_t cluster, uint8_t seq, uint8_t status)
{
    (void)d, (void)cluster, (void)seq, (void)status;
    return false;
}
#endif

// zb_map.c
void map_tick(void);
void map_zdo(uint16_t node, uint16_t cluster, zb_rd_t *r);
void map_mine(const zb_neighbor_t *n, int count);           // the coordinator's own neighbors
void map_route(uint16_t node, uint16_t via);                // and its first hop to a node
bool map_wants_mine(void);
void map_reset(void);
