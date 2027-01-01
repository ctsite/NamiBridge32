// SPDX-License-Identifier: GPL-3.0-or-later
//
// A made-up home on the emulator's radio port, in real time: the simulated
// radio with switches, lamps, remotes and sensors spread over a mesh.
//
//   fake_home <radio port> <control port> [<copies of the home>]
//
// It connects to QEMU's second serial port (tools/emulator.py --radio) and
// comes back when the bridge restarts; the network stays in the radio, as in
// a real one. The control port takes lines of text and answers each:
//
//   list                      devices: node, IEEE address, model
//   join all|<node>           (pairing must be open)
//   permit                    for how long the radio takes new devices
//   flip <node> <ep>          someone presses the switch on the wall
//   fed <lamp> <switch> <ep> [<ms>]          the lamp hangs on that key, and
//                             says something so long after its power is back
//   press <node> <ep> single|double|hold     a button of a remote
//   pad <node>                one more remote joins, whose eight keys speak from
//                             one endpoint
//   scene <node> <key>        a key of that one
//   turn <node> <steps>       the knob; negative turns it back
//   set <node> temperature|humidity|battery|watts|zone <value>
//   mute <node> 0|1           no power
//   quiet 0|1                 no sensor says anything by itself
//   deaf <node> 0|1           says what it has to, and answers nothing
//   group <node> <ep> <id>    another bridge had put it into this group
//   groups <node>             which its endpoints are in
//   state <node>              power and level of its endpoints
//   boot [refuse]             the radio is in its bootloader, which the
//                             emulator can't ask for: it has no reset pin
//   router <node> <host> <a> <b> <c> <d>      a ZigRouter joins, with that
//                             name and address on Wi-Fi
//   zr <node> version|refuses <value>
//   handed <node>             how often it was given a key, and the last one
//   restart <node>, wifi <node> 0|1           that ZigRouter
//   near <node> 0|1           the device is beside it
//   carried                   its hellos, pings and links so far, and what it
//                             has sent since the last time
//   door <node> 0|1           Zigbee doesn't reach the device any more
//   tied <node>               how many bindings to a ZigRouter the device has
//   air <i> <PAN ID> <channel> open|closed      another network nearby
//   way <node> <quality>      a router's first hop to its coordinator
//   stay <n>                  the radio refuses to leave its network n times
//   mesh <n> <ms>             it carries n messages at a time, each for so
//                             long, 0 0: any; says how many were too many
//   kick                      the coordinator removes this router
//   net                       what the radio is in, and what it was told
//   booted                    blocks taken, and whether firmware runs again

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "fake_boot.h"
#include "fake_zr.h"
#include "sim.h"
#include "zb_zcl.h"

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const uint16_t SWITCH_IN[] = {0x0000, 0x0004, 0x0005, 0x0006};
static const uint16_t PLUG_IN[] = {0x0000, 0x0004, 0x0005, 0x0006, 0x0702, 0x0B04};
static const uint16_t LAMP_IN[] = {0x0000, 0x0004, 0x0005, 0x0006, 0x0008, 0x0300};
static const uint16_t REMOTE_IN[] = {0x0000, 0x0001}, REMOTE_OUT[] = {0x0006, 0x0008};
static const uint16_t CLIMATE_IN[] = {0x0000, 0x0001, 0x0402, 0x0405};
static const uint16_t IAS_IN[] = {0x0000, 0x0001, 0x0500};
static const uint16_t OCC_IN[] = {0x0000, 0x0406};
static const uint16_t REPEATER_IN[] = {0x0000};

typedef enum { SWITCH, PLUG, LAMP, REMOTE, KNOB, CLIMATE, CONTACT, MOTION, PRESENCE, REPEATER } kind_t;

typedef struct {
    uint16_t node, parent;
    kind_t kind;
    int eps;
    const char *manuf, *model;
    uint16_t near[5];   // other routers it hears
} home_t;

static const home_t HOME[] = {
    {0x1A01, 0x0000, SWITCH, 2, "_TZ3000_madeup02", "TS0002", {0x1A03, 0x1A05, 0x1A09}},
    {0x1A02, 0x0000, SWITCH, 3, "_TZ3000_madeup03", "TS0003", {0x1A01, 0x1A04, 0x1A07}},
    {0x1A03, 0x1A01, PLUG, 1, "_TZ3000_madeup04", "TS011F", {0x1A05, 0x1A06}},
    {0x1A04, 0x1A02, LAMP, 1, "_TZ3000_madeup05", "TS0502B", {0x1A07, 0x1A08}},
    {0x1A05, 0x1A01, REPEATER, 1, "_TZ3000_madeup06", "TS0207", {0x1A03, 0x1A06, 0x1A0A}},
    {0x1A06, 0x1A05, SWITCH, 1, "_TZ3000_madeup07", "TS0001", {0x1A03, 0x1A0A}},
    {0x1A07, 0x1A02, SWITCH, 2, "_TZ3000_madeup02", "TS0002", {0x1A04, 0x1A08}},
    {0x1A08, 0x1A07, LAMP, 1, "_TZ3000_madeup05", "TS0502B", {0x1A04}},
    {0x1A09, 0x0000, PRESENCE, 1, "SONOFF", "SNZB-06P", {0x1A01}},
    {0x1A0A, 0x1A05, SWITCH, 4, "_TZ3000_madeup08", "TS0004", {0x1A06}},
    {0x2B01, 0x1A01, REMOTE, 4, "_TZ3000_madeup09", "TS0044", {0}},
    {0x2B02, 0x1A04, KNOB, 1, "_TZ3000_madeup10", "TS004F", {0}},
    {0x2B03, 0x1A05, CLIMATE, 1, "SONOFF", "SNZB-02D", {0}},
    {0x2B04, 0x1A07, CLIMATE, 1, "SONOFF", "SNZB-02D", {0}},
    {0x2B05, 0x0000, CONTACT, 1, "SONOFF", "SNZB-04", {0}},
    {0x2B06, 0x1A0A, MOTION, 1, "SONOFF", "SNZB-03", {0}},
};

static sim_t *by_node(const char *text)
{
    unsigned long node = strtoul(text ? text : "", NULL, 16);
    for (int i = 0; i < n_sim; i++) {
        if (sim[i].node == node) {
            return &sim[i];
        }
    }
    return NULL;
}

static void hears(sim_t *d, uint16_t node, uint8_t lqi)
{
    for (int i = 0; i < SIM_NEIGHBORS; i++) {
        if (d->neighbors[i] == node) {
            return;
        }
        if (d->neighbors[i] == 0xFFFF) {
            d->neighbors[i] = node;
            d->lqi[i] = lqi;
            return;
        }
    }
}

static const uint16_t OTA_OUT[] = {0x0019};

static void build(int copy)
{
    if (copy) {
        sim_t *d = &sim[n_sim]; // the same again, further numbers, all near the first one
        for (int i = 0; i < N(HOME); i++, d++) {
            *d = sim[i];
            d->node = (uint16_t)(d->node + 0x100 * copy);
            d->ieee[1] = (uint8_t)(d->node >> 8);
            for (int k = 0; k < SIM_NEIGHBORS; k++) {
                d->neighbors[k] = (uint16_t)(d->neighbors[k] + (d->neighbors[k] && d->neighbors[k] != 0xFFFF ? 0x100 * copy : 0));
            }
        }
        n_sim += N(HOME);
        return;
    }
    sim_clear();
    memset(ncp.neighbors, 0, sizeof(ncp.neighbors));
    memset(ncp.neighbor_lqi, 0, sizeof(ncp.neighbor_lqi));
    ncp.child = ncp.route_to = 0;
    for (int i = 0, k = 0; i < N(HOME); i++) {
        if (!HOME[i].parent && HOME[i].node < 0x2000) {
            ncp.neighbors[k] = HOME[i].node;
            ncp.neighbor_lqi[k++] = (uint8_t)(220 - 14 * i);
        } else if (!HOME[i].parent) {
            ncp.child = HOME[i].node;
        }
    }
    for (int i = 0; i < N(HOME); i++) {
        const home_t *h = &HOME[i];
        sim_t *d = add_sim(h->node, h->kind <= LAMP || h->kind >= PRESENCE, h->manuf, h->model);
        // Made up, and unlike the first byte of anyone's.
        const uint8_t ieee[8] = {(uint8_t)h->node, (uint8_t)(h->node >> 8), 0x5A, 0xA5, 0x00, 0xC0, 0xDE, 0xFA};
        memcpy(d->ieee, ieee, 8);
        d->tells = d->own_groups = true;
        for (int e = 1; e <= h->eps; e++) {
            switch (h->kind) {
            case SWITCH:
                add_ep(d, (uint8_t)e, SWITCH_IN, N(SWITCH_IN), NULL, 0);
                break;
            case PLUG:
                add_ep(d, (uint8_t)e, PLUG_IN, N(PLUG_IN), NULL, 0);
                break;
            case LAMP:
                add_ep(d, (uint8_t)e, LAMP_IN, N(LAMP_IN), NULL, 0);
                d->ep[e - 1].level = 120;
                d->ep[e - 1].ct = 370;
                break;
            case REMOTE:
            case KNOB:
                add_ep(d, (uint8_t)e, REMOTE_IN, N(REMOTE_IN), REMOTE_OUT, N(REMOTE_OUT));
                break;
            case CLIMATE:
                add_ep(d, (uint8_t)e, CLIMATE_IN, N(CLIMATE_IN), NULL, 0);
                break;
            case CONTACT:
            case MOTION:
                add_ep(d, (uint8_t)e, IAS_IN, N(IAS_IN), NULL, 0);
                break;
            case PRESENCE:
                add_ep(d, (uint8_t)e, OCC_IN, N(OCC_IN), OTA_OUT, N(OTA_OUT)); // takes new firmware
                d->fw.manuf = 0x1286;
                d->fw.type = 0x0205;
                d->fw.version = 0x1005;
                break;
            case REPEATER:
                add_ep(d, (uint8_t)e, REPEATER_IN, N(REPEATER_IN), NULL, 0);
                break;
            }
        }
        // What some of Tuya's can set (zb_tuya.c), and one that takes no other value.
        if (h->node == 0x1A01 || h->node == 0x1A07) { // two alike
            d->own[0].ep = d->own[1].ep = d->own[2].ep = 1;
            d->own[0].cluster = d->own[1].cluster = d->own[2].cluster = 0x0006;
            d->own[0].type = d->own[1].type = d->own[2].type = ZT_ENUM8;
            d->own[0].attr = 0x5000;
            d->own[0].value = 1;
            d->own[1].attr = 0x8001;
            d->own[2].attr = 0x8002;
            d->own[2].value = 2;
        } else if (h->kind == PLUG) {
            d->own[0].ep = 1;
            d->own[0].cluster = 0x0006;
            d->own[0].type = ZT_BOOL;
            d->own[0].attr = 0x8000;
            d->own[0].stuck = true;
        }
        d->battery = d->router ? 0 : (uint8_t)(110 + 11 * i % 90);
        d->temperature = h->kind == CLIMATE ? (int16_t)(2310 + 35 * i) : 0;
        d->humidity = h->kind == CLIMATE ? (uint16_t)(5200 + 90 * i) : 0;
        d->watts = h->kind == PLUG ? 423 : 0;
        d->zone_type = h->kind == CONTACT ? 0x0015 : 0x000D;
    }
    for (int i = 0; i < N(HOME); i++) {
        const home_t *h = &HOME[i];
        if (sim[i].router) {
            hears(&sim[i], h->parent, (uint8_t)(215 - 9 * i));
        }
    }
    for (int i = 0; i < N(HOME); i++) {
        const home_t *h = &HOME[i];
        char t[8];
        for (int k = 0; k < 5 && h->near[k]; k++) {
            snprintf(t, sizeof(t), "%x", h->near[k]);
            uint8_t lqi = (uint8_t)(60 + (h->node * 37 + h->near[k] * 11) % 150);
            hears(&sim[i], h->near[k], lqi);
            hears(by_node(t), h->node, (uint8_t)(lqi - 9));
        }
        snprintf(t, sizeof(t), "%x", h->parent);
        if (h->parent) {
            hears(by_node(t), h->node, (uint8_t)(90 + (h->node * 29) % 130));
        }
    }
}

// ---- What happens in the house ----------------------------------------------------

static void zone_changed(sim_t *d)
{
    char hex[24];
    static uint8_t seq;
    if (d->ep[0].in[1] == 0x0406) {
        sim_report(d, 0, 0x0406, 0);
        return;
    }
    snprintf(hex, sizeof(hex), "09%02X00%02X%02X00000000", ++seq, d->zone & 0xFF, d->zone >> 8);
    say(d, 1, 0x0500, 0, hex);
}

static void set(sim_t *d, const char *what, long v)
{
    if (!strcmp(what, "temperature")) {
        d->temperature = (int16_t)v;
        sim_report(d, 0, 0x0402, 0);
    } else if (!strcmp(what, "humidity")) {
        d->humidity = (uint16_t)v;
        sim_report(d, 0, 0x0405, 0);
    } else if (!strcmp(what, "battery")) {
        d->battery = (uint8_t)v;
        sim_report(d, 0, 0x0001, 0x21);
    } else if (!strcmp(what, "watts")) {
        d->watts = (uint16_t)v;
        sim_report(d, 0, 0x0B04, 0x050B);
    } else if (!strcmp(what, "zone")) {
        d->zone = (uint16_t)v;
        zone_changed(d);
    }
}

// ---- A ZigRouter beside them -----------------------------------------------------------

static struct {
    int fd;                     // 0: there is none
    bool off, near[SIM_MAX];
    struct {
        bool used, ok;
        uint8_t tag;
        uint32_t at;
    } out[8];
    char did[1000];             // <node>:<cluster>:<its frame, without the number>
} beside;

static int beside_who(const uint8_t ieee[8])
{
    for (int i = 0; i < n_sim; i++) {
        if (!memcmp(sim[i].ieee, ieee, 8)) {
            return beside.near[i] ? i : -1;
        }
    }
    return -1;
}

bool zr_near(const uint8_t dev[8]) { return beside_who(dev) >= 0; }

void zr_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
    a.sin_addr.s_addr = htonl(ip);
    if (sendto(beside.fd, p, n, 0, (struct sockaddr *)&a, sizeof(a)) < 0) {
        perror("a packet of the ZigRouter's");
    }
}

void zr_air(const uint8_t dev[8], uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len, uint8_t tag)
{
    sim_t *d = &sim[beside_who(dev)];
    size_t k = strlen(beside.did);
    if (k + 2 * len + 20 < sizeof(beside.did)) {
        k += (size_t)snprintf(beside.did + k, 20, "%s%04X:%04X:", k ? " " : "", d->node, cluster);
        for (int i = 0; i < len; i++) {
            k += i == 1 ? 0 : (size_t)snprintf(beside.did + k, 3, "%02X", data[i]);
        }
    }
    int i = 0;
    while (i < 7 && beside.out[i].used) {
        i++;
    }
    beside.out[i].used = true;
    beside.out[i].ok = !d->silent;
    beside.out[i].tag = tag;
    beside.out[i].at = zr_clock + 60;
    sim_carry(d, &(zb_aps_out_t){.to = ZB_TO_NODE, .dst = d->node, .profile = profile, .cluster = cluster, .src_ep = 1, .dst_ep = ep, .data = data, .len = len});
}

static void beside_heard(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    if (beside.near[d - sim] && !beside.off) {
        zr_heard(d->ieee, d->node, profile, cluster, ep, data, len);
    }
}

static void beside_tick(void)
{
    const sim_t *r = NULL;
    for (int i = 0; i < n_sim; i++) {
        r = sim[i].zr.host ? &sim[i] : r;
    }
    if (!r || !beside.fd) {
        return;
    }
    memcpy(zr.ieee, r->ieee, 8);
    memcpy(zr.key, r->zr.key, 16);
    zr.has_key = r->zr.len == 16;
    zr.off = !r->zr.version;
    zr.online = true;
    zr_clock = ncp.clock;
    uint8_t b[600];
    struct sockaddr_in a;
    socklen_t size = sizeof(a);
    ssize_t n;
    while ((n = recvfrom(beside.fd, b, sizeof(b), MSG_DONTWAIT, (struct sockaddr *)&a, &size)) > 0) {
        if (!beside.off) {
            zr_packet(b, (size_t)n, ntohl(a.sin_addr.s_addr), ntohs(a.sin_port));
        }
    }
    for (int i = 0; i < 8; i++) {
        if (beside.out[i].used && (int32_t)(zr_clock - beside.out[i].at) >= 0) {
            beside.out[i].used = false;
            zr_sent(beside.out[i].tag, beside.out[i].ok);
        }
    }
    if (!beside.off) {
        zr_loop();
    }
}

// ---- In another network, as a repeater ---------------------------------------------------

static void (*to_devices)(const zb_aps_out_t *m);
static char wrote[3000];        // what it sent since the last question: <node>:<cluster>:<ep>:<frame>

// Who hears whom there, both ways; the last one is asleep at the third's. What is
// near the repeater besides hears the first.
static const struct {
    uint16_t a, b;
    uint8_t lqi;
} THERE[] = {{0x0000, 0xB222, 180}, {0x0000, 0xC301, 60}, {0xB222, 0xC301, 150}, {0xC301, 0xC302, 90}, {0xC301, 0xD401, 110}};
#define MUTE 0xC302

static void tells(const zb_aps_out_t *m)
{
    uint8_t b[64] = {m->data[0], 0};
    zb_wr_t w = zb_wr(b, sizeof(b));
    w.len = 2;
    if (m->cluster == 0x0032) {
        zb_wn(&w, (const uint8_t *)"\x01\x00\x01\x00\x00\x00", 6);
        zb_w16(&w, m->dst == 0xB222 ? 0x0000 : 0xB222);
    } else {
        uint16_t to[8];
        uint8_t lqi[8], n = 0;
        for (int i = 0; i < N(THERE); i++) {
            if (THERE[i].a == m->dst || (THERE[i].b == m->dst && THERE[i].a != m->dst)) {
                to[n] = THERE[i].a == m->dst ? THERE[i].b : THERE[i].a;
                lqi[n++] = THERE[i].lqi;
            }
        }
        if (!n) {
            to[n] = 0xB222;
            lqi[n++] = 100;
        }
        const uint8_t give = n - m->data[1] > 2 ? 2 : (uint8_t)(n - m->data[1]); // two to an answer
        zb_w8(&w, n);
        zb_w8(&w, m->data[1]);
        zb_w8(&w, give);
        for (uint8_t i = m->data[1]; i < m->data[1] + give; i++) {
            zb_wfill(&w, 0xAA, 16);
            zb_w16(&w, to[i]);
            zb_w8(&w, !to[i] ? 0x24 : to[i] == 0xD401 ? 0x12 : 0x25);
            zb_w8(&w, 2);
            zb_w8(&w, 1);
            zb_w8(&w, lqi[i]);
        }
    }
    ncp_incoming(60, m->dst, 0, m->cluster | 0x8000, 0, 0, 0, 170, b, w.len);
}

static void note(const zb_aps_out_t *m)
{
    const bool who = ncp.node_type == 2 && !m->profile && m->len == 2 && (m->cluster == 0x0031 || m->cluster == 0x0032);
    if (ncp.node_type == 2) {
        size_t k = strlen(wrote);
        if (k + 2 * m->len + 20 < sizeof(wrote)) {
            k += (size_t)snprintf(wrote + k, 20, "%s%04X:%04X:%u:", k ? " " : "", m->dst, m->cluster, m->dst_ep);
            for (int i = 0; i < m->len; i++) {
                k += (size_t)snprintf(wrote + k, 3, "%02X", m->data[i]);
            }
        }
        if (!m->profile && m->cluster == 0x0002 && m->len == 3) { // who it is
            const uint8_t a[] = {m->data[0], 0, m->data[1], m->data[2], 0x01, 0x40, 0x8E};
            ncp_incoming(20, m->dst, 0, 0x8002, 0, 0, 0, 170, a, sizeof(a));
        }
    }
    if (!who) {
        to_devices(m);
    } else if (m->dst != MUTE) {
        tells(m); // for the bridge's own devices as well, which are in that network here
    }
}

// The key of the network the devices were paired in: no other hears them.
static uint8_t home_key[16];
static bool quiet;

static void command(char *line, char *out, size_t max)
{
    static uint8_t seq;
    char *arg[8] = {0};
    int n = 0;
    for (char *p = strtok(line, " \r\n"); p && n < 8; p = strtok(NULL, " \r\n")) {
        arg[n++] = p;
    }
    snprintf(out, max, "ok\n");
    if (!n) {
        return;
    }
    if (!strcmp(arg[0], "list")) {
        size_t k = 0;
        for (int i = 0; i < n_sim; i++) {
            k += (size_t)snprintf(out + k, max - k, "%04X ", sim[i].node);
            for (int b = 7; b >= 0; b--) {
                k += (size_t)snprintf(out + k, max - k, "%02X", sim[i].ieee[b]);
            }
            k += (size_t)snprintf(out + k, max - k, " %s\n", sim[i].model);
        }
        return;
    }
    if (!strcmp(arg[0], "quiet") && n > 1) {
        quiet = atoi(arg[1]) != 0;
        return;
    }
    if (!strcmp(arg[0], "join") && n > 1 && !strcmp(arg[1], "all")) {
        memcpy(home_key, ncp.net.key, 16);
        for (int i = 0; i < n_sim; i++) {
            sim_join(&sim[i]);
        }
        return;
    }
    if (!strcmp(arg[0], "boot")) {
        boot_enter();
        boot.refuse = n > 1;
        return;
    }
    if (!strcmp(arg[0], "asked") && n > 1) { // so many questions about settings since the last time
        sim_t *d = by_node(arg[1]);
        snprintf(out, max, "%d\n", d ? d->asked_own : -1);
        if (d) {
            d->asked_own = 0;
        }
        return;
    }
    if (!strcmp(arg[0], "own") && n > 1) {
        const sim_t *d = by_node(arg[1]);
        size_t k = 0;
        for (int i = 0; d && i < 8 && d->own[i].attr; i++) {
            k += (size_t)snprintf(out + k, max - k, "%04X=%d ", d->own[i].attr, d->own[i].value);
        }
        snprintf(out + k, max - k, "\n");
        return;
    }
    if (!strcmp(arg[0], "fw") && n > 1) {
        const sim_t *d = by_node(arg[1]);
        snprintf(out, max, "%u %u %u %d\n", d ? (unsigned)d->fw.version : 0, d ? (unsigned)d->fw.at : 0, d ? (unsigned)d->fw.sum : 0, d ? d->fw.aborted : 0);
        return;
    }
    if (!strcmp(arg[0], "permit")) {
        snprintf(out, max, "%d\n", ncp.permit);
        return;
    }
    if (!strcmp(arg[0], "air") && n > 4) {
        ncp_air_t *a = &ncp.air[atoi(arg[1]) & 3];
        a->net.pan = (uint16_t)strtoul(arg[2], NULL, 16);
        a->net.channel = (uint8_t)atoi(arg[3]);
        a->net.tx_power = 20;
        memset(a->net.ext_pan, a->net.pan & 0xFF, 8);
        memset(a->net.key, 0xEE, ZB_KEY_LEN); // to be recognised, should it turn up anywhere
        memset(a->net.tc_key, 0xEE, ZB_KEY_LEN);
        a->open = !strcmp(arg[4], "open");
        a->lqi = 170;
        return;
    }
    if (!strcmp(arg[0], "way") && n > 2) {
        ncp.neighbors[0] = ncp.way_home = (uint16_t)strtoul(arg[1], NULL, 16);
        ncp.neighbor_lqi[0] = (uint8_t)atoi(arg[2]);
        ncp.route_to = 0xD333;
        return;
    }
    if (!strcmp(arg[0], "say") && n > 4) { // <node> <cluster> <its endpoint> <frame>: somebody there to the bridge
        uint8_t m[100], len = 0;
        for (unsigned x; len < sizeof(m) && sscanf(arg[4] + 2 * len, "%2x", &x) == 1; len++) {
            m[len] = (uint8_t)x;
        }
        ncp_incoming(5, (uint16_t)strtoul(arg[1], NULL, 16), 0x0104, (uint16_t)strtoul(arg[2], NULL, 16), (uint8_t)atoi(arg[3]), 1, 0, 170, m, len);
        return;
    }
    if (!strcmp(arg[0], "wrote")) {
        snprintf(out, max, "%s\n", wrote);
        *wrote = 0;
        return;
    }
    if (!strcmp(arg[0], "stay") && n > 1) {
        ncp.leave_fails = atoi(arg[1]);
        return;
    }
    if (!strcmp(arg[0], "half")) { // what it is asked about its network it answers in part
        ncp.half = n > 1;
        return;
    }
    if (!strcmp(arg[0], "mesh") && n > 2) {
        snprintf(out, max, "%d\n", ncp.crowded);
        ncp.narrow = atoi(arg[1]);
        ncp.air_ms = (uint32_t)atoi(arg[2]);
        ncp.crowded = 0;
        return;
    }
    if (!strcmp(arg[0], "kick")) {
        ncp_removed(0);
        return;
    }
    if (!strcmp(arg[0], "net")) {
        snprintf(out, max, "{\"joined\":%d,\"type\":%d,\"pan\":%d,\"key\":\"%02X%02X\",\"counter\":%u,\"bits\":%d,"
                 "\"forms\":%d,\"joins\":%d,\"leaves\":%d,\"exports\":%d,\"bad\":%d}\n",
                 ncp.joined, ncp.node_type, ncp.net.pan, ncp.net.key[0], ncp.net.key[15], (unsigned)ncp.net.frame_counter,
                 ncp.security_bits, ncp.forms, ncp.joins, ncp.leaves, ncp.exports, ncp.bad_commands);
        return;
    }
    if (!strcmp(arg[0], "installed")) {
        snprintf(out, max, "%d\n", boot.ended);
        return;
    }
    if (!strcmp(arg[0], "booted")) {
        snprintf(out, max, "%d %d\n", boot.blocks, !boot.on);
        return;
    }
    sim_t *d = by_node(arg[1]);
    if (!strcmp(arg[0], "tuya") && arg[3] && !d) {
        // One more, with data points: tuya <node> <maker> <number:type:value,…>
        static const uint16_t in[] = {0x0000, 0x0004, 0x0005, 0xEF00};
        d = add_sim((uint16_t)strtoul(arg[1], NULL, 16), true, strdup(arg[2]), "TS0601");
        add_ep(d, 1, in, N(in), OTA_OUT, N(OTA_OUT));
        const uint8_t ieee[8] = {(uint8_t)d->node, (uint8_t)(d->node >> 8), 0x5A, 0xA5, 0x00, 0xC0, 0xDE, 0xFA};
        memcpy(d->ieee, ieee, 8);
        const char *p = arg[3];
        for (int i = 0, used = 0; i < 10 && *p; i++, p += used) {
            unsigned dp, type, value;
            if (sscanf(p, "%u:%u:%u%n", &dp, &type, &value, &used) != 3) {
                break;
            }
            d->points[i].dp = (uint8_t)dp;
            d->points[i].type = (uint8_t)type;
            d->points[i].value = value;
            used += p[used] == ',';
        }
        sim_join(d);
        return;
    }
    if (!strcmp(arg[0], "router") && n > 6 && !d) {
        static const uint16_t in[] = {0x0000, 0xFCA0};
        d = add_sim((uint16_t)strtoul(arg[1], NULL, 16), true, "ZigRouter", "ZBBridge");
        add_ep(d, 1, in, N(in), NULL, 0);
        const uint8_t ieee[8] = {(uint8_t)d->node, (uint8_t)(d->node >> 8), 0x5A, 0xA5, 0x00, 0xC0, 0xDE, 0xFA};
        memcpy(d->ieee, ieee, 8);
        d->zr.host = strdup(arg[2]);
        for (int i = 3; i < 7; i++) {
            d->zr.ip = d->zr.ip << 8 | (uint8_t)atoi(arg[i]);
        }
        d->zr.version = 1;
        beside.fd = socket(AF_INET, SOCK_DGRAM, 0);
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(64672)};
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (bind(beside.fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
            snprintf(out, max, "the port is taken\n");
        }
        sim_beside = beside_heard;
        sim_join(d);
        return;
    }
    if (!strcmp(arg[0], "zr") && d && n > 3) {
        *(arg[2][0] == 'v' ? &d->zr.version : &d->zr.refuses) = (uint8_t)strtoul(arg[3], NULL, 0);
        return;
    }
    if (!strcmp(arg[0], "handed") && d) {
        size_t k = (size_t)snprintf(out, max, "%d ", d->zr.handed);
        for (int i = 0; i < d->zr.len && i < 16; i++) {
            k += (size_t)snprintf(out + k, max - k, "%02X", d->zr.key[i]);
        }
        snprintf(out + k, max - k, "\n");
        return;
    }
    if (!strcmp(arg[0], "restart") && d && d->zr.host) {
        zr_restart();
        return;
    }
    if (!strcmp(arg[0], "wifi") && d && d->zr.host && n > 2) {
        beside.off = !atoi(arg[2]);
        return;
    }
    if (!strcmp(arg[0], "door") && d && n > 2) {
        d->closed = atoi(arg[2]) != 0;
        return;
    }
    if (!strcmp(arg[0], "near") && d && n > 2) {
        beside.near[d - sim] = atoi(arg[2]) != 0;
        return;
    }
    if (!strcmp(arg[0], "tied") && d) {
        snprintf(out, max, "%d\n", d->n_tied);
        return;
    }
    if (!strcmp(arg[0], "carried")) {
        snprintf(out, max, "%d %d %d %s\n", zr.hellos, zr.pings, zr.sessions, beside.did);
        beside.did[0] = 0;
        return;
    }
    if (!strcmp(arg[0], "points") && d) {
        size_t k = 0;
        for (int i = 0; i < 10 && d->points[i].dp; i++) {
            k += (size_t)snprintf(out + k, max - k, "%s%d=%u", i ? " " : "", d->points[i].dp, (unsigned)d->points[i].value);
        }
        snprintf(out + k, max - k, "\n");
        return;
    }
    if (!strcmp(arg[0], "point") && d && arg[3]) {
        // point <node> <number> <value>: somebody turns it by hand
        for (int i = 0; i < 10 && d->points[i].dp; i++) {
            if (d->points[i].dp == atoi(arg[2])) {
                d->points[i].value = (uint32_t)strtoul(arg[3], NULL, 0);
                sim_points(d, i, false);
            }
        }
        return;
    }
    if (!strcmp(arg[0], "pad") && arg[1] && !d) {
        static const uint16_t in[] = {0x0001, 0x0003, 0x0004, 0x1000, 0xE001, 0x0000}, out[] = {0x0005, 0x0006, 0x0008, 0x0300};
        d = add_sim((uint16_t)strtoul(arg[1], NULL, 16), false, "_TZ3000_jhqcsfp3", "TS1002");
        add_ep(d, 1, in, N(in), out, N(out));
        const uint8_t ieee[8] = {(uint8_t)d->node, (uint8_t)(d->node >> 8), 0x5A, 0xA5, 0x00, 0xC0, 0xDE, 0xFA};
        memcpy(d->ieee, ieee, 8);
        d->battery = 200;
        sim_join(d);
        return;
    }
    int ep = arg[2] ? atoi(arg[2]) : 1;
    char hex[32];
    if (!d) {
        snprintf(out, max, "no such device\n");
    } else if (!strcmp(arg[0], "join")) {
        sim_join(d);
    } else if (!strcmp(arg[0], "flip") && ep >= 1 && ep <= d->n_ep) {
        sim_press(d, ep - 1, !d->ep[ep - 1].power);
    } else if (!strcmp(arg[0], "fed") && arg[3]) {
        sim_t *key = by_node(arg[2]);
        d->fed_node = key ? key->node : 0;
        d->fed_ep = (uint8_t)atoi(arg[3]);
        d->wakes = (uint16_t)(arg[4] ? atoi(arg[4]) : 1000);
        d->silent = key && !key->ep[d->fed_ep - 1].power;
    } else if (!strcmp(arg[0], "press") && arg[3]) {
        snprintf(hex, sizeof(hex), "01%02XFD%02X", ++seq, !strcmp(arg[3], "hold") ? 2 : !strcmp(arg[3], "double"));
        say(d, (uint8_t)ep, 0x0006, 0, hex);
    } else if (!strcmp(arg[0], "scene")) {
        snprintf(hex, sizeof(hex), "01%02XFD0000%02X", ++seq, ep);
        say(d, 1, 0x0006, 0, hex);
    } else if (!strcmp(arg[0], "turn")) {
        snprintf(hex, sizeof(hex), "01%02X02%02X%02X0100", ++seq, ep < 0, 12 * abs(ep));
        say(d, 1, 0x0008, 0, hex);
    } else if (!strcmp(arg[0], "set") && arg[3]) {
        set(d, arg[2], strtol(arg[3], NULL, 0));
    } else if (!strcmp(arg[0], "mute")) {
        d->silent = ep != 0;
        ncp.off = ep ? d->node : 0;
    } else if (!strcmp(arg[0], "deaf")) {
        d->deaf = ep != 0;
    } else if (!strcmp(arg[0], "group") && arg[3] && ep >= 1 && ep <= d->n_ep) {
        for (int i = 0; i < 6; i++) {
            if (!d->ep[ep - 1].groups[i]) {
                d->ep[ep - 1].groups[i] = (uint16_t)atoi(arg[3]);
                break;
            }
        }
    } else if (!strcmp(arg[0], "groups")) {
        size_t k = 0;
        for (int i = 0; i < d->n_ep; i++) {
            k += (size_t)snprintf(out + k, max - k, "%s%d:", i ? " " : "", d->ep[i].id);
            for (int g = 0; g < 6; g++) {
                k += d->ep[i].groups[g] ? (size_t)snprintf(out + k, max - k, "%u,", d->ep[i].groups[g]) : 0;
            }
        }
        snprintf(out + k, max - k, "\n");
    } else if (!strcmp(arg[0], "obeyed")) { // how many commands it got, how bright and warm it is
        snprintf(out, max, "%d %d %d\n", d->commands, d->ep[0].level, d->ep[0].ct);
    } else if (!strcmp(arg[0], "state")) {
        size_t k = 0;
        for (int i = 0; i < d->n_ep; i++) {
            k += (size_t)snprintf(out + k, max - k, "%d:%d:%d:%d%s", d->ep[i].id, d->ep[i].power, d->ep[i].level,
                                  d->ep[i].ct, i < d->n_ep - 1 ? " " : "\n");
        }
    } else {
        snprintf(out, max, "what?\n");
    }
}

// Sensors have something to say now and then.
static void live(uint32_t now)
{
    static uint32_t next;
    static int turn;
    if (quiet || !ncp.joined || memcmp(home_key, ncp.net.key, 16) || (int32_t)(now - next) < 0) {
        return;
    }
    next = now + 9000;
    turn++;
    for (int i = 0; i < N(HOME); i++) {
        sim_t *d = &sim[i];
        if (HOME[i].kind == CLIMATE && (turn + i) % 3 == 0) {
            set(d, "temperature", d->temperature + (turn * 7 + i) % 9 - 4);
        } else if (HOME[i].kind == PLUG && turn % 2) {
            set(d, "watts", 380 + (turn * 53) % 120);
        }
    }
}

static uint32_t real_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static int dial(int port)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool without_power(uint16_t node)
{
    for (int i = 0; i < n_sim; i++) {
        if (sim[i].node == node) {
            return sim[i].silent || sim[i].closed;
        }
    }
    return false;
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: fake_home <radio port> <control port>\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    ncp_new();
    const char *tested = getenv("FAKE_HOME_TESTED"); // frames sent in a network with a key everybody knows
    if (tested) {
        static const uint8_t KEY[16] = {1, 3, 5, 7, 9, 11, 13, 15, 0, 2, 4, 6, 8, 10, 12, 13};
        ncp.joined = true;
        ncp.node_type = 1;
        ncp.net = (zb_network_t){.pan = 0x5A17, .channel = 15, .frame_counter = (uint32_t)atoi(tested)};
        memcpy(ncp.net.key, KEY, sizeof(KEY));
        memset(ncp.net.ext_pan, 0xDD, 8);
        memset(ncp.net.tc_key, 0x21, 16);
        ncp.half = getenv("FAKE_HOME_HALF"); // and it tells only half of it at first
    }
    ncp.away = without_power;
    for (int i = 0; i < (argc > 3 ? atoi(argv[3]) : 1) && n_sim + N(HOME) <= SIM_MAX; i++) {
        build(i);
    }
    to_devices = ncp.on_send;
    ncp.on_send = note;
    const zb_port_t *port = ncp_port();

    int listener = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(argv[2]))};
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (bind(listener, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(listener, 64) != 0) {
        perror("control port");
        return 1;
    }
    int radio = -1;
    uint32_t start = real_ms(), base = ncp.clock, retry = start;
    for (;;) {
        if (radio < 0 && (int32_t)(real_ms() - retry) >= 0) {
            radio = dial(atoi(argv[1]));
            retry = real_ms() + 300;
            if (radio >= 0) {
                port->reset(NULL, false);
            }
        }
        fd_set r;
        FD_ZERO(&r);
        FD_SET(listener, &r);
        if (radio >= 0) {
            FD_SET(radio, &r);
        }
        struct timeval t = {.tv_usec = 3000};
        select((radio > listener ? radio : listener) + 1, &r, NULL, NULL, &t);
        const uint32_t was = ncp.clock;
        ncp.clock = base + (real_ms() - start);
        if (boot.on) {
            boot_tick(ncp.clock - was);
        }
        uint8_t b[512];
        if (radio >= 0 && FD_ISSET(radio, &r)) {
            ssize_t n = read(radio, b, sizeof(b));
            if (n <= 0) {
                close(radio);
                radio = -1;
            } else {
                size_t at = 0;
                // The bridge's first byte after a reset is 0x1A. A reset
                // would start the firmware, if there is one.
                while (boot.on && at < (size_t)n) {
                    if (!boot.running && !boot.broken && !boot.install && b[at] == 0x1A) {
                        boot.on = false;
                        port->reset(NULL, false);
                    } else {
                        boot_feed(b + at++, 1);
                    }
                }
                port->write(NULL, b + at, (size_t)n - at);
            }
        }
        size_t n;
        while ((n = boot.on ? boot_take(b, sizeof(b)) : port->read(NULL, b, sizeof(b), 0)) > 0) {
            if (radio >= 0 && write(radio, b, n) != (ssize_t)n) {
                close(radio);
                radio = -1;
            }
        }
        if (FD_ISSET(listener, &r)) {
            int c = accept(listener, NULL, NULL);
            char line[200], out[8192];
            struct timeval wait = {.tv_sec = 1};
            setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
            ssize_t k = read(c, line, sizeof(line) - 1);
            if (k > 0) {
                line[k] = 0;
                command(line, out, sizeof(out));
                if (write(c, out, strlen(out)) < 0) {
                    perror("answer");
                }
            }
            close(c);
        }
        sim_tick();
        beside_tick();
        live(ncp.clock);
    }
}
