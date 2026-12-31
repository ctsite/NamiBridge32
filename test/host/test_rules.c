// SPDX-License-Identifier: GPL-3.0-or-later
//
// The triggers, row by row against what the Berry scripts they replace do
// on Tasmota, and what those got wrong.

#include <stdlib.h>

#include "check.h"
#include "nb_rules.h"
#include "odd.h"

#define DOOR "00124B0000000001"
#define LAMP "00124B0000000002"
#define KNOB "00124B0000000003"
#define SW_A "00124B000000000A"
#define SW_B "00124B000000000B"
#define SW_C "00124B000000000C"

static char did[4096];          // everything the rules did, in order
static uint32_t ms;
static int64_t utc;
static cJSON *known;            // "<dev>/<ep>/<attr>"

static void add(const char *t)
{
    strncat(did, did[0] ? " | " : "", sizeof(did) - strlen(did) - 1);
    strncat(did, t, sizeof(did) - strlen(did) - 1);
}
static bool h_command(void *c, const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n)
{
    (void)c;
    char t[120];
    int k = dev ? snprintf(t, sizeof(t), "%s/%u %.60s", dev + 14, ep, cmd) : snprintf(t, sizeof(t), "group %u %.60s", group, cmd);
    for (int i = 0; i < n; i++) {
        k += snprintf(t + k, sizeof(t) - (size_t)k, "%s%u", i ? "," : " ", (unsigned)v[i]);
    }
    add(t);
    return true;
}
static void h_web(void *c, const char *url, bool any)
{
    (void)c;
    char t[700];
    snprintf(t, sizeof(t), "web%s %s", any ? "!" : "", url);
    add(t);
}
static void h_mqtt(void *c, const char *topic, const char *payload, bool retain)
{
    (void)c;
    char t[700];
    snprintf(t, sizeof(t), "mqtt%s %s=%s", retain ? "!" : "", topic, payload);
    add(t);
}
static void h_yeelight(void *c, const char *host, const char *what, int bright)
{
    (void)c;
    char t[100];
    int n = snprintf(t, sizeof(t), "yeelight %.60s %s", host, what);
    if (bright) {
        snprintf(t + n, sizeof(t) - (size_t)n, " %d%%", bright);
    }
    add(t);
}
static const cJSON *h_value(void *c, const char *dev, uint8_t ep, const char *attr)
{
    (void)c;
    char key[80];
    snprintf(key, sizeof(key), "%s/%u/%s", dev, ep ? ep : 1, attr);
    return cJSON_GetObjectItemCaseSensitive(known, key);
}
static int64_t h_utc(void *c)
{
    (void)c;
    return utc;
}
static int64_t summer, winter; // Berlin's, from and to when, for daylight()
static int32_t h_zone(void *c)
{
    (void)c;
    return summer ? (utc >= summer && utc < winter ? 7200 : 3600) : 8 * 3600;
}
static uint32_t h_now(void *c)
{
    (void)c;
    return ms;
}

static void is(const char *dev, int ep, const char *attr, double v)
{
    char key[80];
    snprintf(key, sizeof(key), "%s/%d/%s", dev, ep, attr);
    cJSON_DeleteItemFromObjectCaseSensitive(known, key);
    cJSON_AddNumberToObject(known, key, v);
}

static void pass(uint32_t t)
{
    for (uint32_t i = 0; i < t; i += 100) {
        ms += 100;
        if (utc && ms % 1000 < 100) {
            utc++;
        }
        nb_rules_tick();
    }
}

static void use(const char *json)
{
    char where[40];
    cJSON *d = cJSON_Parse(json);
    CHECK(d != NULL);
    const char *why = nb_rules_set(d, where, sizeof(where));
    if (why) {
        printf("%s at %s\n", why, where);
        cJSON_Delete(d);
    }
    CHECK(!why);
}

static void begin(const char *json)
{
    static const nb_rules_host_t H = {.command = h_command, .web = h_web, .mqtt = h_mqtt, .yeelight = h_yeelight,
                                      .value = h_value, .utc = h_utc, .utc_offset = h_zone, .now_ms = h_now};
    nb_rules_stop();
    cJSON_Delete(known);
    known = cJSON_CreateObject();
    did[0] = 0;
    ms = 4294960000u; // wraps soon
    utc = 1800000000; // 2027-01-15 16:00:00 at UTC+8, a Friday
    nb_rules_start(&H);
    use(json);
}

// A device says something; the bridge remembers it first, as zb_net does.
static void says(const char *dev, int ep, const char *json, bool command)
{
    cJSON *v = cJSON_Parse(json);
    if (!command) {
        for (const cJSON *x = v->child; x; x = x->next) {
            if (cJSON_IsNumber(x)) {
                is(dev, ep, x->string, x->valuedouble);
            }
        }
    }
    nb_rules_values(dev, (uint8_t)ep, v, command, command ? 0 : nb_rules_answers(dev, (uint8_t)ep, v));
    cJSON_Delete(v);
}

static void did_it(int line, const char *want)
{
    check_str(__FILE__, line, did, want);
    did[0] = 0;
}
#define DID(want) did_it(__LINE__, want)

static void two_way(void)
{
    begin("{\"links\":[{\"id\":\"l1\",\"name\":\"Stairs\",\"members\":[{\"dev\":\"" SW_A "\",\"ep\":1},"
          "{\"dev\":\"" SW_B "\",\"ep\":2},{\"dev\":\"" SW_C "\",\"ep\":1}]}]}");
    says(SW_A, 1, "{\"Power\":1}", false);
    DID("0B/2 Power 1 | 0C/1 Power 1");
    pass(100);
    // Their answers are not news, nor is a late word of how it was before.
    says(SW_B, 2, "{\"Power\":0}", false);
    says(SW_B, 2, "{\"Power\":1}", false);
    says(SW_C, 1, "{\"Power\":1}", false);
    DID("");
    pass(5000);
    DID("");
    // Pressed on the other side, at once afterwards.
    says(SW_B, 2, "{\"Power\":0}", false);
    DID("0A/1 Power 0 | 0C/1 Power 0");
    says(SW_A, 1, "{\"Power\":0}", false);
    says(SW_A, 1, "{\"Power\":1}", false);
    DID("0B/2 Power 1"); // the third one has the last command under way still
    says(SW_B, 2, "{\"Power\":1}", false);
    // One that doesn't follow is told what counts now, once more, then left alone.
    pass(2500);
    DID("0C/1 Power 1");
    pass(2000);
    DID("0C/1 Power 1");
    pass(10000);
    DID("");
    // On, off, on before it has followed: that is on, and nothing else to say.
    says(SW_A, 1, "{\"Power\":0}", false);
    says(SW_A, 1, "{\"Power\":1}", false);
    says(SW_A, 1, "{\"Power\":0}", false);
    DID("0B/2 Power 0 | 0C/1 Power 0");
    says(SW_B, 2, "{\"Power\":0}", false);
    says(SW_C, 1, "{\"Power\":0}", false);
    DID("");
    says(SW_A, 1, "{\"Power\":1}", false);
    says(SW_A, 1, "{\"Power\":0}", false);
    DID("0B/2 Power 1 | 0C/1 Power 1");
    says(SW_B, 2, "{\"Power\":1}", false);
    says(SW_C, 1, "{\"Power\":1}", false);
    DID("0B/2 Power 0 | 0C/1 Power 0");
    says(SW_B, 2, "{\"Power\":0}", false);
    says(SW_C, 1, "{\"Power\":0}", false);
    says(SW_A, 1, "{\"Power\":1}", false);
    says(SW_B, 2, "{\"Power\":1}", false);
    says(SW_C, 1, "{\"Power\":1}", false);
    DID("0B/2 Power 1 | 0C/1 Power 1");
    // The other gang of the same switch has nothing to do with it.
    says(SW_B, 1, "{\"Power\":1}", false);
    DID("");
    // The same again, hourly.
    says(SW_A, 1, "{\"Power\":1}", false);
    DID("");
}

// ---- Links over a radio that takes its time -------------------------------------------

static cJSON *said;             // {"00124B0000000001":1}: what each said last
static const cJSON *h_said(void *c, const char *dev, uint8_t ep, const char *attr)
{
    (void)c, (void)ep;
    return strcmp(attr, "Power") ? NULL : cJSON_GetObjectItem(said, dev);
}

#define FLIGHTS 512
static struct {
    uint32_t at;
    uint8_t dev, v;
    bool report;                // else a command on its way there
} fly[FLIGHTS];
static int n_fly, told, state[8];
static uint32_t there[8], back[8], dice;

static uint32_t roll(uint32_t from, uint32_t to)
{
    dice = dice * 1103515245u + 12345u;
    return from + (dice >> 16) % (to - from + 1);
}
// Every word comes a second time, a while after the first, as it may from a
// device that reports to two.
static bool twice;
// Nothing overtakes what went the same way before it.
static void send_off(uint32_t *last, uint32_t wait, int dev, int v, bool report)
{
    *last = ms + wait > *last ? ms + wait : *last + 1;
    CHECK(n_fly < FLIGHTS);
    if (n_fly < FLIGHTS) {
        fly[n_fly].at = *last;
        fly[n_fly].dev = (uint8_t)dev;
        fly[n_fly].v = (uint8_t)v;
        fly[n_fly++].report = report;
    }
    if (report && twice && n_fly < FLIGHTS) {
        fly[n_fly] = fly[n_fly - 1];
        fly[n_fly++].at = *last += roll(1, 900);
    }
}
static uint32_t slowest;
static bool h_far(void *c, const char *dev, uint8_t ep, uint16_t group, const char *cmd, const uint32_t v[3], int n)
{
    (void)c, (void)ep, (void)group, (void)cmd, (void)n;
    told++;
    send_off(&there[dev[15] - '1'], roll(30, slowest / 2), dev[15] - '1', (int)v[0], false);
    return true;
}
static void run_for(uint32_t t)
{
    for (uint32_t end = ms + t; ms < end; ms += 20) {
        for (;;) {
            int b = -1;
            for (int i = 0; i < n_fly; i++) {
                b = fly[i].at <= ms && (b < 0 || fly[i].at < fly[b].at) ? i : b;
            }
            if (b < 0) {
                break;
            }
            const int d = fly[b].dev, v = fly[b].v;
            const bool report = fly[b].report;
            fly[b] = fly[--n_fly];
            if (report) {
                char dev[] = "00124B0000000001";
                dev[15] = (char)('1' + d);
                cJSON_DeleteItemFromObject(said, dev);
                cJSON_AddNumberToObject(said, dev, v);
                says(dev, 1, v ? "{\"Power\":1}" : "{\"Power\":0}", false);
            } else if (state[d] != v) {
                state[d] = v;
                send_off(&back[d], roll(30, slowest / 2), d, v, true);
            }
        }
        nb_rules_tick();
    }
}

// A home of n switches, all off, with a document about them.
static void far_home(const char *doc, int n, int run, uint32_t slow)
{
    static const nb_rules_host_t H = {.command = h_far, .value = h_said, .utc = h_utc, .utc_offset = h_zone, .now_ms = h_now};
    begin("{}");
    cJSON_Delete(said);
    said = cJSON_CreateObject();
    nb_rules_stop();
    ms = 1000;
    nb_rules_start(&H);
    use(doc);
    memset(state, 0, sizeof(state));
    memset(there, 0, sizeof(there));
    memset(back, 0, sizeof(back));
    n_fly = 0;
    dice = (uint32_t)run + 1;
    slowest = slow;
    for (int i = 0; i < n; i++) {
        send_off(&back[i], 10, i, 0, true);
    }
    run_for(1000);
    told = 0;
}
static void press_far(int d, bool on)
{
    state[d] = on;
    send_off(&back[d], roll(30, slowest / 2), d, on, true);
}

// Pressed fast, they end as the last press left them, soon and in few words.
// slow: how long a command and its answer may take together. Up to 20 seconds
// they can be told from somebody pressing; the radio drops what couldn't go
// out within 10.
static void storm(uint32_t slow, int runs)
{
    for (int run = 0; run < runs; run++) {
        const int n = (int[]){2, 3, 4, 8}[run % 4], sides = run / 4 % 2 ? n : 1, presses = 3 + run % 8;
        char doc[700] = "{\"links\":[{\"id\":\"l\",\"members\":[";
        for (int i = 0; i < n; i++) {
            snprintf(doc + strlen(doc), sizeof(doc) - strlen(doc), "%s{\"dev\":\"00124B000000000%d\",\"ep\":1}", i ? "," : "", i + 1);
        }
        strcat(doc, "]}]}");
        far_home(doc, n, run, slow);
        for (int i = 0; i < presses; i++) {
            const int d = (int)roll(0, (uint32_t)sides - 1);
            press_far(d, !state[d]);
            run_for(roll(4, 12) * 20);
        }
        const int last = state[0];
        run_for(10000 + 10 * slow);
        const int by_then = told;
        CHECK(told <= presses * n * (slow > 4000 ? 4 : 2));
        for (int i = 1; i < n; i++) {
            CHECK(state[i] == state[0]);
        }
        // A word that comes twice may pass for a press: zb_twins.c is there to
        // take it out. Without that they still agree in the end, and rest.
        if (sides == 1 && !twice) {
            CHECK(state[0] == last);
        }
        run_for(60000);
        CHECK(told == by_then);
        // And they still follow, from the other end.
        press_far(n - 1, !state[0]);
        run_for(10000 + 4 * slow);
        for (int i = 1; i < n; i++) {
            CHECK(state[i] == state[0]);
        }
    }
}

#define COPY(id, from, to) \
    "{\"id\":\"" id "\",\"when\":[{\"t\":\"value\",\"dev\":\"00124B000000000" from "\",\"attr\":\"Power\",\"op\":\"changes\"" EACH "}]," \
    "\"do\":[{\"a\":\"set\",\"dev\":\"00124B000000000" to "\",\"ep\":1,\"cmd\":\"Power\",\"v\":[\"$\"]}]}"

// Two triggers that copy each other go round when pressed fast. They have to
// stop, at any speed of the mesh, and work again later.
static void mirrors(void)
{
#define EACH ""
    static const char CHANGES[] = "{\"rules\":[" COPY("a", "1", "2") "," COPY("b", "2", "1") "]}";
#undef EACH
#define EACH ",\"each\":true"
    static const char EVERY[] = "{\"rules\":[" COPY("a", "1", "2") "," COPY("b", "2", "1") "]}";
#undef EACH
    int rested = 0;
    for (int run = 0; run < 300; run++) {
        const uint32_t slow = (uint32_t[]){300, 800, 1500, 3000, 6000, 12000}[run % 6];
        far_home(run / 6 % 2 ? EVERY : CHANGES, 2, run, slow);
        for (int i = 0; i < 3 + run % 8; i++) {
            const int d = (int)roll(0, 1);
            press_far(d, !state[d]);
            run_for(roll(4, 12) * 20);
        }
        run_for(5000 + 30 * slow);
        cJSON *st = nb_rules_status(), *a;
        cJSON_ArrayForEach(a, st)
        {
            rested += cJSON_IsTrue(cJSON_GetObjectItem(a, "loop"));
        }
        cJSON_Delete(st);
        const int by_then = told;
        run_for(200000);
        CHECK(told == by_then);
        press_far(0, !state[0]);
        run_for(5000 + 4 * slow);
        CHECK(state[1] == state[0]);
    }
    CHECK(rested > 0);
    // Pressed again and again by people it isn't one.
    far_home(CHANGES, 2, 7, 300);
    for (int i = 0; i < 60; i++) {
        const int d = i / 3 % 2;
        press_far(d, !state[d]);
        run_for(1500);
        CHECK(state[1] == state[0]);
    }
}

// A trigger that undoes what a link does.
// How many of them say that they rest.
static int resting(const char *key)
{
    cJSON *st = nb_rules_status(), *a;
    int n = 0;
    cJSON_ArrayForEach(a, st)
    {
        n += cJSON_IsTrue(cJSON_GetObjectItem(a, "loop")) && (!key || !strcmp(a->string, key));
    }
    cJSON_Delete(st);
    return n;
}

static void against_a_link(uint32_t slow)
{
    far_home("{\"links\":[{\"id\":\"x\",\"members\":[{\"dev\":\"00124B0000000001\",\"ep\":1},{\"dev\":\"00124B0000000002\",\"ep\":1}]}],"
             "\"rules\":[{\"id\":\"x\",\"when\":[{\"t\":\"value\",\"dev\":\"00124B0000000002\",\"attr\":\"Power\",\"op\":\"=\",\"v\":1}],"
             "\"do\":[{\"a\":\"set\",\"dev\":\"00124B0000000002\",\"ep\":1,\"cmd\":\"Power\",\"v\":[0]}]},"
             "{\"id\":\"y\",\"when\":[{\"t\":\"value\",\"dev\":\"00124B0000000001\",\"attr\":\"Power\",\"op\":\"=\",\"v\":0}],"
             "\"do\":[{\"a\":\"set\",\"dev\":\"00124B0000000001\",\"ep\":1,\"cmd\":\"Power\",\"v\":[1]}]}]}", 2, 3, slow);
    press_far(0, true);
    run_for(200000);
    int by_then = told;
    CHECK(told > 4 && told < 60);
    CHECK(resting(NULL) > 0);
    run_for(200000);
    CHECK(told == by_then);
    // Here a trigger began it and gives up. When a press does, and answers
    // come at once, every other step is the link's, the twelfth among them. It
    // says so under a name that isn't the trigger's of the same id.
    CHECK(slow > 1000 || !resting("link/x"));
    press_far(0, !state[0]);
    run_for(200000);
    CHECK(told > by_then && told < by_then + 60 && resting(slow > 1000 ? NULL : "link/x") == 1);
    by_then = told;
    run_for(200000);
    CHECK(told == by_then);
}

static void bad(const char *json, const char *why, const char *at)
{
    char where[40];
    cJSON *d = cJSON_Parse(json);
    const char *got = nb_rules_set(d, where, sizeof(where));
    CHECK_STR(got ? got : "taken", why);
    CHECK_STR(where, at);
    if (got) {
        cJSON_Delete(d);
    }
}

// Rules of Berry's that fire with every message, and lists of patterns, which
// one message has to match as a whole.
static void messages(void)
{
    begin("{\"rules\":["
          "{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Power\",\"op\":\"changes\",\"each\":true}],"
          "\"do\":[{\"a\":\"mqtt\",\"topic\":\"t\",\"payload\":\"{value}\"}]},"
          "{\"id\":\"b\",\"when\":[{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Dimmer\",\"op\":\"<\",\"v\":5,\"each\":true}],"
          "\"do\":[{\"a\":\"mqtt\",\"topic\":\"d\",\"payload\":\"{value}\"}]}]}");
    says(LAMP, 1, "{\"Power\":1}", false);
    DID("mqtt t=1"); // the first one, too
    pass(1000);
    says(LAMP, 1, "{\"Power\":1}", false);
    says(LAMP, 1, "{\"Power\":1}", false); // twice in one message
    DID("mqtt t=1");
    says(LAMP, 1, "{\"Power\":0}", false); // but a change is another
    DID("mqtt t=0");
    pass(1000);
    says(LAMP, 1, "{\"Dimmer\":3}", false);
    pass(1000);
    says(LAMP, 1, "{\"Dimmer\":3}", false);
    says(LAMP, 1, "{\"Dimmer\":90}", false);
    DID("mqtt d=3 | mqtt d=3");

    static const char THERE[] = "{\"rules\":[{\"id\":\"a\",\"all\":true,\"when\":["
        "{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Occupancy\",\"op\":\"=\",\"v\":1},"
        "{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Illuminance\",\"op\":\"=\",\"v\":0}],"
        "\"do\":[{\"a\":\"event\",\"name\":\"x\"},{\"a\":\"mqtt\",\"topic\":\"t\",\"payload\":\"dark\"}]}]}";
    begin(THERE);
    says(DOOR, 1, "{\"Occupancy\":1,\"Illuminance\":0}", false);
    DID("mqtt t=dark");
    pass(1000);
    says(DOOR, 1, "{\"Occupancy\":1,\"Illuminance\":0}", false); // each message
    DID("mqtt t=dark");
    pass(1000);
    says(DOOR, 1, "{\"Occupancy\":1}", false); // dark before isn't dark now
    DID("");
    pass(200);
    says(DOOR, 1, "{\"Temperature\":21}", false); // the message goes on
    pass(200);
    says(DOOR, 1, "{\"Illuminance\":0}", false); // in either order
    DID("mqtt t=dark");
    says(DOOR, 1, "{\"Illuminance\":0}", false);
    DID("");
    pass(1000);
    says(DOOR, 1, "{\"Occupancy\":1}", false);
    pass(400);
    says(DOOR, 1, "{\"Illuminance\":0}", false); // too late
    DID("");
    pass(1000);
    says(DOOR, 1, "{\"Illuminance\":0}", false);
    says(DOOR, 1, "{\"Illuminance\":1}", false); // it changed: another message
    says(DOOR, 1, "{\"Occupancy\":1}", false);
    DID("");
    says(LAMP, 1, "{\"Illuminance\":0}", false);
    DID("");

    bad("{\"rules\":[{\"id\":\"a\",\"all\":true,\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Occupancy\",\"op\":\"=\",\"v\":1},"
        "{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Power\",\"op\":\"=\",\"v\":1}],\"do\":[{\"a\":\"event\",\"name\":\"x\"}]}]}", "same_device", "rules/0/when");
    bad("{\"rules\":[{\"id\":\"a\",\"all\":true,\"when\":[{\"t\":\"start\"}],\"do\":[{\"a\":\"event\",\"name\":\"x\"}]}]}", "same_device", "rules/0/when");
    bad("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"start\"}],\"do\":[{\"a\":\"yeelight\",\"host\":\"h\",\"v\":\"on\",\"bright\":0}]}]}", "value", "rules/0/do/0");
}

static void remotes(void)
{
    // "#name", "g_770" and "e_name" of zb_remote_switch.be.
    begin("{\"rules\":["
          "{\"id\":\"a\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"ep\":1,\"press\":\"single\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"ep\":1,\"cmd\":\"Power\",\"v\":[2]}]},"
          "{\"id\":\"b\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"ep\":2,\"press\":\"single\"}],"
          "\"do\":[{\"a\":\"group\",\"group\":100,\"cmd\":\"Power\",\"v\":[\"alt\"]}]},"
          "{\"id\":\"c\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"ep\":3,\"press\":\"double\"}],"
          "\"do\":[{\"a\":\"event\",\"name\":\"desk\",\"v\":\"{alt}\"}]},"
          "{\"id\":\"d\",\"when\":[{\"t\":\"event\",\"name\":\"Desk\"}],"
          "\"do\":[{\"a\":\"yeelight\",\"host\":\"192.0.2.7\",\"v\":\"$\",\"bright\":100}]}]}");
    says(KNOB, 1, "{\"Click\":\"single\",\"click\":\"single\"}", false);
    DID("02/1 Power 2");
    says(KNOB, 1, "{\"Click\":\"double\"}", false);
    DID("");
    says(KNOB, 2, "{\"0006!FD\":\"00\",\"LidlPower\":0}", true);
    says(KNOB, 2, "{\"0006!FD\":\"00\",\"LidlPower\":0}", true);
    DID("group 100 Power 1 | group 100 Power 0");
    says(KNOB, 3, "{\"0006!FD\":\"01\",\"LidlPower\":1}", true);
    DID("yeelight 192.0.2.7 on 100%");
    says(KNOB, 3, "{\"0006!FD\":\"01\",\"LidlPower\":1}", true);
    DID("yeelight 192.0.2.7 off 100%");
    nb_rules_event("DESK", "2");
    DID("yeelight 192.0.2.7 toggle 100%");
    nb_rules_event("DESK", "1");
    DID("yeelight 192.0.2.7 on 100%");
    // The page's form sends a number as one.
    begin("{\"rules\":["
          "{\"id\":\"a\",\"when\":[{\"t\":\"event\",\"name\":\"one\"}],\"do\":[{\"a\":\"event\",\"name\":\"two\",\"v\":0}]},"
          "{\"id\":\"b\",\"when\":[{\"t\":\"event\",\"name\":\"two\"}],"
          "\"do\":[{\"a\":\"mqtt\",\"topic\":\"t\",\"payload\":\"[{value}]\"}]}]}");
    nb_rules_event("one", "");
    DID("mqtt t=[0]");
}

static void knob(void)
{
    begin("{\"rules\":["
          "{\"id\":\"a\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"press\":\"toggle\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[2]}]},"
          "{\"id\":\"b\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"press\":\"turn_up\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"DimmerStepUp\",\"v\":[\"$\"]}]},"
          "{\"id\":\"c\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"press\":\"press_turn_down\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"ColorTempStepDown\",\"v\":[\"$\"]}]},"
          "{\"id\":\"d\",\"when\":[{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Dimmer\",\"op\":\"<\",\"v\":5}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[0]}]}]}");
    says(KNOB, 1, "{\"0006!02\":\"\",\"Power\":2}", true);
    DID("02/0 Power 2");
    says(KNOB, 1, "{\"0008!02\":\"003301000000\",\"DimmerStepUp\":51}", true);
    DID("02/0 DimmerStepUp 51");
    says(KNOB, 1, "{\"0300!4C\":\"\",\"ColorTempStepDown\":69}", true);
    DID("02/0 ColorTempStepDown 69");
    // However fast it is turned.
    for (int i = 0; i < 100; i++) {
        says(KNOB, 1, "{\"0008!02\":\"003301000000\",\"DimmerStepUp\":51}", true);
        CHECK(!strcmp(did, "02/0 DimmerStepUp 51"));
        did[0] = 0;
        pass(100);
    }
    says(LAMP, 1, "{\"Dimmer\":60}", false);
    says(LAMP, 1, "{\"Dimmer\":4}", false);
    DID("02/0 Power 0");
    says(LAMP, 1, "{\"Dimmer\":3}", false); // still below
    DID("");
}

static void doors(void)
{
    begin("{\"place\":{\"lat\":25.0,\"lon\":121.5},\"rules\":["
          "{\"id\":\"a\",\"name\":\"Front door\",\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Contact\",\"op\":\"=\",\"v\":1}],"
          "\"do\":[{\"a\":\"web\",\"url\":\"https://192.0.2.9/hook?t=x&n={name}&v={value}\",\"any_cert\":true}]},"
          "{\"id\":\"b\",\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Contact\",\"op\":\"=\",\"v\":1}],"
          "\"if\":[{\"c\":\"night\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"PowerOnTimer\",\"v\":[0,300,0]}]}]}");
    says(DOOR, 1, "{\"Contact\":1}", false); // 16:00, daylight
    DID("web! https://192.0.2.9/hook?t=x&n=Front%20door&v=1");
    says(DOOR, 1, "{\"Contact\":1}", false); // the hourly repeat is not another opening
    DID("");
    says(DOOR, 1, "{\"Contact\":0}", false);
    DID("");
    utc += 3 * 3600; // 19:00
    says(DOOR, 1, "{\"Contact\":1}", false);
    DID("web! https://192.0.2.9/hook?t=x&n=Front%20door&v=1 | 02/0 PowerOnTimer 0,300,0");
    utc = 0; // no idea what time it is: no night
    says(DOOR, 1, "{\"Contact\":0}", false);
    says(DOOR, 1, "{\"Contact\":1}", false);
    DID("web! https://192.0.2.9/hook?t=x&n=Front%20door&v=1");

    // Somebody there, and dark.
    begin("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Occupancy\",\"op\":\"=\",\"v\":1}],"
          "\"if\":[{\"c\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Illuminance\",\"op\":\"=\",\"v\":0}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"PowerOnTimer\",\"v\":[0,6000,0]}]}]}");
    says(DOOR, 1, "{\"Occupancy\":1}", false); // the light isn't known
    DID("");
    says(DOOR, 1, "{\"Occupancy\":0,\"Illuminance\":0}", false);
    says(DOOR, 1, "{\"Occupancy\":1,\"Illuminance\":0}", false);
    DID("02/0 PowerOnTimer 0,6000,0");
    says(DOOR, 1, "{\"Occupancy\":0,\"Illuminance\":255}", false);
    says(DOOR, 1, "{\"Occupancy\":1}", false);
    DID("");
}

static void following(void)
{
    // One device's state copied to another, and groups by a wall switch.
    begin("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" SW_A "\",\"ep\":2,\"attr\":\"Power\",\"op\":\"changes\"}],"
          "\"do\":[{\"a\":\"group\",\"group\":300,\"cmd\":\"Power\",\"v\":[\"$\"]},"
          "{\"a\":\"mqtt\",\"topic\":\"home/a\",\"payload\":\"is {value}\",\"retain\":true}]}]}");
    says(SW_A, 2, "{\"Power\":1}", false); // the first word isn't a change
    DID("");
    says(SW_A, 2, "{\"Power\":0}", false);
    DID("group 300 Power 0 | mqtt! home/a=is 0");
    says(SW_A, 2, "{\"Power\":0}", false);
    says(SW_A, 1, "{\"Power\":1}", false);
    DID("");
    // A new document knows what is known.
    use("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" SW_A "\",\"ep\":2,\"attr\":\"Power\",\"op\":\"changes\"}],"
        "\"do\":[{\"a\":\"group\",\"group\":301,\"cmd\":\"Power\",\"v\":[\"$\"]}]}]}");
    says(SW_A, 2, "{\"Power\":1}", false);
    DID("group 301 Power 1");
    cJSON *st = nb_rules_status();
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "a"), "count")) == 2);
    cJSON_Delete(st);
}

static void timing(void)
{
    // Off 60 s after the last movement; starts over when it moves again.
    begin("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"attr\":\"Occupancy\",\"op\":\"=\",\"v\":1}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[1]},{\"a\":\"wait\",\"s\":60},"
          "{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[0]}]},"
          "{\"id\":\"t\",\"when\":[{\"t\":\"time\",\"at\":\"16:05\",\"days\":[5]},{\"t\":\"time\",\"at\":\"16:07\",\"days\":[6]}],"
          "\"do\":[{\"a\":\"event\",\"name\":\"x\"}]},"
          "{\"id\":\"s\",\"when\":[{\"t\":\"start\"}],\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[0]}]},"
          "{\"id\":\"x\",\"when\":[{\"t\":\"event\",\"name\":\"x\"}],\"do\":[{\"a\":\"mqtt\",\"topic\":\"x\",\"payload\":\"\"}]},"
          "{\"id\":\"off\",\"on\":false,\"when\":[{\"t\":\"start\"}],\"do\":[{\"a\":\"event\",\"name\":\"x\"}]}]}");
    nb_rules_online();
    nb_rules_online(); // the radio came back
    DID("02/0 Power 0");
    says(DOOR, 1, "{\"Occupancy\":1}", false);
    pass(40000);
    says(DOOR, 1, "{\"Occupancy\":0}", false);
    says(DOOR, 1, "{\"Occupancy\":1}", false);
    pass(40000);
    DID("02/0 Power 1 | 02/0 Power 1");
    pass(21000);
    DID("02/0 Power 0");
    pass(180000); // 16:04:41
    DID("");
    pass(30000);
    DID("mqtt x=");
    pass(600000);
    DID("");
    utc += 86400 - 700; // a clock that jumps doesn't set off what it jumped over
    pass(5000);
    DID("");
    // By hand, from the page.
    CHECK(nb_rules_run("a") && !nb_rules_run("nobody"));
    DID("02/0 Power 1");

    // Two rules that undo each other are stopped.
    begin("{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Power\",\"op\":\"changes\"}],"
          "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[2]}]},"
          "{\"id\":\"e\",\"when\":[{\"t\":\"event\",\"name\":\"e\"}],\"do\":[{\"a\":\"event\",\"name\":\"e\"}]}]}");
    int n = 0;
    for (int i = 0; i < 100; i++) {
        says(LAMP, 1, i & 1 ? "{\"Power\":1}" : "{\"Power\":0}", false);
        n += did[0] != 0;
        did[0] = 0;
        pass(100);
    }
    CHECK(n == 12);
    cJSON *st = nb_rules_status();
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetObjectItem(st, "a"), "loop")));
    cJSON_Delete(st);
    nb_rules_event("e", ""); // one that sets itself off comes to an end
    pass(61000);
    says(LAMP, 1, "{\"Power\":0}", false);
    DID("02/0 Power 2");
    // One that rested, and one that ran, more than 24.9 days ago: 32 bits of
    // milliseconds say that this is still to come.
    for (int i = 0; i < 100; i++) {
        says(LAMP, 1, i & 1 ? "{\"Power\":0}" : "{\"Power\":1}", false);
        pass(100);
    }
    ms += 26u * 86400u * 1000u;
    did[0] = 0;
    says(LAMP, 1, "{\"Power\":1}", false);
    DID("02/0 Power 2");
    pass(20000);
    ms += 26u * 86400u * 1000u;
    n = 0;
    for (int i = 0; i < 60; i++) {
        did[0] = 0;
        says(LAMP, 1, i & 1 ? "{\"Power\":1}" : "{\"Power\":0}", false);
        n += did[0] != 0;
        pass(20000);
    }
    CHECK(n == 60);
}

// The two nights a year when the clock is changed, as docs/triggers.md tells.
static void daylight(void)
{
    summer = 1806195600; // 2027-03-28 01:00 UTC
    winter = 1824944400; // 2027-10-31 01:00 UTC
    static const char *const RULES =
        "{\"rules\":[{\"id\":\"a\",\"when\":[{\"t\":\"time\",\"at\":\"02:30\"}],\"do\":[{\"a\":\"mqtt\",\"topic\":\"night\",\"payload\":\"\"}]},"
        "{\"id\":\"b\",\"when\":[{\"t\":\"time\",\"at\":\"03:05\"}],\"do\":[{\"a\":\"mqtt\",\"topic\":\"later\",\"payload\":\"\"}]}]}";
    begin(RULES);
    utc = summer - 600; // 01:50, then 03:00
    pass(1500 * 1000);
    DID("mqtt later=");
    begin(RULES);
    utc = winter - 3600; // 02:00, and 02:00 again
    pass(3500 * 1000);
    DID("mqtt night=");
    pass(3600 * 1000);
    DID("mqtt night=");
    pass(700 * 1000);
    DID("mqtt later=");
    summer = 0;
}

static void sunlight(void)
{
    static const struct {
        double lat, lon;
        int64_t utc;
        int off, rise, set;
    } T[] = {
        // Published times, to the minute.
        {51.4769, 0.0, 1782043200, 3600, 4 * 60 + 43, 21 * 60 + 21},          // Greenwich, 2026-06-21
        {-33.8688, 151.2093, 1782007200, 36000, 7 * 60 + 0, 16 * 60 + 54},    // Sydney, 2026-06-21
        {40.7128, -74.0060, 1797868800, -18000, 7 * 60 + 17, 16 * 60 + 32},   // New York, 2026-12-21
        {0.0, 0.0, 1773997200, 0, 6 * 60 + 4, 18 * 60 + 11},                  // the equator, 2026-03-20
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        int r = 0, st = 0;
        CHECK(nb_sun(T[i].lat, T[i].lon, T[i].utc, T[i].off, &r, &st));
        if (abs(r - T[i].rise) > 3 || abs(st - T[i].set) > 3) {
            printf("sun %zu: %02d:%02d %02d:%02d\n", i, r / 60, r % 60, st / 60, st % 60);
            CHECK(!"sunrise or sunset is off");
        }
    }
    int r, st;
    CHECK(!nb_sun(69.65, 18.96, 1782043200, 7200, &r, &st)); // Tromsø in June
}

static void checking(void)
{
#define RULE(w, d) "{\"rules\":[{\"id\":\"a\",\"when\":[" w "],\"do\":[" d "]}]}"
#define W "{\"t\":\"start\"}"
#define D "{\"a\":\"event\",\"name\":\"x\"}"
    begin(RULE(W, D));
    bad(RULE("", D), "empty", "rules/0/when");
    bad(RULE(W, ""), "empty", "rules/0/do");
    bad(RULE("{\"t\":\"press\",\"dev\":\"lamp\"}", D), "device", "rules/0/when/0");
    bad(RULE("{\"t\":\"time\",\"at\":\"24:00\"}", D), "time", "rules/0/when/0");
    bad(RULE("{\"t\":\"time\",\"at\":\"7:00\"}", D), "time", "rules/0/when/0");
    bad(RULE(W, D ",{\"a\":\"web\",\"url\":\"ftp://x\"}"), "url", "rules/0/do/1");
    bad(RULE(W, "{\"a\":\"dance\"}"), "unknown_type", "rules/0/do/0");
    bad(RULE(W, "{\"a\":\"set\",\"dev\":\"" LAMP "\",\"cmd\":\"Power\",\"v\":[\"x\"]}"), "value", "rules/0/do/0");
    bad(RULE("{\"t\":\"value\",\"dev\":\"" LAMP "\",\"attr\":\"Dimmer\",\"op\":\"<\",\"v\":\"x\"}", D), "value", "rules/0/when/0");
    bad("[]", "bad_document", "");
    bad("{\"links\":[{\"id\":\"l\",\"members\":[{\"dev\":\"" SW_A "\",\"ep\":1}]}]}", "empty", "links/0");
    bad("{\"links\":[{\"id\":\"l\",\"members\":[{\"dev\":\"" SW_A "\",\"ep\":1},{\"dev\":\"" SW_A "\",\"ep\":1}]}]}", "twice", "links/0");
    bad("{\"place\":{\"lat\":91,\"lon\":0}}", "place", "place");
    // The old one is still in use, and what isn't known is kept.
    CHECK(cJSON_GetArraySize(cJSON_GetObjectItem(nb_rules_doc(), "rules")) == 1);
    use("{\"later\":7,\"rules\":[]}");
    CHECK(cJSON_GetNumberValue(cJSON_GetObjectItem(nb_rules_doc(), "later")) == 7);
}

// Documents with anything in them, as from a file somebody restores, and
// values as devices, MQTT and other tools may send them. What is refused is as
// good as what is taken: nothing may be read or written where it shouldn't,
// which the sanitizers see, nor go round for good.
static void anything(void)
{
    static const char WHOLE[] =
        "{\"place\":{\"lat\":25,\"lon\":121.5},\"yeelights\":[{\"name\":\"desk\",\"host\":\"10.0.0.9\"}],"
        "\"links\":[{\"id\":\"l1\",\"name\":\"Hall\",\"members\":[{\"dev\":\"" SW_A "\",\"ep\":1},{\"dev\":\"" SW_B "\",\"ep\":2},{\"dev\":\"" SW_C "\",\"ep\":1}]}],"
        "\"rules\":[{\"id\":\"r1\",\"name\":\"n\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\",\"ep\":1,\"v\":\"single\"},{\"t\":\"value\",\"dev\":\"" DOOR "\",\"ep\":1,\"attr\":\"Contact\",\"op\":\"=\",\"v\":1,\"for\":2},{\"t\":\"time\",\"at\":\"16:00\",\"days\":[1,5]},{\"t\":\"sun\",\"at\":\"sunset\",\"offset\":-10},{\"t\":\"event\",\"name\":\"x\"},{\"t\":\"start\"}],"
        "\"if\":[{\"c\":\"value\",\"dev\":\"" LAMP "\",\"ep\":1,\"attr\":\"Power\",\"op\":\"!=\",\"v\":7},{\"c\":\"time\",\"from\":\"15:00\",\"to\":\"14:59\",\"days\":[1,2,3,4,5,6,7]}],"
        "\"do\":[{\"a\":\"set\",\"dev\":\"" LAMP "\",\"ep\":1,\"cmd\":\"Power\",\"v\":[\"$\"]},{\"a\":\"group\",\"group\":5,\"cmd\":\"Power\",\"v\":[\"alt\"]},{\"a\":\"web\",\"url\":\"http://h/{value}/{name}/{alt}\"},{\"a\":\"wait\",\"s\":1},{\"a\":\"mqtt\",\"topic\":\"a/b\",\"payload\":\"{value}\",\"retain\":true},{\"a\":\"yeelight\",\"host\":\"desk\",\"v\":\"$\",\"bright\":50},{\"a\":\"event\",\"name\":\"y\",\"v\":\"{value}\"}]},"
        "{\"id\":\"r2\",\"name\":\"m\",\"all\":true,\"when\":[{\"t\":\"value\",\"dev\":\"" DOOR "\",\"ep\":1,\"attr\":\"Contact\",\"op\":\"=\",\"v\":1},{\"t\":\"value\",\"dev\":\"" DOOR "\",\"ep\":1,\"attr\":\"Illuminance\",\"op\":\"<\",\"v\":100}],\"do\":[{\"a\":\"event\",\"name\":\"x\"}]}]}";
    static const char *DEV[] = {DOOR, LAMP, KNOB, SW_A, SW_B, SW_C, "nobody"};
    static const char *ATTR[] = {"Contact", "Illuminance", "Power", "Dimmer", "Click", "ButtonAction", "RotationRelative", "Temperature"};
    srand(11);
    begin("{}");
    int taken = 0;
    for (int i = 0; i < 6000; i++) {
        cJSON *d = cJSON_Parse(WHOLE);
        CHECK(d != NULL);
        if (i) {
            spoil(d, 4 + rand() % 60);
        }
        char where[1 + (size_t)(i ? rand() % 40 : 40)];
        const char *why = nb_rules_set(d, where, sizeof(where));
        if (why) {
            if (!i) {
                printf("%s at %s\n", why, where);
            }
            cJSON_Delete(d);
        } else {
            taken++;
        }
        CHECK(i || taken == 1);
        if (rand() % 3 == 0) {
            nb_rules_online();
        }
        for (int k = 0; k < 12; k++) {
            cJSON *v = cJSON_CreateObject();
            for (int a = rand() % 3; a >= 0; a--) {
                cJSON_AddItemToObject(v, ATTR[(size_t)rand() % (sizeof(ATTR) / sizeof(ATTR[0]))], odd());
            }
            const char *dev = DEV[rand() % 7];
            const uint8_t ep = (uint8_t)(rand() % 4);
            const bool command = rand() % 4 == 0;
            nb_rules_values(dev, ep, v, command, command ? 0 : nb_rules_answers(dev, ep, v));
            cJSON_Delete(v);
            if (rand() % 3 == 0) {
                cJSON *t = odd();
                nb_rules_event("x", cJSON_IsString(t) ? t->valuestring : "");
                cJSON_Delete(t);
            }
            if (rand() % 9 == 0) {
                nb_rules_run("r1");
            }
            did[0] = 0;
            pass((uint32_t)(rand() % 3000));
        }
        cJSON_Delete(nb_rules_status());
    }
    CHECK(taken > 200); // it isn't all refused, or nothing was tried
}

// Memory that runs out at one piece after the other.
static int pieces, left = -1;
static void *some(size_t size)
{
    if (!left) {
        return NULL;
    }
    left -= left > 0;
    void *p = malloc(size);
    pieces += p != NULL;
    return p;
}
static void gone(void *p)
{
    pieces -= p != NULL;
    free(p);
}

#define PRESSED(id, to) "{\"id\":\"" id "\",\"when\":[{\"t\":\"press\",\"dev\":\"" KNOB "\"}],\"do\":[{\"a\":\"mqtt\",\"topic\":\"" to "\"}]}"
#define TIED(id, a, b) "{\"id\":\"" id "\",\"members\":[{\"dev\":\"" a "\",\"ep\":1},{\"dev\":\"" b "\",\"ep\":1}]}"

// A document there is no room for leaves the one before at work, whole and with
// what its rules did, and nothing behind.
static void no_memory(void)
{
    static const char BEFORE[] = "{\"rules\":[" PRESSED("a", "one") "],\"links\":[" TIED("l", SW_A, SW_B) "]}";
    static const char AFTER[] = "{\"rules\":[" PRESSED("b", "two") "," PRESSED("a", "three") "],\"links\":[" TIED("m", SW_B, SW_C) "," TIED("n", SW_A, LAMP) "]}";
    char where[40];
    nb_rules_stop();
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = some, .free_fn = gone});
    pieces = 0;
    begin(BEFORE);
    says(KNOB, 1, "{\"Click\":\"single\"}", false);
    DID("mqtt one=");
    for (int n = 0; n < 2; n++) {
        const int before = pieces;
        cJSON *doc = cJSON_Parse(AFTER);
        left = n; // none for the triggers, then none for the links
        CHECK_STR(nb_rules_set(doc, where, sizeof(where)), "memory");
        left = -1;
        CHECK_STR(where, "");
        cJSON_Delete(doc);
        CHECK(pieces == before);
        says(KNOB, 1, "{\"Click\":\"single\"}", false);
        DID("mqtt one=");
        says(SW_A, 1, n ? "{\"Power\":0}" : "{\"Power\":1}", false);
        DID(n ? "0B/1 Power 0" : "0B/1 Power 1");
        says(SW_B, 1, n ? "{\"Power\":0}" : "{\"Power\":1}", false);
        DID("");
    }
    cJSON *doc = cJSON_Parse(AFTER);
    left = 2;
    CHECK(!nb_rules_set(doc, where, sizeof(where)));
    left = -1;
    cJSON *is = nb_rules_status(); // the one that stayed goes on counting
    CHECK(cJSON_GetObjectItem(cJSON_GetObjectItem(is, "a"), "count")->valueint == 3 && !cJSON_GetObjectItem(is, "b"));
    cJSON_Delete(is);
    says(KNOB, 1, "{\"Click\":\"single\"}", false);
    DID("mqtt two= | mqtt three=");
    nb_rules_stop();
    cJSON_Delete(known);
    known = NULL;
    CHECK(pieces == 0);
    cJSON_InitHooks(NULL);
}

// All that fit, all at work, and then fewer.
static void full(void)
{
    enum { ROOM = 1 << 16 };
    char *doc = malloc(ROOM), topic[24], where[40];
    for (int n = 64; n >= 0; n -= 32) {
        size_t at = (size_t)snprintf(doc, ROOM, "{\"rules\":[");
        for (int i = 0; i < n; i++) {
            at += (size_t)snprintf(doc + at, ROOM - at, "%s{\"id\":\"r%d\",\"when\":[{\"t\":\"event\",\"name\":\"e%d\"}],\"do\":[{\"a\":\"mqtt\",\"topic\":\"t%d\"}]}", i ? "," : "", i, i, i);
        }
        at += (size_t)snprintf(doc + at, ROOM - at, "],\"links\":[");
        for (int i = 0; i < n / 2; i++) {
            at += (size_t)snprintf(doc + at, ROOM - at, "%s{\"id\":\"l%d\",\"members\":[{\"dev\":\"00124B00000001%02X\",\"ep\":1},{\"dev\":\"00124B00000002%02X\",\"ep\":1}]}", i ? "," : "", i, i, i);
        }
        snprintf(doc + at, ROOM - at, "]}");
        begin(doc);
        for (int i = 0; i < 64; i++) {
            snprintf(topic, sizeof(topic), "e%d", i);
            did[0] = 0;
            nb_rules_event(topic, "");
            snprintf(topic, sizeof(topic), "mqtt t%d=", i);
            CHECK_STR(did, i < n ? topic : "");
            snprintf(topic, sizeof(topic), "r%d", i);
            CHECK(nb_rules_run(topic) == (i < n));
        }
        did[0] = 0;
        says("00124B000000011F", 1, "{\"Power\":1}", false);
        CHECK_STR(did, n == 64 ? "1F/1 Power 1" : "");
        did[0] = 0;
    }
    cJSON *more = cJSON_Parse("{\"rules\":[]}");
    for (int i = 0; i < 65; i++) {
        cJSON_AddItemToArray(cJSON_GetObjectItem(more, "rules"), cJSON_Parse(PRESSED("x", "y")));
    }
    CHECK_STR(nb_rules_set(more, where, sizeof(where)), "too_many");
    cJSON_Delete(more);
    free(doc);
}

int main(void)
{
    no_memory();
    full();
    anything();
    two_way();
    storm(300, 240);
    storm(1500, 240);
    storm(6000, 240);
    storm(12000, 240);
    storm(18000, 240);
    twice = true;
    storm(300, 240);
    storm(6000, 240);
    storm(12000, 240);
    twice = false;
    mirrors();
    against_a_link(300);
    against_a_link(6000);
    messages();
    remotes();
    knob();
    doors();
    following();
    timing();
    sunlight();
    daylight();
    checking();
    nb_rules_stop();
    cJSON_Delete(known);
    return report("test_rules");
}
