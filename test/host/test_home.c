// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a device is in a smart home's app, by HomeKit and by Matter, how it is
// there, and what a wish from there becomes on Zigbee.

#include <math.h>
#include <stdlib.h>

#include "check.h"
#include "zb_home.h"

static char told[300];
static const char *answer;
static bool routed;

bool zb_net_routed(const zb_target_t *t) { (void)t; return routed; }

const char *zb_net_command(const zb_target_t *t, const char *name, const uint32_t v[3], int n)
{
    size_t at = strlen(told);
    at += (size_t)snprintf(told + at, sizeof(told) - at, "%s%s@%u", at ? " " : "", name, t->ep);
    for (int i = 0; i < n; i++) {
        at += (size_t)snprintf(told + at, sizeof(told) - at, i ? ",%u" : "=%u", (unsigned)v[i]);
    }
    return answer;
}

static zb_dev_t *from(const char *json)
{
    cJSON *o = cJSON_Parse(json);
    if (!cJSON_GetObjectItem(o, "ieee")) {
        cJSON_AddStringToObject(o, "ieee", "00124B00DEADBEEF");
    }
    zb_dev_t *d = zb_dev_from_json(o);
    cJSON_Delete(o);
    return d;
}

static void says(zb_dev_t *d, uint8_t ep, const char *json)
{
    cJSON *v = cJSON_Parse(json);
    zb_dev_keep(d, ep, v);
    cJSON_Delete(v);
}

static const char *const NAMES[HM_WHATS] = {"none", "lamp", "switch", "outlet", "cover", "button", "contact", "motion", "vibration",
                                            "leak", "smoke", "co", "temperature", "humidity", "lux", "pressure", "co2", "pm25"};

// "1 lamp+white+colour, 2 switch"
static const char *parts(const zb_dev_t *d, zb_home_app_t app)
{
    static char text[400];
    zb_home_part_t p[ZB_HOME_PARTS];
    const int n = zb_home_parts(d, app, p);
    size_t at = 0;
    text[0] = 0;
    for (int i = 0; i < n; i++) {
        at += (size_t)snprintf(text + at, sizeof(text) - at, "%s%u %s%s%s", i ? ", " : "", p[i].ep, NAMES[p[i].what],
                               p[i].flags & HM_WHITE ? "+white" : "", p[i].flags & HM_COLOUR ? "+colour" : "");
    }
    return n ? text : zb_home_why_not(d);
}

static void is(const char *json, const char *homekit, const char *matter)
{
    zb_dev_t *d = from(json);
    CHECK_STR(parts(d, ZB_HOMEKIT), homekit);
    CHECK_STR(parts(d, ZB_MATTER), matter ? matter : homekit);
    zb_dev_free(d);
}

#define DEV(more, eps) "{\"ready\":true,\"type\":\"router\"," more "\"eps\":[" eps "]}"
#define EP(id, dev, in, out) "{\"id\":" #id ",\"profile\":260,\"device\":" #dev ",\"in\":[" in "],\"out\":[" out "]}"

static void what_it_is(void)
{
    is(DEV("", EP(1, 269, "0,6,8,768", "")), "1 lamp+white+colour", NULL);
    is(DEV("", EP(1, 268, "0,6,8,768", "")), "1 lamp+white", NULL);
    is(DEV("", EP(1, 257, "0,6,8", "")), "1 lamp", NULL);
    is(DEV("", EP(1, 256, "0,6", "") "," EP(2, 256, "6", "") "," EP(242, 97, "", "33")), "1 switch, 2 switch", NULL);
    is(DEV("", EP(1, 81, "0,6,1794", "")), "1 outlet", NULL);
    is(DEV("", EP(1, 514, "0,258,8", "")), "1 cover", NULL);
    is(DEV("\"sleepy\":true,", EP(1, 0, "0,1", "6") "," EP(2, 0, "1", "6")), "1 button, 2 button", NULL);
    is(DEV("\"zone\":21,", EP(1, 1026, "0,1280", "")), "1 contact", NULL);
    is(DEV("\"zone\":13,", EP(1, 1026, "0,1280,1024", "")), "1 motion, 1 lux", NULL);
    is(DEV("", EP(1, 263, "0,1030", "")), "1 motion", NULL);
    is(DEV("\"zone\":42,", EP(1, 1026, "0,1280", "")), "1 leak", NULL);
    is(DEV("\"zone\":40,", EP(1, 1026, "0,1280", "")), "1 smoke", NULL);
    is(DEV("\"zone\":43,", EP(1, 1026, "0,1280", "")), "1 co", NULL);
    is(DEV("\"zone\":45,", EP(1, 1026, "0,1280", "")), "1 vibration", NULL);
    is(DEV("", EP(1, 770, "0,1026,1029,1027", "")), "1 temperature, 1 humidity", "1 temperature, 1 humidity, 1 pressure");
    is(DEV("", EP(1, 769, "0,513,1026", "")), "1 temperature", NULL); // once
    is(DEV("", EP(1, 262, "0,1024", "")), "1 lux", NULL);
    is(DEV("", EP(1, 10, "0,257", "")), "kind", NULL);
    is(DEV("", EP(1, 8, "0,3", "")), "none", NULL);
    is("{\"ready\":false,\"eps\":[]}", "none", NULL);
    // A plug or a lamp that knows how warm it is inside is no thermometer.
    is(DEV("", EP(1, 81, "0,6,1794,1026", "")), "1 outlet", NULL);

    // What nobody promised is there once it was told; not in everything.
    zb_dev_t *d = from(DEV("", EP(1, 770, "0,1026", "")));
    says(d, 1, "{\"Temperature\":21.5,\"CO2\":612,\"PM25\":4,\"Lux\":30}");
    CHECK_STR(parts(d, ZB_HOMEKIT), "1 temperature, 1 lux, 1 co2, 1 pm25");
    CHECK_STR(parts(d, ZB_MATTER), "1 temperature, 1 lux");
    zb_dev_free(d);
}

// Every kind the page knows has an answer here, and it holds what it is given.
static void every_kind(void)
{
    FILE *f = fopen("../fixtures/kinds.json", "r");
    static char text[40000];
    CHECK(f && fread(text, 1, sizeof(text) - 1, f) > 1000);
    cJSON *all = cJSON_Parse(text), *o;
    cJSON_ArrayForEach(o, all)
    {
        char *one = cJSON_PrintUnformatted(o);
        zb_dev_t *d = from(one);
        const char *kind = zb_dev_kind(d);
        for (int app = ZB_HOMEKIT; app <= ZB_MATTER; app++) {
            zb_home_part_t p[ZB_HOME_PARTS];
            const int n = zb_home_parts(d, (zb_home_app_t)app, p);
            const bool no = !strcmp(kind, "lock") || !strcmp(kind, "scale") || !strcmp(kind, "brush") || !strcmp(kind, "relay");
            const bool never = !strcmp(kind, "other") || !strcmp(kind, "alarm") || !strcmp(kind, "remote");
            if (!never && (n == 0) != no) {
                printf("%s: %d parts\n", one, n);
            }
            CHECK(never || (n == 0) == no);
            for (int i = 0; i < n; i++) {
                CHECK(p[i].what > HM_NONE && p[i].what < HM_WHATS);
                for (int k = 0; k < i; k++) {
                    CHECK(p[k].ep != p[i].ep || p[k].what != p[i].what);
                }
            }
        }
        zb_dev_free(d);
        free(one);
    }
    cJSON_Delete(all);
    fclose(f);
}

static zb_home_state_t now(const zb_dev_t *d, uint8_t ep, uint8_t what, bool dark)
{
    zb_home_state_t s;
    const zb_home_part_t p = {.ep = ep, .what = what};
    zb_home_state(d, &p, dark, &s);
    return s;
}

static void how_it_is(void)
{
    zb_dev_t *d = from(DEV("", EP(1, 269, "0,6,8,768", "") "," EP(2, 256, "6", "")));
    CHECK(!now(d, 1, HM_LAMP, false).known);
    CHECK(!now(d, 9, HM_LAMP, false).known); // no such endpoint
    says(d, 1, "{\"Power\":1,\"Dimmer\":127,\"ColorMode\":2,\"CT\":370,\"X\":29997,\"Y\":26925}");
    zb_home_state_t s = now(d, 1, HM_LAMP, false);
    CHECK(s.known && s.on && s.dim == 127 && s.mode == 2 && s.ct == 370);
    // Without power it is off, whatever it said last, and comes back as it was.
    s = now(d, 1, HM_LAMP, true);
    CHECK(s.known && !s.on && s.dim == 127);
    says(d, 1, "{\"ColorMode\":0,\"Hue\":170,\"Sat\":200}");
    s = now(d, 1, HM_LAMP, false);
    CHECK(s.mode == 0 && s.hue == 170 && s.sat == 200);
    says(d, 1, "{\"ColorMode\":1,\"X\":45914,\"Y\":19615}"); // red
    s = now(d, 1, HM_LAMP, false);
    CHECK(s.mode == 1 && (s.hue < 4 || s.hue > 250) && s.sat > 245);
    says(d, 2, "{\"Power\":false}");
    s = now(d, 2, HM_SWITCH, false);
    CHECK(s.known && !s.on);
    // Nonsense stays unknown.
    says(d, 1, "{\"Dimmer\":1e300,\"CT\":-4,\"Hue\":999,\"X\":1e9}");
    s = now(d, 1, HM_LAMP, false);
    CHECK(s.dim == 0 && s.ct == 0 && s.hue == 0 && s.x == 0);
    zb_dev_free(d);

    d = from(DEV("\"zone\":21,", EP(1, 1026, "0,1280,1026", "") "," EP(2, 514, "258", "")));
    says(d, 1, "{\"Contact\":1,\"Temperature\":-7.25}");
    s = now(d, 1, HM_CONTACT, false);
    CHECK(s.known && s.on);
    s = now(d, 1, HM_TEMPERATURE, false);
    CHECK(s.known && fabsf(s.value + 7.25f) < 0.001f);
    says(d, 2, "{\"CurrentPositionLiftPercentage\":30}");
    s = now(d, 2, HM_COVER, false);
    CHECK(s.known && s.value == 70);
    says(d, 2, "{\"CurrentPositionLiftPercentage\":255}"); // it doesn't know
    CHECK(!now(d, 2, HM_COVER, false).known);
    zb_dev_free(d);

    // By the book 30000 is 1000 lux, from Xiaomi's 300 is 300.
    d = from(DEV("\"manuf\":\"Maker\",", EP(1, 262, "0,1024", "")));
    says(d, 1, "{\"Illuminance\":30001}");
    CHECK(fabsf(now(d, 1, HM_LUX, false).value - 1000) < 0.5f);
    zb_dev_free(d);
    d = from(DEV("\"manuf\":\"LUMI\",", EP(1, 262, "0,1024", "")));
    says(d, 1, "{\"Illuminance\":300}");
    CHECK(now(d, 1, HM_LUX, false).value == 300);
    zb_dev_free(d);

    d = from(DEV("\"sleepy\":true,", EP(1, 0, "0,1", "6")));
    CHECK(zb_home_battery(d) == -1);
    d->battery = 200;
    CHECK(zb_home_battery(d) == 100);
    zb_dev_free(d);
    d = from(DEV("", EP(1, 81, "0,1,6", "")));
    CHECK(zb_home_battery(d) == -2);
    zb_dev_free(d);
}

static const char *light(zb_dev_t *d, zb_light_t want)
{
    const zb_target_t t = {.dev = d, .ep = 1};
    told[0] = 0;
    const char *why = zb_light_tell(&t, &want);
    return why ? why : told;
}

#define WANT(...) ({zb_light_t w_ = ZB_LIGHT_NOTHING; zb_light_t *w = &w_; __VA_ARGS__; w_;})

static void what_it_is_told(void)
{
    zb_dev_t *d = from(DEV("", EP(1, 269, "0,6,8,768", "") "," EP(2, 514, "258", "")));
    says(d, 1, "{\"Power\":0}");
    CHECK_STR(light(d, WANT(w->on = 0, w->dim = 20)), "Power@1=0");
    CHECK_STR(light(d, WANT(w->on = 1)), "Power@1=1");
    CHECK_STR(light(d, WANT(w->on = 1, w->dim = 20)), "Dimmer@1=20");
    CHECK_STR(light(d, WANT(w->on = 1, w->ct = 300)), "Power@1=1 CT@1=300");
    CHECK_STR(light(d, WANT(w->on = 1, w->dim = 9, w->hue = 1, w->sat = 2)), "Dimmer@1=9 HueSat@1=1,2");
    says(d, 1, "{\"Power\":1}");
    CHECK_STR(light(d, WANT(w->on = 1, w->ct = 300)), "CT@1=300");
    CHECK_STR(light(d, WANT(w->on = 1, w->x = 5, w->y = 6)), "Color@1=5,6");
    // Nothing said of whether it is on: only that.
    CHECK_STR(light(d, WANT(w->dim = 40)), "Dimmer@1=40");
    CHECK_STR(light(d, WANT(w->ct = 40, w->hue = 3)), "CT@1=40");
    CHECK_STR(light(d, WANT(w->hue = 3)), ""); // half a colour
    routed = true;
    CHECK_STR(light(d, WANT(w->on = 1, w->dim = 20)), "Power@1=1 Dimmer@1=20");
    routed = false;
    answer = "busy";
    CHECK_STR(light(d, WANT(w->on = 1, w->dim = 20, w->ct = 1)), "busy");
    CHECK_STR(told, "Dimmer@1=20");
    answer = NULL;

    const zb_target_t t = {.dev = d, .ep = 2};
    told[0] = 0;
    CHECK(!zb_home_cover(&t, 70));
    CHECK_STR(told, "ShutterOpen@2"); // it never said where it is
    says(d, 2, "{\"CurrentPositionLiftPercentage\":0}");
    told[0] = 0;
    CHECK(!zb_home_cover(&t, 70) && !zb_home_cover(&t, ZB_HOME_STOP));
    CHECK_STR(told, "ShutterLift@2=30 ShutterStop@2");
    CHECK_STR(zb_home_cover(&t, 101), "value");
    zb_dev_free(d);
}

static void colours(void)
{
    static const struct {
        uint16_t x, y;
        int hue, sat;           // of 360 and 100
    } C[] = {{41942, 21626, 0, 100}, {19660, 39321, 120, 100}, {9830, 3932, 240, 100}, {20492, 21561, 0, 0}, {27525, 33220, 60, 100}};
    for (size_t i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        uint8_t h, s;
        zb_home_xy_to_hs(C[i].x, C[i].y, &h, &s);
        int off = abs((int)lround(h * 360.0 / 254) - C[i].hue);
        off = off > 180 ? 360 - off : off;
        if ((C[i].sat && off > 6) || abs((int)lround(s * 100.0 / 254) - C[i].sat) > 4) {
            printf("%u %u: %ld %ld\n", C[i].x, C[i].y, lround(h * 360.0 / 254), lround(s * 100.0 / 254));
            CHECK(false);
        }
        checks++;
    }
    uint8_t h, s;
    zb_home_xy_to_hs(0, 0, &h, &s); // no crash, no NaN turned into a number
    zb_home_xy_to_hs(0xFEFF, 0xFEFF, &h, &s);
    // And back: what a lamp says in the one way is told in the other.
    for (int hue = 0; hue <= 254; hue += 2) {
        for (int sat = 0; sat <= 254; sat += 127) {
            uint16_t x, y;
            zb_home_hs_to_xy((uint8_t)hue, (uint8_t)sat, &x, &y);
            zb_home_xy_to_hs(x, y, &h, &s);
            const int off = abs(h - hue);
            if ((sat && off > 2 && off < 252) || abs(s - sat) > 2) {
                printf("%d %d: %u %u, %u %u\n", hue, sat, x, y, h, s);
                CHECK(false);
            }
            checks++;
        }
    }
}

int main(void)
{
    what_it_is();
    every_kind();
    how_it_is();
    what_it_is_told();
    colours();
    CHECK(zb_home_press("single") == 0 && zb_home_press("double") == 1 && zb_home_press("hold") == 2);
    CHECK(zb_home_press("release") == -1 && zb_home_press("") == -1);
    return report("test_home");
}
