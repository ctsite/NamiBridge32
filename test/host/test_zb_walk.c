// SPDX-License-Identifier: GPL-3.0-or-later
//
// The map a repeater draws of the network it is in, against made-up networks:
// that it is whole, that it ends, and that nothing anybody answers does harm.

#include <stdlib.h>

#include "check.h"
#include "zb_walk.h"

#define N 60
#define AT_ONCE 2           // as in zb_walk.c
#define SELF 0x5E1F

typedef struct {
    uint16_t node, parent;  // parent: whom a sleeping one hangs on, or a router's way
    uint8_t type;
    bool mute, dumb;        // no answer; it doesn't know the question
    bool mum;               // stops in the middle of its table
    int asked;
} one_t;

static struct {
    one_t one[N];
    int n, per;             // entries in one answer
    uint32_t took;          // how long an answer takes
    uint32_t clock;
    int out, most;          // questions under way
    int sent[2];            // about neighbors, about routes
    int refuse;             // the radio doesn't take the next ones
    struct {
        bool busy;
        uint32_t at;
        zb_aps_in_t in;
        uint8_t data[250];
    } air[16];
    int locked;
} net;

static void lock(void)
{
    CHECK(!net.locked++);
}

static void unlock(void)
{
    CHECK(!--net.locked);
}

static int64_t utc(void)
{
    return 1700000000;
}

static one_t *of(uint16_t node)
{
    for (int i = 0; i < net.n; i++) {
        if (net.one[i].node == node) {
            return &net.one[i];
        }
    }
    return NULL;
}

// Whom a node hears: the routers up to three places before and after it, and what hangs on it.
static bool hears(const one_t *a, const one_t *b, uint8_t *lqi, uint8_t *rel)
{
    if (a == b || a->type == 2) {
        return false;
    }
    if (b->type == 2) {
        *lqi = 90;
        *rel = 1;
        return b->parent == a->node;
    }
    const int d = abs((int)(a - b));
    *lqi = (uint8_t)(240 - 50 * d);
    *rel = 2;
    return d <= 3;
}

static void answer(uint16_t node, uint16_t cluster, const uint8_t *data, size_t len, uint32_t after)
{
    for (int i = 0; i < 16; i++) {
        if (!net.air[i].busy) {
            net.air[i].busy = true;
            net.air[i].at = net.clock + after;
            memcpy(net.air[i].data, data, len);
            net.air[i].in = (zb_aps_in_t){.src = node, .cluster = cluster, .data = net.air[i].data, .len = (uint16_t)len};
            return;
        }
    }
    CHECK(!"room in the air");
}

static bool ask(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len)
{
    CHECK(!net.locked && len == 2 && data[0] < 0x80);
    CHECK(cluster == 0x0031 || (cluster == 0x0032 && node));
    if (net.refuse) {
        net.refuse--;
        return false;
    }
    one_t *d = of(node);
    CHECK(d && d->type != 2 && node != SELF);
    net.sent[cluster == 0x0032]++;
    if (!d || d->mute || (d->mum && data[1])) {
        return true;
    }
    d->asked++;
    uint8_t b[250] = {data[0], 0};
    zb_wr_t w = zb_wr(b, sizeof(b));
    w.len = 2;
    if (d->dumb) {
        b[1] = 0x84;
        answer(node, cluster | 0x8000, b, 2, net.took);
        return true;
    }
    int total = 0, given = 0;
    zb_w8(&w, 0);
    zb_w8(&w, data[1]);
    zb_w8(&w, 0);
    if (cluster == 0x0031) {
        for (int i = 0; i < net.n; i++) {
            uint8_t lqi, rel;
            if (!hears(d, &net.one[i], &lqi, &rel)) {
                continue;
            }
            if (total++ >= data[1] && given < net.per) {
                zb_wfill(&w, 0xAA, 16);
                zb_w16(&w, net.one[i].node);
                zb_w8(&w, (uint8_t)(net.one[i].type | 1 << 2 | rel << 4));
                zb_w8(&w, 2);
                zb_w8(&w, 1);
                zb_w8(&w, lqi);
                given++;
            }
        }
    } else {
        // Three that say nothing here before the one that counts, and more after it.
        const uint16_t to[] = {0x7777, 0x0000, 0x6666, 0x0000, 0x4444, 0x3333};
        const uint8_t flags[] = {0, 3, 0, 0, 0, 0};
        total = 6;
        for (int i = data[1]; i < total && given < net.per; i++, given++) {
            zb_w16(&w, to[i]);
            zb_w8(&w, flags[i]);
            zb_w16(&w, i == 3 ? d->parent : 0x1111);
        }
    }
    b[2] = (uint8_t)total;
    b[4] = (uint8_t)given;
    answer(node, cluster | 0x8000, b, w.len, net.took);
    return true;
}

static void make(int routers, int sleepers)
{
    memset(&net, 0, sizeof(net));
    net.per = 3;
    net.took = 120;
    net.clock = 0xFFFFF000; // it wraps on the way
    net.one[net.n++] = (one_t){.node = 0};
    for (int i = 1; i < routers; i++) {
        net.one[net.n++] = (one_t){.node = (uint16_t)(0x1000 + i), .type = 1, .parent = net.one[i > 2 ? i - 2 : 0].node};
    }
    net.one[net.n++] = (one_t){.node = SELF, .type = 1, .parent = net.one[routers - 2].node};
    for (int i = 0; i < sleepers; i++) {
        net.one[net.n++] = (one_t){.node = (uint16_t)(0x2000 + i), .type = 2, .parent = net.one[i % (routers + 1)].node};
    }
}

// What this router hears itself.
static int mine(zb_neighbor_t *near)
{
    int n = 0;
    for (int i = 0; i < net.n; i++) {
        uint8_t lqi, rel;
        if (hears(of(SELF), &net.one[i], &lqi, &rel)) {
            near[n++] = (zb_neighbor_t){.node = net.one[i].node, .lqi = lqi, .type = net.one[i].type == 2 ? 2 : 1};
        }
    }
    return n;
}

static bool begin(void)
{
    zb_neighbor_t near[N];
    const int n = mine(near);
    return zb_walk_start(SELF, of(SELF)->parent, near, n, net.clock);
}

static void pass(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 20) {
        net.clock += 20;
        for (int i = 0; i < 16; i++) {
            if (net.air[i].busy && net.clock - net.air[i].at < 0x80000000u) {
                net.air[i].busy = false;
                zb_walk_told(&net.air[i].in);
            }
        }
        const int before = net.sent[0] + net.sent[1];
        zb_walk_tick(net.clock, ask);
        CHECK(net.sent[0] + net.sent[1] - before <= AT_ONCE);
    }
}

static uint32_t whole(uint32_t most)
{
    uint32_t t = 0;
    for (; zb_walk(true) && t < most; t += 20) {
        pass(20);
    }
    CHECK(!zb_walk(true) && !zb_walk(false)->map.running);
    return t;
}

static const zb_link_t *link(const zb_walk_t *w, uint16_t from, uint16_t to)
{
    const zb_link_t *l = NULL;
    for (int i = 0; i < w->map.n_links; i++) {
        if (w->map.links[i].from == from && w->map.links[i].to == to) {
            CHECK(!l); // once
            l = &w->map.links[i];
        }
    }
    return l;
}

static int route(const zb_walk_t *w, uint16_t from)
{
    int via = -1;
    for (int i = 0; i < w->map.n_routes; i++) {
        CHECK(!w->map.routes[i].to);
        if (w->map.routes[i].from == from) {
            CHECK(via == -1);
            via = w->map.routes[i].via;
        }
    }
    return via;
}

static bool silent(const zb_walk_t *w, uint16_t node)
{
    for (int i = 0; i < w->map.n_silent; i++) {
        if (w->map.silent[i] == node) {
            return true;
        }
    }
    return false;
}

static void compare(const zb_walk_t *w)
{
    int links = 0, routers = 0, there = 0;
    CHECK(w->nodes[0].node == SELF);
    for (int i = 0; i < net.n; i++) {
        const one_t *a = &net.one[i];
        int seen = 0;
        for (int k = 0; k < w->n_nodes; k++) {
            seen += w->nodes[k].node == a->node && w->nodes[k].type == a->type;
        }
        // One that sleeps is known only from whom it hangs on.
        const one_t *by = a->type == 2 ? of(a->parent) : NULL;
        const bool known = !by || !(by->mute || by->dumb || by->mum);
        CHECK(seen == known);
        there += known;
        const bool told = a->type != 2 && !a->mute && !a->dumb;
        routers += a->type != 2 && a->node != SELF;
        for (int k = 0; k < net.n; k++) {
            uint8_t lqi, rel;
            const zb_link_t *l = link(w, a->node, net.one[k].node);
            if (a->mum) {
                continue; // some of them
            }
            const bool is = told && hears(a, &net.one[k], &lqi, &rel);
            CHECK(!l == !is);
            CHECK(!l || (l->lqi == lqi && l->rel == rel));
            links += is;
        }
        if (a->type != 2 && a->node && !a->mum) {
            CHECK(route(w, a->node) == (told ? a->parent : -1));
        }
        CHECK(silent(w, a->node) == (a->type != 2 && a->mute));
    }
    CHECK(w->n_nodes == there && there >= net.n - 3);
    CHECK(w->map.n_links >= links && w->map.total == routers && w->map.asked == routers && w->map.at == utc());
}

static void a_home(void)
{
    zb_walk_host(lock, unlock, utc);
    make(20, 24);
    CHECK(!zb_walk(true) && !zb_walk(false)->n_nodes && !zb_walk(false)->map.at);
    CHECK(begin() && !begin());
    CHECK(zb_walk(true)->map.running && !zb_walk(false)->map.running && !zb_walk(false)->map.links);
    CHECK(zb_walk(true)->n_nodes == 1 + 1 + 3 + 1); // itself, the coordinator, three beside it, one that sleeps
    CHECK(route(zb_walk(true), SELF) == of(SELF)->parent);
    pass(1000);
    CHECK(zb_walk(true)->map.asked && zb_walk(true)->map.asked < zb_walk(true)->map.total && !zb_walk(false)->map.at);
    const uint32_t took = whole(120000);
    CHECK(took > 3000 && took < 15000);
    compare(zb_walk(false));
    // The question of the way ends with the way: 2 pages for the 4th of 6, by three.
    CHECK(net.sent[1] == 19 * 2);

    // The last one stays while the next is drawn, and somebody has gone meanwhile.
    CHECK(begin());
    pass(400);
    CHECK(zb_walk(false)->n_nodes == net.n && zb_walk(false)->map.at && zb_walk(true)->n_nodes < net.n);
    zb_walk_stop();
    CHECK(!zb_walk(true) && !zb_walk(false)->map.running);
    compare(zb_walk(false));
    pass(3000);
    compare(zb_walk(false));    // answers to the one that was stopped
    of(0x1005)->mute = of(0x1009)->dumb = of(0x100B)->mum = true;
    CHECK(begin());
    whole(120000);
    compare(zb_walk(false));
    CHECK(zb_walk(false)->map.n_silent == 1);
    zb_walk_drop();
    CHECK(!zb_walk(false)->n_nodes && !zb_walk(false)->map.at && !zb_walk(false)->map.links);
    pass(1000);
    CHECK(!zb_walk(false)->n_nodes);
}

static void trouble(void)
{
    // Answers that come late: the next try is about the same, so the first one's do.
    make(8, 3);
    net.took = 5000;
    CHECK(begin());
    whole(600000);
    compare(zb_walk(false));
    // Too late for both.
    net.took = 9000;
    CHECK(begin());
    whole(600000);
    CHECK(zb_walk(false)->map.n_silent == 4); // of all it knows itself, nobody
    // The radio is busy now and then.
    make(8, 3);
    CHECK(begin());
    net.refuse = 1;
    whole(600000);
    compare(zb_walk(false));
    // Everybody is mute but the first.
    make(12, 0);
    for (int i = 0; i < net.n; i++) {
        net.one[i].mute = net.one[i].node != SELF;
    }
    CHECK(begin());
    CHECK(whole(600000) < 30000);
    CHECK(zb_walk(false)->n_nodes == 5 && zb_walk(false)->map.n_silent == 4);
    // Without anybody around, or on no network.
    CHECK(zb_walk_start(SELF, 0xFFFF, NULL, 0, net.clock));
    whole(600000);
    CHECK(zb_walk(false)->n_nodes == 2 && !zb_walk(false)->map.n_links && !zb_walk(false)->map.n_routes);
    CHECK(!zb_walk_start(0xFFFE, 0, NULL, 0, net.clock) && !zb_walk_start(0, 0, NULL, 0, net.clock));
    zb_walk_drop();
}

// ---- Whatever they say ----------------------------------------------------------------

static struct {
    int how;
    uint32_t left;
} liar;

static bool lie(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len)
{
    uint8_t b[250];
    size_t n = (size_t)(5 + rand() % 240);
    (void)len;
    CHECK(node <= 0xFFF7 && node != SELF);
    for (size_t i = 0; i < n; i++) {
        b[i] = (uint8_t)rand();
    }
    b[0] = data[0];
    if (rand() % 9) {
        b[1] = 0;
        b[3] = data[1];
    }
    if (liar.how == 1) {        // ever more of them, one to a page
        b[1] = 0;
        b[2] = 255;
        b[3] = data[1];
        b[4] = 1;
        b[5 + 16] = (uint8_t)(rand() % 60);
        b[5 + 17] = 0x10;
        n = 5 + 22;
    } else if (liar.how == 2) { // says there is more, and gives none
        b[1] = 0;
        b[2] = 255;
        b[3] = data[1];
        b[4] = (uint8_t)(rand() % 2 ? 0 : 200);
        n = 5;
    } else if (rand() % 11 == 0) {
        n = (size_t)(rand() % 5);
    }
    // As long as it is, and not a byte more: reading on is found.
    uint8_t *exact = malloc(n ? n : 1);
    memcpy(exact, b, n);
    if (rand() % 7 == 0) {
        const zb_aps_in_t other = {.src = (uint16_t)rand(), .cluster = cluster | 0x8000, .data = exact, .len = (uint16_t)n};
        zb_walk_told(&other);
    }
    const zb_aps_in_t in = {.src = node, .cluster = cluster | 0x8000, .data = exact, .len = (uint16_t)n};
    zb_walk_told(&in);
    zb_walk_told(&in);          // twice
    free(exact);
    return rand() % 5;
}

static void anything(void)
{
    int most_nodes = 0, most_links = 0;
    for (int round = 0; round < 60; round++) {
        srand((unsigned)round);
        liar.how = round % 3;
        zb_neighbor_t near[40];
        for (int i = 0; i < 40; i++) {
            near[i] = (zb_neighbor_t){.node = (uint16_t)rand(), .lqi = (uint8_t)rand(), .type = (uint8_t)rand()};
        }
        near[3].node = SELF;
        near[4].node = 0xFFFF;
        uint32_t clock = (uint32_t)rand() << 1, t = 0;
        CHECK(zb_walk_start(SELF, (uint16_t)rand(), near, 40, clock));
        for (; zb_walk(true) && t <= 910000; t += 20) {
            zb_walk_tick(clock + t, lie);
        }
        CHECK(!zb_walk(true) && t <= 900020);
        const zb_walk_t *w = zb_walk(false);
        CHECK(w->n_nodes <= 250 && w->map.n_links <= 900 && w->map.n_routes <= 250 && w->map.n_silent <= 250);
        CHECK(w->map.asked <= w->map.total);
        for (int i = 0, none = 0; i < w->n_nodes; i++) {
            none += !w->nodes[i].type;
            CHECK(w->nodes[i].node <= 0xFFF7 && w->nodes[i].type <= 3 && (!w->nodes[i].type == !w->nodes[i].node) && none <= 1);
        }
        for (int i = 0; i < w->map.n_links; i++) {
            CHECK(w->map.links[i].from != w->map.links[i].to && w->map.links[i].to <= 0xFFF7 && w->map.links[i].rel <= 3);
        }
        most_nodes = w->n_nodes > most_nodes ? w->n_nodes : most_nodes;
        most_links = w->map.n_links > most_links ? w->map.n_links : most_links;
    }
    CHECK(most_nodes == 250 && most_links == 900);
    zb_walk_drop();
}

// ---- Word for word -------------------------------------------------------------------

static struct {
    uint16_t node, cluster;
    uint8_t seq, index;
} last;     // the question that went out last

static bool hear(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len)
{
    CHECK(len == 2);
    last.node = node;
    last.cluster = cluster;
    last.seq = data[0];
    last.index = data[1];
    return true;
}

// An answer about neighbors with one of them in it.
static void say(uint16_t src, uint8_t seq, uint8_t total, uint8_t start, uint16_t node, uint8_t flags)
{
    uint8_t b[27] = {seq, 0, total, start, 1};
    b[21] = (uint8_t)node;
    b[22] = (uint8_t)(node >> 8);
    b[23] = flags;
    b[26] = 77;
    const zb_aps_in_t in = {.src = src, .cluster = 0x8031, .data = b, .len = sizeof(b)};
    zb_walk_told(&in);
}

static void exact(void)
{
    const zb_neighbor_t near = {.node = 0x0000, .type = 0, .lqi = 100};
    uint32_t t = 5000;
    zb_walk_drop();
    CHECK(zb_walk_start(SELF, 0x0000, &near, 1, t));
    zb_walk_tick(t, hear);
    CHECK(last.node == 0x0000 && last.cluster == 0x0031 && !last.index);
    const zb_walk_t *w = zb_walk(true);
    const int was = w->map.n_links;
    // Only who was asked, what was asked, from where it was asked.
    say(0x2222, last.seq, 9, 0, 0x3333, 0x25);
    say(0x0000, (uint8_t)(last.seq + 1), 9, 0, 0x3333, 0x25);
    say(0x0000, last.seq, 9, 1, 0x3333, 0x25);
    CHECK(w->map.n_links == was && w->n_nodes == 2);
    say(0x0000, last.seq, 9, 0, 0x3333, 0x25);
    CHECK(w->map.n_links == was + 1 && w->n_nodes == 3 && link(w, 0x0000, 0x3333)->lqi == 77);
    say(0x0000, last.seq, 9, 0, 0x4444, 0x25);     // the same once more
    CHECK(w->n_nodes == 3);
    const uint8_t seq = last.seq;
    zb_walk_tick(t += 10, hear);
    CHECK(last.seq != seq);
    // The next page is the coordinator's or the first of the one it named: both are out.
    uint8_t to = last.node == 0x0000 ? last.seq : (uint8_t)(last.seq - 1);
    for (int i = 0; i < 2 && w->n_nodes == 3; i++) {
        say(0x0000, (uint8_t)(to + i), 9, 1, 0x4444, 0x45);     // once its child, which is no link
        say(0x0000, (uint8_t)(to + i - 1), 9, 1, 0x4444, 0x45);
    }
    CHECK(w->n_nodes == 3 && !link(w, 0x0000, 0x4444));
    zb_walk_tick(t += 10, hear);
    for (int i = 0; i < 128 && w->n_nodes == 3; i++) {
        say(0x0000, (uint8_t)i, 9, 2, 0x5555, 0x23);            // nobody told what that is
    }
    CHECK(w->n_nodes == 4 && w->nodes[3].type == 3 && link(w, 0x0000, 0x5555));
    // From now on nobody answers. Whoever is known to pass on is silent then; of the
    // other one that says nothing.
    while (zb_walk(true)) {
        zb_walk_tick(t += 100, hear);
    }
    w = zb_walk(false);
    CHECK(silent(w, 0x3333) && !silent(w, 0x5555) && !silent(w, 0x0000) && w->nodes[3].type == 3);
}

static int named;

// Each names two more, that don't answer: more of them than there is time for.
static bool crowd(uint16_t node, uint16_t cluster, const uint8_t *data, uint8_t len)
{
    if (!node && cluster == 0x0031 && named < 252) {
        hear(node, cluster, data, len);
        named++;
    }
    return true;
}

static void no_end(void)
{
    const zb_neighbor_t near = {.node = 0x0000, .type = 0, .lqi = 100};
    uint32_t t = 0xFFFF0000;    // over the clock's end as well
    named = 0;
    last.node = 1;
    zb_walk_drop();
    CHECK(zb_walk_start(SELF, 0x0000, &near, 1, t));
    const uint32_t from = t;
    for (int k = 0; zb_walk(true) && k < 20000; k++) {
        zb_walk_tick(t += 100, crowd);
        if (!last.node) {
            last.node = 1;
            say(0x0000, last.seq, 255, last.index, (uint16_t)(0x1000 + last.index), 0x25);
        }
    }
    CHECK(!zb_walk(true) && t - from >= 900000 && t - from < 901000);
    CHECK(zb_walk(false)->n_nodes == 250 && zb_walk(false)->map.n_silent > 200 && zb_walk(false)->map.at);
    zb_walk_drop();
}

int main(void)
{
    a_home();
    trouble();
    exact();
    no_end();
    anything();
    return report("test_zb_walk");
}
