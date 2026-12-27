// SPDX-License-Identifier: GPL-3.0-or-later
//
// TI's Z-Stack network processor (ZNP) as seen from its UART: frames
// FE, length, command (2 bytes), data, checksum. A request (SREQ) is answered
// at once by its reply (SRSP); what the radio has to say by itself (AREQ)
// waits in a queue until znp_next() takes it.

#pragma once

#include "zb_buf.h"
#include "zb_port.h"

#define ZNP_DATA_MAX 250

// Requests. A reply has the same number with 0x4000 added.
#define SYS_RESET 0x4100        // an AREQ to the radio: no reply
#define SYS_PING 0x2101
#define SYS_VERSION 0x2102
#define SYS_EXTADDR 0x2104
#define SYS_NV_INIT 0x2107
#define SYS_NV_READ 0x2108
#define SYS_NV_WRITE 0x2109
#define SYS_NV_DELETE 0x2112
#define SYS_NV_LENGTH 0x2113
#define SYS_TX_POWER 0x2114
#define SYS_NV_READ_EXT 0x211C
#define SYS_NV_WRITE_EXT 0x211D
#define SYS_EX_CREATE 0x2130
#define SYS_EX_LENGTH 0x2132
#define SYS_EX_READ 0x2133
#define SYS_EX_WRITE 0x2134
#define AF_REGISTER 0x2400
#define AF_SEND 0x2402
#define ZDO_MGMT_LQI 0x2531
#define ZDO_MGMT_RTG 0x2532
#define ZDO_MGMT_PERMIT 0x2536
#define ZDO_MGMT_UPDATE 0x2537
#define ZDO_CB_REGISTER 0x253E
#define ZDO_STARTUP 0x2540
#define ZDO_ADD_GROUP 0x254B
#define APP_BDB_START 0x2F05
#define APP_BDB_CHANNEL 0x2F08

// What comes by itself.
#define SYS_RESET_IND 0x4180
#define AF_CONFIRM 0x4480
#define AF_INCOMING 0x4481
#define AF_INCOMING_EXT 0x4482
#define ZDO_STATE_IND 0x45C0
#define ZDO_SRC_RTG_IND 0x45C4
#define ZDO_LEAVE_IND 0x45C9
#define ZDO_TC_DEV_IND 0x45CA
#define ZDO_MSG_IN 0x45FF       // any ZDO message, once it was asked for

// Items of its NV memory (herdsman's NvItemsIds).
#define NV_EXTADDR 0x0001
#define NV_STARTUP_OPTION 0x0003
#define NV_NIB 0x0021
#define NV_EXT_PAN 0x002D
#define NV_ACTIVE_KEY 0x003A
#define NV_ALTERN_KEY 0x003B
#define NV_USE_EXT_PAN 0x0047
#define NV_ON_A_NETWORK 0x0055
#define NV_CONFIGURED 0x0060    // 0x55 once a network is complete; Tasmota's, too
#define NV_PRECFGKEY 0x0062
#define NV_PRECFGKEYS_ENABLE 0x0063
#define NV_PAN 0x0083
#define NV_CHANLIST 0x0084
#define NV_LOGICAL_TYPE 0x0087
#define NV_ZDO_DIRECT_CB 0x008F
#define NV_TCLK_SEED 0x0101
// Tables of the extended NV, one item for each entry.
#define EX_ADDRMGR 0x0001
#define EX_TCLK 0x0004
#define EX_NWK_SEC 0x0007

typedef struct {
    uint16_t id;
    zb_rd_t r;
    uint8_t d[ZNP_DATA_MAX];
} znp_frame_t;

void znp_open(const zb_port_t *port); // forgets what came so far
// Sends a request and waits for its reply. False: none came, the radio
// doesn't know the command, or it restarted meanwhile.
bool znp_req(uint16_t id, const zb_wr_t *args, znp_frame_t *reply);
// The same for a reply that is only a status. 0xFF: no reply.
uint8_t znp_status(uint16_t id, const zb_wr_t *args);
void znp_tell(uint16_t id, const zb_wr_t *args); // without a reply
void znp_poll(uint32_t wait_ms);
bool znp_next(znp_frame_t *out);
// Takes the next AREQ for which `is` is true and leaves the others.
bool znp_wait(bool (*is)(znp_frame_t *f), znp_frame_t *out, uint32_t ms);
int znp_unanswered(void); // requests in a row

// Reading gives the length, 0 when there is no such item.
uint16_t znp_nv_read(uint16_t id, uint8_t *out, uint16_t max);
bool znp_nv_write(uint16_t id, const uint8_t *p, uint16_t n); // makes it if need be
bool znp_nv_write8(uint16_t id, uint8_t v);
bool znp_nv_delete(uint16_t id);
uint8_t znp_ex_read(uint16_t table, uint16_t entry, uint8_t *out, uint8_t max);
bool znp_ex_write(uint16_t table, uint16_t entry, const uint8_t *p, uint8_t n);
