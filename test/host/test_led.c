// SPDX-License-Identifier: GPL-3.0-or-later
//
// When the light for Wi-Fi is on, looked at as nb_led.c does.

#include "check.h"
#include "nb_led.h"

// How often it is on, and how often it changes, in 8 seconds.
static void look(nb_led_wifi_t is, int *lit, int *turns)
{
    *lit = *turns = 0;
    bool was = nb_led_wifi_lit(is, 0);
    for (uint32_t ms = 0; ms < 8000; ms += NB_LED_TICK_MS) {
        const bool now = nb_led_wifi_lit(is, ms);
        *lit += now;
        *turns += now != was;
        was = now;
    }
}

int main(void)
{
    int lit, turns;
    look(NB_LED_WIFI_UNUSED, &lit, &turns);
    CHECK(lit == 0);
    look(NB_LED_WIFI_JOINED, &lit, &turns);
    CHECK(lit == 8000 / NB_LED_TICK_MS && turns == 0);
    look(NB_LED_WIFI_JOINING, &lit, &turns);
    CHECK(lit == 4000 / NB_LED_TICK_MS && turns == 7);
    look(NB_LED_WIFI_SETUP, &lit, &turns);
    CHECK(lit == 4000 / NB_LED_TICK_MS && turns == 31);
    CHECK(nb_led_wifi_lit(NB_LED_WIFI_JOINING, 0) && nb_led_wifi_lit(NB_LED_WIFI_SETUP, 0)); // at once
    CHECK(NB_LED_FAST_MS % NB_LED_TICK_MS == 0 && NB_LED_SLOW_MS % NB_LED_TICK_MS == 0);

    // One packet is one wink, and much of it a flicker that is mostly on.
    nb_led_winks_t w = {0};
    uint32_t sent = 0;
    for (int i = 0; i < 20; i++) {
        CHECK(!nb_led_winks(&w, sent));
    }
    sent++;
    CHECK(nb_led_winks(&w, sent));
    for (int i = 0; i < 20; i++) {
        CHECK(!nb_led_winks(&w, sent));
    }
    int dark = 0;
    for (int i = 0; i < 60; i++) {
        dark += nb_led_winks(&w, sent += 7);
    }
    CHECK(dark == 20);
    // What comes while it has to be on again isn't forgotten, and counts once.
    w = (nb_led_winks_t){.seen = UINT32_MAX};
    CHECK(nb_led_winks(&w, 0)); // round the end of the number
    CHECK(!nb_led_winks(&w, 1) && !nb_led_winks(&w, 2) && nb_led_winks(&w, 2) && !nb_led_winks(&w, 2) && !nb_led_winks(&w, 2) && !nb_led_winks(&w, 2));
    return report("test_led");
}
