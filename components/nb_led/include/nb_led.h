// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_led: the board's own lights, for somebody in front of it. One is on as
// long as the firmware runs, the other tells how Wi-Fi is (docs/hardware.md).
// A board without NB_LED_POWER and NB_LED_WIFI in nb_board.h has none.

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    NB_LED_WIFI_UNUSED = 0, // no network is saved: off
    NB_LED_WIFI_JOINING,    // blinks slowly, also while a lost network is looked for
    NB_LED_WIFI_SETUP,      // blinks fast: the setup hotspot waits for somebody
    NB_LED_WIFI_JOINED,     // on, and winks when the bridge sends something
} nb_led_wifi_t;

#define NB_LED_TICK_MS 50
#define NB_LED_FAST_MS 250
#define NB_LED_SLOW_MS 1000

// Whether the light is on after so many ms. Each state begins with it on.
static inline bool nb_led_wifi_lit(nb_led_wifi_t is, uint32_t ms)
{
    return is == NB_LED_WIFI_JOINED ||
           (is == NB_LED_WIFI_JOINING && ms / NB_LED_SLOW_MS % 2 == 0) ||
           (is == NB_LED_WIFI_SETUP && ms / NB_LED_FAST_MS % 2 == 0);
}

// While it is joined the light goes dark for one tick when something was sent, and is
// on for two at least before the next, so that much of it still isn't the hotspot's.
// Only what the bridge sends counts: it answers whatever is meant for it, and what
// others call into the network all day is none of its business.
#define NB_LED_REST_TICKS 2

typedef struct {
    uint32_t seen; // of what was sent
    uint32_t rest;
} nb_led_winks_t;

// Once every tick, with how much was sent so far. True: dark for this one.
static inline bool nb_led_winks(nb_led_winks_t *w, uint32_t sent)
{
    if (w->rest) {
        w->rest--;
        return false;
    }
    if (w->seen == sent) {
        return false;
    }
    w->seen = sent;
    w->rest = NB_LED_REST_TICKS;
    return true;
}

// As early as possible: the firmware runs.
void nb_led_power(void);

// `wifi` is asked with every tick on the timer task, so it mustn't wait.
void nb_led_start(nb_led_wifi_t (*wifi)(void));
