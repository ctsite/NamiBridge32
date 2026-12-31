// SPDX-License-Identifier: GPL-3.0-or-later
//
// A TS0601 device as one of the network's: the keys and clusters it is given,
// and what it is told.

#include <string.h>

#include "zb_net_i.h"
#include "zb_ts0601.h"

#ifdef USE_TUYA_DEVICES

enum { T_BOOL = 1, T_NUMBER = 2, T_CHOICE = 4 };

bool ts_knows(const zb_dev_t *d)
{
    ts_point_t p;
    return ts_point(d->model, d->manuf, 0, &p);
}

static void add_cluster(zb_ep_t *e, uint16_t cluster, bool sends)
{
    uint16_t c[64];
    uint8_t in = 0, out = 0;
    for (int i = 0; i < e->n_in + e->n_out && i < 63; i++) {
        // Its groups know nothing of the data points, so it has none here.
        if (i >= e->n_in || (e->clusters[i] != 0x0004 && e->clusters[i] != 0x0005)) {
            c[in + out] = e->clusters[i];
            *(i < e->n_in ? &in : &out) += 1;
        }
    }
    if (sends) {
        c[in + out++] = cluster;
    } else {
        memmove(&c[in + 1], &c[in], out * sizeof(c[0]));
        c[in++] = cluster;
    }
    zb_ep_set_clusters(e, c, in, c + in, out);
    e->profile = ZCL_HA;
}

void ts_shape(zb_dev_t *d)
{
    static const uint16_t ZONE[8] = {[2] = 0x0015, [3] = 0x0028, [4] = 0x002A, [5] = 0x002B, [7] = 0x002D};
    ts_point_t p;
    bool sends = false, takes = false;
    for (int i = 0; ts_point(d->model, d->manuf, i, &p); i++) {
        const bool press = p.how == TS_PRESS;
        zb_ep_t *e = zb_dev_add_ep(d, p.ep);
        if (e && !zb_ep_has(e, p.cluster, press)) {
            add_cluster(e, p.cluster, press);
        }
        if (p.cluster == 0x0500 && d->zone_type == 0xFFFF) {
            d->zone_type = ZONE[p.attr & 7];
        }
        sends |= press;
        takes |= !press && p.cluster != 0x0001;
    }
    if (sends && !takes && d->n_ep) {
        d->ep[0].device = 0x0000; // a remote
    }
}

// The one that is written, when there are several.
static bool point_for(const zb_dev_t *d, uint16_t cluster, uint16_t attr, uint8_t ep, ts_point_t *p)
{
    for (int i = 0; ts_point(d->model, d->manuf, i, p); i++) {
        if (p->cluster == cluster && p->attr == attr && p->ep == ep && p->how != TS_PRESS) {
            return true;
        }
    }
    return false;
}

void ts_ask(zb_dev_t *d)
{
    if (!d->sleepy) {
        zn_zcl(Q_BACKGROUND, d, zb_net_ep_for(d, 0xEF00), 0xEF00, true, 0x03, NULL, 0);
    }
}

static const char *put(zb_dev_t *d, const ts_point_t *p, uint8_t type, uint32_t v)
{
    return zn_point(d, p->dp, type, v) ? NULL : "busy";
}

static int known(zb_dev_t *d, uint8_t ep, const char *name, int none)
{
    const cJSON *v = zb_dev_value(d, ep, name);
    return cJSON_IsNumber(v) ? v->valueint : none;
}

static const char *level(zb_dev_t *d, uint8_t ep, int to, bool with_on)
{
    ts_point_t p, on;
    if (!point_for(d, 0x0008, 0x0000, ep, &p)) {
        return "not_supported";
    }
    to = to < 0 ? 0 : to > 254 ? 254 : to;
    if (with_on && point_for(d, 0x0006, 0x0000, ep, &on) && (!to || known(d, ep, "Power", 0) != 1)) {
        const char *why = put(d, &on, T_BOOL, to > 0);
        if (why || !to) {
            return why;
        }
    }
    return put(d, &p, T_NUMBER, (uint32_t)((to * 1000 + 127) / 254));
}

static const char *command(zb_dev_t *d, uint8_t ep, uint16_t cluster, uint8_t cmd, const uint8_t *b, uint8_t len)
{
    ts_point_t p;
    if (cluster == 0x0006 && cmd < 3 && point_for(d, cluster, 0x0000, ep, &p)) {
        return put(d, &p, T_BOOL, cmd < 2 ? cmd : known(d, ep, "Power", 0) != 1);
    }
    if (cluster == 0x0008 && (cmd == 0 || cmd == 4) && len) {
        return level(d, ep, b[0], cmd == 4);
    }
    if (cluster == 0x0008 && (cmd == 2 || cmd == 6) && len >= 2) {
        const int now = known(d, ep, "Dimmer", 127), to = b[0] ? now - b[1] : now + b[1];
        return level(d, ep, to < 1 ? 1 : to, cmd == 6);
    }
    if (cluster == 0x0102 && cmd < 3 && point_for(d, cluster, 0xFFFF, ep, &p)) {
        return put(d, &p, T_CHOICE, p.mul >> (cmd == 0 ? 8 : cmd == 2 ? 4 : 0) & 0xF);
    }
    if (cluster == 0x0102 && (cmd < 2 || (cmd == 5 && len)) && point_for(d, cluster, 0x0008, ep, &p)) {
        const int closed = cmd == 5 ? b[0] : cmd ? 100 : 0;
        return closed > 100 ? "value" : put(d, &p, T_NUMBER, (uint32_t)(p.how == TS_LEFT ? 100 - closed : closed));
    }
    return "not_supported";
}

bool ts_has(const zb_dev_t *d, uint16_t cluster)
{
    ts_point_t p;
    for (int i = 0; ts_point(d->model, d->manuf, i, &p); i++) {
        if (p.cluster == cluster) {
            return true;
        }
    }
    return false;
}

bool ts_out(zb_dev_t *d, uint8_t ep, uint16_t cluster, const zcl_hdr_t *h, const uint8_t *payload, uint8_t len,
            const char **why)
{
    ts_point_t p;
    if (!ts_has(d, cluster) || h->manuf) {
        return false;
    }
    *why = "not_supported";
    if (h->cluster_specific) {
        *why = command(d, ep, cluster, h->cmd, payload, len);
    } else if (h->cmd == ZCL_READ) {
        ts_ask(d);
        *why = NULL;
    } else if (h->cmd == ZCL_WRITE && cluster == 0x0201 && len == 5 && payload[0] == 0x12 && !payload[1] &&
               point_for(d, cluster, 0x0012, ep, &p)) {
        const int v = (int16_t)(payload[3] | payload[4] << 8);
        *why = v < 0 ? "value" : put(d, &p, T_NUMBER, (uint32_t)((v + p.mul / 2) / p.mul));
    }
    return true;
}

#endif
