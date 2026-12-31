// SPDX-License-Identifier: GPL-3.0-or-later
//
// All of the way over Wi-Fi together: the queue (zb_net.c), the links to ZigRouters
// (nb_relay.c), a network that loses things, a ZigRouter (fake_zr.c), and a lamp that
// Zigbee reaches only now and then. No command is done twice, whichever way it went,
// and none long after it was given.

#include <stdlib.h>

#include "check.h"
#include "../../components/nb_bridge/src/nb_relay.c"
#include "fake_zr.h"
#include "sim.h"
#include "zb_cmnd.h"
#include "zb_net_i.h"

#define clock_ms ncp.clock

static int locked;
static bool connected = true;

#include "fake_lan.h"

// ---- The bridge around it --------------------------------------------------------------

uint32_t bridge_ms(void) { return clock_ms; }
void bridge_lock(void) { CHECK(!locked++); }
void bridge_unlock(void) { CHECK(!--locked); }
void bridge_shown(zb_dev_t *d) { (void)d; }
void bridge_touch(zb_dev_t *d) { (void)d; }
bool nb_net_connected(void) { return connected; }
bool bridge_get_hex(const cJSON *o, const char *key, uint8_t *p, size_t n) { (void)o; (void)key; (void)p; (void)n; return false; }
char *nb_fs_read(const char *name, size_t max, size_t *len) { (void)name; (void)max; (void)len; return NULL; }
esp_err_t nb_fs_write(const char *name, const void *data, size_t len) { (void)name; (void)data; (void)len; return ESP_OK; }

static void h_lock(void *c) { (void)c; bridge_lock(); }
static void h_unlock(void *c) { (void)c; bridge_unlock(); }
static int64_t h_utc(void *c) { (void)c; return 1800000000; }
static int32_t h_zone(void *c) { (void)c; return 0; }
static void h_event(void *c, zb_event_t ev, zb_dev_t *d) { (void)c; (void)ev; (void)d; }
static void h_message(void *c, zb_dev_t *d, uint8_t ep, const char *json) { (void)c; (void)d; (void)ep; (void)json; }
static void h_values(void *c, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *v, bool command)
{
    (void)c; (void)d; (void)ep; (void)group; (void)v; (void)command;
}

static const zb_host_t HOST = {.lock = h_lock, .unlock = h_unlock, .utc = h_utc, .utc_offset = h_zone, .values = h_values,
                               .message = h_message, .event = h_event, .relayed = relays_there, .relay = relays_send, .router = relays_told};

// ---- The air around the ZigRouter ----------------------------------------------------------

static sim_t *lamp, *router;
static bool near = true;
static struct {
    bool used, ok;
    uint8_t tag;
    uint32_t at;
} out[8];

bool zr_near(const uint8_t dev[8]) { return near && !memcmp(dev, lamp->ieee, 8); }

void zr_air(const uint8_t dev[8], uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len, uint8_t tag)
{
    (void)dev;
    int i = 0;
    while (out[i].used) {
        CHECK(++i < 8);
    }
    out[i].used = true;
    out[i].ok = !lamp->silent && rand() % 20;
    out[i].tag = tag;
    out[i].at = clock_ms + 20 + (uint32_t)rand() % 200;
    sim_carry(lamp, &(zb_aps_out_t){.to = ZB_TO_NODE, .dst = lamp->node, .profile = profile, .cluster = cluster, .src_ep = 1, .dst_ep = ep, .data = data, .len = len});
}

static void beside(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    if (d == lamp && near && !lan.back_ms) {
        zr_heard(d->ieee, d->node, profile, cluster, ep, data, len);
    }
}

static bool out_of_reach(uint16_t node) { return node == lamp->node && lamp->closed; }

// ---- What the lamp got ---------------------------------------------------------------------

static struct {
    uint32_t at, done_at;
    uint8_t times[2];           // by Zigbee, by the ZigRouter
} step_[60000];
static struct {
    uint32_t at[2];             // when it was last told off, on
    uint32_t late;              // the longest after that
} power;

static void got(sim_t *d, const zb_aps_out_t *m, bool carried)
{
    if (d != lamp) {
        return;
    }
    if (m->cluster == 0x0008 && m->len == 6 && m->data[2] == 0x06) {
        const uint16_t k = (uint16_t)(m->data[4] | m->data[5] << 8);
        step_[k].times[carried]++;
        step_[k].done_at = clock_ms;
    }
    if (m->cluster == 0x0006 && m->len == 3 && m->data[2] < 2) {
        const uint32_t late = clock_ms - power.at[m->data[2]];
        power.late = late > power.late ? late : power.late;
    }
}

static void run(uint32_t ms)
{
    for (const uint32_t t = clock_ms; clock_ms - t < ms;) {
        const uint32_t before = clock_ms;
        zb_net_poll(20);
        if (clock_ms == before) {
            clock_ms++;
        }
        zr_clock = clock_ms;
        if (router) { // its key comes over Zigbee
            zr.has_key = router->zr.len == 16;
            memcpy(zr.key, router->zr.key, 16);
        }
        lan_tick();
        for (int i = 0; i < 8; i++) {
            if (out[i].used && (int32_t)(clock_ms - out[i].at) >= 0) {
                out[i].used = false;
                zr_sent(out[i].tag, out[i].ok);
            }
        }
        if (lan.there) {
            zr_loop();
        }
        bridge_lock();
        relays_tick();
        bridge_unlock();
        if (relays_due()) {
            relays_save();
        }
        relays_poll();
    }
}

static zb_dev_t *join(sim_t *d)
{
    zb_net_permit(60);
    run(200);
    sim_join(d);
    run(8000);
    return zb_net_by_ieee(d->ieee);
}

static void restart(void)
{
    zr_restart();
    memset(out, 0, sizeof(out));
    lan.there = false;
    lan.back_ms = clock_ms + 500 + (uint32_t)rand() % 4000;
}

static int is_on(zb_dev_t *z)
{
    const cJSON *v = zb_dev_value(z, 1, "Power");
    return v ? v->valueint : -1;
}

int main(int argc, char **argv)
{
    srand(argc > 1 ? (unsigned)atoi(argv[1]) : 1);
    const int rounds = argc > 2 ? atoi(argv[2]) : 1500;
    ncp_new();
    sim_clear();
    zb_net_start(&zb_radio_ezsp, ncp_port(), &HOST);
    run(3000);
    zb_net_form_new();
    run(5000);
    static const uint16_t IN[] = {0x0000, 0x0004, 0x0006, 0x0008, 0x0300}, ZR_IN[] = {0x0000, 0xFCA0};
    lamp = add_sim(0x4004, true, "_TZ3000_madeup20", "TS0502B");
    add_ep(lamp, 1, IN, 5, NULL, 0);
    lamp->tells = true;
    router = add_sim(0x4005, true, "ZigRouter", "ZBBridge");
    add_ep(router, 1, ZR_IN, 2, NULL, 0);
    router->zr.host = "ZigRouter-5";
    router->zr.ip = lan.ip = ROUTER;
    router->zr.version = 1;
    memcpy(zr.ieee, router->ieee, 8);
    zr.online = lan.there = true;
    sim_beside = beside;
    sim_got = got;
    zb_dev_t *z = join(lamp), *r = join(router);
    CHECK(z && z->ready && r && r->ready);
    char by[60], id[17];
    zb_ieee_text(id, r->ieee);
    snprintf(by, sizeof(by), "{\"by\":\"%s\"}", id);
    cJSON *o = cJSON_Parse(by);
    bridge_lock();
    CHECK(!relays_check(z, o));
    relays_set(z, o);
    bridge_unlock();
    cJSON_Delete(o);
    run(20000);
    bridge_lock();
    CHECK(relays_there(NULL, z->way->by) && z->tie && z->tie->done && lamp->n_tied == 3);
    bridge_unlock();
    ncp.away = out_of_reach;

    const zb_target_t t = {.dev = z, .ep = 1};
    int twice = 0, both = 0, done = 0, late = 0, wrong = 0, carried = 0, later = 0, restarts = 0, gone = 0;
    uint16_t steps = 0;
    for (int round = 0; round < rounds && steps < 59000; round++) {
        lamp->closed = rand() % 3 != 0;
        lan.lose = rand() % 3 ? 0 : rand() % 40;
        lan.twice = rand() % 3 ? 0 : rand() % 40;
        lan.slow = (uint32_t)(rand() % 3 ? 5 : 500);
        lan.garble = rand() % 5 ? 0 : 10;
        const int n = 1 + rand() % 8;
        for (int i = 0; i < n; i++) {
            lamp->closed ^= rand() % 6 == 0;
            near ^= rand() % (near ? 12 : 3) == 0;
            if (rand() % 10 == 0 && !lan.back_ms) {
                restart();
                restarts++;
            }
            if (rand() % 12 == 0 && !lan.back_ms) {
                lan.there = false; // its Wi-Fi is gone for a while
                lan.back_ms = clock_ms + (uint32_t)rand() % 20000;
                gone++;
            }
            const int what = rand() % 6;
            bridge_lock();
            if (what < 4) { // each a step of its own size
                const uint16_t k = ++steps;
                step_[k].at = clock_ms;
                CHECK(zn_zcl(Q_USER, z, 1, 0x0008, true, 0x06, (uint8_t[]){0, (uint8_t)k, (uint8_t)(k >> 8)}, 3));
            }
            bridge_unlock();
            if (what == 4) {
                const uint32_t on = (uint32_t)rand() % 2;
                power.at[on] = clock_ms;
                power.at[!on] = power.at[!on] ? power.at[!on] : clock_ms;
                CHECK(!zb_net_command(&t, "Power", (const uint32_t[3]){on}, 1));
            }
            run((uint32_t)(rand() % 3000));
        }
        // What was given up stays so when everything is there again.
        run(16000);
        const uint8_t was = lamp->ep[0].power;
        const int before = lamp->commands;
        lan.lose = lan.twice = lan.garble = 0;
        lan.slow = 5;
        near = true;
        const bool closed = lamp->closed = rand() % 2;
        run(4000);
        later += lamp->commands != before || lamp->ep[0].power != was;
        // It ends as it was told last, by whichever way there is.
        for (int i = 0; i < 700 && closed; i++) {
            bridge_lock();
            const bool there = relays_there(NULL, z->way->by);
            bridge_unlock();
            if (there) {
                break;
            }
            run(1000);
        }
        for (uint32_t k = 0; k < 2; k++) {
            const uint32_t on = k ^ (uint32_t)(round & 1);
            power.at[on] = clock_ms;
            CHECK(!zb_net_command(&t, "Power", (const uint32_t[3]){on}, 1));
            run(k ? 9000 : (uint32_t)rand() % 700);
            if (k && (lamp->ep[0].power != on || is_on(z) != (int)on)) {
                wrong++;
            }
        }
    }
    for (int i = 1; i <= steps; i++) {
        const int a = step_[i].times[0], b = step_[i].times[1];
        twice += a > 1 || b > 1;
        both += a && b;
        done += a + b == 1;
        carried += b;
        late += a + b && step_[i].done_at - step_[i].at > 11000;
    }
    printf("  %d steps: %d done, %d of them by the ZigRouter, %d twice, %d both ways, %d late; %d restarts, %d times gone; "
           "%d times something was done later, on or off after %u ms at the most, %d ended wrong\n",
           steps, done, carried, twice, both, late, restarts, gone, later, (unsigned)power.late, wrong);
    CHECK(!twice && !both && !late && !later && done > steps / 2 && carried > steps / 10 && power.late < 12000);
    CHECK(!wrong);
    zb_net_stop();
    while (s.n) {
        cJSON_free(s.relay[--s.n]);
    }
    cJSON_free(s.job);
    cJSON_free(s.packet);
    return report("test_ways");
}
