// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frames in, Tasmota's messages out. The layouts are those a Tasmota 16.1
// Zigbee bridge publishes; the names and addresses are made up.

#include <stdlib.h>

#include "check.h"
#include "zb_attr.h"
#include "zb_ts0601.h"

static zb_from_t from;
static zb_learned_t got;
static bool merge;

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    for (; *s; s++) {
        if (*s == ' ') {
            continue;
        }
        unsigned v;
        sscanf(s, "%2x", &v);
        out[n++] = (uint8_t)v;
        s++;
    }
    return n;
}

static cJSON *decode(uint16_t cluster, const char *hex)
{
    // On the heap at its exact size, so that the sanitizer sees an overrun.
    uint8_t tmp[256];
    size_t n = unhex(hex, tmp);
    uint8_t *p = malloc(n ? n : 1);
    memcpy(p, tmp, n);
    zb_rd_t r = zb_rd(p, n);
    zcl_hdr_t h;
    cJSON *o = zcl_header(&r, &h) ? zb_attr_decode(&from, cluster, &h, &r, &got, &merge) : NULL;
    free(p);
    return o;
}

static void expect_at(int line, uint16_t cluster, const char *hex, const char *want)
{
    cJSON *o = decode(cluster, hex);
    char *s = o ? cJSON_PrintUnformatted(o) : NULL;
    check_str(__FILE__, line, s ? s : "none", want);
    free(s);
    cJSON_Delete(o);
}
#define EXPECT(cluster, hex, want) expect_at(__LINE__, cluster, hex, want)

static void as(const char *model, const char *manuf)
{
    from.model = model;
    from.manuf = manuf;
}

static void attributes(void)
{
    as("TS0011", "_TZ3000_abcdefgh");
    EXPECT(0x0000, "18 01 0A 0100 20 4E E2FF 20 1F E4FF 20 00", "{\"AppVersion\":78,\"0000/FFE2\":31,\"0000/FFE4\":0}");
    CHECK(!merge);
    EXPECT(0x0006, "18 02 0A 0000 10 01", "{\"Power\":1}");
    CHECK(merge && !got.command);
    EXPECT(0x0006, "18 02 01 0000 00 10 00 0140 86 0240 00 21 0500", "{\"Power\":0,\"OffWaitTime\":5}");
    EXPECT(0x0402, "18 03 0A 0000 29 5708", "{\"Temperature\":21.35}");
    EXPECT(0x0402, "18 03 0A 0000 29 18FC", "{\"Temperature\":-10}");
    EXPECT(0x0402, "18 03 0A 0000 29 0080", "{\"Temperature\":null}");
    EXPECT(0x0402, "18 03 0A 0000 29 F0D8", "none"); // -100 C
    EXPECT(0x0405, "18 03 0A 0000 21 DE17", "{\"Humidity\":61.1}");
    EXPECT(0x0001, "18 04 0A 2100 20 02 2000 20 19", "{\"BatteryPercentage\":1,\"BatteryVoltage\":2.5}");
    CHECK(got.battery == 1);
    EXPECT(0x0001, "18 04 0A 2000 20 1E", "{\"BatteryVoltage\":3,\"BatteryPercentage\":100}");
    EXPECT(0x0001, "18 04 0A 2000 20 00 2100 20 00", "{\"BatteryVoltage\":0,\"BatteryPercentage\":0}");
    CHECK(got.battery == -1);
    EXPECT(0x0008, "18 05 0A 0000 20 7D", "{\"Dimmer\":125}");
    EXPECT(0x0300, "18 05 0A 0700 21 DC01 0800 30 02", "{\"CT\":476,\"ColorMode\":2}");
    EXPECT(0x0702, "18 05 0A 0000 25 392700000000", "{\"CurrentSummationDelivered\":\"0x000000002739\"}");
    EXPECT(0x0000, "18 06 01 0400 00 42 10 5F545A333030305F6162636465666768 0500 00 42 06 545330303131",
           "{\"Manufacturer\":\"_TZ3000_abcdefgh\",\"ModelId\":\"TS0011\"}");
    CHECK_STR(got.manuf, "_TZ3000_abcdefgh");
    CHECK_STR(got.model, "TS0011");
    // Text that isn't UTF-8, and text padded with zeros.
    EXPECT(0x0000, "18 06 0A 0400 42 03 41FF42 0500 42 04 41420000", "{\"Manufacturer\":\"41FF42\",\"ModelId\":\"AB\"}");
    // A device that reads our clock.
    EXPECT(0x000A, "00 07 00 0700", "{\"Cluster\":10,\"Read\":[7],\"ReadNames\":{\"LocalTime\":true}}");
    CHECK(!merge);
    // Cut off frames give what was whole.
    EXPECT(0x0402, "18 03 0A 0000 29 57", "none");
    EXPECT(0x0001, "18 04 0A 2100 20 C8 2000", "{\"BatteryPercentage\":100}");
    EXPECT(0x0000, "18 04 0A 0400 42 20 4142", "none");
    EXPECT(0x0006, "18 02 0A 0000 77 01", "none"); // unknown type
    CHECK(!decode(0x0006, "18"));

    from.ac[0] = 1;
    from.ac[1] = 10;
    EXPECT(0x0B04, "18 08 0A 0505 21 5504 0805 21 0A00", "{\"RMSVoltage\":110.9,\"RMSCurrent\":10}");
    memset(from.ac, 0, sizeof(from.ac));
    EXPECT(0x0B04, "18 08 01 0106 00 21 0A00", "{\"ACVoltageDivisor\":10}");
    CHECK(got.ac_index == 1 && got.ac_value == 10);
}

static void commands(void)
{
    as("TS004F", "_TZ3000_abcdefgh");
    EXPECT(0x0006, "01 01 02", "{\"0006!02\":\"\",\"Power\":2}");
    CHECK(got.command);
    EXPECT(0x0006, "01 01 FD 01", "{\"0006!FD\":\"01\",\"LidlPower\":1}");
    EXPECT(0x0006, "01 01 42 00 2C01 0000",
           "{\"0006!42\":\"002C010000\",\"Power\":1,\"PowerOnlyWhenOn\":0,\"PowerOnTime\":30,\"PowerOffWait\":0}");
    EXPECT(0x0008, "01 01 02 00 0D 0A00", "{\"0008!02\":\"000D0A00\",\"DimmerStepUp\":13}");
    EXPECT(0x0008, "01 01 02 01 0D 0A00", "{\"0008!02\":\"010D0A00\",\"DimmerStepDown\":13}");
    EXPECT(0x0008, "01 01 07", "{\"0008!07\":\"\",\"DimmerStop\":true}");
    EXPECT(0x0008, "01 01 05 00 32", "{\"0008!05\":\"0032\",\"DimmerMove\":0}");
    EXPECT(0x0300, "01 01 4C 01 4500 0A00 0000 0000", "{\"0300!4C\":\"0145000A0000000000\",\"ColorTempStepUp\":69}");
    EXPECT(0x0300, "01 01 4C 03 4500 0A00 0000 0000", "{\"0300!4C\":\"0345000A0000000000\",\"ColorTempStepDown\":69}");
    EXPECT(0x0005, "05 7C11 01 07 01 01 0D 00", "{\"0005!07\":\"01010D00\",\"ArrowClick\":1}");
    EXPECT(0x0300, "01 01 07 3412 7856 0A00", "{\"0300!07\":\"341278560A00\",\"Color\":[4660,22136]}");
    EXPECT(0xFC00, "09 01 00 0102", "{\"FC00?00\":\"0102\"}");

    // Alarm zones, by the type the device enrolled with.
    from.zone_type = 0x0015;
    EXPECT(0x0500, "09 01 00 0100 00 FF 0000",
           "{\"0500?00\":\"010000FF0000\",\"ZoneStatusChange\":1,\"Contact\":1}");
    CHECK(!got.command);
    EXPECT(0x0500, "09 01 00 0C00 00 00 0000",
           "{\"0500?00\":\"0C0000000000\",\"ZoneStatusChange\":12,\"Contact\":0,\"Tamper\":1,\"BatteryLow\":1}");
    from.zone_type = 0x000D;
    EXPECT(0x0500, "18 01 0A 0200 19 0100", "{\"ZoneStatus\":1,\"Occupancy\":1}");
    from.zone_type = 0xFFFF;
    EXPECT(0x0500, "09 01 00 0100 00 00 0000", "{\"0500?00\":\"010000000000\",\"ZoneStatusChange\":1}");
    EXPECT(0x0500, "18 01 01 0100 00 31 2A00", "{\"ZoneType\":42}");
    CHECK(got.zone_type == 0x2A);
    EXPECT(0x0004, "09 01 02 07 02 6400 6500",
           "{\"0004?02\":\"070264006500\",\"GetGroupCapacity\":7,\"GetGroupCount\":2,\"GetGroup\":[100,101]}");
    EXPECT(0x0004, "09 01 02 07 09 6400", "{\"0004?02\":\"07096400\",\"GetGroupCapacity\":7,\"GetGroupCount\":9,\"GetGroup\":[100]}");
}

static void quirks(void)
{
    as("lumi.remote.b186acn01", "LUMI");
    EXPECT(0x0012, "18 01 0A 5500 21 0100", "{\"MultiInValue\":1,\"Click\":\"single\",\"click\":\"single\"}");
    EXPECT(0x0012, "18 01 0A 5500 21 0000", "{\"MultiInValue\":0,\"Click\":\"hold\",\"action\":\"hold\"}");
    as("lumi.sensor_magnet.aq2", "LUMI");
    EXPECT(0x0006, "18 01 0A 0000 10 01", "{\"Contact\":1}");
    EXPECT(0x0000, "1C 5F11 01 0A 01FF 42 0A 01 21 C70B 64 10 00 03 28 1C",
           "{\"BatteryVoltage\":3.02,\"BatteryPercentage\":100,\"Contact\":0,\"AqaraTemperature\":28}");
    CHECK(got.battery == 100);
    as("lumi.weather", "LUMI");
    EXPECT(0x0000, "1C 5F11 01 0A 01FF 42 0E 64 29 5708 65 21 DE17 66 2B 548B0100",
           "{\"Temperature\":21.35,\"Humidity\":61.1,\"Pressure\":1012}");
    as("lumi.sensor_cube.aqgl01", "LUMI");
    EXPECT(0x0012, "18 01 0A 5500 21 5300", "{\"AqaraCube\":\"flip90\",\"AqaraCubeSide\":3,\"AqaraCubeFromSide\":2}");
    as("TRADFRI remote control", "IKEA of Sweden");
    EXPECT(0x0001, "18 01 0A 2100 20 57", "{\"BatteryPercentage\":87}");
    // Tasmota calls this Power, for Xiaomi's buttons. On Tuya's switches it is the
    // lock of the keys.
    as("lumi.sensor_switch", "LUMI");
    EXPECT(0x0006, "18 01 0A 0080 20 02", "{\"Power\":2}");
    as("TS011F", "_TZ3000_abcdefgh");
    EXPECT(0x0006, "18 01 0A 0080 10 01", "{\"0006/8000\":1}");
    EXPECT(0x0006, "18 01 0A 0000 10 01", "{\"Power\":1}");
    // Tuya data points without a driver.
    as("TS0601", "_TZE200_abcdefgh");
    EXPECT(0xEF00, "09 01 02 0001 01 01 0001 01 02 02 0004 FFFFFFF6", "{\"EF00/0101\":1,\"EF00/0202\":-10}");
    CHECK(!got.command);
    EXPECT(0xEF00, "09 01 02 0001 01 01 0009 01", "none");
    EXPECT(0xEF00, "09 01 24 0001", "none");
    CHECK(got.tuya_time);
}

// The table of data points: one maker for each way of saying something.
static void points(void)
{
    as("TS0601", "_TZE200_bjawzodf"); // a thermometer, by hand from a converter without a table
    EXPECT(0xEF00, "09 01 02 0001 01 02 0004 000000F5 02 02 0004 00000263 04 02 0004 00000040",
           "{\"Temperature\":24.5,\"Humidity\":61.1,\"BatteryPercentage\":64}");
    CHECK(got.battery == 64 && !got.command && !got.keys);
    // Below zero, in 32 bits and in 16.
    EXPECT(0xEF00, "09 01 02 0001 01 02 0004 FFFFFFF6", "{\"Temperature\":-1}");
    EXPECT(0xEF00, "09 01 02 0001 01 02 0004 0000FFF6", "{\"Temperature\":-1}");
    as("TS0601", "_TZE200_ckud7u2l"); // a radiator's valve
    EXPECT(0xEF00, "09 01 01 0001 02 02 0004 000000D7 03 02 0004 000000CD 07 01 0001 01",
           "{\"OccupiedHeatingSetpoint\":21.5,\"LocalTemperature\":20.5,\"EF00/0107\":1}");
    as("TS0601", "_TZE200_wmcdj3aq"); // a shade that counts from the other end
    EXPECT(0xEF00, "09 01 02 0001 01 04 0001 02 03 02 0004 0000001E", "{\"EF00/0401\":2,\"CurrentPositionLiftPercentage\":30}");
    as("TS0601", "_TZE200_fjjbhx9d"); // a dimmer with two keys: each asked for by itself
    EXPECT(0xEF00, "09 01 02 0001 01 01 0001 01 02 02 0004 000003E8 07 01 0001 00 08 02 0004 000001F4 06 02 0004 00000000",
           "{\"Power\":1,\"Dimmer\":254,\"EF00/0206\":0}");
    CHECK(got.keys == 1 << 2);
    from.key = 2;
    EXPECT(0xEF00, "09 01 02 0001 01 01 0001 01 02 02 0004 000003E8 07 01 0001 00 08 02 0004 000001F4 06 02 0004 00000000",
           "{\"Power\":0,\"Dimmer\":127}");
    CHECK(got.keys == 1 << 1);
    from.key = 0;
    as("TS0601", "_TZE200_c88teujp"); // of another maker's file
    EXPECT(0xEF00, "09 01 02 0001 65 01 0001 01 66 02 0004 000000CD", "{\"Power\":1,\"LocalTemperature\":20.5}");
    // Not a type it could be.
    EXPECT(0xEF00, "09 01 02 0001 66 03 0002 4142", "{\"EF00/0366\":\"AB\"}");
    EXPECT(0xEF00, "09 01 02 0001 66 02 0000", "{\"EF00/0266\":null}");
    // Only as TS0601, whoever made it.
    as("TS0001", "_TZE200_c88teujp");
    EXPECT(0xEF00, "09 01 02 0001 65 01 0001 01", "{\"EF00/0165\":1}");

    // Every one of the table is whole.
    static const char *const SOME[] = {"_TZE200_bjawzodf", "_TZE200_ckud7u2l", "_TZE200_fjjbhx9d", "_TZE200_aqnazj70",
                                       "_TZE200_wmcdj3aq", "_TZE204_dwcarsat", "_TZE200_dhke3p9w"};
    for (size_t i = 0; i < sizeof(SOME) / sizeof(SOME[0]); i++) {
        ts_point_t p;
        int n = 0;
        while (ts_point("TS0601", SOME[i], n, &p)) {
            CHECK(p.dp && p.ep >= 1 && p.ep <= 8 && p.cluster && p.how <= TS_PHASE);
            n++;
        }
        CHECK(n > 1);
    }
}

// Presses, and a meter's three phases in one data point each.
static void packed(void)
{
    as("TS0601", "_TZE200_dhke3p9w");
    from.key = 3;
    EXPECT(0xEF00, "09 01 02 0001 03 04 0001 02", "{\"LidlPower\":2}");
    CHECK(got.command);
    from.key = 0;
    ts_value_t v[TS_VALUES];
    static const uint8_t RAW[] = {0x09, 0x26, 0x00, 0x03, 0xE8, 0x00, 0x04, 0xD2}, BACK[] = {0x09, 0x26, 0, 0, 0x92, 0x99, 0x99, 0x86},
                         ALSO[] = {0x09, 0x26, 0, 0, 0x1D, 0xFF, 0xFF, 0xF7};
    const char *maker = "_TZE200_nslr42tt";
    ts_point_t p;
    int i = 0;
    while (ts_point("TS0601", maker, i, &p) && p.how != TS_PHASE) {
        i++;
    }
    CHECK(p.how == TS_PHASE);
    CHECK(ts_values("TS0601", maker, p.dp, 0, RAW, 8, v) == 3 && v[0].v == 234.2 && v[1].v == 1 && v[2].v == 1234);
    CHECK(ts_values("TS0601", maker, p.dp, 0, BACK, 8, v) == 3 && v[2].v == -20);
    CHECK(ts_values("TS0601", maker, p.dp, 0, ALSO, 8, v) == 3 && v[2].v == -9);
    CHECK(!ts_values("TS0601", maker, p.dp, 0, RAW, 7, v) && !ts_values("TS0601", maker, p.dp, 2, RAW, 4, v));
}

static zb_driver_t *parsed(const char *name, const char *text)
{
    int line;
    const char *why;
    zb_driver_t *d = zb_driver_parse(name, text, strlen(text), &line, &why);
    if (!d) {
        printf("%s, line %d: %s\n", name, line, why);
    }
    CHECK(d);
    return d;
}

// Those the firmware brings itself, and what an uploaded one does to them.
static void builtin(void)
{
    const char *model, *manuf;
    zb_driver_t *own = zb_driver_own();
    CHECK(own);
    int n = 0;
    while (zb_driver_model(own, n, &model, &manuf)) {
        n++;
    }
    CHECK(n == 5 && zb_driver_rules(own) == 9);
    from.own = own;
    as("TS0601", "_TZE200_68nvbio9");
    EXPECT(0xEF00, "09 01 02 0001 02 02 0004 00000032 03 02 0004 00000014 0D 02 0004 00000050",
           "{\"BlindsLift\":50,\"CurrentPositionLiftPercentage\":80,\"BlindsPosition\":20,\"BatteryPercentage\":80}");
    CHECK(got.battery == 80);
    EXPECT(0xEF00, "09 01 02 0001 01 04 0001 02 07 04 0001 00", "{\"BlindsMoving\":2,\"RemoteControlBlindsMoving\":0}");
    as("TS0201", "_TZ3000_ywagc4rj");
    EXPECT(0x0405, "18 03 0A 0000 21 6302", "{\"Humidity\":61.1}");
    as("TS0201", "_TZ3000_another1");
    EXPECT(0x0405, "18 03 0A 0000 21 DE17", "{\"Humidity\":61.1}");
    // With the maker's code, as Sonoff's own attributes come, and without.
    as("SNZB-06P", "SONOFF");
    EXPECT(0xFC11, "1C 8612 03 0A 0120 20 01", "{\"Illuminance\":255}");
    EXPECT(0xFC11, "18 03 0A 0120 20 00", "{\"Illuminance\":0}");
    as("ZBMicro", "SONOFF");
    EXPECT(0xFC11, "1C 8612 03 0A 1200 29 1400", "{\"RFTurboValue\":20}");
    zb_attr_ref_t a;
    CHECK(zb_attr_find(&from, "RFTurboValue", &a) && a.cluster == 0xFC11 && a.attr == 0x12 && a.type == 0x29 &&
          a.manuf == 0x1286);
    // A leak has its name from the zone's kind; the driver adds nothing to that.
    for (int i = 0; i < 2; i++) {
        from.own = i ? own : NULL;
        as("TS0207", "_TZ3000_k4ej3ww2");
        from.zone_type = 0x2A;
        EXPECT(0x0500, "19 01 00 0100 00 00 0000", "{\"0500?00\":\"010000000000\",\"ZoneStatusChange\":1,\"Water\":1}");
        from.zone_type = 0xFFFF;
        EXPECT(0x0500, "19 01 00 0100 00 00 0000", "{\"0500?00\":\"010000000000\",\"ZoneStatusChange\":1}");
    }

    // The same as a file, with comments and other line ends, says nothing new.
    zb_driver_t *same = parsed("s.zb", "#Z2Tv1\r\n# humidity\r\n:TS0201,_TZ3000_ywagc4rj\r\n0405/0000=0405/0000,mul:10 # ten\r\n");
    zb_driver_t *more = parsed("m.zb", "#Z2Tv1\n:ZBMicro,SONOFF\nFC11/0012%29,RFTurboValue,manuf:1286\nFC11/0013,More\n");
    CHECK(zb_driver_covered(same, own) && !zb_driver_covered(more, own) && !zb_driver_covered(same, NULL));
    CHECK(zb_driver_meets(same, own) && zb_driver_meets(more, own) && !zb_driver_meets(more, NULL));
    zb_driver_t *far = parsed("f.zb", "#Z2Tv1\n:TS0201,_TZ3000_another1\n0405/0000=0405/0000,mul:10\n");
    CHECK(!zb_driver_meets(far, own) && !zb_driver_covered(far, own));
    zb_driver_free(far);
    zb_driver_free(same);
    zb_driver_free(more);
    // An uploaded one is asked first, attribute by attribute: one for every
    // device doesn't put out what ours says about the rest.
    zb_driver_t *list = NULL;
    zb_driver_add(&list, parsed("old.zb", "#Z2Tv1\n:TS0601,_TZE200_68nvbio9\nEF00/020D,BlindsStop\nEF00/0202,Lift\n"));
    zb_driver_add(&list, parsed("all.zb", "#Z2Tv1\n:   # apply to all devices\n0405/0000=0405/0000,div:2\nEF00/0203=0402/0000,mul:10\n"));
    from.drivers = list;
    as("TS0601", "_TZE200_68nvbio9");
    EXPECT(0xEF00, "09 01 02 0001 02 02 0004 00000032 03 02 0004 00000014 0D 02 0004 00000050",
           "{\"Lift\":50,\"CurrentPositionLiftPercentage\":50,\"Temperature\":2,\"BlindsStop\":80,\"BatteryPercentage\":80}");
    EXPECT(0xEF00, "09 01 02 0001 01 04 0001 02", "{\"BlindsMoving\":2}");
    as("TS0201", "_TZ3000_ywagc4rj");
    EXPECT(0x0405, "18 03 0A 0000 21 DE17", "{\"Humidity\":30.55}");
    from.drivers = from.own = NULL;
    zb_driver_remove(&list, "old.zb");
    zb_driver_remove(&list, "all.zb");
    zb_driver_free(own);
}

static const char DRIVER[] = "#Z2Tv1\r\n"
                             "# a comment with, commas: and more\r\n"
                             ":TS0601,_TZE200_abcdefgh\n"
                             ":TS0601,_TZE204_abcdefgh   # same rules\n"
                             "EF00/0202 , BlindsLift\t# moving\n"
                             "EF00/FF03,Position\n"
                             "FC11/0012%int16,TurboValue,manuf:1286\n"
                             "\n"
                             ":TS02*,\n"
                             "0405/0000=0405/0000,mul:10\n"
                             "0402/0000=0402/0000,add:-50\n"
                             "0400/0000=FFFF/FFFF";

static void drivers(void)
{
    int line;
    const char *why;
    zb_driver_t *d = zb_driver_parse("blind.zb", DRIVER, sizeof(DRIVER) - 1, &line, &why);
    CHECK(d);
    if (!d) {
        printf("line %d: %s\n", line, why);
        return;
    }
    CHECK(zb_driver_rules(d) == 6);
    zb_driver_t *list = NULL;
    zb_driver_add(&list, d);
    from.drivers = list;
    as("TS0601", "_TZE204_abcdefgh");
    EXPECT(0xEF00, "09 01 02 0001 02 02 0004 00000032 03 02 0004 00000014", "{\"BlindsLift\":50,\"Position\":20}");
    as("TS0601", "_TZE200_zzzzzzzz");
    EXPECT(0xEF00, "09 01 02 0001 02 02 0004 00000032", "{\"EF00/0202\":50}");
    as("TS0201", "_TZ3000_abcdefgh");
    EXPECT(0x0405, "18 03 0A 0000 21 6302", "{\"Humidity\":61.1}");
    EXPECT(0x0402, "18 03 0A 0000 29 5708", "{\"Temperature\":20.85}");
    EXPECT(0x0400, "18 03 0A 0000 21 5708", "none");
    as(NULL, NULL);
    EXPECT(0x0405, "18 03 0A 0000 21 6302", "{\"Humidity\":6.11}");

    as("TS0601", "_TZE200_abcdefgh");
    zb_attr_ref_t a;
    CHECK(zb_attr_find(&from, "TurboValue", &a) && a.cluster == 0xFC11 && a.attr == 0x12 && a.type == 0x29 &&
          a.manuf == 0x1286);
    CHECK(zb_attr_find(&from, "dimmer", &a) && a.cluster == 8 && a.attr == 0 && a.type == 0x20);
    CHECK(zb_attr_find(&from, "Temperature", &a) && a.scale == 0.01);
    CHECK(zb_attr_find(&from, "0006/4003", &a) && a.type == 0x30);
    CHECK(zb_attr_find(&from, "0006/7777%21", &a) && a.type == 0x21);
    CHECK(!zb_attr_find(&from, "Nonsense", &a));

    // The same name again replaces it.
    static const char V2[] = "#Z2Tv1\n:TS0601\nEF00/0202,Lift\n";
    zb_driver_add(&list, zb_driver_parse("blind.zb", V2, sizeof(V2) - 1, &line, &why));
    from.drivers = list;
    CHECK(list && !zb_driver_next(list));
    EXPECT(0xEF00, "09 01 02 0001 02 02 0004 00000032", "{\"Lift\":50}");
    CHECK(zb_driver_remove(&list, "blind.zb") && !list);
    CHECK(!zb_driver_remove(&list, "blind.zb"));
    from.drivers = NULL;

    static const struct {
        const char *text, *why;
        int line;
    } BAD[] = {
        {"", "header", 1},
        {"Z2Tv1\n:A,B\n0001/0002,X\n", "header", 1},
        {"#Z2Tv1\n", "empty", 1},
        {"#Z2Tv1\n0001/0002,X\n", "no_model", 2},
        {"#Z2Tv1\n:A,B\n0001-0002,X\n", "attribute", 3},
        {"#Z2Tv1\n:A,B\n0001/0002\n", "name", 3},
        {"#Z2Tv1\n:A,B\n0001/0002%float,X\n", "type", 3},
        {"#Z2Tv1\n:A,B\n0001/0002%021,X\n", "type", 3},
        {"#Z2Tv1\n:A,B\n\n0001/0002,X,times:3\n", "modifier", 4},
        {"#Z2Tv1\n:A,B\n0001/0002,X,div:0\n", "modifier", 3},
        {"#Z2Tv1\n:A,B\n0001/0002=0001,mul:2\n", "attribute", 3},
        {"#Z2Tv1\n:A,B\n0001/0002,XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX"
         "XXXXXXXXXX\n", "long_line", 3},
    };
    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++) {
        d = zb_driver_parse("x.zb", BAD[i].text, strlen(BAD[i].text), &line, &why);
        CHECK(!d);
        CHECK_STR(why, BAD[i].why);
        CHECK(line == BAD[i].line);
        zb_driver_free(d);
    }

    // One with anything in it, and what such a file makes of what a device says.
    static const char ODD[] = ":,=/%#*\n\r\t -+.0129AFaf_xX\"\0\xC3";
    zb_driver_t *own = zb_driver_own();
    srand(5);
    int taken = 0;
    for (int i = 0; i < 40000; i++) {
        size_t n = sizeof(DRIVER) - 1;
        char *t = malloc(n + 8);
        memcpy(t, DRIVER, n);
        for (int k = rand() % 5; k >= 0; k--) {
            const size_t at = 6 + (size_t)rand() % (n - 6);
            if (rand() % 3) {
                t[at] = ODD[(size_t)rand() % (sizeof(ODD) - 1)];
            } else if (rand() % 2 && n < sizeof(DRIVER) + 6) {
                memmove(t + at + 1, t + at, n++ - at);
            } else {
                memmove(t + at, t + at + 1, --n - at);
            }
        }
        if (rand() % 4 == 0) {
            n = (size_t)rand() % n;
        }
        char *exact = malloc(n ? n : 1);
        memcpy(exact, t, n);
        d = zb_driver_parse("odd.zb", exact, n, &line, &why);
        free(exact);
        free(t);
        CHECK(d || (why && line > 0));
        if (d) {
            taken++;
            zb_driver_covered(d, own);
            zb_driver_meets(d, own);
            const char *model, *manuf;
            for (int k = 0; zb_driver_model(d, k, &model, &manuf); k++) {
                zb_driver_model_is(d, k, "TS0601", "_TZE200_abcdefgh");
            }
            from.drivers = d;
            as("TS0601", rand() % 2 ? "_TZE200_abcdefgh" : "_TZE204_abcdefgh");
            zb_attr_ref_t ref;
            zb_attr_find(&from, "TurboValue", &ref);
            cJSON_Delete(decode(0xEF00, "09 01 02 0001 02 02 0004 00000032 03 02 0004 00000014"));
            cJSON_Delete(decode(0x0405, "18 03 0A 0000 21 6302"));
            cJSON_Delete(decode(0x0402, "18 03 0A 0000 29 0080"));
            as(NULL, NULL);
            from.drivers = NULL;
        }
        zb_driver_free(d);
    }
    CHECK(taken > 1000);
    zb_driver_free(own);
}

static void check_text(int line, const zb_report_t *r, uint16_t node, const char *name, int battery, const char *want)
{
    char *s = zb_report_text(r, node, name, battery);
    check_str(__FILE__, line, s, want);
    free(s);
}

static void messages(void)
{
    as("TS0201", "_TZ3000_abcdefgh");
    zb_report_t r = {0};
    cJSON *a = decode(0x0402, "18 03 0A 0000 29 5708");
    CHECK(!zb_report_conflicts(&r, a, 1, 0));
    zb_report_add(&r, a, 1, 0, 87, 1000);
    CHECK(r.due_ms == 1350);
    cJSON *b = decode(0x0405, "18 04 0A 0000 21 DE17");
    CHECK(!zb_report_conflicts(&r, b, 1, 0));
    CHECK(zb_report_conflicts(&r, b, 2, 0)); // another endpoint
    zb_report_add(&r, b, 1, 0, 90, 1100);
    CHECK(r.due_ms == 1450);
    a = decode(0x0402, "18 05 0A 0000 29 5708");
    CHECK(!zb_report_conflicts(&r, a, 1, 0)); // the same value again
    zb_report_add(&r, a, 1, 0, 90, 1100);
    a = decode(0x0402, "18 05 0A 0000 29 5808");
    CHECK(zb_report_conflicts(&r, a, 1, 0)); // a new one
    cJSON_Delete(a);
    check_text(__LINE__, &r, 0x1A2B, "Attic sensor", 50,
               "{\"ZbReceived\":{\"Attic sensor\":{\"Device\":\"0x1A2B\",\"Name\":\"Attic sensor\",\"Temperature\":21.35,"
               "\"Humidity\":61.1,\"BatteryPercentage\":50,\"Endpoint\":1,\"LinkQuality\":90}}}");
    check_text(__LINE__, &r, 0x1A2B, NULL, -1,
               "{\"ZbReceived\":{\"0x1A2B\":{\"Device\":\"0x1A2B\",\"Temperature\":21.35,\"Humidity\":61.1,"
               "\"Endpoint\":1,\"LinkQuality\":90}}}");
    zb_report_clear(&r);
    CHECK(!r.values);
    zb_report_add(&r, decode(0x0006, "01 01 02"), 3, 100, 60, 0);
    check_text(__LINE__, &r, 0x00FF, "\xe6\xb8\xac\xe8\xa9\xa6 \"A\"", -1,
               "{\"ZbReceived\":{\"\xe6\xb8\xac\xe8\xa9\xa6 \\\"A\\\"\":{\"Device\":\"0x00FF\",\"Name\":\"\xe6\xb8\xac\xe8\xa9\xa6 "
               "\\\"A\\\"\",\"0006!02\":\"\",\"Power\":2,\"Endpoint\":3,\"Group\":100,\"LinkQuality\":60}}}");
    zb_report_clear(&r);

    char t[32];
    zb_topic_level(t, sizeof(t), "Attic + #1", 0x1A2B);
    CHECK_STR(t, "Attic____1");
    zb_topic_level(t, sizeof(t), "", 0x1A2B);
    CHECK_STR(t, "1A2B");
    cJSON *v = cJSON_Parse("{\"a\":21.35,\"b\":\"hold\",\"c\":true}");
    static const char *const WANT[] = {"21.35", "hold", "true"};
    int i = 0;
    for (cJSON *m = v->child; m; m = m->next) {
        char *s = zb_value_text(m);
        CHECK_STR(s, WANT[i++]);
        free(s);
    }
    cJSON_Delete(v);
}

// Eight keys that speak from one endpoint, as such a remote sent them.
static void one_endpoint(void)
{
    as("TS1002", "_TZ3000_jhqcsfp3");
    EXPECT(0x0006, "01 09 FD 00 00 01", "{\"0006!FD\":\"000001\",\"LidlPower\":0}");
    CHECK(got.command && !got.keys);
    for (int key = 2; key <= 8; key++) {
        char hex[40], want[64];
        snprintf(hex, sizeof(hex), "01 09 FD 00 00 %02X", key);
        snprintf(want, sizeof(want), "{\"0006!FD\":\"0000%02X\",\"LidlPower\":0}", key);
        from.key = 0;
        EXPECT(0x0006, hex, "none");
        CHECK(got.keys == 1 << key);
        from.key = (uint8_t)key;
        EXPECT(0x0006, hex, want);
        CHECK(got.command && !got.keys);
    }
    from.key = 0;
    // A key it doesn't have is told as it came, and is no press of another one.
    EXPECT(0x0006, "01 09 FD 00 00 00", "{\"0006!FD\":\"000000\"}");
    CHECK(!got.keys);
    EXPECT(0x0006, "01 09 FD 00 00 09", "{\"0006!FD\":\"000009\"}");
    CHECK(!got.keys);
    EXPECT(0x0006, "01 09 FD 00 00 FF", "{\"0006!FD\":\"0000FF\"}");
    CHECK(!got.keys);
    // Anything else of it is as from every other device.
    EXPECT(0x0006, "01 09 FD 01", "{\"0006!FD\":\"01\",\"LidlPower\":1}");
    EXPECT(0x0006, "01 09 FD 00 03", "{\"0006!FD\":\"0003\",\"LidlPower\":0}");
    EXPECT(0x0006, "01 09 FD 00 00 03 04", "{\"0006!FD\":\"00000304\",\"LidlPower\":0}");
    EXPECT(0x0006, "01 09 01", "{\"0006!01\":\"\",\"Power\":1}");
    // And others with such a message are as they were.
    static const char *const OTHER[][2] = {{"TS1002", "_TZ3000_madeup00"}, {"TS004F", "_TZ3000_jhqcsfp3"}, {"TS0044", "_TZ3000_madeup00"}};
    for (int i = 0; i < 3; i++) {
        as(OTHER[i][0], OTHER[i][1]);
        EXPECT(0x0006, "01 09 FD 00 00 03", "{\"0006!FD\":\"000003\",\"LidlPower\":0}");
        CHECK(!got.keys && !zb_attr_keys(OTHER[i][0], OTHER[i][1]));
    }
    CHECK(!zb_attr_keys(NULL, "_TZ3000_jhqcsfp3") && !zb_attr_keys("TS1002", NULL) && zb_attr_keys("TS1002", "_TZ3000_jhqcsfp3") == 8);
}

// Whatever arrives must not be read past its end.
static void noise(void)
{
    static const uint16_t CLUSTERS[] = {0x0000, 0x0001, 0x0004, 0x0005, 0x0006, 0x0012, 0x0101, 0x0300, 0x0500, 0xEF00};
    static const char *const MODELS[] = {NULL, "lumi.weather", "lumi.sensor_magnet", "lumi.remote", "lumi.sensor_cube"};
    srand(1);
    for (int i = 0; i < 200000; i++) {
        size_t n = (size_t)(rand() % 40);
        uint8_t *p = malloc(n ? n : 1);
        for (size_t k = 0; k < n; k++) {
            p[k] = (uint8_t)(rand() % 4 ? rand() : rand() % 0x50);
        }
        if (n > 5 && rand() % 2) {
            p[0] = (uint8_t)(0x18 | (rand() & 1));
            p[2] = (uint8_t)(rand() % 3 ? 0x0A : 1);
        }
        if (rand() % 3) {
            as(MODELS[rand() % 5], "LUMI");
        } else {
            as("TS0601", rand() % 2 ? "_TZE200_fjjbhx9d" : "_TZE200_nslr42tt");
            from.key = (uint8_t)(rand() % 3);
        }
        if (i % 16 == 0) {
            as("TS1002", "_TZ3000_jhqcsfp3");
            from.key = (uint8_t)(rand() % 10);
            if (n > 2 && rand() % 2) {
                p[0] = 0x01;
                p[2] = 0xFD;
            }
        }
        from.zone_type = 0x15;
        zb_rd_t r = zb_rd(p, n);
        zcl_hdr_t h;
        if (zcl_header(&r, &h)) {
            cJSON_Delete(zb_attr_decode(&from, CLUSTERS[rand() % 10], &h, &r, &got, &merge));
        }
        free(p);
    }
    checks++;
}

int main(void)
{
    from.zone_type = 0xFFFF;
    attributes();
    commands();
    quirks();
    drivers();
    points();
    packed();
    builtin();
    messages();
    one_endpoint();
    noise();
    return report("test_zb_attr");
}
