// SPDX-License-Identifier: GPL-3.0-or-later
//
// The drivers this firmware brings itself (USE_BUILTIN_DRIVERS), in the format
// of an uploaded one (docs/drivers.md). For another device add its lines here
// and what it is to DR_KIND in web/src/bridge.js; what is a comment in C takes
// no room. test_zb_attr reads the whole of it.

#include "zb_driver.h"

#include "nb_features.h"

#ifdef USE_BUILTIN_DRIVERS

static const char TEXT[] =
    "#Z2Tv1\n"
    // Zemismart's blind motor ZM16EL. Data point 13 is its battery, as in
    // zigbee-herdsman-converters (TS0601_cover_3).
    ":TS0601,_TZE200_68nvbio9\n"
    "EF00/0202,BlindsLift\n"     // where it was told to go
    "EF00/0203,BlindsPosition\n" // where it is
    "EF00/0401,BlindsMoving\n"   // opens, stops or closes, told by the bridge
    "EF00/0407,RemoteControlBlindsMoving\n"
    "EF00/020D=0001/0021,mul:2\n"
    // Thermometer KCTW1Z: Tasmota's Tuya_KCTW1Z.zb.
    ":TS0201,_TZ3000_ywagc4rj\n"
    "0405/0000=0405/0000,mul:10\n"
    // Leak sensor ZG-222ZA. A leak is called Water without this, too: it is here
    // so that the page can say that a file with it isn't needed.
    ":TS0207,_TZ3000_k4ej3ww2\n"
    "0500/FFF4,Water\n"
    // Presence sensor: 0 is dark and 1 is bright, told as 0 and 255.
    ":SNZB-06P,SONOFF\n"
    "FC11/2001=0400/0000,mul:255\n"
    // USB adapter that switches. Its radio's strength: 9 is usual, 20 is turbo.
    ":ZBMicro,SONOFF\n"
    "FC11/0012%int16,RFTurboValue,manuf:1286\n";

zb_driver_t *zb_driver_own(void)
{
    int line;
    const char *why;
    return zb_driver_parse("", TEXT, sizeof(TEXT) - 1, &line, &why);
}

#else

zb_driver_t *zb_driver_own(void)
{
    return NULL;
}

#endif
