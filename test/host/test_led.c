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
    CHECK(lit == 64 && turns == 0);
    look(NB_LED_WIFI_JOINING, &lit, &turns);
    CHECK(lit == 32 && turns == 7);
    look(NB_LED_WIFI_SETUP, &lit, &turns);
    CHECK(lit == 32 && turns == 31);
    CHECK(nb_led_wifi_lit(NB_LED_WIFI_JOINING, 0) && nb_led_wifi_lit(NB_LED_WIFI_SETUP, 0)); // at once
    CHECK(NB_LED_FAST_MS % NB_LED_TICK_MS == 0 && NB_LED_SLOW_MS % NB_LED_TICK_MS == 0);
    return report("test_led");
}
