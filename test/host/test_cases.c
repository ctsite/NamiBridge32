// SPDX-License-Identifier: GPL-3.0-or-later
//
// The way over Wi-Fi where it once went wrong, one case at a time: the queue, the
// links and the bindings as they are, up to three ZigRouters, a lamp behind a
// door, and a network that loses exactly what a case says. test_ways.c does the
// same at random.
//
// Each case is a process of its own, so that it begins with a new bridge. With
// its name as an argument one runs alone.

#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"
#include "../../components/nb_bridge/src/nb_relay.c"
#include "fake_zr.h"
#include "sim.h"
#include "zb_cmnd.h"
#include "zb_net_i.h"
#include "zb_twins.h"

#ifdef ONE_ROUTER // carry.c, or ZigRouter's own code, which are there once only
#define ROUTERS 1
#define zr_swap(i) ((void)(i))
#else
#define ROUTERS 3
#endif
#define BRIDGE 0x0A000001
#define ROUTER 0x0A000005 // the first
#define clock_ms ncp.clock

// ---- The bridge around it ------------------------------------------------------------------

static int locked;
static bool connected = true;
static char *file;
static int told_power, told_toggles; // what came of the lamp's own words

uint32_t bridge_ms(void) { return clock_ms; }
void bridge_lock(void) { CHECK(!locked++); }
void bridge_unlock(void) { CHECK(!--locked); }
void bridge_shown(zb_dev_t *d) { (void)d; }
void bridge_touch(zb_dev_t *d) { (void)d; }
bool nb_net_connected(void) { return connected; }
bool nb_net_knows(uint32_t addr) { return addr != 0; }  // all of them are on this network

bool bridge_get_hex(const cJSON *o, const char *key, uint8_t *p, size_t n)
{
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(o, key));
    for (size_t i = 0; v && i < n; i++) {
        unsigned x = 0;
        sscanf(v + 2 * i, "%2x", &x);
        p[i] = (uint8_t)x;
    }
    return v && strlen(v) == 2 * n;
}

char *nb_fs_read(const char *name, size_t max, size_t *len)
{
    (void)name, (void)max, (void)len;
    return file ? strdup(file) : NULL;
}

esp_err_t nb_fs_write(const char *name, const void *data, size_t len)
{
    (void)name;
    free(file);
    file = strndup(data, len);
    return ESP_OK;
}

static void h_lock(void *c) { (void)c; bridge_lock(); }
static void h_unlock(void *c) { (void)c; bridge_unlock(); }
static int64_t h_utc(void *c) { (void)c; return 1800000000; }
static int32_t h_zone(void *c) { (void)c; return 0; }
static void h_event(void *c, zb_event_t ev, zb_dev_t *d) { (void)c; (void)ev; (void)d; }
static void h_message(void *c, zb_dev_t *d, uint8_t ep, const char *json) { (void)c; (void)d; (void)ep; (void)json; }
static void h_values(void *c, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *v, bool command)
{
    (void)c; (void)d; (void)ep; (void)group;
    told_power += !command && cJSON_GetObjectItem(v, "Power");
    told_toggles += (command && cJSON_GetObjectItem(v, "Power")) || cJSON_GetObjectItem(v, "Click");
}

static const zb_host_t HOST = {.lock = h_lock, .unlock = h_unlock, .utc = h_utc, .utc_offset = h_zone, .values = h_values,
                               .message = h_message, .event = h_event, .relayed = relays_there, .relay = relays_send, .router = relays_told};

// ---- The network ------------------------------------------------------------------------------

static struct side {
    sim_t *sim;
    zb_dev_t *dev;
    bool there, far;            // on the network; the lamp isn't near it
    bool stands;                // its loop: what comes waits until it goes on
    bool deaf;                  // what comes is lost
    bool mute;                  // what it says is lost
} side[ROUTERS];

static struct {
    int lose_heard;             // so many of what is handed over next are lost
    uint32_t lose_counter;      // and this one, always
    bool copy;                  // the last "send" is kept, as by a network that delivers it twice
    uint8_t kept[IN_SIZE];
    size_t n_kept;
    int forge;                  // somebody without the key answers each hello with "no link", for this reason,
    uint32_t forge_ms;          // so much later
    int heards, got_its;
    uint16_t port;              // of the bridge
    bool open;
} lan = {.port = 4710};

static struct {
    bool used, down;
    int who;
    uint32_t at;
    uint16_t port;
    uint8_t p[IN_SIZE];
    size_t n;
} wire[200];
static int who;                 // the one whose code runs

static void put_at(uint32_t at_ms, int to, bool down, uint16_t port, const uint8_t *p, size_t n)
{
    int i = 0;
    while (i < 199 && wire[i].used) {
        i++;
    }
    CHECK(!wire[i].used);
    wire[i].used = true;
    wire[i].down = down;
    wire[i].who = to;
    wire[i].at = at_ms;
    wire[i].port = port;
    wire[i].n = n;
    memcpy(wire[i].p, p, n);
}

static void put(int to, bool down, uint16_t port, const uint8_t *p, size_t n)
{
    put_at(clock_ms + 1, to, down, port, p, n);
}

void zr_write(uint32_t ip, uint16_t port, const uint8_t *p, size_t n)
{
    CHECK(ip == BRIDGE);
    const uint32_t counter = p[12] | p[13] << 8 | p[14] << 16 | (uint32_t)p[15] << 24;
    const bool heard = p[3] == RELAY_HEARD_ONE;
    lan.heards += heard;
    if (!side[who].there || side[who].mute || (heard && lan.lose_heard && lan.lose_heard--) || (heard && counter == lan.lose_counter)) {
        return;
    }
    put(who, true, port, p, n);
}

int sim_socket(int family, int type, int protocol)
{
    (void)family, (void)type, (void)protocol;
    CHECK(!lan.open);
    lan.open = true;
    lan.port++;
    return 10;
}

int sim_close(int fd)
{
    (void)fd;
    lan.open = false;
    return 0;
}

ssize_t sim_sendto(int fd, const void *data, size_t n, int flags, const struct sockaddr *to, socklen_t len)
{
    (void)fd, (void)flags, (void)len;
    const uint8_t *p = data;
    const uint32_t i = ntohl(((const struct sockaddr_in *)(const void *)to)->sin_addr.s_addr) - ROUTER;
    if (!connected || i >= ROUTERS || !side[i].there || side[i].deaf) {
        return (ssize_t)n;
    }
    if (lan.forge && p[3] == RELAY_HELLO) {
        uint8_t f[25] = {'Z', 'R', 1, RELAY_NO_LINK};
        memcpy(f + 4, p + 16, 8);
        f[16] = (uint8_t)lan.forge;
        memcpy(f + 17, side[i].sim->ieee, 8);
        put_at(clock_ms + 1 + lan.forge_ms, (int)i, true, lan.port, f, sizeof(f));
    }
    lan.got_its += p[3] == RELAY_GOT_IT;
    if (lan.copy && p[3] == RELAY_SEND) {
        memcpy(lan.kept, p, lan.n_kept = n);
    }
    put((int)i, false, lan.port, p, n);
    return (ssize_t)n;
}

ssize_t sim_recvfrom(int fd, void *data, size_t size, int flags, struct sockaddr *from, socklen_t *len)
{
    (void)fd, (void)flags, (void)from, (void)len;
    for (int i = 0; i < 200; i++) {
        if (wire[i].used && wire[i].down && (int32_t)(clock_ms - wire[i].at) >= 0) {
            wire[i].used = false;
            if (wire[i].port == lan.port) {
                CHECK(wire[i].n <= size);
                memcpy(data, wire[i].p, wire[i].n);
                return (ssize_t)wire[i].n;
            }
        }
    }
    errno = EAGAIN;
    return -1;
}

// ---- The air ---------------------------------------------------------------------------------

static sim_t *lamp;
static zb_dev_t *z;
static bool no_answers;         // of the lamp to a question of the ZigRouter's
static struct {
    bool used;
    int who;
    uint8_t tag;
    uint32_t at;
} out[16];

bool zr_near(const uint8_t dev[8]) { return !side[who].far && !memcmp(dev, lamp->ieee, 8); }

void zr_air(const uint8_t dev[8], uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len, uint8_t tag)
{
    (void)dev;
    int i = 0;
    while (i < 15 && out[i].used) {
        i++;
    }
    out[i].used = true;
    out[i].who = who;
    out[i].tag = tag;
    out[i].at = clock_ms + 50;
    sim_carry(lamp, &(zb_aps_out_t){.to = ZB_TO_NODE, .dst = lamp->node, .profile = profile, .cluster = cluster, .src_ep = 1, .dst_ep = ep, .data = data, .len = len});
}

static void at(int i, void (*what)(int))
{
    const int was = who;
    zr_swap(who = i);
    what(i);
    zr_swap(who = was);
}

static struct {
    uint16_t profile, cluster;
    uint8_t ep, len;
    const uint8_t *data;
} says;

static void hears(int i)
{
    if (!side[i].far) {
        zr_heard(lamp->ieee, lamp->node, says.profile, says.cluster, says.ep, says.data, says.len);
    }
}

static void beside(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    if (d != lamp || (no_answers && profile && !(data[0] & 0x03) && data[2] == ZCL_READ_RSP)) {
        return;
    }
    says.profile = profile;
    says.cluster = cluster;
    says.ep = ep;
    says.data = data;
    says.len = len;
    for (int i = 0; i < ROUTERS && side[i].sim; i++) {
        if (sim_beside_to ? !memcmp(sim_beside_to, side[i].sim->ieee, 8) : i == who) {
            at(i, hears);
        }
    }
}

static bool out_of_reach(uint16_t node) { return node == lamp->node && lamp->closed; }

static int steps[2];            // the lamp got, by Zigbee and by a ZigRouter
static struct {
    uint32_t since, late;       // when it was last told to be on, and how long after that it got it
} on_;

static void got(sim_t *d, const zb_aps_out_t *m, bool carried)
{
    if (d == lamp && m->cluster == 0x0008 && m->len == 6 && m->data[2] == 0x06) {
        steps[carried]++;
    }
    if (d == lamp && m->cluster == 0x0006 && m->len == 3 && m->data[2] == 1) {
        on_.late = clock_ms - on_.since;
    }
}

// ---- The course of things -----------------------------------------------------------------------

static void turn(int i)
{
    zr.has_key = side[i].sim->zr.len == 16;
    memcpy(zr.key, side[i].sim->zr.key, 16);
    for (int k = 0; k < 200 && !side[i].stands; k++) {
        if (wire[k].used && !wire[k].down && wire[k].who == i && (int32_t)(clock_ms - wire[k].at) >= 0) {
            wire[k].used = false;
            if (side[i].there) {
                zr_packet(wire[k].p, wire[k].n, BRIDGE, wire[k].port);
            }
        }
    }
    for (int k = 0; k < 16 && !side[i].stands; k++) {
        if (out[k].used && out[k].who == i && (int32_t)(clock_ms - out[k].at) >= 0) {
            out[k].used = false;
            zr_sent(out[k].tag, true);
        }
    }
    if (side[i].there && !side[i].stands) {
        zr_loop();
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
        for (int i = 0; i < ROUTERS && side[i].sim; i++) {
            at(i, turn);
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
    zb_dev_t *is = zb_net_by_ieee(d->ieee);
    CHECK(is && is->ready);
    return is;
}

static void new_router(int i)
{
    static const char *const HOSTS[] = {"ZigRouter-5", "ZigRouter-6", "ZigRouter-7"};
    memcpy(zr.ieee, side[i].sim->ieee, 8);
    zr.online = true;
    side[i].sim->zr.host = HOSTS[i];
    side[i].there = true;
}

static void begins_anew(int i)
{
    (void)i;
    zr_restart();
}

// The one of that number, or none.
static void choose(int i)
{
    char text[60], id[17];
    if (i >= 0) {
        zb_ieee_text(id, side[i].sim->ieee);
    }
    snprintf(text, sizeof(text), i < 0 ? "null" : "{\"by\":\"%s\"}", id);
    cJSON *o = cJSON_Parse(text);
    bridge_lock();
    CHECK(!relays_check(z, o));
    relays_set(z, o);
    bridge_unlock();
    cJSON_Delete(o);
}

static bool there(void)
{
    bridge_lock();
    const bool is = z->way && relays_there(NULL, z->way->by);
    bridge_unlock();
    return is;
}

static bool there_within(uint32_t ms)
{
    for (const uint32_t t = clock_ms; clock_ms - t < ms && !there();) {
        run(20);
    }
    return there();
}

static int is_on(void)
{
    const cJSON *v = zb_dev_value(z, 1, "Power");
    return v ? v->valueint : -1;
}

static void power(uint32_t on)
{
    const zb_target_t t = {.dev = z, .ep = 1};
    on_.since = clock_ms;
    CHECK(!zb_net_command(&t, "Power", (const uint32_t[3]){on}, 1));
}

// "Brighter": what may not be done twice.
static void step_up(void)
{
    bridge_lock();
    CHECK(zn_zcl(Q_USER, z, 1, 0x0008, true, 0x06, (uint8_t[]){0, 9, 0}, 3));
    bridge_unlock();
}

// Somebody switches it at the lamp.
static void by_hand(bool on)
{
    lamp->ep[0].power = on;
    sim_report(lamp, 0, 0x0006, 0);
}

// The next ping of the link is due in so long.
static void before_ping(uint32_t ms)
{
    const relay_t *l = s.relay[0];
    while (l->ping || since(l->step_ms) + ms < l->wait_ms) {
        run(10);
    }
}

// How many of its bindings are to that one.
static int bound(int i)
{
    int n = 0;
    for (int k = 0; k < lamp->n_tied; k++) {
        n += !memcmp(lamp->tied[k].to, side[i].sim->ieee, 8);
    }
    return n;
}

// A home: the lamp, so many ZigRouters, the first of them chosen for the lamp
// and bound to; then the door closes, and the bridge knows it.
static void home(int routers, bool closed)
{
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
    sim_beside = beside;
    sim_got = got;
    z = join(lamp);
    for (int i = 0; i < routers; i++) {
        sim_t *r = add_sim((uint16_t)(0x4005 + i), true, "ZigRouter", "ZBBridge");
        add_ep(r, 1, ZR_IN, 2, NULL, 0);
        r->zr.ip = ROUTER + (uint32_t)i;
        r->zr.version = 1;
        side[i].sim = r;
        at(i, new_router);
        side[i].dev = join(r);
    }
    choose(0);
    run(20000);
    CHECK(there() && lamp->n_tied == 3 && bound(0) == 3);
    ncp.away = out_of_reach;
    if (closed) {
        lamp->closed = true;
        power(1);
        run(15000);
        CHECK(lamp->ep[0].power && is_on() == 1 && z->way->lost && z->way->reached && !z->failed);
    }
    lamp->tells = false;
    told_power = told_toggles = 0;
}

// ---- What takes too long --------------------------------------------------------------------------

// Zigbee takes its time to give up, and then the lamp doesn't say how it is.
// Nothing goes out when somebody has long gone.
static void late(int ms)
{
    home(1, false);
    ncp.away_ms = (uint32_t)ms;
    no_answers = lamp->closed = true;
    power(1);
    run(40000);
    CHECK(on_.late <= 10000);
}

// The same, and the bridge's Wi-Fi goes in the very moment it would go out.
static void hours(int ms)
{
    home(1, false);
    ncp.away_ms = (uint32_t)ms;
    no_answers = lamp->closed = true;
    power(1);
    for (int i = 0; i < 2000 && connected; i++) {
        run(10);
        for (int k = 0; s.job && k < JOBS; k++) {
            connected &= !(s.job[k].is == J_SEND && !s.job[k].times && s.job[k].data[2] == 1);
        }
    }
    connected = false;
    run(3 * 3600000u);
    connected = true;
    run(60000);
    CHECK(!lamp->ep[0].power && on_.late <= 10000);
}

// Weeks without a word of it.
static void weeks(int days)
{
    home(1, true);
    clock_ms += (uint32_t)days * 86400000u;
    run(120000);
    CHECK(there());
    lan.lose_heard = 5; // so that it comes some seconds late
    by_hand(false);
    run(30000);
    CHECK(is_on() == 0);
}

// ---- A ZigRouter that says nothing for a while -------------------------------------------------------

// The network keeps a second copy of the one packet with a step, and delivers it
// when the bridge has gone on to another session by itself, or not.
static void twice(int silent_ms)
{
    const bool restarts = silent_ms < 0; // it does, after it had done the step
    silent_ms = abs(silent_ms);
    home(1, true);
    relay_t *l = s.relay[0];
    while (!l->ping) {
        run(20);
    }
    side[0].mute = true;
    while (!(l->link == L_OPEN && l->tries == TRIES && since(l->step_ms) >= 800)) {
        run(10);
    }
    lan.copy = true;
    step_up();
    while (l->link == L_OPEN) {
        run(10);
    }
    lan.copy = false;
    CHECK(lan.n_kept && steps[1] == 1);
    run((uint32_t)silent_ms);
    if (restarts) {
        at(0, begins_anew);
        put(0, false, lan.port, lan.kept, lan.n_kept);
    }
    side[0].mute = false;
    CHECK(there_within(60000));
    put(0, false, lan.port, lan.kept, lan.n_kept);
    run(20000);
    CHECK(steps[0] + steps[1] == 1);
}

// Its loop stands still with a message in it. What came of that isn't lost.
static void stands(int ms)
{
    home(1, true);
    step_up();
    while (!steps[1]) {
        run(1);
    }
    side[0].stands = true;
    run((uint32_t)ms);
    side[0].stands = false;
    run(4000);
    CHECK(there() && zr.sessions == 1 && !z->failed && z->way->reached);
    for (int i = 0; i < JOBS; i++) {
        CHECK(!s.job[i].is);
    }
    run(20000);
    CHECK(steps[0] + steps[1] == 1);
}

// The same before it had looked at it: its time is over, so it never went out,
// and Zigbee has its try, which works again.
static void stands_before(int ms)
{
    home(1, true);
    side[0].stands = true;
    step_up();
    run((uint32_t)ms);
    lamp->closed = false;
    side[0].stands = false;
    run(20000);
    CHECK(steps[0] == 1 && !steps[1]);
}

// It hears nothing for so long, with a step under way and a report that the
// bridge has, without the ZigRouter knowing.
static void deaf(int ms)
{
    home(1, true);
    before_ping(1500);
    side[0].mute = true;
    step_up();
    run(20);
    side[0].mute = false;
    side[0].deaf = true;
    by_hand(false);
    run(1000);
    by_hand(true);
    run((uint32_t)ms);
    side[0].deaf = false;
    CHECK(there_within(ms < 8000 ? 3000 : 15000));
    run(30000);
    CHECK(steps[0] + steps[1] == 1 && told_power == 2 && is_on() == 1);
}

// The bridge's Wi-Fi goes and comes back, with another port, while a message is out.
static void port(int ms)
{
    home(1, true);
    side[0].mute = true;
    while ((ms & 1) && !s.relay[0]->ping) { // while it is being asked whether it is there
        run(5);
    }
    step_up();
    run(60);
    side[0].mute = false;
    connected = false;
    run((uint32_t)ms);
    connected = true;
    run(3000);
    CHECK(there() && !z->failed && z->way->reached);
    for (int i = 0; i < JOBS; i++) {
        CHECK(!s.job[i].is);
    }
    run(20000);
    CHECK(steps[0] + steps[1] == 1);
}

// The bridge starts anew with what is in its file.
static void starts_anew(void)
{
    char *was = file;
    file = NULL;
    while (s.n) {
        cJSON_free(s.relay[--s.n]);
    }
    cJSON_free(s.job);
    cJSON_free(s.packet);
    if (s.fd) {
        sim_close(s.fd);
    }
    memset(&s, 0, sizeof(s));
    file = was;
    relays_load();
}

// Somebody without the key says "no link" to every hello.
static void forged(int why)
{
    home(1, true);
    lan.forge = why;
    const int keys = side[0].sim->zr.handed;
    uint32_t open = 0;
    for (int i = 0; i < 60; i++) {
        if (i % 20 == 0) {
            at(0, begins_anew);
        }
        run(60000);
        open += there();
    }
    CHECK(open >= 55 && side[0].sim->zr.handed - keys <= 6);
    power(0);
    run(15000);
    CHECK(!lamp->ep[0].power);
}

// It was reset and has no key, and somebody else says that it is switched off.
static void reset_(int why)
{
    home(1, true);
    side[0].sim->zr.len = 0;
    lan.forge = why;
    lan.forge_ms = 60; // the last word is a wrong one
    run(1500000);
    CHECK(side[0].sim->zr.len == 16 && there());
}

// ---- What the lamp says by itself ---------------------------------------------------------------------

// The packet with a report is lost until so many others came after it.
static void behind(int n)
{
    home(1, true);
    lan.lose_counter = s.relay[0]->in + 1;
    by_hand(false);
    run(100);
    for (int i = 0; i < n; i++) {
        lamp->ep[0].level = (uint8_t)(1 + i);
        sim_report(lamp, 0, 0x0008, 0);
        run(100);
    }
    CHECK(is_on() == 1);
    lan.lose_counter = 0;
    run(20000);
    CHECK(is_on() == 0);
}

// What a session ended with comes again in the next.
static void again(int ms)
{
    home(1, true);
    before_ping(1500);
    side[0].deaf = true; // the bridge hears it, and it doesn't hear that
    by_hand(false);
    run(1000);
    by_hand(true);
    run((uint32_t)ms);
    side[0].deaf = false;
    CHECK(there_within(90000));
    run(20000);
    CHECK(told_power == 2);
}

// Two presses of a key: each counts, also when the first comes last, and one
// that is told in two sessions counts once.
static bool clicks;             // it is a button that reports its presses

static void press(uint8_t seq)
{
    const uint8_t m[] = {0x01, seq, 0x02}, click[] = {0x18, seq, 0x0A, 0x55, 0x00, 0x21, 0x02, 0x00};
    if (clicks) {
        strcpy(zb_net_by_ieee(lamp->ieee)->model, "lumi.remote.b1acn01");
    }
    says.profile = 0x0104;
    says.cluster = clicks ? 0x0012 : 0x0006;
    says.ep = 1;
    says.data = clicks ? click : m;
    says.len = clicks ? sizeof(click) : sizeof(m);
    at(0, hears);
}

static void presses(int lost)
{
    home(1, true);
    lan.lose_counter = lost ? s.relay[0]->in + 1 : 0;
    press(41);
    run(900);
    press(42);
    run(300);
    lan.lose_counter = 0;
    run(9000);
    CHECK(told_toggles == 2);
    before_ping(1200);
    side[0].deaf = true;
    press(43);
    run(900);
    press(44);
    run(12000);
    side[0].deaf = false;
    run(60000);
    CHECK(there() && told_toggles == 4);
}

// It hears nothing of "got it", and the bridge starts anew: what a key did isn't
// done again, but how something is, is told.
static void anew(int ms)
{
    home(1, true);
    before_ping(1200);
    side[0].deaf = true;
    press(41);
    by_hand(false);
    run((uint32_t)ms);
    CHECK(told_toggles == 1 && told_power == 1);
    starts_anew();
    tw_reset();
    side[0].deaf = false;
    run(30000);
    CHECK(there() && told_toggles == 1 && told_power == 2 && is_on() == 0);
    press(42);
    run(1000);
    CHECK(told_toggles == 2);
}

static void anew_clicks(int ms)
{
    clicks = true;
    anew(ms);
}

// "Got it" is lost until 130 others came: it is told again and not used, and then
// the ZigRouter knows.
static void unconfirmed(int n)
{
    home(1, true);
    const uint32_t counter = s.relay[0]->in + 1;
    press(41);
    run(100);
    CHECK(told_toggles == 1);
    // as if that "got it" had got lost: the same comes again
    s.relay[0]->in += (uint32_t)n;
    const int got_its = lan.got_its;
    relay_packet_t m = {.type = RELAY_HEARD_ONE, .counter = counter};
    m.heard.ago_ms = 100;
    memcpy(m.heard.ieee, lamp->ieee, 8);
    m.heard.node = lamp->node;
    m.heard.profile = 0x0104;
    m.heard.cluster = 0x0006;
    m.heard.ep = 1;
    m.heard.data = (const uint8_t[]){0x01, 41, 0x02};
    m.heard.len = 3;
    bridge_lock();
    handed_over(s.relay[0], &m);
    bridge_unlock();
    run(20);
    CHECK(told_toggles == 1 && lan.got_its == got_its + 1);
    m.heard.data = (const uint8_t[]){0x01, 42, 0x02}; // one it doesn't know, from so far back
    m.heard.ago_ms = 50;
    m.counter++;
    bridge_lock();
    handed_over(s.relay[0], &m);
    bridge_unlock();
    run(20);
    CHECK(told_toggles == 1 + (n <= 128) && lan.got_its == got_its + 1 + (n <= 128));
}

// ---- Another ZigRouter for the lamp ----------------------------------------------------------------------

#ifndef ONE_ROUTER

static void only(int i)
{
    for (int k = 0; k < 3; k++) {
        CHECK(bound(k) == (k == i ? 3 : 0));
        CHECK((side[k].sim->zr.len == 16) == (k == i)); // its key is taken back
    }
    CHECK(s.n == (i >= 0));
    CHECK(i < 0 ? !z->tie : z->tie && z->tie->done && !z->tie->next && !memcmp(z->tie->by, side[i].sim->ieee, 8));
    if (i >= 0) {
        by_hand(!lamp->ep[0].power);
        run(3000);
        CHECK(is_on() == lamp->ep[0].power);
    }
}

static int sends;

static void count_sends(int i)
{
    (void)i;
    sends = zr.sends;
}

// So many messages one of them was given.
static int sent_to(int i)
{
    at(i, count_sends);
    return sends;
}

// With the door shut, so quickly one after the other that nothing is finished.
static void chain(int order)
{
    static const int8_t TO[][3] = {{1, 1, 1}, {1, 2, 2}, {1, 0, 0}, {1, 2, 0}, {-1, -1, -1}, {1, -1, -1}, {-1, 1, 2}, {-1, 0, 0}};
    home(3, true);
    for (int i = 0; i < 3; i++) {
        choose(TO[order][i]);
        run(1500);
    }
    by_hand(false); // while it is bound to nobody, perhaps
    run(180000);
    if (TO[order][2] >= 0) {
        CHECK(is_on() == 0);
    }
    only(TO[order][2]);
}

// The old one never comes back.
static void dead(int opens)
{
    home(3, true);
    side[0].there = false;
    run(100000);
    choose(1);
    run(120000);
    CHECK(bound(1) == 3 && bound(0) == 3 && there());
    // What it told the old one as well doesn't count twice.
    for (int i = 0; i < 2; i++) {
        zb_relay_heard_t h = {.by = side[i].sim->ieee, .node = lamp->node, .profile = 0x0104, .cluster = 0x0006, .ep = 1, .len = 3,
                              .data = (const uint8_t[]){0x01, 77, 0x02}};
        memcpy(h.ieee, lamp->ieee, 8);
        bridge_lock();
        zb_net_relay_heard(&h);
        bridge_unlock();
        run(100);
        CHECK(told_toggles == i);
    }
    run(3600000);
    CHECK(s.n == 2); // it may still come
    for (int i = 0; i < 25; i++) {
        run(3600000);
    }
    CHECK(s.n == 1 && z->tie && z->tie->next);
    if (opens) { // and then Zigbee does it
        lamp->closed = false;
        by_hand(true);
        run(1300000);
        only(1);
    }
}

// The old one comes back after the bridge has started anew.
static void restarted(int unused)
{
    (void)unused;
    home(3, true);
    side[0].there = false;
    choose(1);
    run(60000);
    CHECK(bound(0) == 3 && s.n == 2);
    starts_anew();
    CHECK(s.n == 2);
    side[0].there = true;
    run(120000); // at once, and not when its rest is over
    only(1);
}

// The old one is taken out of the network.
static void removed(int unused)
{
    (void)unused;
    home(3, true);
    side[0].there = false;
    choose(1);
    run(60000);
    CHECK(s.n == 2);
    bridge_lock();
    relays_gone(side[0].dev);
    bridge_unlock();
    CHECK(s.n == 1 && z->tie && z->tie->next);
    run(60000);
    CHECK(s.n == 1 && bound(1) == 3);
}

// The old one is dead and the lamp's table full, so it refuses the bindings to the
// new one. Days later the door is open.
static void full(int room)
{
    home(3, true);
    lamp->ties_max = 3 + room;
    side[0].there = false;
    choose(1);
    run(120000);
    CHECK(bound(0) == 3 && bound(1) == room && zb_dev_tied(z, side[1].sim->ieee) && !zb_dev_tied(z, side[1].sim->ieee)->done);
    for (int i = 0; i < 48; i++) {
        run(3600000);
    }
    CHECK(bound(0) == 3 && bound(1) == room);
    lamp->closed = false;
    by_hand(true);
    run(1300000);
    only(1);
}

// None any more: only the first question has to find out that Zigbee doesn't reach it.
static void none(int unused)
{
    (void)unused;
    home(1, true);
    choose(-1);
    run(9000);
    CHECK(!bound(0) && !z->tie);
}

// One that is no device of the network any more can undo nothing: its key goes
// at once, and the lamp keeps the bindings until Zigbee reaches it.
static void taken_out(int unused)
{
    (void)unused;
    home(2, true);
    lamp->silent = side[0].far = true;
    choose(1);
    run(20000);
    CHECK(s.n == 2 && zb_dev_tied(z, side[0].sim->ieee) && bound(0) == 3);
    bridge_lock();
    zb_net_remove(side[0].dev);
    bridge_unlock();
    run(3000);
    CHECK(s.n == 1 && zb_dev_tied(z, side[0].sim->ieee));
    lamp->silent = lamp->closed = false;
    by_hand(true);
    run(700000);
    CHECK(!zb_dev_tied(z, side[0].sim->ieee) && !bound(0) && bound(1) == 3);
}

// The old one reaches the lamp and the new one doesn't: what the old one does
// says nothing of the other.
static void far(int unused)
{
    (void)unused;
    home(2, true);
    side[1].far = true;
    choose(1);
    while (bound(0)) {
        run(10);
        CHECK(!z->way->reached);
    }
    run(200);
    CHECK(!z->way->reached);
    run(20000);
    CHECK(!bound(1) && z->failed);
}

// The one between was never asked for a binding, so there is nothing to undo.
static void between(int unused)
{
    (void)unused;
    home(3, true);
    choose(1);
    run(100);
    choose(2);
    run(8000); // the first question goes over Zigbee
    CHECK(!zb_dev_tied(z, side[1].sim->ieee) && !relay_of(side[1].sim->ieee));
    run(60000);
    CHECK(!sent_to(1));
    only(2);
}

// The lamp is gone for good, and another device goes on using its ZigRouter: ever
// fewer questions.
static void gone(int days)
{
    home(2, true);
    bridge_lock();
    zb_dev_way(side[1].dev, side[0].sim->ieee);
    side[1].dev->way->no_reports = true;
    bridge_unlock();
    lamp->silent = side[0].far = true;
    choose(-1);
    run(3600000);
    const int before = sent_to(0);
    for (int i = 0; i < 24 * days; i++) {
        run(3600000);
    }
    CHECK(s.n == 1 && z->tie && sent_to(0) - before <= 3 * (8 + days));
    lamp->silent = side[0].far = false;
    lamp->closed = false;
    by_hand(true); // it is back
    run(700000);
    CHECK(!z->tie && !bound(0));
}

// The lamp has no power while another is chosen, and gets it hours later.
static void dark(int hours)
{
    home(3, true);
    lamp->silent = true;
    side[0].far = side[1].far = true;
    choose(1);
    for (int i = 0; i < hours; i++) {
        run(3600000);
    }
    CHECK(bound(0) == 3 && !bound(1));
    lamp->silent = side[0].far = side[1].far = false;
    run(1500000);
    only(1);
}

#endif

// ---- All of them -------------------------------------------------------------------------------------------

static const struct {
    const char *name;
    void (*run)(int);
    int with;
} CASES[] = {
    {"late", late, 8400}, {"late", late, 9300}, {"late", late, 9900}, {"hours", hours, 9300}, {"hours", hours, 9900},
    {"weeks", weeks, 1}, {"weeks", weeks, 25}, {"weeks", weeks, 40}, {"weeks", weeks, 60},
    {"twice", twice, 100}, {"twice", twice, -2800}, {"twice", twice, 2500}, {"twice", twice, 3500}, {"twice", twice, 5000}, {"twice", twice, 9000},
    {"stands", stands, 1000}, {"stands", stands, 3200}, {"stands", stands, 5000},
    {"stands_before", stands_before, 3200}, {"stands_before", stands_before, 5000},
    {"deaf", deaf, 1000}, {"deaf", deaf, 4000}, {"deaf", deaf, 7000}, {"deaf", deaf, 10000}, {"deaf", deaf, 20000},
    {"port", port, 100}, {"port", port, 1000}, {"port", port, 4000}, {"port", port, 301}, {"port", port, 1001},
    {"forged", forged, 1}, {"forged", forged, 2}, {"forged", forged, 3}, {"reset", reset_, 0}, {"reset", reset_, 1},
    {"behind", behind, 20}, {"behind", behind, 40}, {"behind", behind, 120},
    {"again", again, 1500}, {"again", again, 3500}, {"again", again, 7000}, {"again", again, 15000},
    {"presses", presses, 0}, {"presses", presses, 1}, {"anew", anew, 100}, {"anew", anew, 2000}, {"anew_clicks", anew_clicks, 100}, {"anew_clicks", anew_clicks, 2000},
    {"unconfirmed", unconfirmed, 60}, {"unconfirmed", unconfirmed, 127},
    {"unconfirmed", unconfirmed, 128}, {"unconfirmed", unconfirmed, 200},
#ifndef ONE_ROUTER
    {"chain", chain, 0}, {"chain", chain, 1}, {"chain", chain, 2}, {"chain", chain, 3}, {"chain", chain, 4}, {"chain", chain, 5}, {"chain", chain, 6}, {"chain", chain, 7},
    {"dead", dead, 0}, {"dead", dead, 1}, {"restarted", restarted, 0}, {"removed", removed, 0}, {"full", full, 0}, {"full", full, 1}, {"between", between, 0}, {"none", none, 0}, {"taken_out", taken_out, 0}, {"far", far, 0}, {"gone", gone, 3}, {"dark", dark, 1}, {"dark", dark, 5},
#endif
};

int main(int argc, char **argv)
{
    int *sum = mmap(NULL, sizeof(CASES), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    const int n = sizeof(CASES) / sizeof(CASES[0]);
    pid_t child[sizeof(CASES) / sizeof(CASES[0])];
    for (int i = 0; i < n; i++) {
        child[i] = argc > 1 && strcmp(argv[1], CASES[i].name) ? 0 : fork();
        if (child[i] || (argc > 1 && strcmp(argv[1], CASES[i].name))) {
            continue;
        }
        srand(1);
        CASES[i].run(CASES[i].with);
        if (failed) {
            printf("  so far: %s %d\n", CASES[i].name, CASES[i].with);
        }
        sum[2 * i] = checks;
        sum[2 * i + 1] = failed;
        fflush(stdout);
        _exit(failed != 0);
    }
    for (int i = 0; i < n; i++) {
        int how = 0;
        if (child[i] > 0) {
            waitpid(child[i], &how, 0);
            checks += sum[2 * i];
            failed += sum[2 * i + 1];
            CHECK(WIFEXITED(how) && (WEXITSTATUS(how) != 0) == (sum[2 * i + 1] != 0));
        }
    }
    return report("test_cases");
}
