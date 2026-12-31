// SPDX-License-Identifier: GPL-3.0-or-later
//
// ZCL frames and attribute values.

#pragma once

#include "zb_buf.h"

#define ZCL_HA 0x0104

enum {
    ZCL_READ = 0x00,
    ZCL_READ_RSP = 0x01,
    ZCL_WRITE = 0x02,
    ZCL_WRITE_RSP = 0x04,
    ZCL_CONFIG_REPORT = 0x06,
    ZCL_CONFIG_REPORT_RSP = 0x07,
    ZCL_REPORT = 0x0A,
    ZCL_DEFAULT_RSP = 0x0B,
};

enum {
    ZT_NONE = 0x00,
    ZT_DATA8 = 0x08,
    ZT_BOOL = 0x10,
    ZT_MAP8 = 0x18,
    ZT_MAP16 = 0x19,
    ZT_U8 = 0x20,
    ZT_U16 = 0x21,
    ZT_U32 = 0x23,
    ZT_S8 = 0x28,
    ZT_S16 = 0x29,
    ZT_S32 = 0x2B,
    ZT_ENUM8 = 0x30,
    ZT_ENUM16 = 0x31,
    ZT_SINGLE = 0x39,
    ZT_OCTSTR = 0x41,
    ZT_STRING = 0x42,
    ZT_LOCTSTR = 0x43,
    ZT_LSTRING = 0x44,
    ZT_ARRAY = 0x48,
    ZT_STRUCT = 0x4C,
    ZT_UTC = 0xE2,
    ZT_EUI64 = 0xF0,
    ZT_UNKNOWN = 0xFF,
};

typedef struct {
    bool cluster_specific, manuf_specific, from_server, no_default_rsp;
    uint16_t manuf;
    uint8_t seq, cmd;
} zcl_hdr_t;

// Reads the header; the payload is what is left in r.
bool zcl_header(zb_rd_t *r, zcl_hdr_t *h);
// Writes a header for a request (from_server false) or an answer.
void zcl_put_header(zb_wr_t *w, const zcl_hdr_t *h);

typedef enum { ZV_NONE, ZV_NUM, ZV_TEXT, ZV_RAW } zv_kind_t;

// A value, pointing into the frame it came from.
typedef struct {
    zv_kind_t kind;
    double num;
    const uint8_t *p;   // text or raw bytes
    uint16_t len;
} zv_t;

// Reads one value of a ZCL type; false when the type or length is unknown,
// which ends the frame.
bool zcl_value(zb_rd_t *r, uint8_t type, zv_t *v);
// Writes a number as a ZCL type; false for types that aren't numbers.
bool zcl_put_number(zb_wr_t *w, uint8_t type, double v);
// Bytes of a fixed-size type, 0 when it varies or isn't known.
uint8_t zcl_type_size(uint8_t type);
// "uint8", "int16", "bool"...: the names .zb files use. ZT_UNKNOWN if none.
uint8_t zcl_type_by_name(const char *name);
