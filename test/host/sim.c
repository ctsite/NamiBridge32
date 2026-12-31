// SPDX-License-Identifier: GPL-3.0-or-later

#include "sim.h"

#include <stdio.h>
#include <string.h>

#include "zb_zcl.h"

sim_t sim[SIM_MAX];
int n_sim, sent_all, sent_groups;
uint16_t order[64];
int n_order;
uint8_t permit_all;

void (*sim_beside)(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len);
const uint8_t *sim_beside_to;
void (*sim_got)(sim_t *d, const zb_aps_out_t *m, bool carried);
static bool carried;            // the message it answers came from there

static void reply(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, uint8_t to, const zb_wr_t *w)
{
    if (carried) {
        sim_beside(d, profile, cluster, ep, w->p, (uint8_t)w->len);
        return;
    }
    if (d->closed) {
        return;
    }
    ncp_incoming(d->late && profile ? d->late : 15, d->node, profile, cluster, ep, to, 0, 100, w->p, (uint8_t)w->len);
}

static int count(const uint16_t *c, int max)
{
    int n = 0;
    while (n < max && c[n] != 0xFFFF) {
        n++;
    }
    return n;
}

static const sim_t *by_node(uint16_t node)
{
    for (int i = 0; i < n_sim; i++) {
        if (sim[i].node == node) {
            return &sim[i];
        }
    }
    return NULL;
}

static void sim_zdo(sim_t *d, const zb_aps_out_t *m)
{
    uint8_t b[100];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zb_rd_t r = zb_rd(m->data, m->len);
    zb_w8(&w, zb_u8(&r));
    zb_w8(&w, 0);
    d->questions++;
    if (d->mum) {
        return;
    }
    switch (m->cluster) {
    case 0x0001:
        zb_wn(&w, d->ieee, 8);
        zb_w16(&w, d->node);
        break;
    case 0x0002:
        zb_w16(&w, d->node);
        zb_w8(&w, d->router ? 1 : 2);
        zb_w8(&w, 0x40);
        zb_w8(&w, d->router ? 0x8E : 0x80);
        zb_w16(&w, 0x1141);
        zb_wfill(&w, 0, 8);
        break;
    case 0x0005:
        zb_w16(&w, d->node);
        zb_w8(&w, d->n_ep);
        for (int i = 0; i < d->n_ep; i++) {
            zb_w8(&w, d->ep[i].id);
        }
        break;
    case 0x0004: {
        zb_u16(&r);
        uint8_t id = zb_u8(&r);
        for (int i = 0; i < d->n_ep; i++) {
            if (d->ep[i].id == id) {
                int in = count(d->ep[i].in, 8), out = count(d->ep[i].out, 4);
                zb_w16(&w, d->node);
                zb_w8(&w, (uint8_t)(8 + 2 * (in + out)));
                zb_w8(&w, id);
                zb_w16(&w, 0x0104);
                zb_w16(&w, 0x0100);
                zb_w8(&w, 1);
                zb_w8(&w, (uint8_t)in);
                for (int k = 0; k < in; k++) {
                    zb_w16(&w, d->ep[i].in[k]);
                }
                zb_w8(&w, (uint8_t)out);
                for (int k = 0; k < out; k++) {
                    zb_w16(&w, d->ep[i].out[k]);
                }
            }
        }
        break;
    }
    case 0x0021:
    case 0x0022: {
        uint8_t to[8];
        zb_take(&r, 8);
        const uint8_t ep = zb_u8(&r);
        const uint16_t cluster = zb_u16(&r);
        zb_u8(&r);
        zb_bytes(&r, to, 8);
        if (!memcmp(to, ncp_eui, 8)) {
            d->binds++;
            break;
        }
        b[1] = d->refuses_ties;
        if (b[1]) {
            break;
        }
        int i = 0;
        while (i < d->n_tied && (d->tied[i].ep != ep || d->tied[i].cluster != cluster || memcmp(d->tied[i].to, to, 8))) {
            i++;
        }
        if (m->cluster == 0x0021) {
            if (i == (d->ties_max ? d->ties_max : 16)) {
                b[1] = 0x8C; // its table is full
                break;
            }
            memcpy(d->tied_to, to, 8);
            memcpy(d->tied[i].to, to, 8);
            d->tied[i].ep = ep;
            d->tied[i].cluster = cluster;
            d->n_tied += i == d->n_tied;
        } else if (i < d->n_tied) {
            d->tied[i] = d->tied[--d->n_tied];
            d->unbinds++;
        } else {
            b[1] = 0x88;
        }
        break;
    }
    case 0x0031: {
        uint8_t start = zb_u8(&r);
        int n = count(d->neighbors, SIM_NEIGHBORS);
        int give = start >= n ? 0 : d->tells && n - start > 2 ? 2 : 1;
        zb_w8(&w, (uint8_t)n);
        zb_w8(&w, start);
        zb_w8(&w, (uint8_t)give);
        for (int i = start; i < start + give; i++) {
            const sim_t *o = by_node(d->neighbors[i]);
            zb_wfill(&w, 0xAA, 16);
            zb_w16(&w, d->neighbors[i]);
            // The coordinator as parent, a child that sleeps, or a router beside it.
            zb_w8(&w, !d->neighbors[i] ? 0x04 : o && !o->router ? 0x12 : 0x25);
            zb_w8(&w, 2);
            zb_w8(&w, 1);
            zb_w8(&w, d->lqi[i] ? d->lqi[i] : (uint8_t)(150 + i));
        }
        break;
    }
    case 0x0032:
        zb_u8(&r);
        zb_w8(&w, 2);
        zb_w8(&w, 0);
        zb_w8(&w, 2);
        zb_w16(&w, 0x0000);
        zb_w8(&w, 0); // active
        zb_w16(&w, d->neighbors[0]);
        zb_w16(&w, 0x9999);
        zb_w8(&w, 3); // inactive
        zb_w16(&w, 0x0000);
        break;
    case 0x0034:
        d->leaves++;
        break;
    default:
        return;
    }
    reply(d, 0, m->cluster | 0x8000, 0, 0, &w);
}

static void announce(const sim_t *d, uint32_t ms)
{
    uint8_t b[12] = {1};
    zb_wr_t w = zb_wr(b + 1, 11);
    zb_w16(&w, d->node);
    zb_wn(&w, d->ieee, 8);
    zb_w8(&w, d->router ? 0x8E : 0x80);
    ncp_incoming(ms, d->node, 0, 0x0013, 0, 0, 0, 90, b, 12);
}

// Type and value of an attribute; false when it has none.
static bool value(const sim_t *d, int e, uint16_t cluster, uint16_t attr, zb_wr_t *w)
{
    const char *text = cluster ? NULL : attr == 4 ? d->manuf : attr == 5 ? d->model : NULL;
    if (text) {
        zb_w8(w, ZT_STRING);
        zb_w8(w, (uint8_t)strlen(text));
        zb_wn(w, (const uint8_t *)text, strlen(text));
        return true;
    }
    for (int i = 0; i < 8 && d->own[i].attr; i++) {
        if (d->own[i].ep == d->ep[e].id && d->own[i].cluster == cluster && d->own[i].attr == attr) {
            zb_w8(w, d->own[i].type);
            zb_w8(w, d->own[i].value);
            if (d->own[i].type == ZT_S16) {
                zb_w8(w, 0);
            }
            return true;
        }
    }
    switch ((uint32_t)cluster << 16 | attr) {
    case 0x00010021:
        zb_w8(w, ZT_U8);
        zb_w8(w, d->battery);
        return d->battery;
    case 0x00060000:
        zb_w8(w, ZT_BOOL);
        zb_w8(w, d->ep[e].power);
        return true;
    case 0x00080000:
        zb_w8(w, ZT_U8);
        zb_w8(w, d->ep[e].level);
        return d->ep[e].level;
    case 0x03000007:
        zb_w8(w, ZT_U16);
        zb_w16(w, d->ep[e].ct);
        return d->ep[e].ct;
    case 0x04020000:
        zb_w8(w, ZT_S16);
        zb_w16(w, (uint16_t)d->temperature);
        return d->temperature;
    case 0x04050000:
        zb_w8(w, ZT_U16);
        zb_w16(w, d->humidity);
        return d->humidity;
    case 0x04060000:
        zb_w8(w, ZT_MAP8);
        zb_w8(w, (uint8_t)d->zone);
        return true;
    case 0x05000001:
        zb_w8(w, ZT_ENUM16);
        zb_w16(w, d->zone_type ? d->zone_type : 0x002A);
        return true;
    case 0x0B04050B:
        zb_w8(w, ZT_S16);
        zb_w16(w, d->watts);
        return d->watts;
    default:
        return false;
    }
}

void sim_report(sim_t *d, int e, uint16_t cluster, uint16_t attr)
{
    static uint8_t seq;
    uint8_t b[64];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const zcl_hdr_t h = {.from_server = true, .no_default_rsp = true, .seq = ++seq, .cmd = ZCL_REPORT};
    zcl_put_header(&w, &h);
    zb_w16(&w, attr);
    if (value(d, e, cluster, attr, &w)) {
        const bool was = carried;
        carried = false;
        reply(d, 0x0104, cluster, d->ep[e].id, 1, &w);
        carried = was;
        for (int i = 0; i < d->n_tied && sim_beside; i++) {
            if (d->tied[i].ep == d->ep[e].id && d->tied[i].cluster == cluster) {
                b[1] = ++seq; // one for each binding
                sim_beside_to = d->tied[i].to;
                sim_beside(d, 0x0104, cluster, d->ep[e].id, b, (uint8_t)w.len);
                sim_beside_to = NULL;
            }
        }
    }
}

// What hangs on a key has power, or none.
static void feed(const sim_t *d, int e)
{
    for (int i = 0; i < n_sim; i++) {
        sim_t *l = &sim[i];
        if (!l->fed_node || l->fed_node != d->node || l->fed_ep != d->ep[e].id) {
            continue;
        }
        if (!d->ep[e].power) {
            l->silent = true;
            l->waking = false;
        } else if (l->silent && !l->waking) {
            l->waking = true;
            l->wake_at = ncp.clock + l->wakes;
        }
    }
}

void sim_tick(void)
{
    for (int i = 0; i < n_sim; i++) {
        sim_t *l = &sim[i];
        if (l->waking && (int32_t)(ncp.clock - l->wake_at) >= 0) {
            l->waking = l->silent = false;
            for (int k = 0; k < l->n_ep; k++) {
                l->ep[k].power = !l->stays_off;
            }
            if (l->wakes) {
                announce(l, 5);
            }
        }
    }
}

void sim_press(sim_t *d, int e, bool on)
{
    d->ep[e].power = on;
    sim_report(d, e, 0x0006, 0);
    feed(d, e);
}

// What a command does to a lamp or switch.
static void obey(sim_t *d, int e, uint16_t cluster, uint8_t cmd, zb_rd_t *r)
{
    if (cluster == 0x0006 && cmd < 3) {
        d->ep[e].power = cmd == 2 ? !d->ep[e].power : cmd;
        feed(d, e);
    } else if (cluster == 0x0008 && (cmd == 0 || cmd == 4)) {
        d->ep[e].level = zb_u8(r);
        d->ep[e].power = cmd == 4 ? d->ep[e].level > 0 : d->ep[e].power;
    } else if (cluster == 0x0300 && cmd == 0x0A) {
        d->ep[e].ct = zb_u16(r);
    } else if (cluster == 0x0004 && (cmd == 0 || cmd == 3)) {
        uint16_t g = zb_u16(r);
        for (int i = 0; i < 6; i++) {
            if (cmd == 0 ? !d->ep[e].groups[i] || d->ep[e].groups[i] == g : d->ep[e].groups[i] == g) {
                d->ep[e].groups[i] = cmd == 0 ? g : 0;
                break;
            }
        }
        return;
    } else {
        return;
    }
    if (d->tells) {
        sim_report(d, e, cluster, cluster == 0x0300 ? 7 : 0);
        if (cluster == 0x0008 && cmd == 4) {
            sim_report(d, e, 0x0006, 0);
        }
    }
}

static void be32(zb_wr_t *w, uint32_t v)
{
    for (int i = 24; i >= 0; i -= 8) {
        zb_w8(w, (uint8_t)(v >> i));
    }
}

void sim_points(sim_t *d, int from, bool all)
{
    static uint8_t seq;
    uint8_t b[100];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const zcl_hdr_t h = {.cluster_specific = true, .from_server = true, .seq = ++seq, .cmd = 2};
    zcl_put_header(&w, &h);
    zb_w8(&w, 0);
    zb_w8(&w, seq);
    for (int i = from; i < 10 && d->points[i].dp; i++) {
        zb_w8(&w, d->points[i].dp);
        zb_w8(&w, d->points[i].type);
        zb_w8(&w, 0);
        zb_w8(&w, d->points[i].type == 2 ? 4 : 1);
        if (d->points[i].type == 2) {
            be32(&w, d->points[i].value);
        } else {
            zb_w8(&w, (uint8_t)d->points[i].value);
        }
        if (!all) {
            break;
        }
    }
    reply(d, 0x0104, 0xEF00, d->ep[0].id, 1, &w);
}

// It is told a data point, or asked for all.
static void point(sim_t *d, uint8_t cmd, zb_rd_t *r)
{
    if (cmd == 3) {
        d->asked_points++;
        sim_points(d, 0, true);
        return;
    }
    zb_u16(r);
    const uint8_t dp = zb_u8(r), type = zb_u8(r);
    uint32_t v = 0;
    for (int n = zb_u16(r) >> 8; n; n--) { // high byte first
        v = v << 8 | zb_u8(r);
    }
    for (int i = 0; cmd == 0 && i < 10 && d->points[i].dp; i++) {
        if (d->points[i].dp == dp && d->points[i].type == type) {
            d->points[i].value = v;
            sim_points(d, i, false);
        }
    }
}

// A setting of Tuya's by its attribute, or -1.
static int own_of(const sim_t *d, int e, uint16_t cluster, uint16_t attr)
{
    for (int i = 0; i < 8 && d->own[i].attr; i++) {
        if (d->own[i].ep == d->ep[e].id && d->own[i].cluster == cluster && d->own[i].attr == attr) {
            return i;
        }
    }
    return -1;
}

static bool in_group(const sim_t *d, int e, uint16_t g)
{
    for (int i = 0; i < 6; i++) {
        if (d->ep[e].groups[i] == g) {
            return true;
        }
    }
    return false;
}

static void fw_say(sim_t *d, uint8_t cmd, zb_wr_t *body)
{
    static uint8_t seq;
    uint8_t b[64];
    zb_wr_t w = zb_wr(b, sizeof(b));
    const zcl_hdr_t h = {.cluster_specific = true, .seq = ++seq, .cmd = cmd};
    zcl_put_header(&w, &h);
    zb_wn(&w, body->p, body->len);
    reply(d, 0x0104, 0x0019, d->ep[0].id, 1, &w);
}

static void fw_head(const sim_t *d, zb_wr_t *w, uint8_t first, uint32_t version)
{
    zb_w8(w, first);
    zb_w16(w, d->fw.manuf);
    zb_w16(w, d->fw.type);
    zb_w32(w, version);
}

void sim_fw_query(sim_t *d)
{
    uint8_t b[16];
    zb_wr_t w = zb_wr(b, sizeof(b));
    fw_head(d, &w, 1, d->fw.version);
    zb_w16(&w, 3); // its hardware
    fw_say(d, 1, &w);
}

static void fw_next(sim_t *d)
{
    uint8_t b[24];
    zb_wr_t w = zb_wr(b, sizeof(b));
    if (d->fw.stops && d->fw.at > d->fw.size / 2) {
        return;
    }
    if (d->fw.at >= d->fw.size) {
        fw_head(d, &w, d->fw.refuse ? 0x96 : 0, d->fw.to);
        for (int i = d->fw.twice ? 2 : 1; i; i--) {
            fw_say(d, 6, &w);
        }
        return;
    }
    fw_head(d, &w, 0, d->fw.to);
    zb_w32(&w, d->fw.at);
    zb_w8(&w, 63);
    if (d->fw.page) {
        zb_w16(&w, 1024);
        zb_w16(&w, 100);
        d->fw.page = false;
        fw_say(d, 4, &w);
        return;
    }
    fw_say(d, 3, &w);
}

// What the bridge says about its firmware.
static void fw_heard(sim_t *d, const zcl_hdr_t *h, zb_rd_t *r)
{
    if (!h->cluster_specific) {
        if (h->cmd == ZCL_DEFAULT_RSP && zb_u8(r) == 4) {
            fw_next(d); // no pages: block by block
        }
        return;
    }
    if (h->cmd == 0) {
        d->fw.notified++;
        sim_fw_query(d);
        return;
    }
    const uint8_t status = h->cmd == 7 ? 0 : zb_u8(r);
    if (status) {
        d->fw.none += status == 0x98;
        d->fw.aborted += status == 0x95;
        return;
    }
    zb_u16(r);
    zb_u16(r);
    const uint32_t version = zb_u32(r), n = zb_u32(r);
    if (h->cmd == 2) {
        d->fw.to = version;
        d->fw.size = n;
        d->fw.at = d->fw.sum = 0;
        fw_next(d);
    } else if (h->cmd == 5 && n == d->fw.at) {
        const uint8_t len = zb_u8(r);
        d->fw.big = len > d->fw.big ? len : d->fw.big;
        for (int i = 0; i < len; i++) {
            d->fw.sum = d->fw.sum * 31 + zb_u8(r);
        }
        d->fw.at += len;
        d->fw.blocks++;
        fw_next(d);
    } else if (h->cmd == 7) {
        d->fw.version = d->fw.to; // it starts anew
    }
}

static void zr_heard(sim_t *d, const zcl_hdr_t *h, zb_rd_t *r)
{
    uint8_t b[80];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zcl_hdr_t a = {.from_server = true, .no_default_rsp = true, .seq = h->seq};
    a.cmd = h->cluster_specific ? ZCL_DEFAULT_RSP : ZCL_READ_RSP;
    zcl_put_header(&w, &a);
    if (h->cluster_specific) {
        d->zr.handed++;
        d->zr.len = (uint8_t)zb_left(r);
        zb_bytes(r, d->zr.key, d->zr.len < 16 ? d->zr.len : 16);
        zb_w8(&w, h->cmd);
        zb_w8(&w, d->zr.refuses);
    }
    while (!h->cluster_specific && zb_left(r) >= 2) {
        const uint16_t attr = zb_u16(r);
        zb_w16(&w, attr);
        const bool none = attr != 0x0008 && d->zr.version == 0xFF;
        zb_w8(&w, none ? 0x86 : 0);
        if (none) {
        } else if (attr == 0x0008) {
            zb_w8(&w, ZT_STRING);
            zb_w8(&w, (uint8_t)strlen(d->zr.host));
            zb_wn(&w, (const uint8_t *)d->zr.host, strlen(d->zr.host));
        } else if (attr == 0x0009) {
            zb_w8(&w, 0x23);
            zb_w32(&w, d->zr.ip);
        } else {
            zb_w8(&w, ZT_U8);
            zb_w8(&w, d->zr.version);
        }
    }
    reply(d, 0x0104, 0xFCA0, 1, 1, &w);
}

static void sim_zcl(sim_t *d, const zb_aps_out_t *m)
{
    zb_rd_t r = zb_rd(m->data, m->len);
    zcl_hdr_t h;
    if (!zcl_header(&r, &h)) {
        return;
    }
    if (m->cluster == 0x0019 && d->fw.version) {
        fw_heard(d, &h, &r);
        return;
    }
    if (m->cluster == 0xFCA0 && d->zr.host) {
        zr_heard(d, &h, &r);
        return;
    }
    uint8_t b[120];
    zb_wr_t w = zb_wr(b, sizeof(b));
    zcl_hdr_t a = {.from_server = true, .no_default_rsp = true, .seq = h.seq, .manuf_specific = h.manuf_specific,
                   .manuf = h.manuf};
    int e = 0; // the first gang is the one in groups
    while (m->dst_ep != 0xFF && e < d->n_ep - 1 && d->ep[e].id != m->dst_ep) {
        e++;
    }
    if (h.cluster_specific) {
        if (m->cluster == 0x0500) {
            d->enrolled++;
            return;
        }
        if (m->cluster == 0x0004 && h.cmd == 2) {
            d->asked_groups++;
            a.cluster_specific = true;
            a.cmd = 2;
            zcl_put_header(&w, &a);
            zb_w8(&w, 10);
            size_t at = w.len;
            zb_w8(&w, 0);
            for (int i = 0; i < 6; i++) {
                if (d->ep[e].groups[i]) {
                    zb_w16(&w, d->ep[e].groups[i]);
                    b[at]++;
                }
            }
            reply(d, 0x0104, m->cluster, d->ep[e].id, 1, &w);
            return;
        }
        const int dark = m->cluster == 0x0300 && h.cmd == 0xFA ? own_of(d, e, 0x0300, 0xF00D) : -1;
        if (dark >= 0) {
            d->own[dark].value = zb_u8(&r);
            d->wrote_own++;
            a.cmd = ZCL_DEFAULT_RSP;
            zcl_put_header(&w, &a);
            zb_w8(&w, h.cmd);
            zb_w8(&w, 0);
            reply(d, 0x0104, m->cluster, d->ep[e].id, 1, &w);
            return;
        }
        d->commands++;
        if (sim_got) {
            sim_got(d, m, carried);
        }
        d->last_cluster = m->cluster;
        d->last_len = m->len;
        memcpy(d->last, m->data, m->len < sizeof(d->last) ? m->len : sizeof(d->last));
        if (m->cluster == 0xEF00 && d->points[0].dp) {
            point(d, h.cmd, &r);
            return;
        }
        for (int i = 0; i < d->n_ep; i++) {
            zb_rd_t rest = r;
            if (m->to == ZB_TO_GROUP && d->own_groups ? in_group(d, i, m->dst) : i == e) {
                obey(d, i, m->cluster, h.cmd, &rest);
            }
        }
        return;
    }
    if (h.cmd == ZCL_DEFAULT_RSP) {
        d->defaults++;
        return;
    }
    if (h.cmd == ZCL_READ_RSP) { // an answer of ours
        d->last_cluster = m->cluster;
        d->last_len = m->len;
        memcpy(d->last, m->data, m->len < sizeof(d->last) ? m->len : sizeof(d->last));
        return;
    }
    d->questions++;
    if (h.cmd == ZCL_READ) {
        a.cmd = ZCL_READ_RSP;
        zcl_put_header(&w, &a);
        d->magic += m->cluster == 0 && m->len == 3 + 12;
        zb_rd_t first = r;
        const uint16_t which = zb_u16(&first);
        const int k = own_of(d, e, m->cluster, which);
        d->asked_own += k >= 0 || which >= 0x5000;
        if (k >= 0 && d->own[k].mute) {
            return;
        }
        while (zb_left(&r)) {
            uint16_t attr = zb_u16(&r);
            size_t at = w.len;
            zb_w16(&w, attr);
            zb_w8(&w, 0);
            const int i = own_of(d, e, m->cluster, attr);
            const bool other = i >= 0 && d->own[i].manuf != h.manuf, busy = i >= 0 && d->own[i].busy;
            if (other || busy || !value(d, e, m->cluster, attr, &w)) {
                w.len = at;
                zb_w16(&w, attr);
                zb_w8(&w, busy ? 0x01 : 0x86);
            }
        }
    } else if (h.cmd == ZCL_WRITE) {
        const uint16_t attr = zb_u16(&r);
        const uint8_t type = zb_u8(&r);
        const int k = own_of(d, e, m->cluster, attr);
        if (m->cluster == 0x0500) {
            zb_bytes(&r, d->cie, 8);
        } else if (k >= 0) {
            d->wrote_own++;
            if (type == d->own[k].type && !d->own[k].stuck && d->own[k].manuf == h.manuf) {
                d->own[k].value = zb_u8(&r);
            }
        }
        a.cmd = ZCL_WRITE_RSP;
        zcl_put_header(&w, &a);
        zb_w8(&w, 0);
    } else if (h.cmd == ZCL_CONFIG_REPORT) {
        d->reports++;
        a.cmd = ZCL_CONFIG_REPORT_RSP;
        zcl_put_header(&w, &a);
        zb_w8(&w, 0);
    } else {
        return;
    }
    reply(d, 0x0104, m->cluster, m->dst_ep == 0xFF ? 1 : m->dst_ep, 1, &w);
}

static void on_send(const zb_aps_out_t *m)
{
    if (n_order < 64) {
        order[n_order++] = m->profile ? m->cluster : (uint16_t)(0x4000 | m->cluster);
    }
    if (m->to == ZB_TO_ALL && m->cluster == 0x0036 && !m->profile) {
        permit_all = m->data[1];
    }
    sent_all += m->to == ZB_TO_ALL;
    sent_groups += m->to == ZB_TO_GROUP;
    for (int i = 0; i < n_sim; i++) {
        sim_t *d = &sim[i];
        if ((m->to == ZB_TO_NODE && m->dst != d->node) || d->silent || d->closed || d->sleeping || d->deaf) {
            continue;
        }
        if (m->to == ZB_TO_ALL) {
            continue;
        }
        m->profile ? sim_zcl(d, m) : sim_zdo(d, m);
    }
}

void sim_carry(sim_t *d, const zb_aps_out_t *m)
{
    if (!d->silent && !d->sleeping) {
        carried = true;
        m->profile ? sim_zcl(d, m) : sim_zdo(d, m);
        carried = false;
    }
}

sim_t *add_sim(uint16_t node, bool router, const char *manuf, const char *model)
{
    sim_t *d = &sim[n_sim++];
    memset(d, 0, sizeof(*d));
    d->node = node;
    d->router = router;
    d->manuf = manuf;
    d->model = model;
    for (int i = 0; i < 8; i++) {
        d->ieee[i] = (uint8_t)(node + 17 * i);
    }
    memset(d->neighbors, 0xFF, sizeof(d->neighbors));
    return d;
}

void add_ep(sim_t *d, uint8_t id, const uint16_t *in, int n_in, const uint16_t *out, int n_out)
{
    int e = d->n_ep++;
    d->ep[e].id = id;
    memset(d->ep[e].in, 0xFF, sizeof(d->ep[e].in));
    memset(d->ep[e].out, 0xFF, sizeof(d->ep[e].out));
    if (n_in) {
        memcpy(d->ep[e].in, in, (size_t)n_in * 2);
    }
    if (n_out) {
        memcpy(d->ep[e].out, out, (size_t)n_out * 2);
    }
}

sim_t *a_switch(uint16_t node)
{
    static const uint16_t in[] = {0x0000, 0x0004, 0x0005, 0x0006}, out[] = {0x000A, 0x0019};
    sim_t *d = add_sim(node, true, "_TZ3000_madeup00", "TS0002");
    add_ep(d, 1, in, 4, out, 2);
    add_ep(d, 2, in, 4, out, 0);
    return d;
}

void sim_clear(void)
{
    memset(sim, 0, sizeof(sim));
    n_sim = n_order = sent_all = sent_groups = 0;
    ncp.on_send = on_send;
    sim_beside = NULL;
    sim_got = NULL;
}

void sim_join(sim_t *d)
{
    ncp_joined(10, d->node, d->ieee, 1, 0);
    announce(d, 500);
}

void say(sim_t *d, uint8_t ep, uint16_t cluster, uint16_t group, const char *hex)
{
    uint8_t b[100];
    uint8_t n = 0;
    for (; hex[2 * n]; n++) {
        unsigned v;
        sscanf(hex + 2 * n, "%2x", &v);
        b[n] = (uint8_t)v;
    }
    ncp_incoming(5, d->node, 0x0104, cluster, ep, 1, group, 90, b, n);
}
