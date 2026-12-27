// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which radios run together (nb_radios.h), above all on the ZB-GW03, whose
// rule the emulator can't show: it has no Wi-Fi.

#include <string.h>

#include "check.h"
#include "nb_radios.h"

static const char *state(radios_t r)
{
    return radios_bluetooth_state(&r);
}

int main(void)
{
    // Over Wi-Fi: Zigbee, or Bluetooth.
    CHECK(!radios_bluetooth_fits(true, true, false));
    CHECK(radios_bluetooth_fits(true, false, false));
    // On a cable, or on a board with room: both.
    CHECK(radios_bluetooth_fits(true, true, true));
    CHECK(radios_bluetooth_fits(false, true, false));

    const radios_t gw = {.present = true, .tight = true, .zigbee = true, .wanted = true};
    radios_t r = gw;
    CHECK(radios_want_cable_alone(&r) && radios_only_one(&r));
    CHECK(!strcmp(state(r), "cable"));
    r.cable = true; // plugged in while Wi-Fi runs
    CHECK(!radios_only_one(&r) && !strcmp(state(r), "restart"));
    r.on = true;
    CHECK(!strcmp(state(r), "on"));

    r = gw;
    r.zigbee = false; // then Wi-Fi may stay beside the cable
    CHECK(!radios_want_cable_alone(&r) && radios_only_one(&r));
    CHECK(!strcmp(state(r), "restart"));
    r.on = true;
    CHECK(!strcmp(state(r), "on"));
    r.on = false;
    r.no_memory = true;
    CHECK(!strcmp(state(r), "memory"));
    r.failed = true;
    CHECK(!strcmp(state(r), "failed"));

    r = gw;
    r.wanted = false; // no reason to do without Wi-Fi
    CHECK(!radios_want_cable_alone(&r) && radios_only_one(&r) && !strcmp(state(r), "off"));
    r = gw;
    r.failed = true;
    CHECK(!radios_want_cable_alone(&r));
    r = gw;
    r.present = false; // there is nothing to choose
    CHECK(!radios_want_cable_alone(&r) && !radios_only_one(&r) && !strcmp(state(r), "none"));
    r = gw;
    r.tight = false;
    CHECK(!radios_want_cable_alone(&r) && !radios_only_one(&r) && !strcmp(state(r), "restart"));
    return report("test_radios");
}
