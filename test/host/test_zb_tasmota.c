// SPDX-License-Identifier: GPL-3.0-or-later
//
// What a Tasmota bridge tells about its network and devices. The texts have
// the shape of Tasmota 13.0's and 16.1's; what is in them is made up.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "odd.h"
#include "zb_dev.h"
#include "zb_tasmota.h"

static cJSON *parse(const char *t)
{
    cJSON *o = cJSON_Parse(t);
    CHECK(o != NULL);
    return o;
}

static void network(void)
{
    zb_network_t n;
    cJSON *o = parse("{\"Channel\":20,\"PanID\":\"0x5A12\",\"ExtPanID\":\"0x1122334455667788\",\"KeyL\":\"0x0706050403020100\","
                     "\"KeyH\":\"0x0F0E0D0C0B0A0908\",\"TxRadio\":20}");
    CHECK(zb_tas_network(o, &n));
    CHECK(n.channel == 20 && n.pan == 0x5A12);
    CHECK(!memcmp(n.ext_pan, "\x88\x77\x66\x55\x44\x33\x22\x11", 8));
    for (int i = 0; i < ZB_KEY_LEN; i++) {
        CHECK(n.key[i] == i);
    }
    static const char *const BAD[] = {"KeyL", "KeyH", "PanID", "ExtPanID", "Channel"};
    for (int i = 0; i < 5; i++) {
        cJSON *c = cJSON_Duplicate(o, true);
        cJSON_DeleteItemFromObject(c, BAD[i]);
        CHECK(!zb_tas_network(c, &n));
        cJSON_AddStringToObject(c, BAD[i], "0x12");
        CHECK(!zb_tas_network(c, &n));
        cJSON_Delete(c);
    }
    cJSON_Delete(o);
    CHECK(!zb_tas_network(NULL, &n));

    uint8_t ieee[8];
    o = parse("{\"Device\":\"0x0000\",\"IEEEAddr\":\"0x00124B0001020304\",\"TotalDevices\":19}");
    CHECK(zb_tas_address(o, ieee) && !memcmp(ieee, "\x04\x03\x02\x01\x00\x4B\x12\x00", 8));
    cJSON_Delete(o);
    // Before its radio has started.
    o = parse("{\"Device\":\"0x0000\",\"IEEEAddr\":\"0x0000000000000000\",\"TotalDevices\":19}");
    CHECK(!zb_tas_address(o, ieee));
    cJSON_Delete(o);
}

static void devices(void)
{
    cJSON *o = parse("{\"Device\":\"0x5A01\",\"Name\":\"Old hall\",\"Names\":{\"1\":\"舊燈\",\"3\":\"Fan\"},"
                     "\"IEEEAddr\":\"0xFADEC000A55A1A01\",\"ModelId\":\"TS0003\",\"Manufacturer\":\"_TZ3000_madeup03\","
                     "\"Endpoints\":[1,2,3,242],\"Config\":[\"O01\",\"O02\"],\"Power\":1,\"Reachable\":true,"
                     "\"LastSeen\":103,\"LastSeenEpoch\":1790000000,\"LinkQuality\":61}");
    cJSON *j = zb_tas_device(o);
    zb_dev_t *d = j ? zb_dev_from_json(j) : NULL;
    CHECK(d != NULL);
    if (d) {
        CHECK(d->node == 0x5A01 && !d->ready && !d->sleepy && d->n_ep == 3 && d->lqi == 61 && d->seen == 1790000000);
        CHECK(!strcmp(d->name, "Old hall") && !strcmp(d->model, "TS0003") && !strcmp(d->manuf, "_TZ3000_madeup03"));
        CHECK(!strcmp(d->ep[0].name, "舊燈") && !d->ep[1].name && !strcmp(d->ep[2].name, "Fan"));
        zb_dev_free(d);
    }
    cJSON_Delete(j);
    cJSON_Delete(o);

    o = parse("{\"Device\":\"0x5A02\",\"IEEEAddr\":\"0xFADEC000A55A2B03\",\"Endpoints\":[1],\"BatteryPercentage\":88,"
              "\"BatteryLastSeenEpoch\":1790000001,\"Name\":\"0x1234\"}");
    j = zb_tas_device(o);
    d = j ? zb_dev_from_json(j) : NULL;
    CHECK(d && d->sleepy && d->battery == 88 && d->battery_at == 1790000001 && !d->model[0] && d->zone_type == 0xFFFF);
    zb_dev_free(d);
    cJSON_Delete(j);
    cJSON_Delete(o);

    // What an alarm is about: as it had told, as Tasmota had noted, and by
    // its model for one that came without either.
    static const struct {
        const char *is;
        uint16_t zone;
    } ALARM[] = {{"\"ZoneType\":42,\"Config\":[\"A01.2\"]", 0x002A}, {"\"Config\":[\"~01.1\",\"A01.2\"]", 0x0015},
                 {"\"Config\":[\"A01.9\"]", 0x0226}, {"\"Config\":[\"A01.0\"]", 0xFFFF}, {"\"Config\":[\"A01\",\"A01.F\",7]", 0xFFFF},
                 {"\"ZoneType\":-1", 0xFFFF}, {"\"ModelId\":\"TS0203\",\"BatteryPercentage\":50", 0x0015},
                 {"\"ModelId\":\"TS0207\",\"BatteryPercentage\":50", 0x002A}, {"\"ModelId\":\"TS0207\"", 0xFFFF}};
    for (size_t i = 0; i < sizeof(ALARM) / sizeof(ALARM[0]); i++) {
        char t[160];
        snprintf(t, sizeof(t), "{\"Device\":\"0x5A04\",\"IEEEAddr\":\"0xFADEC000A55A2B05\",\"Endpoints\":[1],%s}", ALARM[i].is);
        o = parse(t);
        j = zb_tas_device(o);
        d = j ? zb_dev_from_json(j) : NULL;
        CHECK(d && d->zone_type == ALARM[i].zone);
        zb_dev_free(d);
        cJSON_Delete(j);
        cJSON_Delete(o);
    }

    o = parse("{\"Device\":\"0x5A03\",\"IEEEAddr\":\"0x0000000000000000\"}");
    CHECK(!zb_tas_device(o));
    cJSON_Delete(o);
    CHECK(!zb_tas_device(NULL));
}

// A file from somewhere, or one that broke: what is kept of a device, and what
// another bridge says of one.
static void anything(void)
{
    static const char *const FROM[] = {
        "{\"Device\":\"0x5A01\",\"Name\":\"Old hall\",\"Names\":{\"1\":\"Lamp\",\"3\":\"Fan\"},\"IEEEAddr\":\"0xFADEC000A55A1A01\","
        "\"ModelId\":\"TS0003\",\"Manufacturer\":\"_TZ3000_madeup03\",\"Endpoints\":[1,2,3,242],\"Config\":[\"O01\",\"O02\"],"
        "\"Power\":1,\"Reachable\":true,\"LastSeen\":103,\"LastSeenEpoch\":1790000000,\"LinkQuality\":61,\"BatteryPercentage\":88}",
        "{\"ieee\":\"FADEC000A55A1A01\",\"node\":23041,\"name\":\"Hall\",\"model\":\"TS0601\",\"manuf\":\"_TZE200_madeup03\","
        "\"type\":\"router\",\"ready\":true,\"sleepy\":false,\"battery\":50,\"battery_at\":1790000000,\"seen\":1790000000,"
        "\"lqi\":61,\"code\":4417,\"zone\":13,\"ac\":[1,2,3,4,5,6],\"eps\":[{\"id\":1,\"name\":\"Lamp\",\"profile\":260,\"device\":256,"
        "\"in\":[0,3,4,6],\"out\":[10,25],\"values\":{\"Power\":1,\"Dimmer\":3}},{\"id\":2,\"in\":[6]}],\"mqtt\":{\"Power\":{\"as\":\"x\"}},"
        "\"lamp\":{\"kind\":1},\"lan\":\"10.0.0.9\",\"ble\":\"x\"}"};
    srand(3);
    int read = 0;
    for (int i = 0; i < 60000; i++) {
        cJSON *o = cJSON_Parse(FROM[i % 2]), *j;
        CHECK(o != NULL);
        if (i > 1) {
            spoil(o, 2 + rand() % 30);
        }
        j = i % 2 ? cJSON_Duplicate(o, true) : zb_tas_device(o);
        zb_dev_t *d = j ? zb_dev_from_json(j) : NULL;
        CHECK(d || i > 1);
        if (d) {
            read++;
            cJSON *again = zb_dev_json(d, true);
            zb_dev_t *e = again ? zb_dev_from_json(again) : NULL;
            CHECK(e && !memcmp(e->ieee, d->ieee, 8) && e->n_ep == d->n_ep);
            zb_dev_free(e);
            cJSON_Delete(again);
            zb_dev_free(d);
        }
        cJSON_Delete(j);
        cJSON_Delete(o);
    }
    CHECK(read > 10000);
}

static void radio(void)
{
    char q[ZB_TAS_REQ];
    zb_tas_ask_nv(q, ZB_TAS_SEED);
    CHECK(!strcmp(q, "211C01010000"));
    zb_tas_ask_entry(q, ZB_TAS_LINKS, 0x0102, ZB_TAS_LINK_LEN);
    CHECK(!strcmp(q, "21330104000201000014"));

    uint32_t next = 0;
    uint8_t b[32];
    static const char LOG[] = "168}11}1\n"
                              "15:57:21.050 HTP: Command\n"
                              "15:57:21.063 ZIG: ZbZNPSent 211C01010000\n"
                              "15:57:21.065 RSL: RESULT = {\"ZbZNPSend\":\"Done\"}\n"
                              "15:57:21.070 ZIG: {\"ZbZNPReceived\":\"4481000006000000010100\"}\n"
                              "15:57:21.085 ZIG: {\"ZbZNPReceived\":\"611C0004DEADBEEF\"}}1";
    CHECK(zb_tas_log_next(LOG, &next) && next == 168);
    CHECK(zb_tas_reply(LOG, false, b, sizeof(b)) == 4 && !memcmp(b, "\xDE\xAD\xBE\xEF", 4));
    CHECK(zb_tas_reply(LOG, true, b, sizeof(b)) == -1);         // only the other kind
    CHECK(zb_tas_reply(LOG, false, b, 3) == -1);                // more than was asked for
    CHECK(zb_tas_reply("1}11}1", false, b, sizeof(b)) == -1);
    CHECK(zb_tas_reply("{\"ZbZNPReceived\":\"61330A00\"}", true, b, sizeof(b)) == 0);   // past the table's end
    CHECK(zb_tas_reply("{\"ZbZNPReceived\":\"61330004DEADBE\"}", true, b, sizeof(b)) == -1);
    CHECK(zb_tas_reply("{\"ZbZNPReceived\":\"61330004DEADBEEF", true, b, sizeof(b)) == -1); // cut off
    CHECK(!zb_tas_log_next("<!DOCTYPE html>", &next) && !zb_tas_log_next("12", &next) && !zb_tas_log_next("", &next));

    uint8_t seed[16], e[ZB_TAS_LINK_LEN] = {5, 1, 0, 0, 7, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 2, 0, 3, 0};
    for (int i = 0; i < 16; i++) {
        seed[i] = (uint8_t)(0x10 * i);
    }
    zb_link_key_t k;
    CHECK(zb_tas_link(seed, e, &k) && k.tx == 0x105 && k.rx == 7 && !memcmp(k.ieee, e + 8, 8));
    CHECK(k.key[0] == (0x30 ^ 1) && k.key[12] == (0xF0 ^ 5) && k.key[13] == (0x00 ^ 6) && k.key[15] == (0x20 ^ 8));
    e[16] = 0xFF; // free, as the radio leaves one
    CHECK(!zb_tas_link(seed, e, &k));
    e[16] = 2;
    memset(e + 8, 0, 8);
    CHECK(!zb_tas_link(seed, e, &k));
    memset(e + 8, 0xFF, 8);
    CHECK(!zb_tas_link(seed, e, &k));

    uint32_t counter = 0;
    static const uint8_t SEC[12] = {0x78, 0x56, 0x34, 0x12, 1, 1, 1, 1, 1, 1, 1, 1};
    CHECK(zb_tas_counter(SEC, SEC + 4, &counter) && counter == 0x12345678);
    CHECK(!zb_tas_counter(SEC, seed, &counter));

    uint8_t nib[116] = {0};
    zb_network_t n = {.pan = 0x5A12, .channel = 11};
    memset(n.ext_pan, 9, 8);
    nib[36] = 0x12;
    nib[37] = 0x5A;
    memset(nib + 57, 9, 8);
    nib[24] = 20;
    nib[114] = 3;
    CHECK(zb_tas_nib(nib, 116, &n) && n.channel == 20 && n.update_id == 3);
    CHECK(!zb_tas_nib(nib, 110, &n));
    nib[36] = 0x13;
    CHECK(!zb_tas_nib(nib, 116, &n));
}

int main(void)
{
    network();
    devices();
    anything();
    radio();
    return report("test_zb_tasmota");
}
