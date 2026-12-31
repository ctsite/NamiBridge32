// SPDX-License-Identifier: GPL-3.0-or-later
//
// See zb_walk.h. Unlike zb_map.c it has no list of devices to begin with, and a
// router has others' messages to pass on, so it asks fewer at a time. What the
// others answer is believed only as far as it can do no harm.

#include "nb_features.h"
#ifdef USE_ZIGBEE_REPEATER

#include "zb_walk.h"

#include <stdlib.h>
#include <string.h>

#include "zb_net_i.h"

#define AT_ONCE 2
#define ANSWER_MS 4000
#define TRIES 2
#define WALK_MS 900000      // whatever they answer, it ends
#define NODES_MAX 250
#define LINKS_MAX 900
#define NODE_LAST 0xFFF7    // what is above isn't anybody's address

enum { NOT_ASKED, TO_ASK, ASKING, TOLD, SILENT };

typedef struct {
    bool busy, waiting, routes; // it is asked about its routes now, no longer about whom it hears
    uint16_t node;
    uint8_t index, tries, seq;
    uint32_t at;
} question_t;

static struct {
    zb_walk_t shown, next;
    question_t q[AT_ONCE];
    uint32_t began;
    uint8_t seq;
} w;

static struct {
    void (*lock)(void), (*unlock)(void);
    int64_t (*utc)(void);
} host;

void zb_walk_host(void (*lock)(void), void (*unlock)(void), int64_t (*utc)(void))
{
    host.lock = lock;
    host.unlock = unlock;
    host.utc = utc;
}

static bool grow(void **p, int n, size_t size)
{
    if (n % 32) {
        return true;
    }
    void *q = realloc(*p, (size_t)(n + 32) * size);
    if (q) {
        *p = q;
    }
    return q != NULL;
}

static zb_walk_node_t *find(uint16_t node)
{
    for (int i = 0; i < w.next.n_nodes; i++) {
        if (w.next.nodes[i].node == node) {
            return &w.next.nodes[i];
        }
    }
    return NULL;
}

static bool add_node(uint16_t node, uint8_t type)
{
    // There is one coordinator, whatever anybody says of it or of others.
    type = !node ? 0 : type ? type : 1;
    zb_walk_node_t *n = find(node);
    if (n) {
        n->type = n->type == 3 ? type : n->type;
        return true;
    }
    if (w.next.n_nodes == NODES_MAX || !grow((void **)&w.next.nodes, w.next.n_nodes, sizeof(*n))) {
        return false;
    }
    const bool ask = type != 2;
    w.next.nodes[w.next.n_nodes++] = (zb_walk_node_t){.node = node, .type = type, .ask = ask ? TO_ASK : NOT_ASKED};
    w.next.map.total += ask;
    return true;
}

static void add_link(uint16_t from, uint16_t to, uint8_t lqi, uint8_t rel)
{
    zb_map_t *m = &w.next.map;
    if (m->n_links < LINKS_MAX && grow((void **)&m->links, m->n_links, sizeof(*m->links))) {
        m->links[m->n_links++] = (zb_link_t){from, to, lqi, rel};
    }
}

static void add_route(uint16_t from, uint16_t via)
{
    zb_map_t *m = &w.next.map;
    if (via <= NODE_LAST && via != from && m->n_routes < NODES_MAX && grow((void **)&m->routes, m->n_routes, sizeof(*m->routes))) {
        m->routes[m->n_routes++] = (zb_route_t){from, 0, via};
    }
}

static void free_walk(zb_walk_t *x)
{
    free(x->map.links);
    free(x->map.routes);
    free(x->map.silent);
    free(x->nodes);
    memset(x, 0, sizeof(*x));
}

// ---- Beginning and end ------------------------------------------------------------

static void stop(void)
{
    free_walk(&w.next);
    memset(w.q, 0, sizeof(w.q));
}

void zb_walk_stop(void)
{
    if (w.next.map.running) {
        host.lock();
        stop();
        host.unlock();
    }
}

void zb_walk_drop(void)
{
    if (w.next.map.running || w.shown.nodes) {
        host.lock();
        stop();
        free_walk(&w.shown);
        host.unlock();
    }
}

bool zb_walk_start(uint16_t self, uint16_t hop, const zb_neighbor_t *near, int n, uint32_t now)
{
    if (w.next.map.running || !self || self > NODE_LAST) {
        return false;
    }
    host.lock();
    stop();
    const bool ok = add_node(self, 1) && add_node(0x0000, 0);
    if (ok) {
        w.next.map.running = true;
        w.next.nodes[0].ask = TOLD; // its own tables are read, not asked for
        w.next.map.total--;
        w.began = now;
        for (int i = 0; i < n; i++) {
            if (near[i].node <= NODE_LAST && near[i].node != self && add_node(near[i].node, near[i].type == 2 ? 2 : 1)) {
                add_link(self, near[i].node, near[i].lqi, near[i].type == 2 ? 1 : 2);
            }
        }
        add_route(self, hop);
    } else {
        stop();
    }
    host.unlock();
    return ok;
}

static void finish(void)
{
    free_walk(&w.shown);
    w.shown = w.next;
    w.shown.map.running = false;
    w.shown.map.at = host.utc();
    memset(&w.next, 0, sizeof(w.next));
    memset(w.q, 0, sizeof(w.q));
}

const zb_walk_t *zb_walk(bool next)
{
    return !next ? &w.shown : w.next.map.running ? &w.next : NULL;
}

// ---- One after the other ------------------------------------------------------------

static void over(question_t *q, bool told)
{
    zb_walk_node_t *n = find(q->node);
    zb_map_t *m = &w.next.map;
    if (n) {
        n->ask = told ? TOLD : SILENT;
        n->type = told && n->type == 3 ? 1 : n->type;
    }
    // Of one nobody knows the kind of, silence says only that it sleeps.
    if (n && !told && n->type != 3 && grow((void **)&m->silent, m->n_silent, sizeof(*m->silent))) {
        m->silent[m->n_silent++] = q->node;
    }
    m->asked++;
    memset(q, 0, sizeof(*q));
}

static void page(question_t *q, uint8_t index)
{
    q->index = index;
    q->tries = 0;
    q->waiting = false;
    q->seq = w.seq = (w.seq + 1) & 0x7F; // the stack uses the upper half
}

// It said whom it hears. The coordinator has no way to itself.
static void next_table(question_t *q)
{
    if (q->routes || !q->node) {
        over(q, true);
        return;
    }
    q->routes = true;
    page(q, 0);
}

void zb_walk_tick(uint32_t now, bool (*ask)(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len))
{
    if (!w.next.map.running) {
        return;
    }
    host.lock();
    bool busy = false;
    for (int i = 0, k = 0; i < AT_ONCE; i++) {
        question_t *q = &w.q[i];
        if (q->waiting && now - q->at >= ANSWER_MS) {
            q->waiting = false;
            if (q->tries == TRIES) {
                // What it told before that counts.
                q->routes || q->index ? next_table(q) : over(q, false);
            }
        }
        for (; !q->busy && k < w.next.n_nodes; k++) {
            if (w.next.nodes[k].ask == TO_ASK) {
                w.next.nodes[k].ask = ASKING;
                *q = (question_t){.busy = true, .node = w.next.nodes[k].node};
                page(q, 0);
            }
        }
        busy |= q->busy;
    }
    if (!busy || now - w.began >= WALK_MS) {
        finish();
        host.unlock();
        return;
    }
    host.unlock();
    // The radio takes its time, and nobody else changes what is out.
    for (int i = 0; i < AT_ONCE; i++) {
        question_t *q = &w.q[i];
        if (q->busy && !q->waiting) {
            const uint8_t b[] = {q->seq, q->index};
            q->waiting = true;
            q->tries++;
            q->at = now;
            ask(q->node, q->routes ? ZDO_MGMT_RTG : ZDO_MGMT_LQI, b, sizeof(b)); // one it doesn't take is lost like any other
        }
    }
}

static void neighbors(uint16_t from, zb_rd_t *r, uint8_t count)
{
    while (count--) {
        zb_take(r, 16); // extended PAN and IEEE address
        const uint16_t to = zb_u16(r);
        const uint8_t flags = zb_u8(r);
        zb_u8(r); // permit joining
        zb_u8(r); // depth
        const uint8_t lqi = zb_u8(r), type = flags & 3, rel = flags >> 4 & 7;
        if (r->bad) {
            return;
        }
        if (to <= NODE_LAST && to != from && rel != 4 && add_node(to, type)) { // 4: it was its child once
            add_link(from, to, lqi, rel > 3 ? 3 : rel);
        }
    }
}

// True: the way to the coordinator was among them, and nothing else is wanted.
static bool way(uint16_t from, zb_rd_t *r, uint8_t count)
{
    while (count--) {
        const uint16_t to = zb_u16(r);
        const uint8_t flags = zb_u8(r);
        const uint16_t via = zb_u16(r);
        if (r->bad) {
            return false;
        }
        if (!to && !(flags & 7)) { // active
            add_route(from, via);
            return true;
        }
    }
    return false;
}

void zb_walk_told(const zb_aps_in_t *in)
{
    zb_rd_t r = zb_rd(in->data, in->len);
    const uint8_t seq = zb_u8(&r), status = zb_u8(&r);
    question_t *q = NULL;
    for (int i = 0; i < AT_ONCE; i++) {
        if (w.q[i].waiting && w.q[i].node == in->src && w.q[i].seq == seq &&
            in->cluster == (ZDO_RSP | (w.q[i].routes ? ZDO_MGMT_RTG : ZDO_MGMT_LQI))) {
            q = &w.q[i];
        }
    }
    if (!q || r.bad) {
        return;
    }
    const uint8_t total = zb_u8(&r), start = zb_u8(&r), count = zb_u8(&r);
    if (!status && (r.bad || start != q->index)) {
        return; // not what it was asked
    }
    host.lock();
    if (status) {
        next_table(q); // it doesn't do this
    } else {
        bool all = false;
        if (q->routes) {
            all = way(q->node, &r, count);
        } else {
            neighbors(q->node, &r, count);
        }
        const int next = start + count; // never back to the start, whatever it says
        if (all || r.bad || !count || next >= total) {
            next_table(q);
        } else {
            page(q, (uint8_t)next);
        }
    }
    host.unlock();
}

#endif // USE_ZIGBEE_REPEATER
