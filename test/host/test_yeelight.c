// SPDX-License-Identifier: GPL-3.0-or-later
//
// What Yeelight lamps are told, and what they say. The answers are written
// after the protocol's document and a real lamp's, with made-up ids.

#include "check.h"
#include "yeelight.h"

#include <stdlib.h>

static void told(yl_want_t w, int lines, const char *want)
{
    char out[YL_LINES];
    CHECK(yl_tell(out, &w) == lines);
    CHECK_STR(out, want);
}

static void telling(void)
{
#define ON(id) "{\"id\":" #id ",\"method\":\"set_power\",\"params\":[\"on\",\"smooth\",300]}\r\n"
    told((yl_want_t){.on = 1}, 1, ON(1));
    told((yl_want_t){.on = 0}, 1, "{\"id\":1,\"method\":\"set_power\",\"params\":[\"off\",\"smooth\",300]}\r\n");
    told((yl_want_t){.on = 1, .bright = 40}, 2, ON(1) "{\"id\":2,\"method\":\"set_bright\",\"params\":[40,\"smooth\",300]}\r\n");
    told((yl_want_t){.on = -1, .bright = 100}, 1, "{\"id\":1,\"method\":\"set_bright\",\"params\":[100,\"smooth\",300]}\r\n");
    told((yl_want_t){.on = -1, .kelvin = 4000}, 1, "{\"id\":1,\"method\":\"set_ct_abx\",\"params\":[4000,\"smooth\",300]}\r\n");
    told((yl_want_t){.on = 0, .bright = 40, .kelvin = 4000}, 1, "{\"id\":1,\"method\":\"set_power\",\"params\":[\"off\",\"smooth\",300]}\r\n");
    told((yl_want_t){.on = -1}, 0, "");
    // The longest there is fits.
    char out[YL_LINES];
    CHECK(yl_tell(out, &(yl_want_t){.on = 1, .bright = 100, .kelvin = 6500}) == 3);
    CHECK(strlen(out) < YL_LINES - 1 && !strcmp(out + strlen(out) - 2, "\r\n"));
}

static void answers(void)
{
    bool on = false;
    CHECK(yl_answer("", 1, NULL) == 0);
    CHECK(yl_answer("{\"id\":1, \"result\":[\"ok\"]}\r\n", 1, NULL) == 1);
    CHECK(yl_answer("{\"id\":1, \"result\":[\"ok\"]}", 1, NULL) == 0); // the rest is on its way
    CHECK(yl_answer("{\"id\":1, \"result\":[\"ok\"]}\r\n", 2, NULL) == 0);
    CHECK(yl_answer("{\"id\":1,\"result\":[\"ok\"]}\r\n{\"id\":2,\"result\":[\"ok\"]}\r\n", 2, NULL) == 1);
    CHECK(yl_answer("{\"id\":2, \"error\":{\"code\":-1, \"message\":\"client quota exceeded\"}}\r\n", 2, NULL) == -1);
    // What it says by itself comes in between.
    CHECK(yl_answer("{\"method\":\"props\",\"params\":{\"power\":\"on\",\"bright\":\"10\"}}\r\n", 1, NULL) == 0);
    CHECK(yl_answer("{\"method\":\"props\",\"params\":{\"power\":\"on\"}}\r\n{\"id\":1,\"result\":[\"off\"]}\r\n", 1, &on) == 1 && !on);
    CHECK(yl_answer("{\"id\":1,\"result\":[\"on\"]}\r\n", 1, &on) == 1 && on);
    CHECK(yl_answer("nonsense\r\n\r\n{\"id\":1,\"result\":[\"ok\"]}\r\n", 1, NULL) == 1);
    CHECK(yl_answer("{\"id\":1,\"result\":[]}\n", 1, NULL) == -1);
    CHECK(yl_answer("{\"id\":\"1\",\"result\":[\"ok\"]}\n[1]\n1\n", 1, NULL) == 0);
}

#define FOUND(id, more) "HTTP/1.1 200 OK\r\nCache-Control: max-age=3600\r\nDate: \r\nExt: \r\nLocation: yeelight://192.0.2.7:55443\r\n" \
    "Server: POSIX UPnP/1.0 YGLC/1\r\nid: " id "\r\nmodel: desklamp\r\nfw_ver: 58\r\n" more

static void searching(void)
{
    yl_lamp_t l;
    CHECK(yl_found(FOUND("0x00000000015243fA", "support: get_prop set_default set_power toggle set_ct_abx set_bright start_cf stop_cf set_scene cron_add\r\n"
                         "power: on\r\nbright: 37\r\ncolor_mode: 2\r\nct: 3200\r\nrgb: 0\r\nhue: 0\r\nsat: 0\r\nname: \r\n"), &l));
    CHECK_STR(l.id, "0000015243fa");
    CHECK_STR(l.model, "desklamp");
    CHECK(l.on && l.dims && l.warms && l.bright == 37 && l.kelvin == 3200);
    CHECK(yl_found(FOUND("0x1", "support: get_prop set_power toggle\r\npower: off\r\nname: set_bright set_ct_abx\r\n"), &l));
    CHECK(!l.on && !l.dims && !l.warms && l.bright == 1 && l.kelvin == 0);
    CHECK(yl_found("HTTP/1.1 200 OK\r\nID: 0xabc\r\n", &l) && !strcmp(l.id, "000000000abc") && !l.model[0]);
    // Not lamps, or not whole.
    CHECK(!yl_found("", &l));
    CHECK(!yl_found("M-SEARCH * HTTP/1.1\r\nid: 0x12\r\n", &l));
    CHECK(!yl_found(FOUND("0x0", ""), &l));
    CHECK(!yl_found(FOUND("12", ""), &l));
    CHECK(!yl_found(FOUND("0x", ""), &l));
    CHECK(!yl_found(FOUND("0x12zz", ""), &l));
    CHECK(!yl_found(FOUND("0x11112222333344445", ""), &l));
    CHECK(!yl_found("HTTP/1.1 200 OK\r\nmodel: desklamp\r\n", &l));
    CHECK(yl_found(FOUND("0x12", "model: x\r\nbright: 900\r\nct: -4\r\nsupport: set_bright"), &l) && l.bright == 100 && !l.kelvin);
    // Anything at all.
    char any[400];
    srand(7);
    for (int i = 0; i < 20000; i++) {
        static const char *const PART[] = {"HTTP/1.1 200 OK\r\n", "id: 0x", "\n", "support:", "ct: ", "12", "zz", "\r\nmodel: ", "power: on\r\n", ":", " "};
        any[0] = 0;
        for (int k = rand() % 24; k >= 0; k--) {
            strcat(any, PART[k == 0 && i % 2 ? 0 : (size_t)rand() % (sizeof(PART) / sizeof(PART[0]))]);
        }
        if (yl_found(any, &l)) {
            CHECK(strlen(l.id) == 12 && strlen(l.model) < sizeof(l.model));
        }
        yl_answer(any, 1, NULL);
    }
}

static void units(void)
{
    CHECK(yl_percent(1) == 1 && yl_percent(127) == 50 && yl_percent(254) == 100 && yl_percent(400) == 100 && yl_percent(-3) == 1);
    for (int p = 1; p <= 100; p++) {
        CHECK(yl_percent(yl_dimmer(p)) == p);
    }
    CHECK(yl_dimmer(100) == 254 && yl_dimmer(1) == 3);
    CHECK(yl_kelvin(250) == 4000 && yl_mired(4000) == 250);
    CHECK(yl_kelvin(500) == YL_KELVIN_MIN && yl_kelvin(100) == YL_KELVIN_MAX && yl_kelvin(0) == YL_KELVIN_MAX);
    CHECK(yl_mired(YL_KELVIN_MIN) == 370 && yl_mired(YL_KELVIN_MAX) == 154 && yl_mired(0) == 0);
}

int main(void)
{
    telling();
    answers();
    searching();
    units();
    return report("test_yeelight");
}
