// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_zcl.h"

#include <math.h>
#include <stdlib.h>

bool zcl_header(zb_rd_t *r, zcl_hdr_t *h)
{
    uint8_t fc = zb_u8(r);
    h->cluster_specific = (fc & 3) == 1;
    h->manuf_specific = fc & 0x04;
    h->from_server = fc & 0x08;
    h->no_default_rsp = fc & 0x10;
    h->manuf = h->manuf_specific ? zb_u16(r) : 0;
    h->seq = zb_u8(r);
    h->cmd = zb_u8(r);
    return !r->bad && (fc & 3) < 2;
}

void zcl_put_header(zb_wr_t *w, const zcl_hdr_t *h)
{
    zb_w8(w, (uint8_t)((h->cluster_specific ? 1 : 0) | (h->manuf_specific ? 0x04 : 0) | (h->from_server ? 0x08 : 0) |
                       (h->no_default_rsp ? 0x10 : 0)));
    if (h->manuf_specific) {
        zb_w16(w, h->manuf);
    }
    zb_w8(w, h->seq);
    zb_w8(w, h->cmd);
}

uint8_t zcl_type_size(uint8_t t)
{
    if (t >= 0x08 && t <= 0x0F) {
        return (uint8_t)(t - 0x07);
    }
    if (t >= 0x18 && t <= 0x1F) {
        return (uint8_t)(t - 0x17);
    }
    if (t >= 0x20 && t <= 0x27) {
        return (uint8_t)(t - 0x1F);
    }
    if (t >= 0x28 && t <= 0x2F) {
        return (uint8_t)(t - 0x27);
    }
    switch (t) {
    case ZT_BOOL:
    case ZT_ENUM8:
        return 1;
    case ZT_ENUM16:
    case 0x38: // half float
    case 0xE8: // cluster id
    case 0xE9: // attribute id
        return 2;
    case ZT_SINGLE:
    case 0xE0: // time of day
    case 0xE1: // date
    case ZT_UTC:
    case 0xEA: // BACnet object
        return 4;
    case 0x3A:
    case ZT_EUI64:
        return 8;
    case 0xF1: // 128-bit key
        return 16;
    default:
        return 0;
    }
}

static bool is_signed(uint8_t t)
{
    return t >= 0x28 && t <= 0x2F;
}

// The size of an array's or structure's elements, read past.
static bool skip_composite(zb_rd_t *r, uint8_t type)
{
    if (type == ZT_STRUCT) {
        uint16_t n = zb_u16(r);
        while (n-- && !r->bad) {
            zv_t v;
            if (!zcl_value(r, zb_u8(r), &v)) {
                return false;
            }
        }
        return !r->bad;
    }
    uint8_t et = zb_u8(r);
    uint16_t n = zb_u16(r);
    while (n-- && !r->bad) {
        zv_t v;
        if (!zcl_value(r, et, &v)) {
            return false;
        }
    }
    return !r->bad;
}

bool zcl_value(zb_rd_t *r, uint8_t type, zv_t *v)
{
    memset(v, 0, sizeof(*v));
    uint8_t size = zcl_type_size(type);
    if (size) {
        const uint8_t *p = zb_take(r, size);
        if (!p) {
            return false;
        }
        v->p = p;
        v->len = size;
        if (type == ZT_SINGLE) {
            uint32_t bits = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
            float f;
            memcpy(&f, &bits, 4);
            v->kind = isfinite(f) ? ZV_NUM : ZV_NONE;
            v->num = isfinite(f) ? (double)f : 0;
            return true;
        }
        if (type == 0x3A) {
            double d;
            memcpy(&d, p, 8); // both the ESP32 and the hosts are little-endian
            v->kind = isfinite(d) ? ZV_NUM : ZV_NONE;
            v->num = isfinite(d) ? d : 0;
            return true;
        }
        if (size > 8 || type == ZT_EUI64 || type == 0x38) {
            v->kind = ZV_RAW;
            return true;
        }
        uint64_t n = 0;
        for (int i = size - 1; i >= 0; i--) {
            n = n << 8 | p[i];
        }
        v->kind = ZV_NUM;
        uint64_t top = 1ull << (8 * size - 1);
        if (is_signed(type)) {
            // The most negative value means "no value".
            if (n == top) {
                v->kind = ZV_NONE;
                return true;
            }
            int64_t sn = size == 8 ? (int64_t)n : (n & top ? (int64_t)(n | ~(2 * top - 1)) : (int64_t)n);
            v->num = (double)sn;
        } else {
            uint64_t all = size == 8 ? UINT64_MAX : 2 * top - 1;
            if (n == all && type != ZT_BOOL && !(type >= 0x18 && type <= 0x1F) && !(type >= 0x08 && type <= 0x0F)) {
                v->kind = ZV_NONE; // so does all ones, unsigned
                return true;
            }
            v->num = (double)n;
        }
        return true;
    }
    uint32_t len;
    const uint8_t *start = r->p + r->pos;
    switch (type) {
    case ZT_NONE:
        return true;
    case ZT_OCTSTR:
    case ZT_STRING:
        len = zb_u8(r);
        if (len == 0xFF) {
            len = 0;
        }
        break;
    case ZT_LOCTSTR:
    case ZT_LSTRING:
        len = zb_u16(r);
        if (len == 0xFFFF) {
            len = 0;
        }
        break;
    case ZT_ARRAY:
    case ZT_STRUCT:
    case 0x50: // set
    case 0x51: // bag
        if (!skip_composite(r, type)) {
            return false;
        }
        v->kind = ZV_RAW;
        v->p = start;
        v->len = (uint16_t)(r->p + r->pos - start);
        return true;
    default:
        return false;
    }
    v->p = zb_take(r, len);
    if (!v->p) {
        return false;
    }
    v->len = (uint16_t)len;
    v->kind = type == ZT_STRING || type == ZT_LSTRING ? ZV_TEXT : ZV_RAW;
    if (v->kind == ZV_TEXT) {
        // Some devices pad with zeros.
        while (v->len && v->p[v->len - 1] == 0) {
            v->len--;
        }
    }
    return true;
}

bool zcl_put_number(zb_wr_t *w, uint8_t type, double num)
{
    if (type == ZT_SINGLE) {
        float f = (float)num;
        uint32_t bits;
        memcpy(&bits, &f, 4);
        zb_w32(w, bits);
        return true;
    }
    uint8_t size = zcl_type_size(type);
    if (!size || size > 8 || type == 0x38 || type == 0x3A || type == ZT_EUI64) {
        return false;
    }
    uint64_t n = num < 0 ? (uint64_t)(int64_t)llround(num) : (uint64_t)llround(num);
    for (uint8_t i = 0; i < size; i++) {
        zb_w8(w, (uint8_t)(n >> (8 * i)));
    }
    return true;
}

uint8_t zcl_type_by_name(const char *name)
{
    static const struct {
        const char *name;
        uint8_t type;
    } NAMES[] = {
        {"nodata", 0x00}, {"data8", 0x08}, {"data16", 0x09}, {"data24", 0x0A}, {"data32", 0x0B}, {"bool", 0x10},
        {"map8", 0x18}, {"map16", 0x19}, {"map24", 0x1A}, {"map32", 0x1B}, {"uint8", 0x20}, {"uint16", 0x21},
        {"uint24", 0x22}, {"uint32", 0x23}, {"uint40", 0x24}, {"uint48", 0x25}, {"uint56", 0x26}, {"uint64", 0x27},
        {"int8", 0x28}, {"int16", 0x29}, {"int24", 0x2A}, {"int32", 0x2B}, {"int40", 0x2C}, {"int48", 0x2D},
        {"int56", 0x2E}, {"int64", 0x2F}, {"enum8", 0x30}, {"enum16", 0x31}, {"single", 0x39}, {"double", 0x3A},
        {"octstr", 0x41}, {"string", 0x42}, {"octstr16", 0x43}, {"string16", 0x44}, {"UTC", 0xE2}, {"EUI64", 0xF0},
    };
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++) {
        const char *a = NAMES[i].name, *b = name;
        while (*a && (*a | 32) == (*b | 32)) {
            a++;
            b++;
        }
        if (!*a && !*b) {
            return NAMES[i].type;
        }
    }
    // Tasmota takes the number as well: %21.
    char *end;
    unsigned long n = strtoul(name, &end, 16);
    return *name && !*end && end - name <= 2 ? (uint8_t)n : ZT_UNKNOWN;
}
