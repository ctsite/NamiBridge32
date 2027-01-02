// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Zigbee network core with simulated devices behind a simulated radio:
// joining, the interview, messages, commands, answers and the map.

#include <stdlib.h>

#include "check.h"
#include "sim.h"
#include "zb_cmnd.h"
#include "zb_net_i.h"
#include "zb_twins.h"

// ---- The host -------------------------------------------------------------------

static struct {
    int locked, events[ZB_EV_HEARD + 1], values, commands, messages;
    uint16_t naming[4];         // where they were just before that changed
    char last[600], topic[100];
    zb_dev_t *dev;
    cJSON *first;
} got;
static int64_t clock_utc;

static void h_lock(void *c)
{
    (void)c;
    CHECK(++got.locked == 1);
}
static void h_unlock(void *c)
{
    (void)c;
    CHECK(--got.locked == 0);
}
static int64_t h_utc(void *c)
{
    (void)c;
    return clock_utc;
}
static int32_t h_zone(void *c)
{
    (void)c;
    return 8 * 3600;
}
static void h_values(void *c, zb_dev_t *d, uint8_t ep, uint16_t group, const cJSON *v, bool command)
{
    (void)c;
    (void)d;
    (void)ep;
    (void)group;
    CHECK(got.locked == 1 && v->child);
    got.values++;
    got.commands += command;
}
static void h_message(void *c, zb_dev_t *d, uint8_t ep, const char *json)
{
    (void)c;
    got.messages++;
    snprintf(got.last, sizeof(got.last), "%s", json);
    zb_topic_level(got.topic, sizeof(got.topic), zb_dev_ep_name(d, ep), d->node);
}
static bool open_at_once;
static void h_event(void *c, zb_event_t ev, zb_dev_t *d)
{
    if (ev == ZB_EV_NAMING) {
        got.naming[got.events[ev] % 4] = d->node;
    }
    (void)c;
    got.events[ev]++;
    if (d) {
        got.dev = d;
    }
    if (open_at_once && ev == ZB_EV_STATE && zb_net_state() == ZB_RADIO_ONLINE) {
        zb_network_t n;
        CHECK(!zb_net_network(&n)); // it is up, and hasn't said yet which one it is
        open_at_once = false;
        zb_net_permit(60);
    }
}

static struct {
    int calls, n;
    uint8_t ep;
    uint16_t id[8];
} told;

static void h_groups(void *c, zb_dev_t *d, uint8_t ep, const uint16_t *ids, int n)
{
    (void)c;
    CHECK(d && got.locked == 1 && n <= 8);
    told.calls++;
    told.ep = ep;
    told.n = n;
    memcpy(told.id, ids, (size_t)n * sizeof(ids[0]));
}

// Another router beside the device, asked over Wi-Fi (nb_relay.c). It takes
// its time, loses nothing by itself, and does what the test says.
enum { IT_DELIVERS, IT_LOSES, IT_LOSES_THE_WORD, IT_IS_FAR, IT_CANT, IT_IS_BUSY };
static struct {
    bool there;                 // it can be asked, as far as is known
    int does;                   // IT_…
    uint32_t takes;             // so long for each, and for what it hands over
    bool mute;                  // what devices tell it gets lost
    int asked, refused, sent;   // messages it was given, had no room for, brought to a device
    char log[700];              // what it was given
    struct {
        uint16_t id;            // 0: free
        uint32_t due;
        uint16_t node, profile, cluster;
        uint8_t ep, len, data[ZB_RELAY_MAX];
    } out[3];
    struct {
        bool used;
        uint32_t due, at;
        uint8_t ieee[8], ep, len, data[100];
        uint16_t node, profile, cluster;
    } in[40];
    int told;
    zb_router_told_t router;
    char host[33];
} other;
static const uint8_t BY[8] = {1, 2, 3, 4, 5, 6, 7, 8};

static bool h_relayed(void *c, const uint8_t by[8])
{
    (void)c;
    CHECK(by && got.locked == 1);
    return other.there;
}

static bool h_relay(void *c, const zb_relay_ask_t *a)
{
    (void)c;
    CHECK(got.locked == 1 && a->id && a->len && a->len <= ZB_RELAY_MAX && a->left_ms && a->left_ms <= 120000);
    int k = -1;
    for (int i = 0; i < 3; i++) {
        CHECK(!other.out[i].id || (other.out[i].node != a->dev->node && other.out[i].id != a->id)); // one at a time to each device
        k = other.out[i].id ? k : i;
    }
    if (k < 0) {
        other.refused++;
        return false;
    }
    other.asked++;
    other.out[k].id = a->id;
    other.out[k].due = ncp.clock + other.takes;
    other.out[k].node = a->dev->node;
    other.out[k].profile = a->profile;
    other.out[k].cluster = a->cluster;
    other.out[k].ep = a->ep;
    other.out[k].len = a->len;
    memcpy(other.out[k].data, a->data, a->len);
    const size_t n = strlen(other.log);
    const bool cmd = a->profile && (a->data[0] & 3) == 1;
    snprintf(other.log + n, sizeof(other.log) - n, "%s%s%X:%X", n ? " " : "", cmd ? "" : a->profile ? "?" : "z", a->cluster,
             a->profile ? a->data[2] : a->len);
    return true;
}

// A device says something to it.
static void beside(sim_t *d, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data, uint8_t len)
{
    for (int i = 0; !other.mute && i < 40; i++) {
        if (!other.in[i].used) {
            other.in[i].used = true;
            other.in[i].at = ncp.clock;
            other.in[i].due = ncp.clock + other.takes / 2;
            memcpy(other.in[i].ieee, d->ieee, 8);
            other.in[i].node = d->node;
            other.in[i].profile = profile;
            other.in[i].cluster = cluster;
            other.in[i].ep = ep;
            other.in[i].len = len;
            memcpy(other.in[i].data, data, len);
            return;
        }
    }
    CHECK(other.mute);
}

static void hand(const uint8_t *by, const uint8_t *ieee, uint16_t node, uint16_t profile, uint16_t cluster, uint8_t ep, const uint8_t *data,
                 uint8_t len, uint32_t ago)
{
    uint8_t *exact = malloc(len ? len : 1); // so that a byte too far is seen
    memcpy(exact, data, len);
    zb_relay_heard_t h = {.by = by, .node = node, .profile = profile, .cluster = cluster, .ep = ep, .len = len, .data = exact, .ago_ms = ago};
    memcpy(h.ieee, ieee, 8);
    h_lock(NULL);
    zb_net_relay_heard(&h);
    h_unlock(NULL);
    free(exact);
}

static void other_router(void)
{
    static const zb_relay_came_t CAME[] = {[IT_DELIVERS] = ZB_RELAY_DELIVERED, [IT_LOSES] = ZB_RELAY_LOST, [IT_LOSES_THE_WORD] = ZB_RELAY_LOST,
                                           [IT_IS_FAR] = ZB_RELAY_NOT_NEAR, [IT_CANT] = ZB_RELAY_UNSENT, [IT_IS_BUSY] = ZB_RELAY_LATER};
    for (int i = 0; i < 3; i++) {
        if (!other.out[i].id || (int32_t)(ncp.clock - other.out[i].due) < 0) {
            continue;
        }
        const uint16_t id = other.out[i].id;
        sim_t *d = NULL;
        for (int k = 0; k < n_sim; k++) {
            d = sim[k].node == other.out[i].node ? &sim[k] : d;
        }
        const bool gets = (other.does == IT_DELIVERS || other.does == IT_LOSES_THE_WORD) && d && !d->silent;
        if (gets) {
            other.sent++;
            sim_carry(d, &(zb_aps_out_t){.to = ZB_TO_NODE, .dst = d->node, .profile = other.out[i].profile, .cluster = other.out[i].cluster,
                                         .src_ep = 1, .dst_ep = other.out[i].ep, .data = other.out[i].data, .len = other.out[i].len});
        }
        other.out[i].id = 0;
        h_lock(NULL);
        zb_net_relayed(id, other.does == IT_DELIVERS && !gets ? ZB_RELAY_NOT_NEAR : CAME[other.does]);
        h_unlock(NULL);
    }
    for (int i = 0; i < 40; i++) {
        if (other.in[i].used && (int32_t)(ncp.clock - other.in[i].due) >= 0) {
            other.in[i].used = false;
            hand(BY, other.in[i].ieee, other.in[i].node, other.in[i].profile, other.in[i].cluster, other.in[i].ep, other.in[i].data,
                 other.in[i].len, ncp.clock - other.in[i].at);
        }
    }
}

static void h_router(void *c, zb_dev_t *d, const zb_router_told_t *r)
{
    (void)c;
    CHECK(d && got.locked == 1);
    other.told++;
    other.router = *r;
    snprintf(other.host, sizeof(other.host), "%s", r->host ? r->host : "");
}

static const zb_host_t HOST = {.lock = h_lock, .unlock = h_unlock, .utc = h_utc, .utc_offset = h_zone,
                               .values = h_values, .message = h_message, .event = h_event, .groups = h_groups,
                               .relayed = h_relayed, .relay = h_relay, .router = h_router};

static void run(uint32_t ms)
{
    for (uint32_t t = ncp.clock; ncp.clock - t < ms;) {
        uint32_t before = ncp.clock;
        zb_net_poll(20);
        CHECK(got.locked == 0);
        other_router();
        if (ncp.clock == before) {
            ncp.clock++;
        }
    }
}

static void begin(void)
{
    ncp_new();
    sim_clear();
    memset(&got, 0, sizeof(got));
    clock_utc = 1800000000;
    zb_net_start(&zb_radio_ezsp, ncp_port(), &HOST);
    run(3000);
    CHECK(zb_net_state() == ZB_RADIO_NO_NETWORK);
    zb_net_form_new();
    run(5000);
    zb_network_t n;
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && zb_net_network(&n) && n.pan && n.pan != 0xFFFF);
    CHECK(n.channel == 11 || n.channel == 15 || n.channel == 20 || n.channel == 25);
}

static zb_dev_t *join(sim_t *d)
{
    zb_net_permit(60);
    run(200);
    sim_join(d);
    run(8000);
    return zb_net_by_ieee(d->ieee);
}

static void opening(void)
{
    open_at_once = true;
    permit_all = 0;
    begin();
    CHECK(!open_at_once && ncp.permit == 60 && permit_all > 50 && zb_net_permit_left() > 50);
    zb_net_stop();
    begin();
    ncp.permit_fails = 2;
    zb_net_permit(60);
    run(500);
    CHECK(ncp.permit == 0 && zb_net_permit_left() == 60);
    run(3000);
    CHECK(ncp.permit > 50 && ncp.permit < 60 && got.events[ZB_EV_PERMIT] == 1);
    zb_net_permit(0);
    run(200);
    CHECK(ncp.permit == 0 && zb_net_permit_left() == 0);
    // It never does: nobody waits for devices then.
    ncp.permit_fails = 99;
    zb_net_permit(60);
    run(3000);
    CHECK(zb_net_permit_left() > 0);
    run(3000);
    CHECK(ncp.permit == 0 && zb_net_permit_left() == 0 && got.events[ZB_EV_PERMIT] == 4 && ncp.permit_fails == 94);
    ncp.permit_fails = 0;
    zb_net_permit(60);
    run(200);
    CHECK(ncp.permit == 60);
    // Closing is asked again too.
    ncp.permit_fails = 1;
    zb_net_permit(0);
    run(2000);
    CHECK(ncp.permit == 0);
}

static bool is_last(const sim_t *d, const char *hex)
{
    char t[130] = "";
    for (int i = 0; i < d->last_len; i++) {
        snprintf(t + 2 * i, 3, "%02X", d->last[i]);
    }
    CHECK_STR(t, hex);
    return true;
}

// ---- The tests --------------------------------------------------------------------

static void joining(void)
{
    begin();
    sim_t *d = a_switch(0x1A2B);
    zb_dev_t *z = join(d);
    CHECK(ncp.permit == 60 && permit_all == 60 && zb_net_permit_left() > 40);
    CHECK(got.events[ZB_EV_JOINED] == 1 && got.events[ZB_EV_READY] == 1);
    CHECK(z && !z->paired_again && z->ready && z->n_ep == 2 && z->type == ZB_TYPE_ROUTER && !z->sleepy && z->manuf_code == 0x1141);
    if (!z) {
        return;
    }
    CHECK_STR(z->model, "TS0002");
    CHECK_STR(z->manuf, "_TZ3000_madeup00");
    CHECK(zb_ep_has(&z->ep[0], 0x0006, false) && zb_ep_has(&z->ep[0], 0x0019, true) && !zb_ep_has(&z->ep[1], 0x0019, true));
    CHECK(d->binds == 2 && d->reports == 2 && d->magic == 1);
    CHECK(zb_dev_value(z, 1, "Power") && zb_dev_value(z, 2, "Power"));

    // It closes by itself.
    run(62000);
    CHECK(ncp.permit == 0 && zb_net_permit_left() == 0 && got.events[ZB_EV_PERMIT] == 2);

    // Paired again: known by its address, names kept, asked everything anew.
    CHECK(zb_name_set(&z->name, "Attic switch") && zb_name_set(&z->ep[1].name, "Attic lamp"));
    d->node = 0x2B3C;
    CHECK(join(d) == z && zb_net_count() == 1);
    CHECK(z->ready && z->node == 0x2B3C && d->binds == 4 && got.events[ZB_EV_JOINED] == 2 && z->paired_again == 1);
    CHECK_STR(z->name, "Attic switch");
    CHECK_STR(zb_dev_ep_name(z, 2), "Attic lamp");
    CHECK_STR(zb_dev_ep_name(z, 1), "Attic switch");

    uint8_t ep = 9;
    CHECK(zb_net_find("Attic switch", &ep) == z && ep == 0);
    CHECK(zb_net_find("Attic lamp", &ep) == z && ep == 2);
    CHECK(zb_net_find("attic LAMP", &ep) == z && ep == 2);
    CHECK(zb_net_find("0x2B3C", &ep) == z && ep == 0);
    CHECK(!zb_net_find("0x1A2B", &ep) && !zb_net_find("0x", &ep) && !zb_net_find("", &ep) && !zb_net_find("x", &ep));
    char id[17];
    zb_ieee_text(id, d->ieee);
    CHECK(zb_net_find(id, &ep) == z);

    // Stored and read back.
    cJSON *j = zb_dev_json(z, true);
    char *t1 = cJSON_PrintUnformatted(j);
    zb_dev_t *copy = zb_dev_from_json(j);
    cJSON *j2 = zb_dev_json(copy, true);
    char *t2 = cJSON_PrintUnformatted(j2);
    CHECK_STR(t2, t1);
    CHECK(!zb_net_add(copy)); // there already
    cJSON_free(t1);
    cJSON_free(t2);
    cJSON_Delete(j);
    cJSON_Delete(j2);
    zb_dev_free(copy);

    // A bad name is refused and the old one stays.
    CHECK(!zb_name_set(&z->name, "tab\there") && !zb_name_set(&z->name, "\xE5\xB0") && !zb_name_set(&z->name, "\xFF"));
    CHECK(zb_name_set(&z->ep[0].name, "\xE9\x96\xA3\xE6\xA8\x93")); // two Chinese characters
    zb_net_stop();
}

static void talking(void)
{
    begin();
    static const uint16_t in[] = {0x0000, 0x0001, 0x0402, 0x0405, 0x0500}, out[] = {0x000A};
    sim_t *d = add_sim(0x1A2B, false, "_TZ3000_madeup01", "TS0201");
    add_ep(d, 1, in, 5, out, 1);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready && z->sleepy && z->type == ZB_TYPE_END && z->zone_type == 0x2A);
    if (!z) {
        return;
    }
    CHECK(!memcmp(d->cie, zb_net_ieee(), 8) && d->enrolled == 1);
    CHECK(d->binds == 4 && d->reports == 4); // not the Basic cluster
    zb_name_set(&z->name, "Attic sensor");
    got.messages = got.values = 0;

    // Two reports 60 ms apart share a message.
    say(d, 1, 0x0402, 0, "18010A0000295708");
    run(60);
    say(d, 1, 0x0405, 0, "18020A000021DE17");
    run(100);
    CHECK(got.values == 2 && got.messages == 0);
    run(500);
    CHECK(got.messages == 1);
    CHECK_STR(got.last, "{\"ZbReceived\":{\"Attic sensor\":{\"Device\":\"0x1A2B\",\"Name\":\"Attic sensor\","
                        "\"Temperature\":21.35,\"Humidity\":61.1,\"Endpoint\":1,\"LinkQuality\":90}}}");
    CHECK_STR(got.topic, "Attic_sensor");
    CHECK(cJSON_GetNumberValue(zb_dev_value(z, 1, "Temperature")) == 21.35);

    // The battery is remembered; the same value again in the window is a
    // conflict and flushes what waited.
    say(d, 1, 0x0001, 0, "18030A21002064");
    run(20);
    say(d, 1, 0x0402, 0, "18040A0000295808");
    run(20);
    say(d, 1, 0x0402, 0, "18050A0000295908");
    run(20);
    CHECK(got.messages == 2 && strstr(got.last, "\"BatteryPercentage\":50") && strstr(got.last, "21.36"));
    run(500);
    CHECK(got.messages == 3 && strstr(got.last, "21.37,\"BatteryPercentage\":50"));
    CHECK(z->battery == 50 && z->battery_at == clock_utc && z->seen == clock_utc);

    // It reads the time.
    got.messages = 0;
    say(d, 1, 0x000A, 0, "0011000000010002000700");
    run(100);
    CHECK(got.messages == 1 && strstr(got.last, "\"Read\":[0,1,2,7]"));
    CHECK(d->last_cluster == 0x000A);
    // 1800000000 - 946684800 = 0x32DC8E80, and 8 hours later 0x32DCFF00.
    is_last(d, "181101" "000000E2808EDC32" "0100001802" "0200002B80700000" "0700002300FFDC32");

    // Occupancy ends by itself after 90 s, unless the device says so.
    static const uint16_t pir[] = {0x0000, 0x0406};
    sim_t *p = add_sim(0x1C2D, false, "LUMI", "lumi.sensor_motion");
    add_ep(p, 1, pir, 2, out, 0);
    CHECK(join(p) != NULL);
    got.messages = 0;
    say(p, 1, 0x0406, 0, "18010A00001801");
    run(1000);
    CHECK(got.messages == 1 && strstr(got.last, "\"Occupancy\":1"));
    run(88000);
    CHECK(got.messages == 1);
    run(2000);
    CHECK(got.messages == 2 && strstr(got.last, "\"Occupancy\":0"));
    say(p, 1, 0x0406, 0, "18010A00001801");
    say(p, 1, 0x0406, 0, "18020A00001800");
    run(1000);
    CHECK(got.messages == 4);
    run(95000);
    CHECK(got.messages == 4);
    sim_t *q = add_sim(0x1D2E, false, "Made up", "Presence");
    add_ep(q, 1, pir, 2, out, 0);
    CHECK(join(q) != NULL);
    got.messages = 0;
    say(q, 1, 0x0406, 0, "18010A00001801");
    run(95000);
    CHECK(got.messages == 1); // still there
    zb_net_stop();
}

static void pressing(void)
{
    begin();
    static const uint16_t in[] = {0x0000, 0x0001}, out[] = {0x0006, 0x0008};
    sim_t *d = add_sim(0x1A2B, false, "_TZ3000_madeup02", "TS0044");
    add_ep(d, 1, in, 2, out, 2);
    add_ep(d, 2, in, 2, out, 2);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready);
    if (!z) {
        return;
    }
    zb_name_set(&z->ep[1].name, "Remote/2");
    got.messages = got.commands = 0;
    // The remote repeats a press it thinks was lost; it counts once.
    say(d, 2, 0x0006, 0, "0121FD01");
    run(60);
    say(d, 2, 0x0006, 0, "0121FD01");
    run(60);
    CHECK(got.messages == 1 && got.commands == 1 && d->defaults == 2);
    CHECK(strstr(got.last, "\"0006!FD\":\"01\"") && strstr(got.last, "\"Endpoint\":2"));
    CHECK_STR(got.topic, "Remote/2");
    run(1400);
    say(d, 2, 0x0006, 0, "0121FD01");
    run(60);
    CHECK(got.messages == 1 && got.commands == 1);
    run(10000);
    say(d, 2, 0x0006, 0, "0121FD01"); // the same number much later is another press
    run(60);
    CHECK(got.messages == 2 && got.commands == 2);
    CHECK(!zb_dev_value(z, 2, "Power"));

    // A press for a group: we ask its members how they are.
    sim_t *lamp = a_switch(0x3C4D);
    CHECK(join(lamp) != NULL);
    int before = sent_groups;
    say(d, 1, 0x0006, 100, "013002");
    run(1000);
    CHECK(sent_groups == before + 1);
    CHECK(strstr(got.last, "\"0x3C4D\"") && strstr(got.last, "\"Power\":0"));
    zb_net_stop();
}

static void commanding(void)
{
    begin();
    sim_t *d = a_switch(0x1A2B);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready);
    if (!z) {
        return;
    }
    zb_target_t t = {.dev = z, .ep = 2};
    uint32_t v[3] = {2};
    got.messages = 0;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(1000);
    CHECK(d->commands == 1 && d->ep[1].power == 1 && d->ep[0].power == 0);
    CHECK(got.messages == 1 && strstr(got.last, "\"Power\":1,\"Endpoint\":2")); // read back
    CHECK(!strcmp(zb_net_command(&t, "Nonsense", v, 1), "unknown_command"));
    t.ep = 0;
    v[0] = 128;
    v[1] = 10;
    CHECK(!zb_net_command(&t, "DimmerStepUp", v, 2) || !zb_net_command(&t, "Dimmer", v, 1));

    static const char *const names[] = {"Power", "ModelId"};
    d->questions = 0;
    run(2000);
    int q = d->questions;
    CHECK(!zb_net_read(&t, names, 2));
    run(1000);
    CHECK(d->questions == q + 2); // two clusters, two messages
    static const char *const bad[] = {"Nonsense"};
    CHECK(!strcmp(zb_net_read(&t, bad, 1), "unknown_attribute"));

    // Temperature is written in hundredths.
    d->commands = 0;
    CHECK(!zb_net_write(&t, "EF00/0210", 215));
    run(500);
    CHECK(d->commands == 1 && d->last_cluster == 0xEF00 && d->last_len == 3 + 10);
    CHECK(!memcmp(d->last + 5, "\x10\x02\x00\x04\x00\x00\x00\xD7", 8));

    CHECK(!zb_net_group_member(z, 1, 100, true));
    run(500);
    CHECK(d->last_cluster == 0x0004 && !memcmp(d->last + 2, "\x00\x64\x00\x00", 4));

    // Asked for its groups, it tells the host alone: nothing is published.
    d->ep[0].groups[2] = 0x1234;
    int spoken = got.values;
    CHECK(zb_net_groups_ask(z, 1));
    run(500);
    CHECK(told.calls == 1 && told.ep == 1 && told.n == 2 && told.id[0] == 100 && told.id[1] == 0x1234);
    CHECK(got.values == spoken);
    // Somebody else's question is answered as before.
    CHECK(!zb_net_frame(&t, 0x0004, 0, true, false, 0x02, (const uint8_t *)"", 1));
    run(500);
    CHECK(told.calls == 1 && got.values == spoken + 1);

    // Commands keep their order and go before other questions.
    zb_net_interview(z);
    run(30);
    n_order = 0;
    v[0] = 2;
    for (int i = 0; i < 6; i++) {
        CHECK(!zb_net_command(&t, "Power", v, 1));
    }
    run(5000);
    CHECK(d->ep[0].power == 0);
    int commands = 0;
    for (int i = 0; i < 8 && i < n_order; i++) {
        commands += order[i] == 0x0006;
    }
    CHECK(commands >= 5);
    CHECK(z->ready);

    // The radio restarts under a command: it still arrives.
    ncp_crash();
    v[0] = 1;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(8000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && d->ep[0].power == 1);

    // Groups; never more broadcasts than routers can remember.
    zb_target_t g = {.group = 100};
    sent_groups = 0;
    for (int i = 0; i < 14; i++) {
        zb_net_command(&g, "Power", v, 1);
    }
    run(4000);
    CHECK(sent_groups <= 9);
    run(20000);
    zb_net_stop();
}

static void ask(const char *command, const char *payload, const char *want)
{
    cJSON *o = zb_cmnd(command, payload);
    char *t = o ? cJSON_PrintUnformatted(o) : NULL;
    CHECK_STR(t ? t : "nothing", want);
    cJSON_free(t);
    cJSON_Delete(o);
}

// Tasmota's commands and its answers.
static void tasmota(void)
{
    begin();
    sim_t *d = a_switch(0x1A2B);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready);
    if (!z) {
        return;
    }
    ask("ZbName", "0x1A2B,Attic switch", "{\"0x1A2B\":{\"Name\":\"Attic switch\"}}");
    ask("zbname", "Attic switch,Lamp,2", "{\"0x1A2B\":{\"Name\":\"Attic switch\",\"Names\":{\"2\":\"Lamp\"}}}");
    ask("ZbName", "1,Fan,1",
        "{\"0x1A2B\":{\"Name\":\"Attic switch\",\"Names\":{\"1\":\"Fan\",\"2\":\"Lamp\"}}}");
    ask("ZbName", "1,x,7", "{\"ZbName\":\"Unknown endpoint\"}");

    // An endpoint's name addresses that endpoint; keys in any case.
    ask("ZbSend", "{\"device\":\"Lamp\",\"send\":{\"Power\":\"toggle\"}}", "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->ep[1].power == 1 && d->ep[0].power == 0);
    ask("ZbSend", "{\"Device\":\"0x1A2B\",\"Endpoint\":\"0x02\",\"Send\":\"0006!00/\"}", "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->ep[1].power == 0);
    ask("ZbSend", "{\"Device\":\"Attic switch\",\"Send\":{\"Power\":true}}", "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->ep[0].power == 1);
    // As the page gives it to be copied, where a name is there twice.
    char line[96], ieee[17];
    zb_ieee_text(ieee, z->ieee);
    snprintf(line, sizeof(line), "{\"Device\":\"0x%s\",\"Endpoint\":2,\"Send\":{\"Power\":1}}", ieee);
    ask("ZbSend", line, "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->ep[1].power == 1 && d->ep[0].power == 1);
    ask("ZbSend", "{\"Device\":\"Attic switch\",\"Endpoint\":2,\"Send\":{\"Power\":0}}", "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->ep[1].power == 0 && d->ep[0].power == 1);
    d->questions = 0;
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Read\":{\"Power\":true}}", "{\"ZbSend\":\"Done\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Cluster\":6,\"Read\":0}", "{\"ZbSend\":\"Done\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Cluster\":\"0x0006\",\"Read\":[0,1]}", "{\"ZbSend\":\"Done\"}");
    run(1000);
    CHECK(d->questions == 2); // the first two are the same one
    ask("ZbSend", "{\"Group\":100,\"Send\":{\"Power\":1}}", "{\"ZbSend\":\"Done\"}");

    ask("ZbSend", "nonsense", "{\"ZbSend\":\"Invalid JSON\"}");
    ask("ZbSend", "{\"Device\":\"Nobody\",\"Send\":{\"Power\":1}}", "{\"ZbSend\":\"Unknown device\"}");
    ask("ZbSend", "{\"Send\":{\"Power\":1}}", "{\"ZbSend\":\"Unknown device\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Endpoint\":1,\"Send\":{\"Power\":1}}",
        "{\"ZbSend\":\"Conflicting destination endpoints\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Send\":{\"Pow\":1}}", "Unrecognized zigbee command: Pow");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Send\":{\"Power\":1,\"Dimmer\":3}}", "Only 1 command allowed (2)");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Send\":\"0006:00\"}", "{\"ZbSend\":\"Wrong delimiter for payload\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Send\":\"0006!00/1\"}", "{\"ZbSend\":\"Invalid parameter\"}");
    ask("ZbSend", "{\"Device\":\"Lamp\",\"Write\":{\"Nonsense\":1}}", "{\"ZbSend\":\"Unknown attribute\"}");

    run(1000);
    ask("ZbSwitch", "{\"Lamp\":0}", "device:Lamp targetValue:0 currentValue:0 already synced");
    ask("ZbSwitch", "{\"Lamp\":1}", "ZbSend {\"device\":\"Lamp\", \"send\":{\"Power\":\"1\"}}");
    run(1000);
    CHECK(d->ep[1].power == 1);
    ask("ZbSwitch", "{\"Lamp\":2}", "ZbSend {\"device\":\"Lamp\", \"send\":{\"Power\":\"2\"}}");
    ask("ZbSwitch", "{\"Nobody\":1}", "{\"ZbSwitch\":\"Unknown device\"}");
    ask("ZbGroup", "{\"100\":0}", "ZbSend {\"group\":100, \"send\":{\"Power\":\"0\"}}");
    run(1000);

    ask("ZbStatus1", "", "{\"ZbStatus1\":[{\"Device\":\"0x1A2B\",\"Name\":\"Attic switch\"}]}");
    ask("ZbStatus", "", "{\"ZbStatus1\":[{\"Device\":\"0x1A2B\",\"Name\":\"Attic switch\"}]}");
    ask("ZbStatus2", "Lamp",
        "{\"ZbStatus2\":[{\"Device\":\"0x1A2B\",\"Name\":\"Attic switch\",\"Names\":{\"1\":\"Fan\",\"2\":\"Lamp\"},"
        "\"IEEEAddr\":\"0xA291806F5E4D3C2B\",\"ModelId\":\"TS0002\",\"Manufacturer\":\"_TZ3000_madeup00\","
        "\"Endpoints\":[1,2]}]}");
    cJSON *o = zb_cmnd("ZbStatus3", "1");
    char *t = cJSON_PrintUnformatted(o);
    CHECK(strstr(t, "\"Power\":0,") && strstr(t, "\"Power2\":0") && strstr(t, "\"Reachable\":true,\"LastSeen\":0,"));
    cJSON_free(t);
    cJSON_Delete(o);
    ask("ZbStatus3", "", "{\"ZbStatus3\":\"Unknown device\"}");
    ask("ZbStatus0", "", "{\"ZbStatus0\":{\"Device\":\"0x0000\",\"IEEEAddr\":\"0x00124B00DEADBEEF\",\"TotalDevices\":1}}");
    ask("ZbPermitJoin", "1", "{\"ZbPermitJoin\":\"Done\"}");
    CHECK(zb_net_permit_left() == 60);
    CHECK(!zb_cmnd("Power", "1") && !zb_cmnd("ZbStatus9", ""));
    zb_net_stop();
}

// A device takes the address another one had, and speaks: what was on its way
// to the first isn't for that one.
static void taken(void)
{
    begin();
    sim_t *d = a_switch(0x1A2B), *n = a_switch(0x1C2D);
    say(d, 1, 0x0006, 0, "18010A00001001");
    say(n, 1, 0x0006, 0, "18020A00001001");
    run(16000);
    zb_dev_t *z = zb_net_by_node(0x1A2B), *y = zb_net_by_node(0x1C2D);
    CHECK(z && z->ready && y && y->ready);
    if (!z || !y) {
        return;
    }
    d->ep[0].power = n->ep[0].power = 1;
    zb_target_t t = {.dev = z, .ep = 1};
    uint32_t v[3] = {0};
    ncp.deliver = 0;
    d->silent = true;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(60);
    d->node = 0x7779;
    n->node = 0x1A2B;
    ncp.deliver = 1;
    uint8_t b[12] = {1};
    zb_wr_t w = zb_wr(b + 1, 11);
    zb_w16(&w, n->node);
    zb_wn(&w, n->ieee, 8);
    zb_w8(&w, 0x8E);
    ncp_incoming(5, n->node, 0, 0x0013, 0, 0, 0, 0, b, 12);
    run(5000);
    CHECK(z->node == 0xFFFF && y->node == 0x1A2B && n->ep[0].power == 1);
    // Both were told about while they still had their old address.
    CHECK(got.events[ZB_EV_NAMING] == 2 && got.naming[0] == 0x1A2B && got.naming[1] == 0x1C2D);
    zb_net_stop();
}

static void trouble(void)
{
    // A stranger speaks: asked who it is, then taken in.
    begin();
    sim_t *d = a_switch(0x1A2B);
    say(d, 1, 0x0006, 0, "18010A00001001");
    say(d, 1, 0x0006, 0, "18020A00001001");
    run(8000);
    zb_dev_t *z = zb_net_by_node(0x1A2B);
    CHECK(z && z->ready && zb_net_count() == 1);
    if (!z) {
        return;
    }

    // When it was heard is told once a minute, however much it says.
    int heard = got.events[ZB_EV_HEARD];
    clock_utc += 60;
    say(d, 1, 0x0006, 0, "18030A00001001");
    say(d, 1, 0x0006, 0, "18040A00001001");
    run(200);
    CHECK(got.events[ZB_EV_HEARD] == heard + 1 && z->seen == clock_utc);

    // A command nobody acknowledges.
    zb_target_t t = {.dev = z, .ep = 1};
    uint32_t v[3] = {1};
    ncp.deliver = 0;
    d->silent = true;
    sent_all = 0;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(15000);
    CHECK(z->failed && sent_all == 1); // and its address looked for
    CHECK(got.events[ZB_EV_HEARD] == heard + 2);
    ncp.deliver = 1;
    d->silent = false;

    // It has a new address.
    uint8_t b[12] = {1};
    const uint8_t lqi = z->lqi;
    zb_wr_t w = zb_wr(b + 1, 11);
    d->node = 0x7777;
    zb_w16(&w, d->node);
    zb_wn(&w, d->ieee, 8);
    zb_w8(&w, 0x8E);
    d->questions = 0;
    ncp_incoming(5, d->node, 0, 0x0013, 0, 0, 0, 0, b, 12); // without a word on its signal
    run(100);
    CHECK(z->node == 0x7777 && z->lqi == lqi);
    run(3000);
    CHECK(z->node == 0x7777 && !z->failed && z->ready && d->questions == 2); // both gangs read
    CHECK(got.events[ZB_EV_HEARD] == heard + 3);

    // A key pressed while it moves: what didn't arrive follows it.
    d->ep[0].power = 0;
    ncp.deliver = 0;
    d->silent = true;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(60);
    d->node = 0x7778;
    d->silent = false;
    ncp.deliver = 1;
    w = zb_wr(b + 1, 11);
    zb_w16(&w, d->node);
    zb_wn(&w, d->ieee, 8);
    zb_w8(&w, 0x8E);
    ncp_incoming(5, d->node, 0, 0x0013, 0, 0, 0, 0, b, 12);
    run(3000);
    CHECK(z->node == 0x7778 && d->ep[0].power == 1 && !z->failed);
    heard = got.events[ZB_EV_HEARD];

    // Removed: told to leave, and not taken back when it speaks again.
    zb_net_remove(z);
    run(1000);
    CHECK(d->leaves == 1 && !zb_net_count() && got.events[ZB_EV_REMOVED] == 1);
    say(d, 1, 0x0006, 0, "18030A00001001");
    run(1000);
    CHECK(d->leaves == 2 && !zb_net_count());
    // Unless it is paired.
    CHECK(join(d) && zb_net_count() == 1);

    // A sleepy device that dozes off in the middle is asked on when it wakes.
    static const uint16_t in[] = {0x0000, 0x0402}, out[] = {0x0019};
    sim_t *p = add_sim(0x4E5F, false, "Made up", "Sleeper");
    add_ep(p, 1, in, 2, out, 1);
    zb_net_permit(60);
    run(200);
    ncp_joined(10, p->node, p->ieee, 1, 0);
    p->sleeping = true;
    run(120000);
    z = zb_net_by_ieee(p->ieee);
    CHECK(z && !z->ready && z->iv.stalled);
    int asked = ncp.sends;
    run(20000);
    CHECK(ncp.sends == asked); // left alone
    p->sleeping = false;
    say(p, 1, 0x0402, 0, "18010A0000295708");
    run(5000);
    CHECK(z->ready && p->reports == 1);

    // Its name is somebody else's address now.
    CHECK(zb_net_by_node(0x4E5F) == z);
    sim_t *q = a_switch(0x4E5F);
    q->ieee[0] = 0x55;
    p->silent = true;
    CHECK(join(q) && z->node == 0xFFFF && zb_net_by_node(0x4E5F) != z);
    zb_net_stop();
}

// Devices of another bridge whose place this one took: only their addresses,
// endpoints and names are known.
static zb_dev_t *brought(sim_t *d, const char *more)
{
    char t[300], id[17];
    zb_ieee_text(id, d->ieee);
    snprintf(t, sizeof(t), "{\"ieee\":\"%s\",\"node\":%u,\"ready\":false,%s}", id, d->node, more);
    cJSON *j = cJSON_Parse(t);
    zb_dev_t *z = zb_dev_from_json(j);
    cJSON_Delete(j);
    CHECK(z && zb_net_add(z));
    return z;
}

// A sensor that 0.8.1 took over and stored. Nobody knows what it is about but
// by its model, and it never says: what it reports has its name all the same.
static void stored_before(void)
{
    begin();
    static const uint16_t in[] = {0x0000, 0x0001, 0x0500};
    sim_t *door = add_sim(0x2B05, false, "_TZ3000_madeup03", "TS0203"), *other = add_sim(0x2B06, false, "Somebody", "Else");
    add_ep(door, 1, in, 3, NULL, 0);
    add_ep(other, 1, in, 3, NULL, 0);
    door->deaf = other->deaf = true;
    zb_dev_t *z = brought(door, "\"model\":\"TS0203\",\"manuf\":\"_TZ3000_madeup03\",\"sleepy\":true,\"battery\":80,\"eps\":[{\"id\":1,\"values\":{\"ZoneStatus\":0}}]");
    zb_dev_t *y = brought(other, "\"model\":\"Else\",\"sleepy\":true,\"eps\":[{\"id\":1}]");
    CHECK(z->zone_type == 0x0015 && y->zone_type == 0xFFFF);
    say(door, 1, 0x0500, 0, "09010001000000" "0000");
    say(other, 1, 0x0500, 0, "09010001000000" "0000");
    run(20000);
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(z->ep[0].values, "Contact");
    CHECK(!z->ready && cJSON_IsNumber(v) && v->valueint == 1);
    CHECK(!cJSON_GetObjectItemCaseSensitive(y->ep[0].values, "Contact") && cJSON_GetObjectItemCaseSensitive(y->ep[0].values, "ZoneStatusChange"));
    say(door, 1, 0x0500, 0, "09020000000000" "0000");
    run(1000);
    CHECK(strstr(got.last, "\"Contact\":0"));
    v = cJSON_GetObjectItemCaseSensitive(z->ep[0].values, "Contact");
    CHECK(v && v->valueint == 0);
    // Stored once more it says so itself.
    cJSON *j = zb_dev_json(z, false);
    CHECK(cJSON_GetObjectItemCaseSensitive(j, "zone")->valueint == 0x15);
    cJSON_Delete(j);
    zb_net_stop();
}

static void moving(void)
{
    begin();
    static const uint16_t in[] = {0x0000, 0x0001}, out[] = {0x0006, 0x0008};
    static const uint16_t climate[] = {0x0000, 0x0001, 0x0402};
    sim_t *d = a_switch(0x1A2B), *far = a_switch(0x1A2C);
    sim_t *remote = add_sim(0x2B01, false, "_TZ3000_madeup02", "TS0044");
    add_ep(remote, 2, in, 2, out, 2);
    sim_t *sensor = add_sim(0x2B02, false, "SONOFF", "SNZB-02D");
    add_ep(sensor, 1, climate, 3, NULL, 0);
    remote->silent = sensor->silent = true; // asleep
    zb_dev_t *z = brought(d, "\"name\":\"Hall\",\"sleepy\":false,\"eps\":[{\"id\":1},{\"id\":2,\"name\":\"Porch\"}]");
    zb_dev_t *y = brought(far, "\"sleepy\":false,\"eps\":[{\"id\":1},{\"id\":2}]");
    zb_dev_t *r = brought(remote, "\"sleepy\":true,\"battery\":80,\"eps\":[{\"id\":2,\"name\":\"Remote/2\"}]");
    zb_dev_t *s = brought(sensor, "\"sleepy\":true,\"battery\":70,\"eps\":[{\"id\":1}]");
    got.messages = got.commands = got.values = 0;

    // At once, before anything is known of them: commands, presses, reports.
    zb_target_t t = {.dev = z, .ep = 2};
    uint32_t v[3] = {1};
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(300);
    CHECK(d->ep[1].power == 1);
    say(remote, 2, 0x0006, 0, "0121FD01");
    run(60);
    CHECK(got.commands == 1);
    CHECK_STR(got.topic, "Remote/2");
    say(sensor, 1, 0x0402, 0, "18220A0000296608");
    run(60);
    double temperature = 0;
    const cJSON *value = zb_dev_value(s, 1, "Temperature");
    temperature = cJSON_IsNumber(value) ? value->valuedouble : 0;
    CHECK(temperature > 21.4 && temperature < 21.6);

    // The rest is asked for by itself, of those that are awake.
    run(30000);
    CHECK(z->ready && y->ready && d->binds > 0 && zb_ep_has(&z->ep[0], 0x0006, false));
    CHECK_STR(z->name, "Hall");
    CHECK_STR(z->ep[1].name, "Porch");
    CHECK(!r->ready && !s->ready && r->battery == 80);
    remote->silent = false; // it wakes up
    say(remote, 2, 0x0006, 0, "0122FD00");
    run(30000);
    CHECK(r->ready);
    CHECK_STR(r->ep[0].name, "Remote/2");
    zb_net_stop();
}

static void mapping(void)
{
    begin();
    CHECK(zb_net_map()->at == 0);
    sim_t *a = a_switch(0xB222), *b = a_switch(0xB333), *c = a_switch(0xB444);
    a->neighbors[0] = 0x0000;
    a->neighbors[1] = 0xB333;
    b->neighbors[0] = 0xB222;
    b->neighbors[1] = 0xB444; // not in our list, found on the way
    c->neighbors[0] = 0xB333;
    CHECK(join(a) && join(b));
    CHECK(zb_net_map_scan() && !zb_net_map_scan());
    CHECK(zb_net_map()->running);
    run(15000);
    const zb_map_t *m = zb_net_map();
    CHECK(!m->running && m->at == clock_utc && m->asked == 3 && m->total == 3 && m->n_silent == 0);
    bool ab = false, bc = false, cb = false, route = false, parent = false;
    for (int i = 0; i < m->n_links; i++) {
        const zb_link_t *l = &m->links[i];
        ab |= l->from == 0xB222 && l->to == 0xB333 && l->lqi == 151 && l->rel == 2;
        parent |= l->from == 0xB222 && l->to == 0x0000 && l->rel == 0;
        bc |= l->from == 0xB333 && l->to == 0xB444;
        cb |= l->from == 0xB444 && l->to == 0xB333;
    }
    for (int i = 0; i < m->n_routes; i++) {
        route |= m->routes[i].from == 0xB444 && m->routes[i].to == 0 && m->routes[i].via == 0xB333;
        CHECK(m->routes[i].to != 0x9999);
    }
    CHECK(ab && bc && cb && route && parent);

    // A router that is off is named, and doesn't stop the rest.
    b->silent = true;
    CHECK(zb_net_map_scan());
    run(30000);
    m = zb_net_map();
    CHECK(!m->running && m->n_silent == 1 && m->silent[0] == 0xB333);
    zb_net_stop();
}

// Who is there and who isn't: only what a device says or confirms tells.
static void there_or_not(void)
{
    begin();
    ncp.zdo_passes = true;
    sim_t *a = a_switch(0xB222), *b = a_switch(0xB333);
    a->neighbors[0] = b->neighbors[0] = 0x0000;
    zb_dev_t *x = join(a), *y = join(b);
    CHECK(x && y && x->ready && y->ready);
    if (!x || !y) {
        return;
    }
    // Without power.
    b->silent = true;
    ncp.off = 0xB333;
    zb_target_t t = {.dev = y, .ep = 1};
    uint32_t v[3] = {1};
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(15000);
    CHECK(y->failed);
    const int64_t seen = y->seen;
    const int heard = got.events[ZB_EV_HEARD];
    clock_utc += 300;
    // Questions leave the radio, and nobody confirms or answers them.
    zb_net_ping(y);
    run(20000);
    CHECK(y->failed);
    CHECK(zb_net_map_scan());
    run(30000);
    CHECK(!zb_net_map()->running && zb_net_map()->n_silent == 1 && zb_net_map()->silent[0] == 0xB333);
    CHECK(y->failed && y->seen == seen && !x->failed);
    CHECK(got.events[ZB_EV_HEARD] <= heard + 1); // the other one

    // Somebody else tells its address, as a parent does for a sleeping child.
    uint8_t b2[13] = {9, 0};
    zb_wr_t w = zb_wr(b2 + 2, 11);
    zb_wn(&w, b->ieee, 8);
    zb_w16(&w, 0xB333);
    ncp_incoming(5, 0xB222, 0, 0x8000, 0, 0, 200, -50, b2, 12);
    run(100);
    CHECK(y->failed && y->seen == seen && y->lqi != 200);
    // Now it does so itself.
    ncp_incoming(5, 0xB333, 0, 0x8000, 0, 0, 200, -50, b2, 12);
    run(100);
    CHECK(!y->failed && y->seen == clock_utc);

    // A weak link: our answer to what it just said gets lost, and nobody is
    // told that it is gone, nor is the whole network asked for it.
    b->silent = false;
    sent_all = 0;
    say(b, 1, 0x0000, 0, "08010A0100204E");
    run(20000);
    CHECK(!y->failed && !sent_all);
    // A command that gets lost says so all the same.
    b->silent = true;
    say(b, 1, 0x0000, 0, "08020A0100204E");
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(15000);
    CHECK(y->failed && sent_all == 1);
    // And whatever gets lost when it hasn't been heard for a while.
    ncp.off = 0;
    b->silent = false;
    say(b, 1, 0x0000, 0, "08030A0100204E");
    run(40000);
    CHECK(!y->failed);
    b->silent = true;
    ncp.off = 0xB333;
    CHECK(zb_net_groups_ask(y, 1));
    run(15000);
    CHECK(y->failed && sent_all == 2);
    zb_net_stop();
}

static void busy_line(void)
{
    // Six devices at once over a bad line.
    begin();
    ncp.lose_percent = 3;
    ncp.garble_percent = 3;
    zb_net_permit(200);
    run(500);
    for (int i = 0; i < 6; i++) {
        sim_t *d = a_switch((uint16_t)(0x1100 + 0x111 * i));
        ncp_joined(10, d->node, d->ieee, 1, 0);
        run(100);
    }
    run(90000);
    int ready = 0;
    for (zb_dev_t *d = zb_net_devices(); d; d = d->next) {
        ready += d->ready && d->n_ep == 2 && !strcmp(d->model, "TS0002");
    }
    CHECK(ready == 6);
    zb_net_stop();
}

static bool in_the_dark(uint16_t node)
{
    return node >= 0x1100 && node < 0x1100 + 8;
}

// Everything in a large home switched at once, some of it without power.
static void crowd(void)
{
    enum { HOME = 64 };
    sim_t *d[HOME];
    int had[HOME] = {0};
    begin();
    zb_net_permit(250);
    run(500);
    for (int i = 0; i < HOME; i++) {
        d[i] = a_switch((uint16_t)(0x1100 + i));
        ncp_joined(10, d[i]->node, d[i]->ieee, 1, 0);
        run(3000);
        if (i % 30 == 29) {
            zb_net_permit(250);
        }
    }
    run(60000);
    CHECK(zb_net_count() == HOME);
    for (int i = 0; i < 8; i++) {
        d[i]->silent = true;
    }
    ncp.away = in_the_dark;
    const uint32_t v[2][3] = {{0}, {1}};
    for (int round = 0; round < 3; round++) {
        // Twice there and back in no time: only how it ends goes out.
        const int times = round == 2 ? 5 : 1, last = round == 1 ? 0 : 1;
        for (int k = 0; k < times; k++) {
            for (int i = 0; i < HOME; i++) {
                for (uint8_t ep = 1; ep <= 2; ep++) {
                    zb_target_t t = {.dev = zb_net_by_node(d[i]->node), .ep = ep};
                    CHECK(t.dev && zb_net_command(&t, "Power", v[(last + times - 1 - k) % 2], 1) == NULL);
                }
            }
        }
        run(9500);
        int right = 0;
        for (int i = 8; i < HOME; i++) {
            for (int e = 0; e < 2; e++) {
                right += d[i]->ep[e].power == last;
            }
            if (round == 2) {
                CHECK(d[i]->commands - had[i] <= 4);
            }
            had[i] = d[i]->commands;
        }
        CHECK(right == 2 * (HOME - 8));
        run(20000);
        int known = 0; // they don't tell by themselves here: each was asked
        for (int i = 8; i < HOME; i++) {
            for (int e = 0; e < 2; e++) {
                const cJSON *p = zb_dev_value(zb_net_by_node(d[i]->node), (uint8_t)(e + 1), "Power");
                known += p && p->valueint == last;
            }
        }
        if (known != right) {
            printf("round %d: %d switched, %d known of %d\n", round, right, known, 2 * (HOME - 8));
        }
        CHECK(known == right);
    }
    int faulty = 0;
    for (int i = 0; i < 8; i++) {
        faulty += zb_net_by_node(d[i]->node)->failed;
    }
    CHECK(faulty == 8);
    zb_net_stop();
}

// Three of them have no power.
static bool dead_ones(uint16_t node)
{
    return node >= 0x1200 && node < 0x1203;
}

// Homebridge starts and reads every key of the home within two seconds, over a
// mesh where a message and its answer take longer than LATE_MS.
static void all_asked(void)
{
    enum { HOME = 24, DEAD = 3 };
    static const char *const POWER[] = {"Power"};
    sim_t *d[HOME];
    zb_dev_t *z[HOME];
    begin();
    zb_net_permit(250);
    run(500);
    for (int i = 0; i < HOME; i++) {
        d[i] = a_switch((uint16_t)(0x1200 + i));
        ncp_joined(10, d[i]->node, d[i]->ieee, 1, 0);
        run(3000);
    }
    run(60000);
    CHECK(zb_net_count() == HOME);
    static const struct {
        uint32_t air_ms, within;
        int narrow, lost;
    } MESH[] = {{300, 15000, 3, 0}, {1500, 45000, 6, 0}, {1200, 45000, 4, 0}, {2000, 60000, 5, 0}};
    for (size_t k = 0; k < sizeof(MESH) / sizeof(MESH[0]); k++) {
        run(40000); // nobody was heard just now
        ncp.narrow = MESH[k].narrow;
        ncp.air_ms = MESH[k].air_ms;
        ncp.crowded = 0;
        ncp.away = dead_ones;
        const uint8_t on = !(k % 2);
        for (int i = 0; i < HOME; i++) {
            z[i] = zb_net_by_node(d[i]->node);
            d[i]->questions = d[i]->commands = 0;
            d[i]->silent = i < DEAD;
            d[i]->ep[0].power = d[i]->ep[1].power = on; // which nobody was told
        }
        for (int i = 0; i < 2 * HOME; i++) {
            const zb_target_t t = {.dev = z[i % HOME], .ep = (uint8_t)(1 + i / HOME)};
            CHECK(!zb_net_read(&t, POWER, 1) && !zb_net_read(&t, POWER, 1)); // and some twice
            run(40);
        }
        // Somebody presses a key meanwhile, of a switch that is to be asked, too.
        const zb_target_t t = {.dev = z[HOME - 1], .ep = 2};
        const uint32_t v[3] = {!on};
        const int asked = d[HOME - 1]->questions;
        CHECK(!zb_net_command(&t, "Power", v, 1));
        run(150);
        CHECK(d[HOME - 1]->ep[1].power == !on && d[HOME - 1]->questions == asked);
        run(MESH[k].within);
        int known = 0, faulty = 0;
        for (int i = DEAD; i < HOME; i++) {
            faulty += z[i]->failed;
            for (int e = 0; e < 2; e++) {
                const cJSON *p = zb_dev_value(z[i], (uint8_t)(e + 1), "Power");
                known += p && p->valueint == d[i]->ep[e].power;
            }
        }
        if (known != 2 * (HOME - DEAD) || faulty || ncp.crowded > MESH[k].lost) {
            printf("mesh %d: %d of %d known, %d failed, %d lost\n", (int)k, known, 2 * (HOME - DEAD), faulty, ncp.crowded);
        }
        CHECK(known == 2 * (HOME - DEAD) && !faulty && ncp.crowded <= MESH[k].lost);
        run(40000);
        for (int i = 0; i < DEAD; i++) {
            CHECK(z[i]->failed);
        }
        CHECK(d[DEAD]->questions == 2); // asked once each, however often it was wanted
    }
    // One that is lost twice arrives after all, and nobody is at fault.
    ncp.narrow = 0;
    ncp.air_ms = 0;
    run(40000);
    zb_target_t t = {.dev = z[5], .ep = 1};
    ncp.off = d[5]->node;
    d[5]->silent = true;
    CHECK(!zb_net_read(&t, POWER, 1));
    run(1000);
    d[5]->questions = 0;
    run(5000);
    CHECK(z[5]->failed); // as before: nothing was heard of it
    ncp.off = 0;
    d[5]->silent = false;
    run(9000);
    CHECK(!z[5]->failed && d[5]->questions >= 1);
    // The queue is full of questions: every command still finds a place, and
    // an answer, too.
    ncp.refuse_sends = true;
    int taken = 0;
    for (int i = 0; i < 400; i++) {
        t = (zb_target_t){.dev = z[DEAD + i % (HOME - DEAD)], .ep = 1};
        const uint8_t what[2] = {(uint8_t)(i / (HOME - DEAD)), 0x40};
        const char *why = zb_net_frame(&t, 0x0006, 0, false, false, ZCL_READ, what, 2);
        taken += !why;
        CHECK(!why || !strcmp(why, "busy"));
    }
    CHECK(taken >= 150 && taken < 400);
    for (int i = DEAD; i < HOME; i++) {
        for (uint8_t e = 1; e <= 2; e++) {
            const uint32_t v[3] = {i & 1};
            t = (zb_target_t){.dev = z[i], .ep = e};
            CHECK(!zb_net_command(&t, "Power", v, 1));
        }
    }
    ncp.refuse_sends = false;
    run(9000);
    for (int i = DEAD; i < HOME; i++) {
        CHECK(d[i]->ep[0].power == (i & 1) && d[i]->ep[1].power == (i & 1));
    }
    zb_net_stop();
}

// The radio is lent for an update, which costs a CC2652 its link keys: they
// are read while it still answers.
static zb_link_key_t lent[4];
static int n_lent;

static int a_link(zb_link_key_t *out, int max)
{
    CHECK(max == 4 && !zb_net_held());
    out[0].rx = 77;
    return 1;
}

// A lamp by itself, told what goes out in that order.
typedef struct {
    int on, level, mode, a, b;  // a and b: warmth; x and y; hue and saturation
} light_t;
static struct {
    uint16_t node, group;
    light_t is;
    int sent, levels, colors, last_level;
    uint32_t last_ms, first_ms;
    void (*was)(const zb_aps_out_t *m);
} air;

static void does(light_t *l, uint16_t cluster, uint8_t cmd, const uint8_t *p)
{
    if (cluster == 0x0006) {
        l->on = cmd == 2 ? !l->on : cmd;
    } else if (cluster == 0x0008 && cmd == 4) {
        l->on = p[0] > 0;
        l->level = p[0] ? p[0] : l->level;
    } else if (cluster == 0x0008 && cmd == 6) { // a step
        l->level = l->on ? (l->level + p[1] - 1) % 254 + 1 : l->level;
    } else if (cluster == 0x0300 && l->on) {
        const int n = cmd == 0x07 ? 2 : 1;
        l->a = cmd == 0x03 ? l->a : cmd == 0x0A || cmd == 0x07 ? p[0] | p[1] << 8 : p[0];
        l->b = cmd == 0x03 ? p[0] : cmd == 0x07 ? p[n] | p[n + 1] << 8 : cmd == 0x06 ? p[1] : cmd == 0x0A ? 0 : l->b;
        l->mode = cmd == 0x0A || cmd == 0x07 ? cmd : 6;
    }
}

static void on_air(const zb_aps_out_t *m)
{
    if ((m->to == ZB_TO_NODE ? m->dst == air.node : m->to == ZB_TO_GROUP && m->dst == air.group) && m->len >= 3 && (m->data[0] & 3) == 1) {
        does(&air.is, m->cluster, m->data[2], m->data + 3);
        air.sent++;
        air.levels += m->cluster == 0x0008;
        air.colors += m->cluster == 0x0300;
        air.last_level = m->cluster == 0x0008 ? m->data[3] : air.last_level;
        air.first_ms = air.sent == 1 ? ncp.clock : air.first_ms;
        air.last_ms = ncp.clock;
    }
    air.was(m);
}

static void does_too(light_t *l, const char *name, uint32_t a, uint32_t b)
{
    uint8_t p[32];
    zb_wr_t w = zb_wr(p, sizeof(p));
    uint16_t cluster;
    uint8_t cmd;
    CHECK(zb_command_build(name, (uint32_t[3]){a, b}, 2, &cluster, &cmd, &w));
    does(l, cluster, cmd, p);
}

// A slider in an app sends more than a lamp can follow: of brightnesses,
// colours and the like only the newest goes on, and it ends as it was meant.
static void sliding(void)
{
    static const uint16_t in[] = {0x0000, 0x0004, 0x0006, 0x0008, 0x0300};
    begin();
    sim_t *d = add_sim(0x4004, true, "_TZ3000_madeup20", "TS0502B");
    add_ep(d, 1, in, 5, NULL, 0);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready);
    if (!z) {
        return;
    }
    const zb_target_t one = {.dev = z, .ep = 1}, all = {.group = 100};
    CHECK(!zb_net_group_member(z, 1, 100, true));
    run(3000);
    air.was = ncp.on_send;
    ncp.on_send = on_air;
    air.node = d->node;
    air.group = 100;
#define SEND(t, name, ...) CHECK(!zb_net_command(&(t), name, (uint32_t[3]){__VA_ARGS__}, 2))
#define FRESH() (air.sent = air.levels = air.colors = 0)

    // Four in a second, as Homebridge sends them, and twenty.
    static const struct {
        int n;
        uint32_t every, most;
    } HAND[] = {{4, 200, 4}, {20, 50, 5}, {40, 10, 5}};
    for (size_t k = 0; k < sizeof(HAND) / sizeof(HAND[0]); k++) {
        run(2000);
        FRESH();
        const uint32_t t = ncp.clock;
        for (int i = 1; i <= HAND[k].n; i++) {
            SEND(one, "Dimmer", (uint32_t)(5 * i));
            SEND(one, "CT", (uint32_t)(200 + i));
            run(HAND[k].every);
        }
        const uint32_t end = ncp.clock;
        run(400);
        CHECK(air.first_ms - t <= 60); // the first at once
        if (air.levels > (int)HAND[k].most || air.colors > (int)HAND[k].most) {
            printf("hand %d: %d and %d sent, the last after %u\n", (int)k, air.levels, air.colors, (unsigned)(air.last_ms - t));
        }
        CHECK(air.levels <= (int)HAND[k].most && air.colors <= (int)HAND[k].most);
        CHECK(air.colors >= 2);
        CHECK(air.is.level == 5 * HAND[k].n && air.is.a == 200 + HAND[k].n && (int32_t)(air.last_ms - end) <= 350);
        CHECK(d->ep[0].level == 5 * HAND[k].n && d->ep[0].ct == 200 + HAND[k].n);
        run(2500);
        const cJSON *v = zb_dev_value(z, 1, "Dimmer");
        CHECK(v && v->valueint == 5 * HAND[k].n); // and read back
    }
    // Off comes at once and stays, whatever was on its way.
    FRESH();
    SEND(one, "Dimmer", 100);
    SEND(one, "CT", 300);
    run(100);
    SEND(one, "Dimmer", 120);
    run(60);
    SEND(one, "Power", 0);
    run(120);
    CHECK(!air.is.on && !d->ep[0].power && air.last_level == 120);
    run(3000);
    CHECK(!air.is.on);
    // Each step counts, and the other way, and the other way again.
    FRESH();
    for (int i = 0; i < 6; i++) {
        SEND(one, "DimmerStepUp", 10, 0);
        SEND(one, "Power", 2);
    }
    run(6000);
    CHECK(air.sent == 12);
    // A group: routers remember 9 broadcasts in 9 seconds, so before, the
    // brightness somebody left it at came up to 9 seconds later, or never.
    run(10000);
    FRESH();
    for (int i = 1; i <= 60; i++) {
        SEND(all, "Dimmer", (uint32_t)(4 * i));
        run(50);
    }
    const uint32_t end = ncp.clock;
    run(1100);
    CHECK(air.levels <= 5 && air.is.level == 240 && (int32_t)(air.last_ms - end) <= 1000);
    // One lamp of it is switched off right after, and stays off.
    SEND(all, "Dimmer", 50);
    run(100);
    SEND(all, "Dimmer", 60);
    SEND(one, "Power", 0);
    run(4000);
    CHECK(!air.is.on && air.is.level == 60);

    // It didn't get one: tried again is what is wanted by then.
    run(10000);
    SEND(one, "Dimmer", 10);
    run(1000);
    FRESH();
    ncp.off = d->node;
    SEND(one, "Dimmer", 20);
    run(30);
    SEND(one, "Dimmer", 30);
    for (int i = 0; i < 1000 && air.levels < 1; i++) {
        run(10);
    }
    ncp.off = 0;
    run(8000);
    CHECK(d->ep[0].level == 30 && air.last_level == 30 && !z->failed);
    CHECK(air.levels == 2);
    // A slider for a lamp without power doesn't go on for good.
    ncp.off = d->node;
    for (int i = 0; i < 300 && !z->failed; i++) {
        SEND(one, "Dimmer", (uint32_t)(1 + i % 200));
        run(100);
    }
    CHECK(z->failed);
    ncp.off = 0;
    run(30000);

    // Whatever comes in whatever order: the same light as if each had been
    // carried out in its turn.
    srand(7);
    int wrong = 0, least = 0, meant = 0;
    for (int round = 0; round < 4000; round++) {
        const bool mixed = round % 5 == 0, white = round % 2; // hue alone means nothing after white
        light_t want = air.is;
        FRESH();
        const int n = 2 + rand() % 14;
        int groups = 0;
        for (int i = 0; i < n; i++) {
            static const char *const CMD[] = {"Dimmer", "Dimmer", "Dimmer", "CT", "CT", "Color", "HueSat", "Hue", "Sat", "Power", "DimmerStepUp"};
            int c = rand() % 11;
            c = white && c > 4 && c < 9 ? 3 : !white && (c == 3 || c == 4 || c == 5) ? 7 : c;
            const uint32_t a = c < 3 ? (uint32_t)(rand() % 8 ? 1 + rand() % 254 : 0) : c == 9 ? (uint32_t)(rand() % 3) : (uint32_t)(1 + rand() % 250);
            const uint32_t b = c == 10 ? 0 : (uint32_t)(1 + rand() % 250);
            const bool g = mixed && groups < 4 && rand() % 3 == 0;
            groups += g;
            does_too(&want, CMD[c], a, b);
            CHECK(!zb_net_command(g ? &all : &one, CMD[c], (uint32_t[3]){a, b}, 2));
            if (rand() % 3 == 0) {
                run((uint32_t)(rand() % 400));
            }
        }
        run(mixed ? 14000 : 5000);
        meant += n;
        least += air.sent;
        const light_t *is = &air.is;
        if (is->on != want.on || is->level != want.level || is->mode != want.mode || is->a != want.a || is->b != want.b) {
            if (!wrong++) {
                printf("round %d: %d %d %d %d %d, meant %d %d %d %d %d\n", round, is->on, is->level, is->mode, is->a, is->b, want.on, want.level,
                       want.mode, want.a, want.b);
            }
            air.is = want;
        }
    }
    CHECK(!wrong);
    CHECK(least < meant * 9 / 10);
#undef SEND
#undef FRESH
    zb_net_stop();
}

// One more way to a device, by a router beside it. What may not be done twice
// goes one way only, and what the device says by both is told once.
static struct {
    uint16_t node;
    int sent, asked;            // over Zigbee: commands to it, and all else
    uint8_t seq;                // of the last one
    char log[600];
    void (*was)(const zb_aps_out_t *m);
    bool deaf_ends;             // it gets everything, and we aren't told so
} z_way;

static void on_way(const zb_aps_out_t *m)
{
    if (m->to == ZB_TO_NODE && m->dst == z_way.node && m->profile && (m->data[0] & 3) == 1) {
        z_way.sent++;
        const size_t n = strlen(z_way.log);
        snprintf(z_way.log + n, sizeof(z_way.log) - n, "%s%X:%X", n ? " " : "", m->cluster, m->data[2]);
    } else if (m->to == ZB_TO_NODE && m->dst == z_way.node) {
        z_way.asked++;
    }
    z_way.seq = m->to == ZB_TO_NODE && m->dst == z_way.node && m->profile ? m->data[1] : z_way.seq;
    z_way.was(m);
}

static bool out_of_reach(uint16_t node)
{
    return node == z_way.node || (node & 0xFFF0) == 0x6000;
}

static void way_new(void)
{
    z_way.sent = z_way.asked = sent_all = 0;
    z_way.log[0] = other.log[0] = 0;
    other.asked = other.refused = other.sent = 0;
    got.values = got.messages = 0;
}

static int value_of(zb_dev_t *z, const char *name)
{
    const cJSON *v = zb_dev_value(z, 1, name);
    return v ? v->valueint : -1;
}

static void close_door(sim_t *d, bool closed)
{
    ncp.away = closed ? out_of_reach : NULL;
    d->closed = closed;
}

// A lamp with a router beside it, and whether its reports go there as well.
static zb_dev_t *lamp_beside(sim_t **d, bool ties)
{
    static const uint16_t in[] = {0x0000, 0x0004, 0x0006, 0x0008, 0x0300};
    begin();
    memset(&other, 0, sizeof(other));
    memset(&z_way, 0, sizeof(z_way));
    *d = add_sim(0x4004, true, "_TZ3000_madeup20", "TS0502B");
    add_ep(*d, 1, in, 5, NULL, 0);
    sim_beside = beside;
    zb_dev_t *z = join(*d);
    CHECK(z && z->ready && !z->tie);
    if (!z || !zb_dev_way(z, BY)) {
        return NULL;
    }
    z_way.node = (*d)->node;
    z_way.was = ncp.on_send;
    ncp.on_send = on_way;
    other.there = true;
    other.takes = 100;
    (*d)->refuses_ties = ties ? 0 : 0x84;
    run(10000);
    CHECK(z->tie && z->tie->done && (*d)->n_tied == (ties ? 3 : 0));
    (*d)->refuses_ties = 0;
    return z;
}

#define SEND(name, ...) CHECK(!zb_net_command(&t, name, (uint32_t[3]){__VA_ARGS__}, 1))

static void another_way(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, false);
    if (!z) {
        return;
    }
    const zb_target_t t = {.dev = z, .ep = 1};

    // Zigbee works: nobody else is asked.
    way_new();
    SEND("Power", 1);
    run(3000);
    CHECK(z_way.sent == 1 && !other.asked && value_of(z, "Power") == 1 && !z->way->lost && d->commands);

    // It doesn't. Over the other way the lamp is asked first, told then, and
    // asked again how it is now; nothing goes over Zigbee any more.
    close_door(d, true);
    way_new();
    const uint32_t since = z->heard_ms;
    clock_utc += 600;
    SEND("Power", 0);
    run(10000);
    CHECK_STR(z_way.log, "6:0");
    CHECK_STR(other.log, "?6:0 6:0 ?6:0");
    CHECK(!z_way.asked && !sent_all && !d->ep[0].power && !value_of(z, "Power"));
    CHECK(!z->failed && z->way->lost && z->way->reached && z->heard_ms == since && z->seen == clock_utc);

    // What follows takes that way from the start, toggles and steps as they are.
    way_new();
    d->commands = 0;
    SEND("Power", 2);
    run(3000);
    SEND("Dimmer", 90);
    run(3000);
    SEND("DimmerUp", 0);
    run(3000);
    CHECK(!z_way.sent && !z_way.asked && d->commands == 3 && d->ep[0].power == 1 && value_of(z, "Dimmer") == 90);
    CHECK_STR(other.log, "6:2 ?6:0 8:4 ?8:0 8:6 ?8:0");
    // Questions somebody asks, too.
    way_new();
    d->ep[0].ct = 333;
    SEND("CT", 333);
    run(100);
    CHECK(!zb_net_read(&t, (const char *[]){"Dimmer"}, 1));
    run(4000);
    CHECK(!z_way.sent && !z_way.asked && value_of(z, "CT") == 333 && strstr(other.log, "?8:0"));

    // It had got the command, and only the word of that was lost: not again.
    close_door(d, false);
    say(d, 1, 0x0006, 0, "18010A00001001");
    run(500);
    CHECK(!z->way->lost && !z->way->reached);
    ncp.away = out_of_reach; // what we send passes, and nobody confirms it
    way_new();
    d->commands = 0;
    d->ep[0].power = 1;
    SEND("Power", 0);
    run(400);
    d->ep[0].power = 0;
    run(8000);
    CHECK(d->commands == 1 && z_way.sent == 1 && !strstr(other.log, " 6:0 ") && !value_of(z, "Power"));

    // It answers, and only the radio says that nothing was delivered: then it
    // has it, and nobody else is asked, for a command or a question.
    char said[24];
    way_new();
    z->way->lost = z->way->reached = false;
    d->commands = 0;
    d->ep[0].power = 1;
    SEND("Power", 0);
    run(200);
    snprintf(said, sizeof(said), "18%02X0B0000", z_way.seq);
    say(d, 1, 0x0006, 0, said);
    run(9000);
    CHECK(d->commands == 1 && !d->ep[0].power && !value_of(z, "Power"));
    CHECK(z_way.sent == 1 && z_way.asked == 1 && !other.asked && !z->way->lost && !z->failed);
    way_new();
    CHECK(!zb_net_read(&t, (const char *[]){"Dimmer"}, 1));
    run(9000);
    CHECK(z_way.asked == 1 && got.values == 1 && !other.asked && !z->way->lost && !z->failed);
    // An answer to something else says nothing of this one, nor does a report
    // that happens to have its number, or the same of another key.
    for (int k = 0; k < 3; k++) {
        way_new();
        z->way->lost = z->way->reached = false;
        d->silent = true;
        CHECK(!zb_net_read(&t, (const char *[]){"Dimmer"}, 1));
        run(200);
        snprintf(said, sizeof(said), k == 1 ? "18%02X0A00002005" : "18%02X010000002005", k ? z_way.seq : z_way.seq ^ 1);
        say(d, k == 2 ? 2 : 1, 0x0008, 0, said);
        d->silent = false;
        run(9000);
        CHECK(z_way.asked == 1 && other.asked >= 1 && z->way->lost && !z->failed);
    }

    // A toggle whose fate nobody knows isn't sent again, whatever else could
    // carry it. The lamp is asked how it is instead.
    way_new();
    z->way->lost = z->way->reached = false;
    z->way->sure = 0;
    close_door(d, true);
    d->commands = 0;
    d->ep[0].power = 1;
    SEND("Power", 2);
    run(8000);
    CHECK_STR(z_way.log, "6:2");
    CHECK_STR(other.log, "?6:0");
    CHECK(!d->commands && value_of(z, "Power") == 1 && !z->failed && z->way->reached);
    // One that has said how it is gets "off" for a toggle, and that may be
    // tried again.
    way_new();
    z->way->lost = z->way->reached = false;
    CHECK(z->way->sure == 1);
    SEND("Power", 2);
    run(8000);
    CHECK_STR(z_way.log, "6:0");
    CHECK_STR(other.log, "?6:0 6:0 ?6:0");
    CHECK(d->commands == 1 && !d->ep[0].power);
    // It has the toggle, and only the radio says no: whichever comes first, that
    // no, its answer or the news of how it is, it is switched once.
    for (int k = 0; k < 6; k++) {
        way_new();
        close_door(d, false);
        say(d, 1, 0x0006, 0, k & 1 ? "18330A00001000" : "18340A00001001");
        run(6000);
        ncp.away = out_of_reach;
        ncp.away_ms = 1100;
        way_new();
        z->way->lost = z->way->reached = false;
        z->way->sure = k < 3;
        d->commands = 0;
        d->ep[0].power = !(k & 1);
        SEND("Power", 2);
        run(k % 3 == 2 ? 1300 : 300);
        CHECK(d->commands == 1 && d->ep[0].power == (k & 1));
        snprintf(said, sizeof(said), k % 3 == 1 ? "18770A000010%02X" : "18%02X0B0200", k % 3 == 1 ? k & 1 : z_way.seq);
        say(d, 1, 0x0006, 0, said);
        run(9000);
        CHECK(d->commands == 1 && d->ep[0].power == (k & 1) && value_of(z, "Power") == (k & 1) && z_way.sent == 1 && !z->failed);
        CHECK(other.log[0] != '6' && !strstr(other.log, " 6:") && (k % 3 || !other.asked));
    }
    ncp.away_ms = 0;
    close_door(d, true);
    // Up and down don't get lost: they are told how far, not how much.
    way_new();
    z->way->lost = z->way->reached = false;
    SEND("Dimmer", 40);
    SEND("DimmerUp", 0);
    run(12000);
    CHECK_STR(z_way.log, "8:4");
    CHECK(d->ep[0].level == 40 && strstr(other.log, "8:4 8:6"));

    // It gets the question and says nothing: then it is told all the same.
    way_new();
    z->way->lost = z->way->reached = false;
    other.mute = true;
    d->commands = 0;
    SEND("Power", 1);
    run(9000);
    CHECK(d->ep[0].power == 1 && d->commands == 1 && !strncmp(other.log, "?6:0 6:1", 8));
    other.mute = false;

    // It has too much to do, for a while.
    way_new();
    other.does = IT_IS_BUSY;
    SEND("Power", 0);
    run(2000);
    CHECK(other.asked > 3 && !other.sent && d->ep[0].power == 1);
    other.does = IT_DELIVERS;
    run(2000);
    CHECK(!d->ep[0].power && !z_way.sent && other.sent == 2);

    // Gone from there as well: said once, and what follows costs the air
    // nothing. Only now and then Zigbee gets another chance, or whoever carried
    // the other router away would never have it back.
    way_new();
    other.does = IT_IS_FAR;
    const int heard = got.events[ZB_EV_HEARD];
    SEND("Power", 1);
    run(8000);
    CHECK(z->failed && !z->way->reached && got.events[ZB_EV_HEARD] == heard + 1 && !z_way.sent && sent_all == 1);
    way_new();
    for (int i = 0; i < 8; i++) {
        SEND("Power", (uint32_t)(i & 1));
        run(3000);
    }
    CHECK(other.asked == 8 && !z_way.sent && !z_way.asked && !sent_all && got.events[ZB_EV_HEARD] == heard + 1);
    run(600000);
    way_new();
    SEND("Power", 1);
    run(12000);
    CHECK(z_way.sent == 1 && other.asked == 1 && z->failed);
    // Nor when nobody sends it anything.
    way_new();
    run(1200000);
    CHECK(!z_way.sent && !z_way.asked && !other.asked);
    // The door is open again, and somebody uses it.
    close_door(d, false);
    way_new();
    SEND("Power", 1);
    run(6000);
    CHECK(z_way.sent == 1 && !other.asked && !z->failed && !z->way->lost && d->ep[0].power == 1);

    // Sent there and not confirmed: that is as far as it goes, a toggle too.
    close_door(d, true);
    z->way->lost = z->way->reached = true;
    for (int does = IT_LOSES; does <= IT_LOSES_THE_WORD; does++) {
        other.does = does;
        way_new();
        d->commands = 0;
        z->way->reached = true;
        SEND("Power", 2);
        run(12000);
        CHECK(other.log[0] == '6' && !z_way.sent && z->failed && !z->way->reached && d->commands == (does == IT_LOSES_THE_WORD));
    }

    // The other one can't be asked after all. What nobody sent yet goes over
    // Zigbee, a toggle too.
    other.does = IT_CANT;
    close_door(d, false);
    z->way->lost = z->way->reached = true;
    way_new();
    const int was = d->ep[0].power;
    SEND("Power", 2);
    run(6000);
    CHECK(z_way.sent == 1 && d->ep[0].power == !was && !z->failed && !z->way->lost);
    // It is known not to be there: as without one.
    other.there = false;
    close_door(d, true);
    way_new();
    SEND("Power", 1);
    run(12000);
    CHECK_STR(z_way.log, "6:1 6:1");
    CHECK(!other.asked && z->failed);

    // Not everything is for others to carry: keys, firmware, codes, groups, an
    // answer that is waited for, and what doesn't fit.
    other.there = true;
    other.does = IT_DELIVERS;
    static const uint16_t NOT[] = {0x0015, 0x0019, 0x0021, 0x0101, 0x0800, 0x1000, 0x0006, 0x0006, 0x0006, 0x0501};
    uint8_t large[ZB_RELAY_MAX];
    memset(large, 0, sizeof(large));
    for (int i = 0; i < 10; i++) {
        z->way->lost = z->way->reached = true;
        way_new();
        h_lock(NULL);
        CHECK(zn_zcl(i == 7 ? Q_REPLY : Q_USER, z, 1, NOT[i], true, 0x40, large, i == 6 ? ZB_RELAY_MAX - 2 : i == 8 ? ZB_RELAY_MAX - 3 : 1));
        h_unlock(NULL);
        run(20000);
        CHECK(i == 8 ? !z_way.sent && other.asked == 1 : z_way.sent && !strstr(other.log, ":40"));
    }
    way_new();
    CHECK(!zb_net_command(&(zb_target_t){.group = 7}, "Power", (uint32_t[3]){1}, 1));
    run(20000);
    CHECK(sent_groups && !strstr(other.log, "6:1")); // asked how it is, at most

    // The radio starts anew while the other has it: that is no reason to send
    // it once more.
    z->way->lost = z->way->reached = true;
    other.takes = 6000;
    way_new();
    d->commands = 0;
    SEND("Power", 2);
    run(200);
    ncp_crash();
    run(20000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && d->commands == 1 && !z_way.sent);
    // An answer to something else, and one that comes twice.
    h_lock(NULL);
    zb_net_relayed(0, ZB_RELAY_LOST);
    zb_net_relayed(4711, ZB_RELAY_DELIVERED);
    h_unlock(NULL);
    CHECK(!z->failed);
    // Its host never says what came of it.
    other.takes = 100000;
    way_new();
    SEND("Power", 1);
    run(32000);
    CHECK(z->failed && !z_way.sent);
    run(80000);

    // It goes while the other is at it.
    other.takes = 3000;
    z->way->lost = z->way->reached = true;
    SEND("Power", 1);
    run(200);
    h_lock(NULL);
    zb_net_remove(z);
    h_unlock(NULL);
    run(9000);
    CHECK(!zb_net_count());
    zb_net_stop();
}

// The way is chosen for each device alone, and a slow one holds up nobody.
static void side_by_side(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, false);
    if (!z) {
        return;
    }
    zb_dev_t *y[4];
    sim_t *o[4];
    for (int i = 0; i < 4; i++) {
        o[i] = a_switch((uint16_t)(0x6000 + i));
        y[i] = join(o[i]);
        CHECK(y[i] && y[i]->ready && zb_dev_way(y[i], BY));
        o[i]->refuses_ties = 0x84;
    }
    run(20000);
    for (int i = 0; i < 4; i++) {
        o[i]->closed = true;
        o[i]->commands = 0;
        y[i]->way->lost = y[i]->way->reached = true;
    }
    close_door(d, true);
    z->way->lost = z->way->reached = true;
    d->commands = 0;
    other.takes = 700;
    way_new();
    for (int i = 0; i < 5; i++) {
        const zb_target_t t = {.dev = i < 4 ? y[i] : z, .ep = 1};
        SEND("Power", 2);
        SEND("Power", 2);
        SEND("Power", 2);
    }
    run(900);
    CHECK(o[0]->commands + o[1]->commands + o[2]->commands + o[3]->commands + d->commands == 3); // three at a time
    run(9000);
    CHECK(o[0]->commands == 3 && o[1]->commands == 3 && o[2]->commands == 3 && o[3]->commands == 3 && d->commands == 3 && other.refused);
    CHECK(!z_way.sent && !got.events[ZB_EV_LEFT]);
    zb_net_stop();
}

// Any sequence, with a door that opens and closes, confirmations that get lost,
// and another router that does what it likes: nothing that may be done only once
// is done twice, and in the end the lamp is as it was meant.
static uint8_t times[60000][2];
static void counted(sim_t *d, const zb_aps_out_t *m, bool carried)
{
    (void)d;
    if (m->cluster == 0x0008 && m->len == 6 && m->data[2] == 0x06) {
        times[m->data[4] | m->data[5] << 8][carried]++;
    }
}

static int behind[2];

// A command that waits behind a question when the link to the other router goes:
// the question is lost, which marks the lamp, and the command hasn't been anywhere
// yet. It may still go out while it is wanted, once, and not a moment later.
static void behind_a_question(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, true);
    if (!z) {
        return;
    }
    const zb_target_t t = {.dev = z, .ep = 1};
    for (int late = 0; late < 2; late++) {
        for (uint32_t back = late ? 10500 : 3500; back < (late ? 20000 : 9500); back += 250) {
            close_door(d, true);
            z->way->lost = z->way->reached = true;
            z->failed = false;
            other.there = true;
            other.does = IT_LOSES;
            other.takes = 3000;
            d->ep[0].power = 1;
            d->commands = 0;
            way_new();
            CHECK(!zb_net_read(&t, (const char *[]){"Power"}, 1));
            run(100);
            CHECK_STR(other.log, "?6:0");
            const uint32_t at = ncp.clock;
            SEND("Power", 0);
            while (!z->failed && ncp.clock - at < 4000) {
                run(1);
            }
            other.there = false; // the link ends with what is lost on it
            CHECK(z->failed && !d->commands && other.asked == 1);
            run(back - (ncp.clock - at));
            CHECK(!d->commands);
            other.there = true;
            other.does = IT_DELIVERS;
            other.takes = 100;
            run(15000);
            CHECK(d->commands <= !late && d->ep[0].power == !d->commands);
            behind[late] += d->commands;
        }
    }
    printf("  behind a question: %d went out in time, %d too late\n", behind[0], behind[1]);
    CHECK(behind[0] > 5 && !behind[1]);
    zb_net_stop();
}

static void any_way(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, true);
    if (!z) {
        return;
    }
    const zb_target_t t = {.dev = z, .ep = 1};
    sim_got = counted;
    memset(times, 0, sizeof(times));
    srand(9);
    int twice = 0, both = 0, wrong = 0, late = 0, done = 0, carried = 0;
    uint16_t steps = 0;
    for (int round = 0; round < 1200; round++) {
        other.takes = (uint32_t)(20 + rand() % 2500);
        const int n = 1 + rand() % 8;
        way_new();
        for (int i = 0; i < n; i++) {
            const int r = rand() % 6;
            close_door(d, rand() % 3 != 0);
            if (rand() % 4 == 0) {
                ncp.away = d->closed ? NULL : out_of_reach; // it arrives, and nobody confirms it; or the other way round
            }
            other.there = rand() % 5 != 0;
            other.does = rand() % 3 ? IT_DELIVERS : rand() % (IT_IS_BUSY + 1);
            if (r < 4) { // each a step of its own size
                const uint16_t k = ++steps;
                h_lock(NULL);
                CHECK(zn_zcl(Q_USER, z, 1, 0x0008, true, 0x06, (uint8_t[]){0, (uint8_t)k, (uint8_t)(k >> 8)}, 3));
                h_unlock(NULL);
            }
            run((uint32_t)(rand() % 2500));
            CHECK(t.dev == z);
        }
        run(25000);
        carried += other.sent;
        // Somebody reaches it: it ends as it was told last.
        other.there = true;
        other.does = IT_DELIVERS;
        other.takes = 60;
        const bool door = rand() % 2;
        close_door(d, door);
        z->way->lost &= door;
        run(100);
        const uint32_t to = (uint32_t)(rand() % 2);
        SEND("Power", to ^ 1);
        run((uint32_t)(rand() % 600));
        const uint32_t at = ncp.clock;
        SEND("Power", to);
        while (d->ep[0].power != to && ncp.clock - at < 10000) {
            run(100);
        }
        late += ncp.clock - at > 6000;
        run(4000);
        wrong += d->ep[0].power != to || value_of(z, "Power") != (int)to;
    }
    for (int i = 1; i <= steps; i++) {
        twice += times[i][0] > 1 || times[i][1] > 1;
        both += times[i][0] && times[i][1];
        done += times[i][0] + times[i][1] == 1;
    }
    CHECK(!twice && !both && !wrong && !late && done > steps / 2 && carried > 500);
    printf("  %d steps: %d done, %d twice, %d both ways, %d carried; %d ended wrong, %d late\n", steps, done, twice, both, carried, wrong, late);
    zb_net_stop();
}

// What a device says by both ways.
static void said_twice(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, true);
    if (!z) {
        return;
    }
    // Zigbee is first, or the other is: told once, and not late.
    for (int first = 0; first < 2; first++) {
        other.takes = first ? 2 : 900;
        way_new();
        for (int i = 0; i < 4; i++) {
            sim_press(d, 0, i & 1);
            run(40);
        }
        CHECK(value_of(z, "Power") == 1);
        run(5000);
        CHECK(got.values == 4 && value_of(z, "Power") == 1 && !other.asked);
    }
    // Only the other one heard it: a second later it counts, too.
    way_new();
    other.takes = 100;
    d->closed = true;
    sim_press(d, 0, false);
    run(900);
    CHECK(!got.values);
    run(400);
    CHECK(got.values == 1 && !value_of(z, "Power"));
    // Zigbee is known not to reach it: at once.
    z->way->lost = z->way->reached = true;
    sim_press(d, 0, true);
    run(100);
    CHECK(got.values == 2 && value_of(z, "Power") == 1);
    // On and off again, quicker than the copies come: none of them is a press.
    d->closed = false;
    z->way->lost = false;
    for (uint32_t takes = 2; takes < 4000; takes += 333) {
        other.takes = takes;
        way_new();
        sim_press(d, 0, false);
        run(150);
        sim_press(d, 0, true);
        run(150);
        sim_press(d, 0, false);
        run(150);
        sim_press(d, 0, true);
        run(6000);
        CHECK(got.values == 4 && value_of(z, "Power") == 1);
    }
    // What the other one kept while its Wi-Fi was away is no news, once Zigbee
    // has heard the device since; but it is, when that hasn't.
    way_new();
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, (uint8_t[]){0x18, 200, 0x0A, 0, 0, 0x10, 0}, 7, 30000);
    run(2000);
    CHECK(!got.values && value_of(z, "Power") == 1);
    run(60000);
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, (uint8_t[]){0x18, 200, 0x0A, 0, 0, 0x10, 0}, 7, 30000);
    run(2000);
    CHECK(got.values == 1 && !value_of(z, "Power"));
    // The same handed over again, after the link was made anew.
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, (uint8_t[]){0x18, 200, 0x0A, 0, 0, 0x10, 0}, 7, 32000);
    run(2000);
    CHECK(got.values == 1);

    // Whom nobody chose isn't believed, nor a router about another's device; one
    // whose address it doesn't know is found by the short one.
    way_new();
    static const uint8_t WHO[8] = {9}, NOBODY[8];
    const uint8_t on[] = {0x18, 220, 0x0A, 0, 0, 0x10, 1};
    hand(WHO, d->ieee, d->node, 0x0104, 0x0006, 1, on, 7, 0);
    hand(BY, WHO, d->node, 0x0104, 0x0006, 1, on, 7, 0);
    hand(BY, d->ieee, d->node, 0x0109, 0x0006, 1, on, 7, 0);
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 0, on, 7, 0);
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, on, 0, 0);
    run(3000);
    CHECK(!got.values);
    hand(BY, NOBODY, d->node, 0x0104, 0x0006, 1, on, 7, 0);
    run(3000);
    CHECK(got.values == 1);
    // Whatever a device says is answered by the router that got it, never by us.
    way_new();
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, (uint8_t[]){0x08, 221, 0x0A, 0, 0, 0x10, 0}, 7, 0);
    hand(BY, d->ieee, d->node, 0x0104, 0x000A, 1, (uint8_t[]){0x00, 222, 0x00, 0, 0}, 5, 0);
    hand(BY, d->ieee, d->node, 0x0104, 0x0500, 1, (uint8_t[]){0x09, 223, 0x01, 0, 0, 0, 0}, 7, 0);
    run(3000);
    CHECK(!z_way.sent && !z_way.asked && !other.asked);

    // Many at once: none is kept forever, none is lost.
    way_new();
    d->closed = true;
    for (int i = 0; i < 20; i++) {
        const uint8_t level[] = {0x18, (uint8_t)(100 + i), 0x0A, 0, 0, 0x20, (uint8_t)i};
        hand(BY, d->ieee, d->node, 0x0104, 0x0008, 1, level, 7, 0);
    }
    run(3000);
    CHECK(got.values == 20 && zb_dev_value(z, 1, "Dimmer")->valueint == 19); // in their order
    // Cut off anywhere, and with anything in it.
    srand(5);
    for (int i = 0; i < 20000; i++) {
        uint8_t b[100];
        const uint8_t n = (uint8_t)(1 + rand() % 100);
        for (int k = 0; k < n; k++) {
            b[k] = (uint8_t)rand();
        }
        b[0] = (uint8_t)(rand() % 2 ? 0x18 : rand());
        b[2 % n] = (uint8_t)(rand() % 2 ? 0x0A : rand());
        static const uint16_t WHICH[] = {0x0006, 0x0008, 0x0300, 0x0500, 0x0004, 0x0019, 0xEF00, 0xFCA0, 0x0000};
        hand(BY, d->ieee, d->node, rand() % 9 ? 0x0104 : 0, WHICH[rand() % 9], (uint8_t)(rand() % 3), b, n, (uint32_t)rand() % 70000);
        if (i % 50 == 0) {
            run(20);
        }
    }
    CHECK(zb_net_count() == 1);
    // It is thrown out while something it said waits.
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, on, 7, 0);
    h_lock(NULL);
    zb_net_remove(z);
    h_unlock(NULL);
    run(3000);
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, on, 7, 0);
    zb_net_stop();
}

static bool tied(const sim_t *d, uint8_t ep, uint16_t cluster)
{
    for (int i = 0; i < d->n_tied; i++) {
        if (d->tied[i].ep == ep && d->tied[i].cluster == cluster) {
            return true;
        }
    }
    return false;
}

// The second binding: made when a router is chosen, undone when it isn't any
// more, and never forgotten in between.
static void ties(void)
{
    static const uint8_t NEXT[8] = {8, 7, 6, 5, 4, 3, 2, 1};
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, true);
    if (!z) {
        return;
    }
    CHECK(tied(d, 1, 6) && tied(d, 1, 8) && tied(d, 1, 0x0300) && !memcmp(d->tied_to, BY, 8) && !z->tie->refused);
    cJSON *o = zb_dev_json(z, false);
    zb_dev_t *back = zb_dev_from_json(o);
    CHECK(back && back->way && back->tie && back->tie->done && !memcmp(back->tie->by, BY, 8));
    zb_dev_free(back);
    // Two of them, and one alone as the first builds wrote it.
    cJSON *list = cJSON_GetObjectItem(o, "tied"), *one = cJSON_Duplicate(cJSON_GetArrayItem(list, 0), true);
    CHECK(cJSON_GetArraySize(list) == 1 && one);
    cJSON_AddItemToArray(list, cJSON_Parse("{\"by\":\"0x0102030405060708\",\"done\":false}"));
    back = zb_dev_from_json(o);
    CHECK(back && zb_dev_tied(back, BY) && zb_dev_tied(back, BY)->done && zb_dev_tied(back, NEXT) && !zb_dev_tied(back, NEXT)->done);
    zb_dev_free(back);
    cJSON_ReplaceItemInObject(o, "tied", one);
    back = zb_dev_from_json(o);
    CHECK(back && back->tie && !back->tie->next && back->tie->done && !memcmp(back->tie->by, BY, 8));
    zb_dev_free(back);
    cJSON_Delete(o);

    // Another one: the old ones go first.
    h_lock(NULL);
    zb_dev_way(z, NEXT);
    h_unlock(NULL);
    for (int i = 0; i < 100 && !d->unbinds; i++) {
        run(10);
    }
    CHECK(d->unbinds == 1 && d->n_tied == 2 && zb_dev_tied(z, BY) && zb_dev_tied(z, NEXT));
    run(12000);
    CHECK(d->unbinds == 3 && d->n_tied == 3 && !memcmp(d->tied_to, NEXT, 8) && z->tie->done && !z->tie->next && !memcmp(z->tie->by, NEXT, 8));

    // None any more, while it has no power: it isn't asked for nothing, and it
    // isn't forgotten.
    d->silent = true;
    ncp.off = d->node;
    const zb_target_t t = {.dev = z, .ep = 1};
    other.there = false;
    SEND("Power", 1);
    run(12000);
    CHECK(z->failed);
    h_lock(NULL);
    zb_dev_way(z, NULL);
    h_unlock(NULL);
    way_new();
    run(1800000);
    CHECK(!z_way.asked && z->tie && d->n_tied == 3);
    o = zb_dev_json(z, false);
    CHECK(cJSON_GetObjectItem(o, "tied") && !cJSON_GetObjectItem(o, "relay"));
    back = zb_dev_from_json(o);
    CHECK(back && !back->way && back->tie && !memcmp(back->tie->by, NEXT, 8));
    zb_dev_free(back);
    cJSON_Delete(o);
    d->silent = false;
    ncp.off = 0;
    sim_report(d, 0, 6, 0);
    run(5000);
    CHECK(!d->n_tied && !z->tie);
    way_new();
    run(1200000);
    CHECK(!z_way.asked);

    // Chosen and left alone: nothing is written into it, also after a start,
    // until somebody wants that. What was made is undone when it no longer is.
    h_lock(NULL);
    zb_dev_way(z, BY);
    z->way->no_reports = true;
    h_unlock(NULL);
    way_new();
    run(1200000);
    CHECK(!d->n_tied && !z->tie && !z_way.asked && !d->refuses_ties);
    o = zb_dev_json(z, false);
    back = zb_dev_from_json(o);
    CHECK(back && back->way && back->way->no_reports && !back->tie);
    zb_dev_free(back);
    cJSON_Delete(o);
    z->way->no_reports = false;
    run(20000);
    CHECK(d->n_tied == 3 && z->tie && z->tie->done);
    z->way->no_reports = true;
    run(20000);
    CHECK(!d->n_tied && !z->tie && z->way);
    h_lock(NULL);
    zb_dev_way(z, NULL);
    h_unlock(NULL);
    run(5000);
    way_new();

    // Chosen again, and it doesn't answer: three times, then it is left alone
    // for a while.
    d->deaf = true;
    h_lock(NULL);
    zb_dev_way(z, BY);
    h_unlock(NULL);
    run(300000);
    CHECK(z_way.asked == 3 && z->tie && !z->tie->done);
    d->deaf = false;
    run(600000);
    CHECK(z->tie->done && d->n_tied == 3);

    // Paired again, which takes all bindings away.
    d->n_tied = 0;
    CHECK(join(d) == z);
    run(20000);
    CHECK(z->ready && d->n_tied == 3 && z->tie->done);

    // Behind the door they are made by way of the router itself.
    close_door(d, true);
    other.there = true;
    z->way->lost = z->way->reached = true;
    d->n_tied = 0;
    h_lock(NULL);
    tie_anew(z);
    h_unlock(NULL);
    way_new();
    run(6000);
    CHECK(d->n_tied == 3 && z->tie->done && !z_way.asked);
    CHECK_STR(other.log, "z21:16 z21:16 z21:16 ?6:0 ?8:0 ?300:0"); // and how it is, which nobody told meanwhile
    close_door(d, false);

    // One that sleeps gets none, and refusals end it as well.
    z->sleepy = true;
    run(6000);
    CHECK(!z->tie && !d->n_tied);
    z->sleepy = false;
    d->refuses_ties = 0x8C;
    run(12000);
    CHECK(z->tie && z->tie->done && z->tie->refused == 3 && !d->n_tied);
    zb_net_stop();
    memset(&other, 0, sizeof(other));
}
#undef SEND

// A router with a cluster of its own says where it is on Wi-Fi.
static void routers(void)
{
    static const uint16_t in[] = {0x0000, 0xFCA0};
    begin();
    memset(&other, 0, sizeof(other));
    sim_t *d = add_sim(0x5005, true, "ZigRouter", "ZBBridge"), *l = a_switch(0x1A2B);
    add_ep(d, 1, in, 2, NULL, 0);
    zb_dev_t *z = join(d), *y = join(l);
    CHECK(z && y && zb_net_router_is(z) && !zb_net_router_is(y));
    if (!z) {
        return;
    }
    // By itself: where to ask it isn't told to anybody else, its name is.
    got.messages = 0;
    say(d, 1, 0xFCA0, 0, "180B0A0800420B5A6967526F757465722D35090023070200C0");
    run(1000);
    CHECK(other.told == 1 && other.router.has_ip && other.router.ip == 0xC0000207 && !other.router.has_version && !other.router.has_key);
    CHECK_STR(other.host, "ZigRouter-5");
    CHECK(got.messages == 1);
    CHECK(strstr(got.last, "ZigRouter-5") && !strstr(got.last, "FCA0/0009") && !strstr(got.last, "FCA0/000A"));
    // Where it was before it said so doesn't count, told by Wi-Fi afterwards.
    static const uint8_t WAS[] = {0x18, 0x0C, 0x0A, 0x09, 0x00, 0x23, 0x06, 0x02, 0x00, 0xC0};
    hand(z->ieee, z->ieee, z->node, 0x0104, 0xFCA0, 1, WAS, sizeof(WAS), 5000);
    CHECK(other.told == 1 && other.router.ip == 0xC0000207);
    hand(z->ieee, z->ieee, z->node, 0x0104, 0xFCA0, 1, WAS, sizeof(WAS), 200);
    CHECK(other.told == 2 && other.router.ip == 0xC0000206);
    other.told = 1;
    got.messages = 0;
    // A lamp may say what it likes.
    say(l, 1, 0xFCA0, 0, "180B0A090023070200C0");
    run(200);
    CHECK(other.told <= 2);

    // Asked: the answer is ours alone. Old firmware doesn't know the last.
    got.messages = 0;
    h_lock(NULL);
    CHECK(zb_net_router_ask(z));
    h_unlock(NULL);
    run(500);
    CHECK(got.messages == 0);
    d->zr.host = "Attic-1";
    d->zr.ip = 0xC0000208;
    for (int v = 0; v < 3; v++) {
        d->zr.version = v == 2 ? 0xFF : (uint8_t)v;
        h_lock(NULL);
        CHECK(zb_net_router_ask(z));
        h_unlock(NULL);
        run(500);
        CHECK(other.router.has_version && other.router.version == (v == 1) && other.router.old == (v == 2));
        CHECK_STR(other.host, "Attic-1");
        CHECK(v == 2 ? !other.router.has_ip : other.router.ip == 0xC0000208);
    }
    CHECK(got.messages == 0);
    d->zr.host = NULL;

    // The key: only the answer to it counts, whatever comes before.
    static const uint8_t KEY[16] = {1, 2, 3};
    const int told = other.told;
    h_lock(NULL);
    CHECK(zb_net_router_key(z, KEY));
    h_unlock(NULL);
    run(500);
    CHECK(d->last_cluster == 0xFCA0 && d->last_len == 19 && d->last[2] == 0x00 && !memcmp(d->last + 3, KEY, 16));
    char t[20];
    snprintf(t, sizeof(t), "18%02X0B0000", (uint8_t)(d->last[1] + 1));
    say(d, 1, 0xFCA0, 0, t);
    run(200);
    CHECK(other.told == told);
    snprintf(t, sizeof(t), "18%02X0B007E", d->last[1]);
    say(d, 1, 0xFCA0, 0, t);
    run(200);
    CHECK(other.told == told + 1 && other.router.has_key && other.router.key == 0x7E);
    say(d, 1, 0xFCA0, 0, t); // and once
    run(200);
    CHECK(other.told == told + 1);
    // Cut off anywhere.
    static const char WHOLE[] = "180B0A0800420B5A6967526F757465722D35090023070200C00A002001";
    for (size_t i = 0; i < sizeof(WHOLE) / 2; i++) {
        char cut[sizeof(WHOLE)];
        snprintf(cut, sizeof(cut), "%.*s", (int)(2 * i), WHOLE);
        say(d, 1, 0xFCA0, 0, cut);
        run(40);
    }
    zb_net_stop();
}

static void before_lending(void)
{
    n_lent = zb_net_links(lent, 4);
}

static bool hears(uint16_t group)
{
    int i = 0;
    while (i < 16 && ncp.groups[i] != group) {
        i++;
    }
    return i < 16;
}

static void lending(void)
{
    static zb_radio_t radio;
    radio = zb_radio_ezsp;
    radio.links = a_link;
    ncp_new();
    sim_clear();
    memset(&got, 0, sizeof(got));
    zb_net_start(&radio, ncp_port(), &HOST);
    run(3000);
    before_lending();
    CHECK(n_lent == -1); // without a network it can't tell
    zb_net_form_new();
    run(5000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE);
    zb_net_listen(4242);
    zb_net_listen(4243);
    run(500);
    CHECK(hears(4242) && hears(4243));
    n_lent = 0;
    zb_net_hold(true, before_lending);
    CHECK(!zb_net_held());
    zb_net_poll(20);
    CHECK(zb_net_held() && n_lent == 1 && lent[0].rx == 77);
    CHECK(zb_net_state() == ZB_RADIO_UPDATING && zb_net_links(lent, 4) == -1);
    memset(ncp.groups, 0, sizeof(ncp.groups)); // as after an update, or any restart
    zb_net_hold(false, NULL);
    run(5000);
    CHECK(!zb_net_held() && zb_net_state() == ZB_RADIO_ONLINE);
    CHECK(hears(4242) && hears(4243));
    memset(ncp.groups, 0, sizeof(ncp.groups));
    zb_net_restart_radio();
    run(5000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && hears(4242) && hears(4243));
    zb_net_hold(true, NULL);
    zb_net_poll(20);
    CHECK(zb_net_held());
    zb_net_hold(false, NULL);
    run(5000);
}

// ---- What can be set on Tuya's devices ----

static void own(sim_t *d, uint8_t ep, uint16_t cluster, uint16_t attr, uint8_t type, uint8_t value)
{
    int i = 0;
    while (d->own[i].attr) {
        i++;
    }
    d->own[i].ep = ep;
    d->own[i].cluster = cluster;
    d->own[i].attr = attr;
    d->own[i].type = type;
    d->own[i].value = value;
}

static bool settings_are(const zb_dev_t *d, const char *want)
{
    cJSON *o = zb_net_settings_json(d);
    char *t = cJSON_PrintUnformatted(o);
    const bool same = !strcmp(t, want);
    if (!same) {
        printf("settings: %s\n", t);
    }
    free(t);
    cJSON_Delete(o);
    return same;
}

// What it has said of its kind, to be freed; NULL: nothing new.
static char *learned(const char *kind)
{
    cJSON *o = zb_net_settings_learned();
    const cJSON *x = cJSON_GetObjectItemCaseSensitive(o, kind);
    CHECK(!o || (x && cJSON_GetArraySize(o) == 1));
    char *t = x ? strdup(x->valuestring) : NULL;
    cJSON_Delete(o);
    return t;
}

// The next of a kind isn't asked again what there is, only how it is.
static void kinds(void)
{
    static const char KIND[] = "_TZ3000_madeup00/TS0002/77";
    begin();
    sim_t *a[3];
    zb_dev_t *d[3];
    for (int i = 0; i < 3; i++) {
        a[i] = a_switch((uint16_t)(0x4101 + i));
        a[i]->ep[0].in[4] = a[i]->ep[1].in[4] = 0xE001;
        own(a[i], 1, 0x0006, 0x5000, ZT_ENUM8, 1);
        own(a[i], 1, 0x0006, 0x8001, ZT_ENUM8, 2);
        own(a[i], 1, 0xE001, 0xD010, ZT_ENUM8, 0);
        own(a[i], 2, 0xE001, 0xD010, ZT_ENUM8, (uint8_t)i);
        d[i] = join(a[i]);
        cJSON *v = cJSON_CreateObject();
        cJSON_AddNumberToObject(v, "AppVersion", 77);
        zb_dev_keep(d[i], 1, v);
        cJSON_Delete(v);
        char kind[80];
        zb_net_settings_kind(d[i], kind, sizeof(kind));
        CHECK(!strcmp(kind, KIND));
    }
    a[0]->own[1].mute = true; // keeps quiet about one
    a[0]->own[3].busy = true; // and can't say another right now
    CHECK(!zb_net_settings_ask(d[0], NULL));
    run(50);
    CHECK(!zb_net_settings_learned()); // not before all is said
    run(20000);
    char *has = learned(KIND);
    CHECK(has && !strcmp(has, "000650000130" "0006800201FF" "E001D0100130" "E001D02001FF" "E001D02002FF" "0006800001FF"));
    CHECK(!zb_net_settings_learned()); // once

    // The second: what is there is known before it has said a word.
    CHECK(!zb_net_settings_ask(d[1], has));
    CHECK(settings_are(d[1], "{\"items\":[{\"key\":\"backlight\",\"busy\":true},{\"key\":\"start\",\"ep\":1,\"busy\":true}],"
                             "\"state\":\"ready\"}"));
    CHECK(!strcmp(zb_net_settings_set(d[1], "backlight", 0, 0), "no_setting")); // how it is, first
    a[1]->asked_own = 0;
    run(3000);
    CHECK(a[1]->asked_own == 4); // two known, two that the first left open
    CHECK(settings_are(d[1], "{\"items\":[{\"key\":\"backlight\",\"value\":1},{\"key\":\"led\",\"value\":2},"
                             "{\"key\":\"start\",\"ep\":1,\"value\":0},{\"key\":\"start\",\"ep\":2,\"value\":1}],\"state\":\"ready\"}"));
    char *more = learned(KIND);
    CHECK(more && strstr(more, "000680010130") && strstr(more, "E001D0100230") && strlen(more) == 8 * 12);

    // The third is asked for four values, and nothing is news.
    a[2]->asked_own = 0;
    CHECK(!zb_net_settings_ask(d[2], more));
    run(3000);
    CHECK(a[2]->asked_own == 4 && !zb_net_settings_learned());
    CHECK(!zb_net_settings_set(d[2], "start", 2, 1));
    run(3000);
    CHECK(a[2]->own[3].value == 1 && !zb_net_settings_learned());

    // What is only looked for keeps nobody waiting.
    a[1]->own[1].mute = true;
    CHECK(!zb_net_settings_ask(d[1], has));
    run(1000);
    CHECK(!zb_net_settings_set(d[1], "backlight", 0, 0));
    run(1000);
    CHECK(a[1]->own[0].value == 0);
    run(20000);
    a[1]->own[1].mute = false;

    // Without power it is silent, and what is known of its kind stays.
    a[1]->silent = true;
    CHECK(!zb_net_settings_ask(d[1], more));
    run(1000);
    CHECK(settings_are(d[1], "{\"items\":[{\"key\":\"backlight\",\"busy\":true},{\"key\":\"led\",\"busy\":true},"
                             "{\"key\":\"start\",\"ep\":1,\"busy\":true},{\"key\":\"start\",\"ep\":2,\"busy\":true}],\"state\":\"ready\"}"));
    run(60000);
    CHECK(settings_are(d[1], "{\"items\":[],\"state\":\"silent\"}") && !zb_net_settings_learned());
    a[1]->silent = false;

    // One value that doesn't come: it is there all the same.
    a[1]->own[0].mute = true;
    CHECK(!zb_net_settings_ask(d[1], more));
    run(20000);
    cJSON *o = zb_net_settings_json(d[1]);
    const cJSON *x = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 4 && !cJSON_GetObjectItem(x, "value") &&
          !cJSON_GetObjectItem(x, "busy") && !zb_net_settings_learned());
    cJSON_Delete(o);
    a[1]->own[0].mute = false;

    // One that is different after all is asked for everything.
    a[2]->own[1].attr = 0x8002;
    CHECK(!zb_net_settings_ask(d[2], more));
    run(5000);
    CHECK(settings_are(d[2], "{\"items\":[{\"key\":\"backlight\",\"value\":1},{\"key\":\"start\",\"ep\":1,\"value\":0},"
                             "{\"key\":\"start\",\"ep\":2,\"value\":1}],\"state\":\"ready\"}"));
    char *other = learned(KIND);
    CHECK(other && strstr(other, "0006800101FF") && strstr(other, "000680020130"));

    // A kind that has nothing: said at once, and it isn't asked.
    a[2]->asked_own = 0;
    CHECK(!zb_net_settings_ask(d[2], "0006500001FF" "0006800101FF" "0006800201FF" "E001D01001FF" "E001D01002FF"
                                     "E001D02001FF" "E001D02002FF" "0006800001FF"));
    CHECK(settings_are(d[2], "{\"items\":[],\"state\":\"ready\"}"));
    run(3000);
    CHECK(!a[2]->asked_own && settings_are(d[2], "{\"items\":[],\"state\":\"ready\"}"));

    // What a file may hold.
    static const char *const ODD[] = {"", "x", "0006500001", "zzzzzzzzzzzz", "0006500001300006", "FFFFFFFFFFFF", "000650000100"};
    for (int i = 0; i < (int)(sizeof(ODD) / sizeof(ODD[0])); i++) {
        CHECK(!zb_net_settings_ask(d[2], ODD[i]));
        run(5000);
        o = zb_net_settings_json(d[2]);
        CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 3);
        cJSON_Delete(o);
    }
    free(has);
    free(more);
    free(other);
    cJSON_Delete(zb_net_settings_learned());
}

static void settings(void)
{
    begin();
    sim_t *a = a_switch(0x4001);
    own(a, 1, 0x0006, 0x5000, ZT_ENUM8, 1);
    own(a, 1, 0x0006, 0x8001, ZT_ENUM8, 2);
    own(a, 1, 0x0006, 0x8002, ZT_ENUM8, 2);
    own(a, 1, 0xE001, 0xD010, ZT_ENUM8, 0);
    own(a, 2, 0xE001, 0xD010, ZT_ENUM8, 1);
    own(a, 1, 0x0006, 0x8000, ZT_BOOL, 1);
    // Its endpoints say so.
    a->ep[0].in[4] = a->ep[1].in[4] = 0xE001;
    zb_dev_t *d = join(a);
    CHECK(d && d->ready && zb_net_settings_can(d));
    CHECK(!a->asked_own); // not while it joins
    CHECK(settings_are(d, "{\"items\":[],\"state\":\"none\"}"));
    CHECK(!strcmp(zb_net_settings_set(d, "backlight", 0, 0), "no_setting"));

    const int before = got.messages, values = got.values;
    CHECK(!zb_net_settings_ask(d, NULL) && settings_are(d, "{\"items\":[],\"state\":\"asking\"}"));
    CHECK(!zb_net_settings_ask(d, NULL));
    run(2000);
    CHECK(a->asked_own == 8);
    // Each key says what it does after a power cut, so the whole device doesn't.
    CHECK(settings_are(d, "{\"items\":[{\"key\":\"backlight\",\"value\":1},{\"key\":\"led\",\"value\":2},"
                          "{\"key\":\"start\",\"ep\":1,\"value\":0},{\"key\":\"start\",\"ep\":2,\"value\":1},"
                          "{\"key\":\"lock\",\"value\":1}],\"state\":\"ready\"}"));
    // Nobody else hears of it: 0x8000 is Power in Tasmota's table.
    CHECK(got.messages == before && got.values == values);

    CHECK(!strcmp(zb_net_settings_set(d, "backlight", 0, 2), "value"));
    CHECK(!strcmp(zb_net_settings_set(d, "start", 3, 1), "no_setting"));
    CHECK(!strcmp(zb_net_settings_set(d, "level", 0, 1), "no_setting"));
    CHECK(!zb_net_settings_set(d, "backlight", 0, 0) && !zb_net_settings_set(d, "start", 2, 2));
    CHECK(settings_are(d, "{\"items\":[{\"key\":\"backlight\",\"value\":0,\"busy\":true},{\"key\":\"led\",\"value\":2},"
                          "{\"key\":\"start\",\"ep\":1,\"value\":0},{\"key\":\"start\",\"ep\":2,\"value\":2,\"busy\":true},"
                          "{\"key\":\"lock\",\"value\":1}],\"state\":\"ready\"}"));
    run(2000);
    CHECK(a->own[0].value == 0 && a->own[4].value == 2 && a->own[3].value == 0 && a->wrote_own == 2);
    CHECK(settings_are(d, "{\"items\":[{\"key\":\"backlight\",\"value\":0},{\"key\":\"led\",\"value\":2},"
                          "{\"key\":\"start\",\"ep\":1,\"value\":0},{\"key\":\"start\",\"ep\":2,\"value\":2},"
                          "{\"key\":\"lock\",\"value\":1}],\"state\":\"ready\"}"));
    // Changed its mind before it was answered: the last one counts.
    CHECK(!zb_net_settings_set(d, "led", 0, 0));
    run(30);
    CHECK(!zb_net_settings_set(d, "led", 0, 1));
    run(3000);
    CHECK(a->own[1].value == 1);

    // It says yes and stays as it was.
    a->own[0].stuck = true;
    CHECK(!zb_net_settings_set(d, "backlight", 0, 1));
    run(4000);
    cJSON *o = zb_net_settings_json(d);
    const cJSON *x = cJSON_GetArrayItem(cJSON_GetObjectItem(o, "items"), 0);
    CHECK(cJSON_GetObjectItem(x, "value")->valueint == 0 && cJSON_GetObjectItem(x, "refused") && !cJSON_GetObjectItem(x, "busy"));
    cJSON_Delete(o);
    CHECK(got.messages == before && got.values == values);

    // It reports its switch as before, while the lock stays the lock.
    say(a, 1, 0x0006, 0, "1801" "0A" "0000" "10" "01");
    say(a, 1, 0x0006, 0, "1802" "0A" "0080" "10" "00");
    run(2000);
    CHECK(strstr(got.last, "\"0006/8000\":0") && strstr(got.last, "\"Power\":1"));

    // Switched off at the wall: what is asked stays unanswered, and no harm done.
    a->silent = true;
    CHECK(!zb_net_settings_ask(d, NULL));
    run(40000);
    CHECK(settings_are(d, "{\"items\":[],\"state\":\"silent\"}"));
    a->silent = false;

    // One that takes longer than it is waited for: its answers aren't values.
    a->late = 6000;
    const int said = got.messages, had = got.values;
    CHECK(!zb_net_settings_ask(d, NULL));
    run(60000);
    CHECK(got.messages == said && got.values == had);
    a->late = 0;

    // Quiet about one of them only.
    a->own[1].mute = true;
    CHECK(!zb_net_settings_ask(d, NULL));
    run(20000);
    o = zb_net_settings_json(d);
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(o, "items")) == 4);
    cJSON_Delete(o);

    // One that knows none of it.
    sim_t *b = a_switch(0x4002);
    zb_dev_t *e = join(b);
    CHECK(!zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(b->asked_own && settings_are(e, "{\"items\":[],\"state\":\"ready\"}"));
    CHECK(settings_are(d, "{\"items\":[],\"state\":\"none\"}")); // the page is at the other one

    // Bright by steps, and a lamp and a curtain.
    sim_t *c = a_switch(0x4003);
    c->model = "TS0014";
    own(c, 1, 0x0006, 0x8001, ZT_ENUM8, 1);
    e = join(c);
    CHECK(!zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"level\",\"value\":1}],\"state\":\"ready\"}"));

    // A scene switch: what each key is for.
    sim_t *k = a_switch(0x4007);
    k->ep[0].in[4] = k->ep[1].in[4] = 0xE001;
    own(k, 1, 0xE001, 0xD020, ZT_ENUM8, 0);
    own(k, 2, 0xE001, 0xD020, ZT_ENUM8, 1);
    e = join(k);
    CHECK(!zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"mode\",\"ep\":1,\"value\":0},{\"key\":\"mode\",\"ep\":2,\"value\":1}],\"state\":\"ready\"}"));
    CHECK(!zb_net_settings_set(e, "mode", 1, 1));
    run(3000);
    CHECK(k->own[0].value == 1 && k->own[1].value == 1);

    static const uint16_t lamp_in[] = {0x0000, 0x0006, 0x0008, 0x0300}, shut_in[] = {0x0000, 0x0006, 0x0102};
    sim_t *l = add_sim(0x4004, true, "_TZ3000_madeup20", "TS0502B");
    add_ep(l, 1, lamp_in, 4, NULL, 0);
    own(l, 1, 0x0300, 0xF00D, ZT_BOOL, 0);
    e = join(l);
    CHECK(!zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"stay_off\",\"value\":0}],\"state\":\"ready\"}"));
    CHECK(!zb_net_settings_set(e, "stay_off", 0, 1));
    run(3000);
    CHECK(l->own[0].value == 1 && l->wrote_own == 1);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"stay_off\",\"value\":1}],\"state\":\"ready\"}"));

    sim_t *w = add_sim(0x4005, true, "_TZ3000_madeup21", "TS130F");
    add_ep(w, 1, shut_in, 3, NULL, 0);
    own(w, 1, 0x0006, 0x5000, ZT_ENUM8, 0);
    own(w, 1, 0x0006, 0x8001, ZT_ENUM8, 0); // means something else there
    own(w, 1, 0x0102, 0xF002, ZT_ENUM8, 1);
    e = join(w);
    CHECK(!zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"backlight\",\"value\":0},{\"key\":\"reverse\",\"ep\":1,\"value\":1}],\"state\":\"ready\"}"));

    // Sonoff's adapter: a number of its own, by its maker's code.
    static const uint16_t adapter_in[] = {0x0000, 0x0006, 0xFC11};
    sim_t *z = add_sim(0x4008, true, "SONOFF", "ZBMicro");
    add_ep(z, 1, adapter_in, 3, NULL, 0);
    own(z, 1, 0xFC11, 0x0012, ZT_S16, 9);
    z->own[0].manuf = 0x1286;
    e = join(z);
    CHECK(zb_net_settings_can(e) && !zb_net_settings_ask(e, NULL));
    run(3000);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"turbo\",\"value\":0}],\"state\":\"ready\"}"));
    CHECK(!zb_net_settings_set(e, "turbo", 0, 1));
    run(3000);
    CHECK(z->own[0].value == 20 && z->wrote_own == 1);
    CHECK(settings_are(e, "{\"items\":[{\"key\":\"turbo\",\"value\":1}],\"state\":\"ready\"}"));
    CHECK(!zb_net_settings_set(e, "turbo", 0, 0));
    run(3000);
    CHECK(z->own[0].value == 9 && z->wrote_own == 2);

    // Somebody else's, and one that sleeps, aren't asked.
    sim_t *o1 = a_switch(0x4006);
    o1->manuf = "SONOFF";
    e = join(o1);
    CHECK(!zb_net_settings_can(e) && !strcmp(zb_net_settings_ask(e, NULL), "not_supported"));
    zb_net_remove(e);
    // One that goes while it is asked.
    CHECK(!zb_net_settings_ask(d, NULL));
    run(50);
    zb_net_remove(d);
    run(3000);
}

// ---- A remote whose keys speak from one endpoint ----

static int astray; // what went to an endpoint that the remote doesn't have
static void (*to_sim)(const zb_aps_out_t *m);

static void to_first_only(const zb_aps_out_t *m)
{
    zb_rd_t r = zb_rd(m->data, m->len);
    if (m->dst_ep > 1) {
        astray++;
    } else if (!m->profile && (m->cluster == ZDO_BIND || m->cluster == ZDO_SIMPLE_DESC)) {
        zb_take(&r, m->cluster == ZDO_BIND ? 9 : 3); // the sequence number, and whose
        astray += zb_u8(&r) != 1;
    }
    to_sim(m);
}

// One that is read anew keeps what it was until all of it is read again: what shows
// it elsewhere would take it for gone meanwhile, and one that sleeps may take days.
static void read_anew(void)
{
    static const uint16_t in[] = {0x0000, 0x0006}, out[] = {0x0019}, meter[] = {0x0702, 0x0006};
    begin();
    sim_t *d = add_sim(0x3D01, false, "Made up", "Two");
    add_ep(d, 1, in, 2, out, 1);
    add_ep(d, 2, in, 2, out, 1);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready && z->known && z->n_ep == 2);
    if (!z) {
        return;
    }
    // It says that it has one endpoint less and two others, and falls asleep.
    d->ep[1].id = 5;
    add_ep(d, 9, meter, 2, out, 0);
    zb_net_permit(60);
    run(200);
    ncp_joined(10, d->node, d->ieee, 1, 0);
    for (int i = 0; i < 6000 && (z->ready || z->iv.stage < 3); i++) {
        run(1);
    }
    d->sleeping = true;
    run(60000);
    CHECK(!z->ready && z->known && z->iv.stage == 3 && z->n_ep == 4);
    for (int i = 0; i < z->n_ep; i++) {
        const uint8_t id = z->ep[i].id;
        CHECK(id == "\1\2\5\11"[i] && (id > 2 || zb_ep_has(&z->ep[i], 0x0006, false)));
    }
    // A restart finds all of it again.
    cJSON *j = zb_dev_json(z, true);
    zb_dev_t *copy = zb_dev_from_json(j);
    CHECK(copy && !copy->ready && copy->known && copy->n_ep == 4 && zb_ep_has(&copy->ep[1], 0x0006, false));
    cJSON_Delete(j);
    zb_dev_free(copy);
    // Awake, it is read to the end, and only then what it doesn't have any more goes.
    d->sleeping = false;
    sim_join(d);
    run(9000);
    CHECK(z->ready && z->n_ep == 3 && z->ep[1].id == 5 && zb_ep_has(&z->ep[1], 0x0006, false) && zb_ep_has(&z->ep[2], 0x0702, false));
    j = zb_dev_json(z, true);
    CHECK(!cJSON_GetObjectItem(j, "known")); // it says so already
    cJSON_Delete(j);

    // One with a name of its own stays, with nothing in it.
    CHECK(zb_name_set(&z->ep[1].name, "Lamp"));
    d->ep[1].id = 2;
    CHECK(join(d) == z && z->ready && z->n_ep == 4 && z->ep[2].id == 5 && !z->ep[2].n_in && !z->ep[2].n_out && zb_ep_has(&z->ep[1], 0x0006, false));

    // Says it has none: that is no answer.
    d->n_ep = 0;
    join(d);
    CHECK(!z->ready && z->n_ep == 4 && zb_ep_has(&z->ep[0], 0x0006, false));

    // No room for the old ones beside the new: those go that weren't spoken of.
    sim_t *k = add_sim(0x3D02, false, "_TZ3000_jhqcsfp3", "TS1002");
    add_ep(k, 1, in, 2, out, 1);
    zb_dev_t *y = join(k);
    CHECK(y && y->ready && y->n_ep == 8);
    if (y) {
        add_ep(k, 11, in, 2, out, 1);
        k->model = "Other";
        CHECK(join(k) == y && y->ready && zb_dev_ep(y, 1) && zb_dev_ep(y, 11) && zb_ep_has(zb_dev_ep(y, 11), 0x0006, false));
    }
    zb_net_stop();
}

static void one_endpoint(void)
{
    static const uint16_t in[] = {0x0001, 0x0003, 0x0004, 0x1000, 0xE001, 0x0000}, out[] = {0x0005, 0x0006, 0x0008, 0x0300};
    begin();
    to_sim = ncp.on_send;
    ncp.on_send = to_first_only;
    astray = 0;
    sim_t *d = add_sim(0x5E70, false, "_TZ3000_jhqcsfp3", "TS1002");
    add_ep(d, 1, in, 6, out, 4);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready && z->sleepy && z->n_ep == 8);
    if (!z) {
        return;
    }
    // Its own endpoint stays as it said, the others are keys and nothing else.
    CHECK(zb_ep_has(&z->ep[0], 0x0300, true) && zb_ep_has(&z->ep[0], 0xE001, false) && z->ep[0].n_in == 6);
    for (int i = 1; i < 8; i++) {
        CHECK(z->ep[i].id == i + 1 && zb_ep_has(&z->ep[i], 0x0006, true) && !z->ep[i].n_in && z->ep[i].n_out == 1 && z->ep[i].profile == 0x0104);
    }
    CHECK_STR(zb_dev_kind(z), "remote");
    for (int key = 1; key <= 8; key++) {
        CHECK(zb_dev_only_tells(z, (uint8_t)key));
    }
    CHECK(!zb_dev_only_tells(z, 9) && !zb_dev_only_tells(z, 0));
    const int binds = d->binds;
    CHECK(binds && !astray);

    // Each press once, from its key and under the key's name.
    CHECK(zb_name_set(&z->name, "Desk remote") && zb_name_set(&z->ep[6].name, "Reading"));
    for (int key = 1; key <= 8; key++) {
        char hex[40], want[80];
        snprintf(hex, sizeof(hex), "01%02XFD0000%02X", 0x40 + key, key);
        snprintf(want, sizeof(want), "\"0006!FD\":\"0000%02X\",\"LidlPower\":0,", key);
        got.messages = got.commands = 0;
        say(d, 1, 0x0006, 0, hex);
        say(d, 1, 0x0006, 0, hex); // the same one, sent again
        run(400);
        CHECK(got.messages == 1 && got.commands == 1 && strstr(got.last, want));
        snprintf(want, sizeof(want), "\"Endpoint\":%d", key);
        CHECK(strstr(got.last, want));
        CHECK_STR(got.topic, key == 7 ? "Reading" : "Desk_remote");
    }
    // Two in a row are two, whether of one key or not.
    got.commands = 0;
    say(d, 1, 0x0006, 0, "0160FD000003");
    say(d, 1, 0x0006, 0, "0161FD000003");
    say(d, 1, 0x0006, 0, "0162FD000005");
    run(400);
    CHECK(got.commands == 3);
    // One that wasn't confirmed comes again, after the next one as well.
    got.commands = 0;
    say(d, 1, 0x0006, 0, "0164FD000002");
    run(930);
    say(d, 1, 0x0006, 0, "0165FD000002");
    run(1426);
    say(d, 1, 0x0006, 0, "0165FD000002");
    say(d, 1, 0x0006, 0, "0164FD000002");
    run(5000);
    say(d, 1, 0x0006, 0, "0165FD000002");
    run(400);
    CHECK(got.commands == 2);
    // Its numbers begin anew some time, and with a new battery.
    run(5000);
    say(d, 1, 0x0006, 0, "0165FD000002");
    run(400);
    CHECK(got.commands == 3);
    // What no key of it stands for.
    got.messages = 0;
    say(d, 1, 0x0006, 0, "0163FD000009");
    run(400);
    CHECK(got.messages == 1 && z->n_ep == 8 && strstr(got.last, "\"0006!FD\":\"000009\",") && !strstr(got.last, "LidlPower") &&
          strstr(got.last, "\"Endpoint\":1"));

    // Paired again it is asked about the one endpoint it has, and keeps its names.
    CHECK(join(d) == z && z->ready && z->n_ep == 8 && d->binds == 2 * binds && !astray);
    CHECK_STR(zb_dev_ep_name(z, 7), "Reading");
    for (int i = 0; i < 8; i++) {
        CHECK(zb_ep_has(&z->ep[i], 0x0006, true));
    }

    // One that was stored before the bridge knew it has its keys at once.
    cJSON *j = zb_dev_json(z, true);
    cJSON *eps = cJSON_GetObjectItem(j, "eps");
    while (cJSON_GetArraySize(eps) > 1) {
        cJSON_DeleteItemFromArray(eps, 1);
    }
    zb_dev_t *old = zb_dev_from_json(j);
    cJSON_Delete(j);
    zb_net_remove(z);
    run(3000);
    CHECK(old && old->n_ep == 1 && old->ready && zb_net_add(old) && old->n_ep == 8 && zb_ep_has(&old->ep[7], 0x0006, true));
    got.commands = 0;
    say(d, 1, 0x0006, 0, "0170FD000008");
    run(400);
    CHECK(got.commands == 1 && strstr(got.last, "\"Endpoint\":8"));
    run(60000);
    CHECK(!astray);

    // One whose reading never ended tells them apart as well, also those that
    // have no endpoint yet, and has them once it answers.
    j = zb_dev_json(old, true);
    cJSON_ReplaceItemInObject(j, "ready", cJSON_CreateFalse());
    eps = cJSON_GetObjectItem(j, "eps");
    while (cJSON_GetArraySize(eps) > 1) {
        cJSON_DeleteItemFromArray(eps, 1);
    }
    zb_dev_t *half = zb_dev_from_json(j);
    cJSON_Delete(j);
    zb_net_remove(old);
    run(3000);
    d->deaf = true;
    CHECK(half && zb_net_add(half) && !half->ready && half->n_ep == 1);
    run(2000);
    got.messages = got.commands = 0;
    say(d, 1, 0x0006, 0, "0171FD000005");
    run(400);
    CHECK(got.messages == 1 && got.commands == 1 && !half->ready && strstr(got.last, "\"0006!FD\":\"000005\",\"LidlPower\":0,") &&
          strstr(got.last, "\"Endpoint\":5"));
    say(d, 1, 0x0006, 0, "0172FD000001");
    run(400);
    CHECK(got.messages == 2 && got.commands == 2 && strstr(got.last, "\"Endpoint\":1"));
    d->deaf = false;
    for (int i = 0; i < 40 && !half->ready; i++) {
        char hex[40];
        snprintf(hex, sizeof(hex), "01%02XFD000002", 0x80 + i);
        say(d, 1, 0x0006, 0, hex);
        run(10000);
    }
    CHECK(half->ready && half->n_ep == 8 && zb_ep_has(&half->ep[4], 0x0006, true) && !astray);

    // And one whose maker is told only after all the rest.
    sim_t *l = add_sim(0x5E72, false, "", "TS1002");
    add_ep(l, 1, in, 6, out, 4);
    zb_dev_t *slow = join(l);
    CHECK(slow && slow->ready && slow->n_ep == 1);
    say(l, 1, 0x0000, 0, "18200A040042105F545A333030305F6A68716373667033");
    run(400);
    CHECK(slow && !strcmp(slow->manuf, "_TZ3000_jhqcsfp3") && slow->n_ep == 8 && zb_ep_has(&slow->ep[7], 0x0006, true));
    run(60000);
    CHECK(!astray);

    // Another maker's stays as it says it is.
    sim_t *o = add_sim(0x5E71, false, "_TZ3000_madeup00", "TS1002");
    add_ep(o, 1, in, 6, out, 4);
    zb_dev_t *x = join(o);
    CHECK(x && x->ready && x->n_ep == 1);
    // A remote that claims to take "on" is none the less one, but not where it
    // always listens: that may be a relay.
    static const uint16_t on_off = 0x0006;
    if (x) {
        x->ep[0].device = 0x0000;
        zb_ep_set_clusters(&x->ep[0], &on_off, 1, &on_off, 1);
        CHECK(zb_dev_only_tells(x, 1));
        x->sleepy = false;
        CHECK(!zb_dev_only_tells(x, 1));
        zb_ep_set_clusters(&x->ep[0], NULL, 0, &on_off, 1);
        CHECK(zb_dev_only_tells(x, 1));
        // While it is read anew its clusters are away: one that sleeps is as good as a remote.
        zb_ep_set_clusters(&x->ep[0], NULL, 0, NULL, 0);
        x->ready = false;
        CHECK(!zb_dev_only_tells(x, 1));
        x->sleepy = true;
        CHECK(zb_dev_only_tells(x, 1) && !zb_dev_only_tells(x, 2));
        CHECK_STR(zb_dev_kind(x), "other");
    }
    zb_net_stop();
}

// ---- New firmware for a device ----

static sim_t *a_tuya(uint16_t node, const char *maker, const char *points)
{
    static const uint16_t in[] = {0x0000, 0x0004, 0x0005, 0xEF00}, out[] = {0x0019, 0x000A};
    sim_t *d = add_sim(node, true, maker, "TS0601");
    add_ep(d, 1, in, 4, out, 2);
    unsigned dp, type, value;
    int n = 0, used = 0;
    while (sscanf(points, " %u:%u:%u%n", &dp, &type, &value, &used) == 3) {
        d->points[n].dp = (uint8_t)dp;
        d->points[n].type = (uint8_t)type;
        d->points[n++].value = value;
        points += used;
    }
    return d;
}

static int is_now(zb_dev_t *d, uint8_t ep, const char *name)
{
    const cJSON *v = zb_dev_value(d, ep, name);
    return cJSON_IsNumber(v) ? (int)(v->valuedouble * 10) : -999;
}

// Tuya's own protocol: devices with data points are lamps, switches and shades
// like any other.
static void data_points(void)
{
    begin();
    sim_t *d = a_tuya(0x1A2B, "_TZE200_fjjbhx9d", "1:1:0 2:2:500 7:1:1 8:2:1000");
    zb_dev_t *z = join(d);
    CHECK(z && z->ready && z->n_ep == 2);
    if (!z) {
        return;
    }
    // Two keys that dim, how they are, and nothing the device doesn't know.
    CHECK(zb_ep_has(&z->ep[0], 0x0006, false) && zb_ep_has(&z->ep[0], 0x0008, false) && zb_ep_has(&z->ep[0], 0xEF00, false));
    CHECK(zb_ep_has(&z->ep[1], 0x0006, false) && zb_ep_has(&z->ep[1], 0x0008, false) && z->ep[1].profile == 0x0104);
    CHECK(!zb_ep_has(&z->ep[0], 0x0004, false) && zb_ep_has(&z->ep[0], 0x0019, true));
    CHECK(!d->binds && !d->reports && d->asked_points == 1);
    CHECK(is_now(z, 1, "Power") == 0 && is_now(z, 1, "Dimmer") == 1270 && is_now(z, 2, "Power") == 10 && is_now(z, 2, "Dimmer") == 2540);
    CHECK(strstr(got.last, "\"Endpoint\":2") && strstr(got.last, "\"Dimmer\":254"));

    zb_target_t t = {.dev = z, .ep = 2};
    uint32_t v[3] = {0};
    int q = d->questions;
    got.messages = 0;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(500);
    CHECK(d->points[2].value == 0 && d->points[0].value == 0 && is_now(z, 2, "Power") == 0);
    CHECK(d->last_cluster == 0xEF00 && d->last_len == 3 + 7 && !memcmp(d->last + 5, "\x07\x01\x00\x01\x00", 5));
    CHECK(got.messages == 1 && strstr(got.last, "\"Power\":0,\"Endpoint\":2"));
    v[0] = 2;
    CHECK(!zb_net_command(&t, "Power", v, 1));
    run(500);
    CHECK(d->points[2].value == 1 && is_now(z, 2, "Power") == 10);
    t.ep = 0; // the first that dims
    v[0] = 254;
    CHECK(!zb_net_command(&t, "Dimmer", v, 1));
    run(500);
    CHECK(d->points[0].value == 1 && d->points[1].value == 1000 && is_now(z, 1, "Dimmer") == 2540);
    int c = d->commands;
    v[0] = 127;
    CHECK(!zb_net_command(&t, "Dimmer", v, 1)); // on already: said once
    run(500);
    CHECK(d->commands == c + 1 && d->points[1].value == 500);
    v[0] = 27;
    CHECK(!zb_net_command(&t, "DimmerStepUp", v, 1));
    run(500);
    CHECK(is_now(z, 1, "Dimmer") == 1540);
    v[0] = 0;
    CHECK(!zb_net_command(&t, "Dimmer", v, 1));
    run(500);
    CHECK(d->points[0].value == 0 && d->points[1].value == 606);
    // Reading asks for all of it at once; nothing else is asked.
    static const char *const names[] = {"Power"};
    CHECK(!zb_net_read(&t, names, 1));
    run(12000);
    CHECK(d->asked_points == 2 && d->questions == q);
    // Paired again, it is what it was, and its keys keep their names.
    zb_name_set(&z->ep[1].name, "Two");
    sim_join(d);
    run(8000);
    CHECK(d->asked_points == 3 && z->ready && z->n_ep == 2 && z->ep[1].name && !strcmp(z->ep[1].name, "Two") && zb_ep_has(&z->ep[1], 0x0008, false));

    // A shade: told where to go, or only to move. This one counts from the other end.
    sim_t *s = a_tuya(0x2B3C, "_TZE200_wmcdj3aq", "1:4:1 2:2:0 3:2:30");
    zb_dev_t *w = join(s);
    CHECK(w && w->ready && w->n_ep == 1 && zb_ep_has(&w->ep[0], 0x0102, false));
    CHECK(is_now(w, 1, "CurrentPositionLiftPercentage") == 300);
    t = (zb_target_t){.dev = w};
    v[0] = 75;
    CHECK(!zb_net_command(&t, "ShutterLift", v, 1));
    run(500);
    CHECK(s->points[1].value == 75 && s->points[2].value == 30);
    CHECK(!zb_net_command(&t, "ShutterOpen", v, 0));
    run(500);
    CHECK(s->points[0].value == 2);
    CHECK(!zb_net_command(&t, "ShutterClose", v, 0));
    run(500);
    CHECK(s->points[0].value == 0);
    CHECK(!zb_net_command(&t, "ShutterStop", v, 0));
    run(500);
    CHECK(s->points[0].value == 1);
    v[0] = 101;
    CHECK(!strcmp(zb_net_command(&t, "ShutterLift", v, 1), "value"));
    // As the page gives it to be copied.
    char line[96], ieee[17];
    zb_ieee_text(ieee, w->ieee);
    snprintf(line, sizeof(line), "{\"Device\":\"0x%s\",\"Send\":{\"ShutterLift\":50}}", ieee);
    ask("ZbSend", line, "{\"ZbSend\":\"Done\"}");
    run(500);
    CHECK(s->points[1].value == 50);
    t.dev = z;

    // A thermostat's setpoint, and data points that keep their numbers.
    sim_t *h = a_tuya(0x3C4D, "_TZE200_ckud7u2l", "2:2:200 3:2:185 7:1:0");
    zb_dev_t *x = join(h);
    CHECK(x && x->ready && zb_ep_has(&x->ep[0], 0x0201, false) && is_now(x, 1, "OccupiedHeatingSetpoint") == 200);
    t.dev = x;
    CHECK(!zb_net_write(&t, "OccupiedHeatingSetpoint", 21.5) && !zb_net_write(&t, "EF00/0107", 1));
    run(500);
    CHECK(h->points[0].value == 215 && h->points[2].value == 1 && is_now(x, 1, "OccupiedHeatingSetpoint") == 215);

    // A sensor's zone is what it is; one that only tells of presses is a remote.
    sim_t *l = a_tuya(0x4D5E, "_TZE200_kzm5w4iz", "1:1:1 3:2:80");
    zb_dev_t *y = join(l);
    CHECK(y && y->zone_type == 0x0015 && y->battery == 80 && is_now(y, 1, "Contact") == 10);
    // Its battery comes by itself: nobody asks an attribute it doesn't have.
    CHECK(!zb_net_settings_can(y) && !zb_net_settings_can(z));
    sim_t *r = a_tuya(0x5E6F, "_TZE200_dhke3p9w", "");
    zb_dev_t *p = join(r);
    CHECK(p && p->n_ep == 8 && !p->ep[0].device && zb_ep_has(&p->ep[7], 0x0006, true) && !zb_ep_has(&p->ep[7], 0x0006, false));
    got.messages = 0;
    say(r, 1, 0xEF00, 0, "09330200330304000101");
    run(400);
    CHECK(got.messages == 1 && strstr(got.last, "\"LidlPower\":1,\"Endpoint\":3"));

    // Unknown makers keep their numbers, and are what they were.
    sim_t *u = a_tuya(0x6F70, "_TZE200_abcdefgh", "1:1:1 2:2:200");
    zb_dev_t *o = join(u);
    CHECK(o && o->ready && o->n_ep == 1 && !zb_ep_has(&o->ep[0], 0x0006, false) && zb_ep_has(&o->ep[0], 0x0004, false));
    CHECK(!u->asked_points);

    // One that was known before this firmware knew what it is.
    cJSON *kept = zb_dev_json(o, true);
    cJSON_ReplaceItemInObjectCaseSensitive(kept, "manuf", cJSON_CreateString("_TZE200_aqnazj70"));
    cJSON_ReplaceItemInObjectCaseSensitive(kept, "ieee", cJSON_CreateString("00124B0000001234"));
    zb_dev_t *back = zb_dev_from_json(kept);
    cJSON_Delete(kept);
    CHECK(back && back->ready && zb_net_add(back) && back->n_ep == 4 && zb_ep_has(&back->ep[3], 0x0006, false));
    zb_net_stop();
}

static uint32_t sum;

// An image as such files are: a header, then parts with their length.
static uint8_t *image(uint16_t manuf, uint16_t type, uint32_t version, uint32_t body, uint16_t fields, uint16_t hw_from, uint32_t *len)
{
    const uint16_t head = (uint16_t)(56 + (fields & 4 ? 4 : 0));
    *len = head + 6 + body;
    uint8_t *p = calloc(1, *len + 16); // and something behind it
    zb_wr_t w = zb_wr(p, *len);
    zb_w32(&w, 0x0BEEF11E);
    zb_w16(&w, 0x0100);
    zb_w16(&w, head);
    zb_w16(&w, fields);
    zb_w16(&w, manuf);
    zb_w16(&w, type);
    zb_w32(&w, version);
    zb_w16(&w, 2);
    w.len += 32;
    zb_w32(&w, *len);
    if (fields & 4) {
        zb_w16(&w, hw_from);
        zb_w16(&w, 9);
    }
    zb_w16(&w, 0);
    zb_w32(&w, body);
    for (uint32_t i = 0; i < body; i++) {
        zb_w8(&w, (uint8_t)(i * 7 + (i >> 8)));
    }
    CHECK(!w.bad && w.len == *len);
    sum = 0;
    for (uint32_t i = 0; i < *len; i++) {
        sum = sum * 31 + p[i];
    }
    return p;
}

static bool fw_is(const zb_dev_t *d, const char *state, const char *why)
{
    cJSON *o = zb_net_ota_json(d);
    const cJSON *s = cJSON_GetObjectItem(o, "state"), *w = cJSON_GetObjectItem(o, "why");
    const bool same = !strcmp(s->valuestring, state) && (why ? w && !strcmp(w->valuestring, why) : !w);
    if (!same) {
        char *t = cJSON_PrintUnformatted(o);
        printf("firmware: %s\n", t);
        free(t);
    }
    cJSON_Delete(o);
    return same;
}

// Whoever gives an image away gets it back once, whatever becomes of it.
static int images_out;

static void image_back(void *p)
{
    images_out--;
    free(p);
}

static const char *offer(zb_dev_t *d, uint16_t manuf, uint16_t type, uint32_t version, uint16_t fields, uint16_t hw)
{
    uint32_t len;
    uint8_t *p = image(manuf, type, version, 3000, fields, hw, &len);
    images_out++;
    return zb_net_ota_begin(d, p, len + 16, image_back);
}

static void updating_devices(void)
{
    begin();
    sim_t *a = a_switch(0x5001), *b = a_switch(0x5002);
    a->fw.version = 0x1005;
    a->fw.manuf = 0x1286;
    a->fw.type = 0x0201;
    b->fw = a->fw;
    zb_dev_t *d = join(a), *e = join(b);
    CHECK(zb_net_ota_can(d) && fw_is(d, "none", NULL));

    // It asks by itself, as many do every day: there is nothing, and nobody is told.
    const int before = got.messages;
    sim_fw_query(a);
    run(1000);
    CHECK(a->fw.none == 1 && got.messages == before && fw_is(d, "none", NULL));

    CHECK(!strcmp(zb_net_ota_check(d), "ask_first") && !strcmp(offer(d, 0x1286, 0x0201, 0x1006, 0, 0), "ask_first"));
    CHECK(!zb_net_ota_ask(d) && fw_is(d, "asking", NULL));
    run(1000);
    CHECK(a->fw.notified == 1 && fw_is(d, "known", NULL) && !zb_net_ota_check(d));
    cJSON *o = zb_net_ota_json(d);
    CHECK(cJSON_GetObjectItem(o, "version")->valueint == 0x1005 && cJSON_GetObjectItem(o, "manuf")->valueint == 0x1286);
    CHECK(cJSON_GetObjectItem(o, "hw") && cJSON_GetObjectItem(o, "hw")->valueint == 3);
    cJSON_Delete(o);

    // Nothing that isn't for it.
    CHECK(!strcmp(offer(d, 0x1286, 0x0202, 0x1006, 0, 0), "other_device"));
    CHECK(!strcmp(offer(d, 0x1287, 0x0201, 0x1006, 0, 0), "other_device"));
    CHECK(!strcmp(offer(d, 0x1286, 0x0201, 0x1005, 0, 0), "not_newer_device"));
    CHECK(!strcmp(offer(d, 0x1286, 0x0201, 0x1006, 4, 4), "other_hardware"));
    uint32_t len;
    uint8_t *p = image(0x1286, 0x0201, 0x1006, 3000, 0, 0, &len);
    images_out += 3;
    CHECK(!strcmp(zb_net_ota_begin(d, p, len - 1, image_back), "not_ota_file")); // cut short
    p = image(0x1286, 0x0201, 0x1006, 3000, 0, 0, &len);
    p[58]++; // a part longer than there is
    CHECK(!strcmp(zb_net_ota_begin(d, p, len, image_back), "not_ota_file"));
    p = image(0x1286, 0x0201, 0x1006, 3000, 0, 0, &len);
    p[0]++;
    CHECK(!strcmp(zb_net_ota_begin(d, p, len, image_back), "not_ota_file") && !zb_net_ota_busy() && !images_out);

    // Whole, in blocks, and not faster than the network likes it.
    a->fw.page = a->fw.twice = true;
    CHECK(!offer(d, 0x1286, 0x0201, 0x1006, 4, 2) && fw_is(d, "offered", NULL) && zb_net_ota_busy());
    const uint32_t whole = sum;
    CHECK(!strcmp(zb_net_ota_ask(e), "busy") && fw_is(e, "none", NULL));
    run(5000);
    CHECK(fw_is(d, "sending", NULL) && a->fw.blocks > 10 && a->fw.blocks < 22);
    sim_fw_query(b); // another one asks meanwhile
    run(500);
    CHECK(b->fw.none == 1);
    run(15000);
    CHECK(a->fw.sum == whole && a->fw.at == 3066 && a->fw.big == 50 && a->fw.version == 0x1006);
    CHECK(fw_is(d, "installing", NULL) && a->fw.aborted == 0 && got.messages == before);
    const int asked = a->questions;
    run(20000);
    CHECK(fw_is(d, "done", NULL) && !zb_net_ota_busy() && a->questions > asked);

    // It finds something wrong with it.
    b->fw.refuse = true;
    CHECK(!zb_net_ota_ask(e));
    run(1000);
    CHECK(!offer(e, 0x1286, 0x0201, 0x1006, 0, 0));
    run(25000);
    CHECK(fw_is(e, "failed", "refused") && b->fw.version == 0x1005 && !zb_net_ota_busy());

    // Stopped on the way, by somebody and by itself.
    b->fw.refuse = false;
    CHECK(!strcmp(zb_net_ota_stop(e), "not_running") && !zb_net_ota_ask(e));
    run(1000);
    CHECK(!offer(e, 0x1286, 0x0201, 0x1006, 0, 0));
    run(4000);
    CHECK(!zb_net_ota_stop(e));
    run(1000);
    CHECK(fw_is(e, "failed", "stopped") && b->fw.aborted == 1 && !zb_net_ota_busy());
    b->fw.stops = true;
    CHECK(!zb_net_ota_ask(e));
    run(1000);
    CHECK(!offer(e, 0x1286, 0x0201, 0x1006, 0, 0));
    run(200000);
    CHECK(fw_is(e, "failed", "silent") && !zb_net_ota_busy());
    // The bridge itself is updated, and one that is gone.
    b->fw.stops = false;
    CHECK(!zb_net_ota_ask(e));
    run(1000);
    CHECK(!offer(e, 0x1286, 0x0201, 0x1006, 0, 0));
    run(3000);
    zb_net_ota_drop();
    run(3000);
    CHECK(fw_is(e, "failed", "bridge") && b->fw.aborted == 2);
    b->silent = true;
    CHECK(!zb_net_ota_ask(e));
    run(40000);
    CHECK(fw_is(e, "silent", NULL) && !strcmp(zb_net_ota_check(e), "ask_first"));
    b->silent = false;
    CHECK(!zb_net_ota_ask(e));
    run(1000);
    CHECK(!offer(e, 0x1286, 0x0201, 0x1006, 0, 0));
    run(3000);
    zb_net_remove(e);
    run(1000);
    CHECK(!zb_net_ota_busy() && !images_out);
    // Whatever comes on that cluster does no harm.
    for (int i = 0; i < 9; i++) {
        char hex[40];
        snprintf(hex, sizeof(hex), "01%02X%02X", i, i);
        say(a, 1, 0x0019, 0, hex);
        strcat(hex, "8612010206100000000000000032");
        say(a, 1, 0x0019, 0, hex);
    }
    run(2000);
}

// Milliseconds in 32 bits: after 24.9 days a time that has passed looks like
// one to come. Whatever happens again after a longer pause must work.
#define LONG_MS (26u * 86400u * 1000u)

// ---- Reading one that sleeps ---------------------------------------------------------

static uint16_t dozing;         // it fetches nothing

static bool dozes(uint16_t node)
{
    return node == dozing;
}

static void doze(sim_t *d, bool asleep)
{
    dozing = asleep ? d->node : 0;
    d->sleeping = asleep;
    ncp.away = dozes;
}

// "name=state:value …", then what was counted.
static bool reads_are(const zb_dev_t *z, const char *want)
{
    char t[600] = "";
    size_t n = 0;
    cJSON *o = zb_net_later_json(z);
    const cJSON *x;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(o, "items"))
    {
        char *v = cJSON_PrintUnformatted(cJSON_GetObjectItem(x, "value"));
        n += (size_t)snprintf(t + n, sizeof(t) - n, "%s=%s%s%s ", cJSON_GetObjectItem(x, "name")->valuestring,
                              cJSON_GetObjectItem(x, "state")->valuestring, v ? ":" : "", v ? v : "");
        free(v);
    }
    snprintf(t + n, sizeof(t) - n, "%s", cJSON_GetObjectItem(o, "state")->valuestring);
    cJSON_Delete(o);
    if (strcmp(t, want)) {
        printf("reads: %s\n       %s expected\n", t, want);
    }
    return !strcmp(t, want);
}

static int counted_reads(const zb_dev_t *z, const char *what)
{
    cJSON *o = zb_net_later_json(z);
    const cJSON *x = cJSON_GetObjectItem(o, what);
    const int n = cJSON_IsNumber(x) ? x->valueint : -1;
    cJSON_Delete(o);
    return n;
}

// How often it says so in what the page shows of the last tries.
static int in_log(const zb_dev_t *z, const char *what)
{
    int n = 0;
    cJSON *o = zb_net_later_json(z);
    const cJSON *x;
    cJSON_ArrayForEach(x, cJSON_GetObjectItem(o, "log"))
    {
        n += !strcmp(cJSON_GetObjectItem(x, "what")->valuestring, what);
    }
    cJSON_Delete(o);
    return n;
}

static zb_dev_t *a_sleeper(sim_t **out, uint16_t node)
{
    static const uint16_t in[] = {0x0000, 0x0001, 0x0402, 0x0405}, o[] = {0x0019};
    sim_t *p = add_sim(node, false, "Made up", "Sleeper");
    add_ep(p, 1, in, 4, o, 1);
    p->battery = 150;
    p->temperature = 2150;
    p->humidity = 5500;
    *out = p;
    return join(p);
}

#define AWAKE(p) say(p, 1, 0x0402, 0, "18010A0000295708")

static void sleeping_ones(void)
{
    static const zb_later_t T[] = {{"Temperature", 0}}, TWO[] = {{"Temperature", 1}, {"TemperatureMinMeasuredValue", 1}},
                            ALL[] = {{"Humidity", 0}, {"BatteryPercentage", 0}, {"ModelId", 0}, {"Temperature", 0}},
                            NO[] = {{"Nothing", 0}}, V[] = {{"BatteryVoltage", 0}},
                            PLAIN[] = {{"0402/0000", 0}, {"0000/0005", 0}, {"0402/0001", 0}};
    static const char *const READ[] = {"Temperature"};
    begin();
    sim_t *p, *q;
    zb_dev_t *z = a_sleeper(&p, 0x4E5F);
    CHECK(z && z->ready && z->sleepy);
    if (!z) {
        return;
    }
    z->battery_at = clock_utc; // not asked for that as well
    CHECK(!zb_net_later_state(z) && reads_are(z, "none"));
    CHECK(!strcmp(zb_net_later_begin(z, NO, 1, false), "unknown_attribute") && !zb_net_later_state(z));
    CHECK(!strcmp(zb_net_later_begin(z, T, 0, false), "bad_request"));

    // It fetches what waits for it though it says nothing: answered at once.
    CHECK(!zb_net_later_begin(z, T, 1, false));
    run(1000);
    CHECK(reads_are(z, "Temperature=value:21.5 done") && counted_reads(z, "asked") == 1 && counted_reads(z, "got") == 1);

    // It sleeps for hours. One question, then nothing until it says a word, and nobody takes it for gone.
    doze(p, true);
    run(40000);
    int marks = got.events[ZB_EV_HEARD], sends = ncp.sends;
    CHECK(!zb_net_later_begin(z, ALL, 4, false));
    run(4 * 3600000);
    CHECK(reads_are(z, "Humidity=waiting BatteryPercentage=waiting ModelId=waiting Temperature=waiting waiting"));
    CHECK(counted_reads(z, "asked") == 2 && !counted_reads(z, "got") && !counted_reads(z, "woke") && in_log(z, "lost") == 2);
    CHECK(!z->failed && got.events[ZB_EV_HEARD] == marks && ncp.sends < sends + 400);
    doze(p, false);
    say(p, 1, 0x0405, 0, "18020A0000219411"); // humidity, by itself
    run(3000);
    CHECK(reads_are(z, "Humidity=value:45 BatteryPercentage=value:75 ModelId=value:\"Sleeper\" Temperature=value:21.5 done"));
    CHECK(counted_reads(z, "asked") == 5 && counted_reads(z, "woke") == 1);
    CHECK(got.events[ZB_EV_HEARD] == marks + 1); // the page is told that it is over
    run(4 * 3600000);
    CHECK(!zb_net_later_state(z)); // and it is forgotten

    // Somebody asks, then presses its button. The question from before is gone at
    // its parent, but the radio hasn't said so yet: it is asked anew all the same.
    doze(p, true);
    run(40000);
    ncp.away_ms = 20000;
    CHECK(!zb_net_later_begin(z, T, 1, false));
    run(9000);
    doze(p, false);
    say(p, 1, 0x0405, 0, "18020A0000219411");
    run(400);
    CHECK(reads_are(z, "Temperature=value:21.5 done") && counted_reads(z, "asked") == 2 && in_log(z, "lost") == 1);
    run(30000);
    CHECK(counted_reads(z, "asked") == 2 && in_log(z, "lost") == 1); // the radio's word comes late, and counts no more
    // It tells it by itself, which doesn't say that it had the question.
    doze(p, true);
    CHECK(!zb_net_later_begin(z, T, 1, false));
    run(3000);
    AWAKE(p);
    run(30000);
    CHECK(reads_are(z, "Temperature=value:21.35 done") && !counted_reads(z, "got") && counted_reads(z, "woke") == 1 && !in_log(z, "got"));
    // Its parent still has it when it wakes, and it gets lost all the same: asked once more, at once.
    doze(p, true);
    ncp.away_ms = 5000;
    CHECK(!zb_net_later_begin(z, V, 1, false));
    run(3000);
    doze(p, false);
    say(p, 1, 0x0405, 0, "18020A0000219411");
    run(1000);
    CHECK(counted_reads(z, "asked") == 1 && reads_are(z, "BatteryVoltage=waiting waiting"));
    run(1500);
    CHECK(reads_are(z, "BatteryVoltage=none done") && counted_reads(z, "asked") == 2 && counted_reads(z, "woke") == 1);
    // One that is heard and never fetches anything is asked once for each word, not on and on.
    doze(p, true);
    CHECK(!zb_net_later_begin(z, V, 1, false));
    run(20000);
    AWAKE(p);
    run(60000);
    CHECK(counted_reads(z, "asked") == 2 && in_log(z, "lost") == 2);
    doze(p, false);
    ncp.away_ms = 0;
    zb_net_later_end(z);

    // One value it doesn't have: it says so, and isn't asked again.
    int asked = p->questions;
    CHECK(!zb_net_later_begin(z, TWO, 2, false));
    run(1000);
    CHECK(reads_are(z, "Temperature=value:21.5 TemperatureMinMeasuredValue=none done") && p->questions == asked + 1);

    // By numbers, as the device says it.
    CHECK(!zb_net_later_begin(z, PLAIN, 3, false));
    run(1000);
    CHECK(reads_are(z, "0402/0000=value:2150 0000/0005=value:\"Sleeper\" 0402/0001=none done"));

    // It has the question and doesn't answer: that is something else than asleep.
    p->deaf = true;
    CHECK(!zb_net_later_begin(z, V, 1, false));
    run(10000);
    CHECK(reads_are(z, "BatteryVoltage=silent waiting") && counted_reads(z, "got") == 1);
    for (int i = 0; i < 2; i++) {
        AWAKE(p);
        run(10000);
    }
    CHECK(reads_are(z, "BatteryVoltage=silent done") && counted_reads(z, "asked") == 3 && !z->failed);
    AWAKE(p);
    run(3000);
    CHECK(counted_reads(z, "asked") == 3);
    p->deaf = false;

    // Often: one question after the other, for five minutes, and it goes on waiting then.
    doze(p, true);
    run(40000);
    CHECK(!zb_net_later_begin(z, V, 1, true) && counted_reads(z, "often") == 300);
    run(100000);
    int n = counted_reads(z, "asked");
    CHECK(n >= 15 && n <= 19 && reads_are(z, "BatteryVoltage=waiting waiting"));
    CHECK(counted_reads(z, "often") > 190 && counted_reads(z, "often") <= 200);
    run(210000);
    n = counted_reads(z, "asked");
    CHECK(n >= 45 && n <= 52 && counted_reads(z, "often") == -1 && !strcmp(zb_net_later_state(z), "waiting"));
    run(60000);
    CHECK(counted_reads(z, "asked") == n && !z->failed);
    // Again, and somebody presses its button: the question is there already.
    CHECK(!zb_net_later_often(z, true));
    run(20000);
    CHECK(counted_reads(z, "asked") > n);
    // Only one device at a time, but others may wait.
    zb_dev_t *y = a_sleeper(&q, 0x5A5A);
    y->battery_at = clock_utc;
    CHECK(!strcmp(zb_net_later_begin(y, T, 1, true), "busy") && !zb_net_later_state(y));
    CHECK(!zb_net_later_begin(y, T, 1, false));
    run(1000);
    CHECK(reads_are(y, "Temperature=value:21.5 done") && !strcmp(zb_net_later_state(z), "waiting"));
    CHECK(!strcmp(zb_net_later_often(y, true), "not_running"));
    CHECK(!zb_net_later_often(z, false) && counted_reads(z, "often") == -1);
    n = counted_reads(z, "asked");
    run(60000);
    CHECK(counted_reads(z, "asked") == n);
    doze(p, false);
    AWAKE(p);
    run(2000);
    CHECK(!strcmp(zb_net_later_state(z), "done"));
    zb_net_later_end(z);
    CHECK(reads_are(z, "none"));

    // One that came from another bridge, and never says what it can do: asked all the same.
    sim_t *r;
    zb_dev_t *x = a_sleeper(&r, 0x6B6B);
    x->battery_at = clock_utc;
    doze(r, true);
    x->ready = false;
    memset(&x->iv, 0, sizeof(x->iv));
    while (x->n_ep) {
        zb_dev_forget_ep(x, x->n_ep - 1);
    }
    CHECK(!x->n_ep);
    r->mum = true;
    CHECK(!zb_net_later_begin(x, ALL, 4, false));
    run(40000);
    CHECK(reads_are(x, "Humidity=waiting BatteryPercentage=waiting ModelId=waiting Temperature=waiting waiting") && in_log(x, "lost") == 2);
    doze(r, false);
    AWAKE(r);
    run(3000);
    CHECK(reads_are(x, "Humidity=value:55 BatteryPercentage=value:75 ModelId=value:\"Sleeper\" Temperature=value:21.35 done") && !x->ready);
    r->mum = false;
    run(60000);
    zb_net_later_end(x);

    // While it is asked, somebody else's messages go on as before: a command isn't
    // held up, and one that reads it and gets nothing marks it as always.
    doze(p, true);
    run(40000);
    CHECK(!zb_net_later_begin(z, V, 1, true));
    run(20000);
    CHECK(!z->failed);
    const zb_target_t t = {.dev = z};
    CHECK(!zb_net_read(&t, READ, 1));
    run(60000);
    CHECK(z->failed);
    doze(p, false);
    run(8000); // fetched by itself: the answer clears the mark
    CHECK(!z->failed && !strcmp(zb_net_later_state(z), "done"));

    // After a day nobody waits any more. A device that goes takes it along.
    doze(p, true);
    run(40000);
    CHECK(!zb_net_later_begin(z, T, 1, false));
    run(86390000);
    CHECK(!strcmp(zb_net_later_state(z), "waiting"));
    run(20000);
    CHECK(reads_are(z, "Temperature=waiting expired"));
    CHECK(!zb_net_later_begin(z, T, 1, true));
    run(100);
    zb_net_remove(z);
    run(30000);
    zb_net_stop();

    // One that speaks in data points is asked for all of them at once.
    begin();
    p = a_tuya(0x1A2B, "_TZE200_fjjbhx9d", "1:1:0 2:2:500 7:1:1 8:2:1000");
    z = join(p);
    CHECK(z && z->ready);
    static const zb_later_t POINTS[] = {{"Power", 2}, {"Dimmer", 2}};
    asked = p->asked_points;
    CHECK(!zb_net_later_begin(z, POINTS, 2, false));
    run(1000);
    CHECK(reads_are(z, "Power=value:1 Dimmer=value:254 done") && p->asked_points == asked + 1);
    zb_net_stop();
}

static void long_quiet(void)
{
    begin();
    ncp.clock += LONG_MS; // nobody has paired anything yet
    run(100);
    sim_t *d = a_switch(0x1A2B);
    zb_dev_t *z = join(d);
    CHECK(z && z->ready);
    if (!z) {
        return;
    }
    for (int i = 0; i < 12; i++) {
        zb_net_permit(60);
        run(1500);
    }
    say(d, 1, 0x0006, 0, "0121FD01");
    run(100);
    ncp.clock += LONG_MS;
    run(100);
    permit_all = 0;
    zb_net_permit(60);
    run(500);
    CHECK(permit_all > 50); // the last nine broadcasts were long ago
    got.commands = 0;
    say(d, 1, 0x0006, 0, "0121FD01");
    run(100);
    CHECK(got.commands == 1); // and so was the press with this number
    zb_net_remove(z);
    const int left = zb_net_count();
    run(1000);
    CHECK(d->leaves == 1);
    ncp.clock += LONG_MS;
    run(100);
    say(d, 1, 0x0006, 0, "18030A00001001");
    run(1000);
    CHECK(d->leaves == 2 && zb_net_count() == left);
    zb_net_stop();
}

// Whatever comes over the air, made up or cut short: each message in memory of
// its own size, so that a byte read behind its end is found.
static zb_radio_events_t to_core;
static void wire_start(const zb_port_t *port, const zb_radio_events_t *ev)
{
    to_core = *ev;
    zb_radio_ezsp.start(port, ev);
}

static size_t made_up(uint8_t *b, size_t max, uint16_t cluster)
{
    static const uint8_t TYPE[] = {0x00, 0x08, 0x10, 0x18, 0x19, 0x1B, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x27, 0x28, 0x29, 0x2A, 0x2B,
                                   0x30, 0x31, 0x38, 0x39, 0x3A, 0x41, 0x42, 0x43, 0x44, 0x48, 0x4C, 0x50, 0x51, 0xE0, 0xE1, 0xE2,
                                   0xE8, 0xE9, 0xEA, 0xF0, 0xF1, 0xFF};
    static const uint8_t CONTROL[] = {0x18, 0x18, 0x08, 0x09, 0x19, 0x01, 0x11, 0x10, 0x00, 0x1C, 0x0D};
    static const uint16_t ATTR[] = {0x0000, 0x0001, 0x0002, 0x0004, 0x0005, 0x0008, 0x0020, 0x0021, 0x4001, 0x5000, 0x8001, 0xFF01, 0xFF02, 0xF7, 0xD010};
    size_t n = 0;
    b[n++] = rand() % 12 ? CONTROL[(size_t)rand() % sizeof(CONTROL)] : (uint8_t)rand();
    if (b[0] & 4) {
        b[n++] = 0x5F;
        b[n++] = 0x11;
    }
    b[n++] = (uint8_t)rand();
    static const uint8_t COMMAND[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0A, 0x0A, 0x0A, 0x0B, 0x0D, 0x11, 0x24, 0x25, 0xFD};
    const uint8_t cmd = b[n++] = rand() % 8 ? COMMAND[(size_t)rand() % sizeof(COMMAND)] : (uint8_t)rand();
    if (cluster == 0xEF00 && rand() % 4) { // Tuya's data points
        b[n++] = 0;
        b[n++] = (uint8_t)rand();
        while (n + 9 < max && rand() % 4) {
            const uint8_t type = (uint8_t)(rand() % 6), len = (uint8_t)(rand() % 6 ? (type == 2 ? 4 : 1) : rand() % 20);
            b[n++] = (uint8_t)(1 + rand() % 20);
            b[n++] = type;
            b[n++] = 0;
            b[n++] = len;
            for (int i = 0; i < len && n < max; i++) {
                b[n++] = (uint8_t)(rand() % 3 ? 0 : rand());
            }
        }
    }
    while (n + 8 < max && rand() % (max > 100 ? 20 : 5)) { // attributes, as reported or as answered
        const uint16_t attr = rand() % 6 ? ATTR[(size_t)rand() % (sizeof(ATTR) / 2)] : (uint16_t)rand();
        b[n++] = (uint8_t)attr;
        b[n++] = (uint8_t)(attr >> 8);
        if (cmd == 1) {
            b[n++] = rand() % 6 ? 0 : 0x86;
        }
        b[n++] = TYPE[(size_t)rand() % sizeof(TYPE)];
        for (int i = rand() % 10; i > 0 && n < max; i--) {
            b[n++] = (uint8_t)(rand() % 2 ? rand() % 12 : rand());
        }
    }
    return rand() % 3 ? n : (size_t)rand() % (n + 1);
}

static void anything(void)
{
    static const uint16_t CLUSTER[] = {0x0000, 0x0001, 0x0003, 0x0004, 0x0005, 0x0006, 0x0008, 0x0012, 0x0019, 0x000A, 0x0020, 0x0101, 0x0102,
                                       0x0201, 0x0300, 0x0400, 0x0402, 0x0403, 0x0405, 0x0406, 0x0500, 0x0501, 0x0502, 0x0702, 0x0B04,
                                       0x1000, 0xE000, 0xE001, 0xEF00, 0xEF00, 0xEF00, 0xFC00, 0xFCC0, 0xFC11, 0xFC7F};
    static const uint16_t ZDO[] = {0x0000, 0x0001, 0x0006, 0x0013, 0x0036, 0x8000, 0x8001, 0x8002, 0x8004, 0x8005, 0x8021, 0x8031, 0x8032, 0x8034, 0x8038};
    static zb_radio_t wire;
    wire = zb_radio_ezsp;
    wire.start = wire_start;
    begin();
    zb_net_stop();
    zb_net_start(&wire, ncp_port(), &HOST);
    run(5000);
    CHECK(zb_net_state() == ZB_RADIO_ONLINE && to_core.aps);
    sim_t *d[4] = {a_switch(0x1A2B), a_tuya(0x1A2C, "_TZE200_fjjbhx9d", "1:1:0 2:2:500 7:1:1 8:2:1000"),
                   a_tuya(0x1A2D, "_TZE200_nobody00", "1:1:0 2:2:500"), a_switch(0x4001)};
    for (int i = 0; i < 4; i++) {
        zb_dev_t *z = join(d[i]);
        CHECK(z && z->ready);
    }
    srand(1);
    for (int i = 0; i < 150000; i++) {
        uint8_t b[250]; // as much as ZNP hands over
        const bool zdo = rand() % 12 == 0;
        const uint16_t cluster = zdo ? ZDO[(size_t)rand() % (sizeof(ZDO) / 2)] : rand() % 30 ? CLUSTER[(size_t)rand() % (sizeof(CLUSTER) / 2)] : (uint16_t)rand();
        size_t n = made_up(b, i % 4 ? 80 : sizeof(b), cluster);
        if (zdo) {
            n = (size_t)rand() % (i % 4 ? 60 : sizeof(b));
            for (size_t k = 0; k < n; k++) {
                b[k] = (uint8_t)(rand() % 3 ? rand() % 5 : rand());
            }
            if (n > 3 && rand() % 2) { // about one it knows
                b[1] = 0;
                b[2] = 0x2B;
                b[3] = 0x1A;
            }
        }
        uint8_t *exact = malloc(n ? n : 1);
        memcpy(exact, b, n);
        const zb_aps_in_t in = {.src = d[rand() % 4]->node, .group = rand() % 20 ? 0 : (uint16_t)(rand() % 100), .profile = zdo ? 0 : 0x0104,
                                .cluster = cluster, .src_ep = zdo ? 0 : (uint8_t)(rand() % 8 ? 1 + rand() % 2 : rand()), .dst_ep = zdo ? 0 : 1,
                                .lqi = (uint8_t)rand(), .rssi = -60, .data = n ? exact : exact + 1, .len = (uint16_t)n};
        to_core.aps(to_core.ctx, &in);
        free(exact);
        if (i % 40 == 0) {
            run(20);
        }
    }
    // Among them were devices that aren't there; each is asked a few times.
    run(20 * 60000);
    for (zb_dev_t *q = zb_net_devices(); q; q = q->next) {
        CHECK(q->ready || q->node == 0xFFFF || q->iv.stalled);
    }
    CHECK(got.locked == 0 && zb_net_state() == ZB_RADIO_ONLINE);
    // It goes on as if nothing had been.
    zb_dev_t *z = join(d[0]);
    CHECK(z && z->ready);
    got.commands = 0;
    say(d[0], 1, 0x0006, 0, "01F7FD01");
    run(200);
    CHECK(got.commands == 1);
    zb_net_stop();
}

// Commands as somebody's script may send them when it goes wrong.
static void any_command(void)
{
    static const char *const NAMES[] = {"ZbSend", "ZbSend", "ZbSend", "ZbSend", "ZbName", "ZbSwitch", "ZbGroup", "ZbPermitJoin", "Zb"};
    static const char *const PARTS[] = {"{", "}", "[", "]", ":", ",", "\"Device\":", "\"Group\":", "\"Endpoint\":", "\"Cluster\":", "\"Manuf\":", "\"Send\":",
                                        "\"Read\":", "\"Write\":", "\"Power\"", "\"Dimmer\"", "\"Color\"", "\"HueSat\"", "\"Hue\"", "\"0006/5000\"", "\"0006/00\"",
                                        "\"CT\"", "\"0x1A2B\"", "\"1\"", "\"0006_40/011E00\"", "\"EF00/0101010001\"", "\"FFFF!02/\"", "0", "1", "2", "-1", "1e30",
                                        "65536", "4294967296", "null", "true", "\"a\\\"b\"", "\"\"", "1.5", "0x1A2B", ",Name", ",1", "toggle", "0006", "/", "!", "_"};
    begin();
    sim_t *d = a_switch(0x1A2B), *t = a_tuya(0x1A2C, "_TZE200_fjjbhx9d", "1:1:0 2:2:500 7:1:1 8:2:1000");
    zb_dev_t *z = join(d);
    CHECK(z && z->ready && join(t));
    ask("ZbSend", "{\"Device\":-1,\"Send\":{\"Power\":1}}", "{\"ZbSend\":\"Unknown device\"}");
    ask("ZbSend", "{\"Device\":\"0x1A2B\",\"Endpoint\":1,\"Send\":{\"Dimmer\":1e30}}", "{\"ZbSend\":\"Done\"}");
    srand(2);
    for (int i = 0; i < 200000; i++) {
        char p[1200] = "";
        if (rand() % 2) { // close to right
            static const char *const HOW[] = {"Send", "Read", "Write"};
            snprintf(p, sizeof(p), "{\"%s\":%s,\"%s\":", rand() % 4 ? "Device" : "Group", PARTS[22 + rand() % 2 * (rand() % 14)], HOW[rand() % 3]);
        }
        for (int k = rand() % 14; k > 0; k--) {
            strcat(p, PARTS[(size_t)rand() % (sizeof(PARTS) / sizeof(PARTS[0]))]);
        }
        if (rand() % 2) {
            strcat(p, "}");
        }
        if (i % 500 == 0) { // and a long one
            memset(p, i % 1000 ? 'x' : '1', sizeof(p) - 1);
        }
        cJSON *o = zb_cmnd(NAMES[(size_t)rand() % (sizeof(NAMES) / sizeof(NAMES[0]))], p);
        char *text = o ? cJSON_PrintUnformatted(o) : NULL;
        cJSON_free(text);
        cJSON_Delete(o);
        if (i % 50 == 0) {
            run(20);
        }
    }
    run(120000);
    CHECK(got.locked == 0 && zb_net_state() == ZB_RADIO_ONLINE);
    z = join(d);
    CHECK(z && z->ready);
    zb_net_stop();
}

// The radio answers half of what it is asked about its network. What was known
// must not become zeros, which the settings would then keep.
static void public_keys(void)
{
    uint8_t k[16] = {1, 3, 5, 7, 9, 11, 13, 15, 0, 2, 4, 6, 8, 10, 12, 13};
    CHECK(zb_net_key_public(k));
    k[15]++;
    CHECK(!zb_net_key_public(k));
    memcpy(k, "ZigBeeAlliance09", 16);
    CHECK(zb_net_key_public(k));
    memset(k, 0xFF, 16);
    CHECK(zb_net_key_public(k));
    k[0] = 0;
    CHECK(!zb_net_key_public(k));
}

static void half_told(void)
{
    static const uint8_t NONE[ZB_KEY_LEN];
    begin();
    ncp.net.frame_counter = 5000;
    ncp.net.key_seq = 2;
    run(70000); // a new one has sent nothing: asked again after a minute
    zb_network_t was, n;
    CHECK(zb_net_network(&was) && was.frame_counter == 5000 && was.key_seq == 2 && memcmp(was.tc_key, NONE, ZB_KEY_LEN));
    ncp.half = true;
    ncp.net.frame_counter = 6000;
    run(3700000);
    CHECK(zb_net_network(&n) && n.frame_counter == 5000 && n.key_seq == 2 && !memcmp(n.tc_key, was.tc_key, ZB_KEY_LEN));
    ncp.half = false;
    run(3700000);
    CHECK(zb_net_network(&n) && n.frame_counter == 6000);

    // Right after a start only the settings know.
    zb_network_t kept = n;
    kept.frame_counter = kept.key_seq = 0;
    memset(kept.tc_key, 0, ZB_KEY_LEN);
    CHECK(zb_net_fill(&kept, &was) && kept.frame_counter == 5000 && kept.key_seq == 2 && !memcmp(kept.tc_key, was.tc_key, ZB_KEY_LEN));

    // Another network has nothing from the one before.
    kept = n;
    kept.key[0] ^= 1;
    kept.frame_counter = 0;
    memset(kept.tc_key, 0, ZB_KEY_LEN);
    CHECK(!zb_net_fill(&kept, &was) && !kept.frame_counter && !memcmp(kept.tc_key, NONE, ZB_KEY_LEN));
}

// What was pressed long ago is told to nobody any more. What a device says of
// itself is, however old, and a keypad's codes never come by this way.
static void late(void)
{
    sim_t *d;
    zb_dev_t *z = lamp_beside(&d, true);
    CHECK(z && z->way);
    if (!z || !z->way) {
        return;
    }
    static const struct {
        uint16_t cluster;
        uint8_t len, said[12];
    } PRESS[] = {
        {0x0006, 3, {0x01, 0, 0x02}},                               // toggle
        {0x0008, 7, {0x01, 0, 0x02, 0x00, 0x20, 0x05, 0x00}},       // a step
        {0x0005, 6, {0x01, 0, 0x05, 0x00, 0x00, 0x02}},             // a scene
        {0x0012, 8, {0x18, 0, 0x0A, 0x55, 0x00, 0x21, 0x02, 0x00}}, // a report that is a double press,
        {0x0012, 8, {0x18, 0, 0x0A, 0x55, 0x00, 0x21, 0x00, 0x00}}, // and one of a cube that is shaken,
        {0x000C, 10, {0x18, 0, 0x0A, 0x55, 0x00, 0x39, 0x00, 0x00, 0x34, 0x42}}, // or turned
    };
    uint8_t seq = 40;
    for (int i = 0; i < 6; i++) {
        if (i >= 3) {
            strcpy(z->model, i == 3 ? "lumi.remote.b1acn01" : "lumi.sensor_cube"); // whose reports are presses
        }
        for (int late = 0; late < 2; late++) {
            uint8_t b[12];
            memcpy(b, PRESS[i].said, sizeof(b));
            b[1] = ++seq;
            run(20000);         // nothing newer of it was heard
            z->way->lost = z->way->reached = true;
            way_new();
            hand(BY, d->ieee, d->node, 0x0104, PRESS[i].cluster, 1, b, PRESS[i].len, late ? 10500 : 9000);
            run(1000);          // a report waits a moment for more
            CHECK(got.values == !late && got.messages == !late);
        }
    }
    run(60000);
    z->way->lost = z->way->reached = true;
    way_new();
    const int was = value_of(z, "Power");
    hand(BY, d->ieee, d->node, 0x0104, 0x0006, 1, (uint8_t[]){0x18, ++seq, 0x0A, 0, 0, 0x10, was != 1}, 7, 50000);
    run(100);
    CHECK(got.values == 1 && value_of(z, "Power") == (was != 1));
    way_new();
    hand(BY, d->ieee, d->node, 0x0104, 0x0500, 1, (uint8_t[]){0x09, ++seq, 0x00, 1, 0, 0, 0, 0, 0}, 9, 50000);
    run(100);
    CHECK(got.values == 1);
    way_new();
    hand(BY, d->ieee, d->node, 0x0104, 0x0501, 1, (uint8_t[]){0x01, ++seq, 0x02}, 3, 0);
    hand(BY, d->ieee, d->node, 0x0104, 0x0101, 1, (uint8_t[]){0x09, ++seq, 0x20, 0, 0, 1, 1}, 7, 0);
    run(100);
    CHECK(!got.values && !got.messages);
    zb_net_stop();
}

static void ways(void)
{
    late();
    another_way();
    side_by_side();
    behind_a_question();
    any_way();
    said_twice();
    ties();
}

int main(int argc, char **argv)
{
    ncp_verbose = argc > 1 && !strcmp(argv[1], "-v");
    if (argc > 1 && !strcmp(argv[1], "ways")) { // these alone, while working on them
        ways();
        return report("test_zb_net");
    }
    if (argc > 1 && !strcmp(argv[1], "sleeping")) {
        sleeping_ones();
        return report("test_zb_net");
    }
    joining();
    read_anew();
    opening();
    lending();
    talking();
    pressing();
    commanding();
    tasmota();
    taken();
    trouble();
    moving();
    stored_before();
    mapping();
    half_told();
    public_keys();
    there_or_not();
    busy_line();
    crowd();
    all_asked();
    sliding();
    ways();
    routers();
    settings();
    kinds();
    data_points();
    one_endpoint();
    updating_devices();
    sleeping_ones();
    long_quiet();
    anything();
    any_command();
    return report("test_zb_net");
}
