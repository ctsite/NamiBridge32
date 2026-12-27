// SPDX-License-Identifier: GPL-3.0-or-later
//
// The map of the mesh: every router is asked for its neighbors (Mgmt_Lqi)
// and its routes (Mgmt_Rtg). It costs a few messages per router, so it only
// runs when somebody wants to look at it.

#include <stdlib.h>
#include <string.h>

#include "zb_net_i.h"

#define AT_ONCE 3
#define ANSWER_MS 4000
#define TRIES 2
#define LINKS_MAX 2000
#define ROUTES_MAX 2000

enum { ASK_LQI, ASK_RTG, ASKED };

typedef struct {
    uint16_t node;
    uint8_t stage, index, tries;
    bool waiting, answered;
    uint32_t due_ms;
} router_t;

static struct {
    zb_map_t shown;             // the last complete scan
    zb_map_t next;
    router_t *routers;
    int n_routers;
    bool mine;                  // the coordinator's own tables are wanted
} m;

static bool grow(void **p, int n, size_t size)
{
    // In steps of 32.
    if (n % 32) {
        return true;
    }
    void *q = realloc(*p, (size_t)(n + 32) * size);
    if (q) {
        *p = q;
    }
    return q != NULL;
}

static void add_link(uint16_t from, uint16_t to, uint8_t lqi, uint8_t rel)
{
    if (m.next.n_links < LINKS_MAX && grow((void **)&m.next.links, m.next.n_links, sizeof(zb_link_t))) {
        m.next.links[m.next.n_links++] = (zb_link_t){from, to, lqi, rel};
    }
}

static void add_route(uint16_t from, uint16_t to, uint16_t via)
{
    if (m.next.n_routes < ROUTES_MAX && grow((void **)&m.next.routes, m.next.n_routes, sizeof(zb_route_t))) {
        m.next.routes[m.next.n_routes++] = (zb_route_t){from, to, via};
    }
}

static void add_router(uint16_t node)
{
    if (!node || node >= 0xFFF8) {
        return;
    }
    for (int i = 0; i < m.n_routers; i++) {
        if (m.routers[i].node == node) {
            return;
        }
    }
    if (m.n_routers < ZB_DEV_MAX && grow((void **)&m.routers, m.n_routers, sizeof(router_t))) {
        m.routers[m.n_routers++] = (router_t){.node = node};
        m.next.total++;
    }
}

static void free_map(zb_map_t *x)
{
    free(x->links);
    free(x->routes);
    free(x->silent);
    memset(x, 0, sizeof(*x));
}

static void end_scan(void)
{
    free(m.routers);
    m.routers = NULL;
    m.n_routers = 0;
    m.mine = false;
}

void map_reset(void)
{
    if (m.next.running) {
        free_map(&m.next);
        end_scan();
        zn_event(ZB_EV_MAP, NULL);
    }
}

bool zb_net_map_scan(void)
{
    if (m.next.running || zb_net_state() != ZB_RADIO_ONLINE) {
        return false;
    }
    free_map(&m.next);
    end_scan();
    m.next.running = true;
    m.mine = true;
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        if (d->type == ZB_TYPE_ROUTER && d->node != 0xFFFF) {
            add_router(d->node);
        }
    }
    zn_event(ZB_EV_MAP, NULL);
    return true;
}

const zb_map_t *zb_net_map(void)
{
    m.shown.running = m.next.running;
    m.shown.asked = m.next.asked;
    m.shown.total = m.next.total;
    return &m.shown;
}

const zb_map_t *zb_net_map_next(void)
{
    return m.next.running ? &m.next : NULL;
}

bool map_wants_mine(void)
{
    return m.next.running && m.mine;
}

void map_mine(const zb_neighbor_t *n, int count)
{
    m.mine = false;
    for (int i = 0; i < count; i++) {
        zb_dev_t *d = zb_net_by_node(n[i].node);
        uint8_t lqi = n[i].lqi ? n[i].lqi : d ? d->lqi : 0;
        add_link(0, n[i].node, lqi, n[i].type == 2 ? 1 : 2);
        if (n[i].type == 1) {
            add_router(n[i].node);
        }
    }
}

void map_route(uint16_t node, uint16_t via)
{
    if (m.next.running) {
        add_route(0, node, via);
    }
}

static void done(router_t *q)
{
    q->stage = ASKED;
    q->waiting = false;
    m.next.asked++;
    if (!q->answered && grow((void **)&m.next.silent, m.next.n_silent, sizeof(uint16_t))) {
        m.next.silent[m.next.n_silent++] = q->node;
    }
    zn_event(ZB_EV_MAP, NULL);
}

static void next_stage(router_t *q)
{
    q->index = q->tries = 0;
    q->waiting = false;
    if (q->stage == ASK_LQI) {
        q->stage = ASK_RTG;
    } else {
        done(q);
    }
}

void map_tick(void)
{
    if (!m.next.running || m.mine) {
        return;
    }
    uint32_t t = zn_now();
    int busy = 0, left = 0;
    for (int i = 0; i < m.n_routers; i++) {
        router_t *q = &m.routers[i];
        if (q->waiting && zn_after(t, q->due_ms)) {
            q->waiting = false;
            if (q->tries >= TRIES) {
                // One that is silent about its neighbors is not asked more.
                q->answered ? next_stage(q) : done(q);
            }
        }
        busy += q->waiting;
        left += q->stage != ASKED;
    }
    for (int i = 0; i < m.n_routers && busy < AT_ONCE; i++) {
        router_t *q = &m.routers[i];
        if (q->stage == ASKED || q->waiting) {
            continue;
        }
        uint8_t b[2] = {0, q->index};
        zb_wr_t w = {.p = b, .cap = 2, .len = 2};
        if (!zn_zdo(q->node, q->stage == ASK_LQI ? ZDO_MGMT_LQI : ZDO_MGMT_RTG, &w)) {
            break; // the queue is full
        }
        q->waiting = true;
        q->tries++;
        q->due_ms = t + ANSWER_MS;
        busy++;
    }
    if (!left) {
        free_map(&m.shown);
        m.shown = m.next;
        m.shown.running = false;
        m.shown.at = zn_utc();
        memset(&m.next, 0, sizeof(m.next));
        m.next.asked = m.shown.asked;
        m.next.total = m.shown.total;
        end_scan();
        zn_event(ZB_EV_MAP, NULL);
    }
}

void map_zdo(uint16_t node, uint16_t cluster, zb_rd_t *r)
{
    router_t *q = NULL;
    for (int i = 0; i < m.n_routers; i++) {
        if (m.routers[i].node == node) {
            q = &m.routers[i];
        }
    }
    if (!q || !q->waiting || cluster != (ZDO_RSP | (q->stage == ASK_LQI ? ZDO_MGMT_LQI : ZDO_MGMT_RTG))) {
        return;
    }
    uint8_t status = zb_u8(r), total = zb_u8(r), start = zb_u8(r), count = zb_u8(r);
    if (status || r->bad) {
        q->answered = true; // it doesn't do this
        next_stage(q);
        return;
    }
    if (start != q->index) {
        return; // the answer to an earlier try
    }
    q->answered = true;
    for (uint8_t i = 0; i < count; i++) {
        if (cluster == (ZDO_RSP | ZDO_MGMT_LQI)) {
            zb_take(r, 16); // extended PAN and IEEE address
            uint16_t to = zb_u16(r);
            uint8_t flags = zb_u8(r);
            zb_u8(r); // permit joining
            zb_u8(r); // depth
            uint8_t lqi = zb_u8(r);
            if (r->bad) {
                break;
            }
            uint8_t type = flags & 3, rel = flags >> 4 & 7;
            add_link(node, to, lqi, rel > 3 ? 3 : rel);
            if (type == 1) {
                uint16_t at = q->node;
                add_router(to); // may move the array
                for (int k = 0; k < m.n_routers; k++) {
                    if (m.routers[k].node == at) {
                        q = &m.routers[k];
                    }
                }
            }
        } else {
            uint16_t to = zb_u16(r);
            uint8_t flags = zb_u8(r);
            uint16_t via = zb_u16(r);
            if (r->bad) {
                break;
            }
            if (!(flags & 7)) { // active
                add_route(node, to, via);
            }
        }
    }
    const int next = start + count; // never back to the start, whatever it says
    if (r->bad || !count || next >= total) {
        next_stage(q);
    } else {
        q->index = (uint8_t)next;
        q->tries = 0;
        q->waiting = false;
    }
}
