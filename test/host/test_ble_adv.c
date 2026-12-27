// SPDX-License-Identifier: GPL-3.0-or-later

#include "ble_adv.h"
#include "check.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t MAC[6] = {0xA4, 0xC1, 0x38, 0x00, 0x5A, 0x01};
static const uint8_t *from = MAC;
static ble_adv_t a;

// hex: service data with its UUID as on the air
static bool say(const char *hex)
{
    uint8_t d[64] = {0x02, 0x01, 0x06};
    const int n = (int)strlen(hex) / 2;
    d[3] = (uint8_t)(n + 1);
    d[4] = 0x16;
    for (int i = 0; i < n; i++) {
        unsigned x;
        sscanf(hex + 2 * i, "%2x", &x);
        d[5 + i] = (uint8_t)x;
    }
    // On the heap in its exact size, so that reading past the end is noticed.
    uint8_t *h = malloc((size_t)n + 5);
    memcpy(h, d, (size_t)n + 5);
    const bool ok = ble_adv_parse(&a, from, -60, h, (size_t)n + 5);
    free(h);
    return ok;
}

static bool is(const char *name, double want)
{
    const ble_value_t *v = ble_adv_value(&a, name);
    return v && fabs(v->value - want) < 1e-9;
}

static void test_bthome(void)
{
    // The example of bthome.io.
    CHECK(say("D2FC4002C40903BF13") && a.n_v == 2 && is("Temperature", 25) && is("Humidity", 50.55));
    CHECK(a.packet == -1 && !a.encrypted && a.rssi == -60 && !memcmp(a.mac, MAC, 6));
    CHECK_STR(a.model, "BTHome");
    CHECK(say("D2FC4000090157023CF6") && a.packet == 9 && is("BatteryPercentage", 87) && is("Temperature", -25));
    CHECK(say("D2FC4004138A01051387010C020C") && is("Pressure", 1008.83) && is("Lux", 1001.15) && is("BatteryVoltage", 3.074));
    CHECK(say("D2FC4011012D00") && a.n_v == 1 && is("Contact", 1)); // the first counts
    CHECK(say("D2FC4021012001") && is("Occupancy", 1) && is("Water", 1));
    CHECK(say("D2FC40142A0D56E803") && is("SoilMoisture", 33.7) && is("SoilConductivity", 1000));
    CHECK(say("D2FC4045110157EA") && a.n_v == 1 && is("Temperature", 27.3));
    CHECK(say("D2FC4058EC") && is("Temperature", -7));
    CHECK(say("D2FC405C02FBFFFF") && is("ActivePower", -12.78));
    // Two buttons, the second pressed twice; then a knob.
    CHECK(say("D2FC4400013A003A02") && a.n_e == 1 && a.buttons == 2 && a.e[0].button == 2 && !strcmp(a.e[0].press, "double"));
    CHECK(say("D2FC443A00") && a.n_e == 0 && a.buttons == 1); // a remote that rests is still one
    CHECK(say("D2FC443C0203") && a.n_e == 1 && !strcmp(a.e[0].press, "turn_up") && a.e[0].steps == 3);
    // Text is skipped, and what can't be known ends it.
    CHECK(say("D2FC4053034142432E32") && is("Humidity", 50));
    CHECK(say("D2FC402E32EE010203") && a.n_v == 1);
    CHECK(say("D2FC402E3202C4") && a.n_v == 1);
    CHECK(!say("D2FC4053FF"));
    CHECK(!say("D2FC40"));
    CHECK(!say("D2FC2002C409")); // version 1
    CHECK(say("D2FC41A47266C95F730011223378237214") && a.encrypted && a.n_v == 0);
}

static void test_atc(void)
{
    CHECK(say("1A18A4C138005A0100E7373C0B7205") && is("Temperature", 23.1) && is("Humidity", 55) && is("BatteryPercentage", 60));
    CHECK(is("BatteryVoltage", 2.93) && a.packet == 5);
    CHECK(say("1A18015A0038C1A4F6FF8C15720B3C0705") && is("Temperature", -0.1) && is("Humidity", 55.16) && a.packet == 7);
    CHECK(!say("1A18A4C138005A0200E7373C0B7205")); // another's address
    CHECK(say("1A180102030405060708090A0B") && a.encrypted);
    CHECK(!say("1A180102"));
}

static void test_xiaomi(void)
{
    CHECK(say("95FE5020AA0131015A0038C1A40D1004F7009F01") && is("Temperature", 24.7) && is("Humidity", 41.5) && a.packet == 0x31);
    CHECK_STR(a.model, "LYWSDCGQ");
    // The plant sensor, which also lists what it can do.
    CHECK(say("95FE7120980052015A0038C1A40D0810011E") && is("SoilMoisture", 30));
    CHECK_STR(a.model, "HHCCJCY01");
    CHECK(say("95FE4020AA0101041002F6FF") && is("Temperature", -1));
    CHECK(say("95FE4020530102011003000001") && a.n_e == 1 && a.e[0].button == 1 && !strcmp(a.e[0].press, "double"));
    CHECK(say("95FE40208B090319100101") && is("Contact", 0) && !strcmp(a.model, "MCCGQ02HL"));
    CHECK(say("95FE58585B0510015A0038C1A41122334455667788") && a.encrypted);
    CHECK(!say("95FE30585B0510015A0038C1A408")); // only its presence
    CHECK(!say("95FE4020AA0101041009F6FF"));        // longer than it is
    CHECK(!say("95FE4020"));
}

static void test_others(void)
{
    CHECK(!say("0F180102"));
    CHECK(!ble_adv_parse(&a, MAC, -60, NULL, 0));
    static const uint8_t named[] = {0x05, 0x09, 'D', 'e', 's', 'k', 0x06, 0x16, 0xD2, 0xFC, 0x40, 0x2E, 0x32};
    CHECK(ble_adv_parse(&a, MAC, -60, named, sizeof(named)) && is("Humidity", 50));
    CHECK_STR(a.name, "Desk");
    // Anything at all may be on the air.
    srand(1);
    int ok = 0;
    for (int i = 0; i < 300000; i++) {
        uint8_t *d = malloc(31);
        const size_t n = (size_t)(rand() % 32);
        for (size_t k = 0; k < n; k++) {
            d[k] = (uint8_t)rand();
        }
        if (n > 8) { // mostly in the right frame
            static const uint16_t U[] = {0x181A, 0xFE95, 0xFCD2, 0x181B, 0x181D, 0xFDCD, 0xFD50};
            const uint16_t u = U[rand() % 7];
            d[0] = (uint8_t)(n - 1);
            d[1] = 0x16;
            d[2] = (uint8_t)u;
            d[3] = (uint8_t)(u >> 8);
            if (u == 0xFCD2) {
                d[4] = 0x40;
            }
        }
        uint8_t *e = realloc(d, n ? n : 1);
        ok += ble_adv_parse(&a, MAC, 0, e, n);
        CHECK(a.n_v <= BLE_VALUES && a.n_e <= BLE_EVENTS && strlen(a.name) < sizeof(a.name));
        free(e);
    }
    CHECK(ok > 1000);
}

// Whoever it is that says nothing we read.
static void test_who(void)
{
    ble_who_t w;
    static const uint8_t phone[] = {0x02, 0x01, 0x1A, 0x05, 0xFF, 0x4C, 0x00, 0x10, 0x05};
    ble_adv_who(&w, phone, sizeof(phone));
    CHECK(w.company == 0x004C && !w.service && !w.product && !w.name[0]);
    // A service it lists gives way to one it has data for, in either order.
    static const uint8_t scale[] = {0x05, 0x03, 0x0A, 0x18, 0x1D, 0x18, 0x05, 0x16, 0x1B, 0x18, 0x01, 0x02, 0x04, 0x08, 'M', 'i', '2'};
    ble_adv_who(&w, scale, sizeof(scale));
    CHECK(w.service == 0x181B && !w.company);
    CHECK_STR(w.name, "Mi2");
    ble_adv_who(&w, scale, 6);
    CHECK(w.service == 0x180A);
    // A thermometer of Xiaomi's that only says it is there.
    static const uint8_t there[] = {0x0F, 0x16, 0x95, 0xFE, 0x30, 0x58, 0x5B, 0x05, 0x01, 1, 2, 3, 0x38, 0xC1, 0xA4, 0x08};
    ble_adv_t a;
    CHECK(!ble_adv_parse(&a, MAC, -60, there, sizeof(there)));
    ble_adv_who(&w, there, sizeof(there));
    CHECK(w.service == 0xFE95 && w.product == 0x055B);
    CHECK_STR(ble_adv_xiaomi(w.product), "LYWSD03MMC");
    CHECK(!ble_adv_xiaomi(0x1234) && !ble_adv_xiaomi(0));
    static const uint8_t longer[] = {0x1E, 0x09, 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm', 'n', 'o',
                                     'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z', '0', '1', '2'};
    ble_adv_who(&w, longer, sizeof(longer));
    CHECK_STR(w.name, "abcdefghijklmnopqrstuvw");
    ble_adv_who(&w, NULL, 0);
    CHECK(!w.company && !w.service && !w.name[0]);
    for (int i = 0; i < 100000; i++) {
        const size_t n = (size_t)(rand() % 32);
        uint8_t *d = malloc(n ? n : 1);
        for (size_t k = 0; k < n; k++) {
            d[k] = (uint8_t)(rand() % 3 ? rand() : rand() % 10);
        }
        ble_adv_who(&w, d, n);
        CHECK(strlen(w.name) < sizeof(w.name));
        free(d);
    }
}

// What real sensors sent, from the tests of other projects
// (THIRD_PARTY_NOTICES.md).
static void test_real(void)
{
    CHECK(say("95FE5020AA01A3BF2E3B342D580D1004B40095020A10013B") && is("Temperature", 18) && is("Humidity", 66.1) && is("BatteryPercentage", 59));
    CHECK_STR(a.model, "LYWSDCGQ");
    CHECK(say("95FE50305B05034C94B438C1A40D10041001EA01") && is("Temperature", 27.2) && is("Humidity", 49));
    CHECK_STR(a.model, "LYWSD03MMC");
    CHECK(say("95FE7120980012F34F6B8D7CC40D041002C400") && is("Temperature", 19.6));
    CHECK_STR(a.model, "HHCCJCY01");
    CHECK(say("95FE5040D60301D6030A38C1A419100100") && is("Contact", 1));
    CHECK(say("95FE4030DD032403000101") && is("Occupancy", 1));
    CHECK(say("95FE5040830A0183000A38C1A40F0003640000") && is("Occupancy", 1) && is("Lux", 100)); // a CGPR1
    CHECK(say("95FE503053013F7450E94124F8011003000000") && a.n_e == 1 && !strcmp(a.e[0].press, "single"));
    CHECK(say("95FE4859D53B0ABC078FF2348C844138E930220000009E538599") && a.encrypted && !a.n_v);
    CHECK(say("D2FC40002E01641E012E34451601") && is("BatteryPercentage", 100) && is("Temperature", 27.8) && is("Humidity", 52) && a.packet == 0x2E);
    CHECK(say("D2FC42B2188D38C1A404138A01") && is("Pressure", 1008.83)); // its address first
    CHECK(say("D2FC43A5808FE64854F196C06FFB4900112233F08ECBDE") && a.encrypted && !a.n_v);
    CHECK(say("D2FC4002CA0902CF0902CF0803B71803B717015D") && is("Temperature", 25.06) && is("Humidity", 63.27) && is("BatteryPercentage", 93));
    // These are only taken from the address they name.
    CHECK(!say("1A18A4C1388D18B201122F640CA025"));
    static const uint8_t THEIRS[6] = {0xA4, 0xC1, 0x38, 0x8D, 0x18, 0xB2};
    from = THEIRS;
    CHECK(say("1A18A4C1388D18B201122F640CA025") && is("Temperature", 27.4) && is("Humidity", 47) && is("BatteryPercentage", 100));
    CHECK(say("1A18B2188D38C1A4590AAD13B6091F1E05") && is("Temperature", 26.49) && is("Humidity", 50.37) && is("BatteryPercentage", 31));
    CHECK(say("1A1811D603FBFA7B6DFB1E26FD") && a.encrypted && say("1A1858E9E6556581B3F9") && a.encrypted);
    from = MAC;
    CHECK(!say("D2FC42B2188D38") && !say("D2FC42")); // cut off in its address
}

// Xiaomi's and Qingping's without a key, from the same tests, each with what
// is asked of it there.
static void test_mi(void)
{
    CHECK(say("95FE50303C0C034C94B438C1A40D10041001EA01") && is("Temperature", 27.2) && is("Humidity", 49));
    CHECK_STR(a.model, "CGC1");
    CHECK(say("95FE5059DB780DF4F80238C1A40D1004EB00E701") && is("Temperature", 23.5) && is("Humidity", 48.7));
    CHECK_STR(a.model, "ESM787");
    CHECK(!say("95FE1059DB780DF4F80238C1A4"));
    // An object that is too short is passed over, not the one after it.
    CHECK(say("95FE5059DB780DF4F80238C1A4084A030000000D1004EB00E701") && a.n_v == 2 && is("Temperature", 23.5));
    CHECK(say("95FE5040DF0201DF02008D7CC41010027D00") && is("Formaldehyde", 1.25) && !strcmp(a.model, "JQJCY01YM"));
    CHECK(say("95FE7120BC03CD3E596D8D7CC40D0410023C01") && is("Temperature", 31.6) && !strcmp(a.model, "GCLS002"));
    CHECK(say("95FE71205D01015D01008D7CC40D081001400910025702") && is("SoilMoisture", 64) && is("SoilConductivity", 599));
    CHECK_STR(a.model, "HHCCPOT002");
    CHECK(say("95FE50400A04010A04008D7CC41310015A") && is("Consumable", 90) && !strcmp(a.model, "WX08ZM"));
    CHECK(say("95FE7022DB006FC16FDDF9810009002005C60D630D51") && is("Temperature", 36.43) && is("BatteryPercentage", 81));
    CHECK(say("95FE7022DB006FC16FDDF9810009002005F07FF27F42") && !ble_adv_value(&a, "Temperature") && is("BatteryPercentage", 66));
    CHECK(say("95FE702291030FDBAB531824D0090A0002750D07") && is("Temperature", 34.45) && !strcmp(a.model, "MMC-W505"));
    // The toothbrush: it starts, it ends with a score.
    CHECK(say("95FE7130890437115B174371E6091000020003") && is("Brushing", 1) && a.n_v == 1);
    CHECK(say("95FE5020890401FFEEDDCCBBAA1000020146") && is("Brushing", 0) && is("Score", 70));
    CHECK(say("95FE5020890401FFEEDDCCBBAA10000100") && is("Brushing", 1));
    // The lock: opened with a fingerprint, whose number is told to nobody.
    CHECK(say("95FE50449E0643918AEB441FD70B000920020001807C442F61") && a.n_v == 1 && is("LockState", 2) && !strcmp(a.model, "ZNMS16LM"));
    CHECK(say("95FE50449E0643918AEB441FD70B000921020001807C442F61") && is("LockState", 1));
    CHECK(!say("95FE50449E0642918AEB441FD7060005FFFFFFFF00"));
    CHECK(say("95FE50449E0642918AEB441FD707000100") && is("Contact", 1) && say("95FE50449E0642918AEB441FD707000101") && is("Contact", 0));
    // Motion: with the light, as a yes or no or in lux; without an end; and the end.
    CHECK(say("95FE5040F6070101F60738C1A40F0003640000") && is("Occupancy", 1) && is("Light", 1) && !ble_adv_value(&a, "Lux") && !a.no_end);
    CHECK(say("95FE5040F6070101F60738C1A40F0003010000") && is("Light", 0));
    CHECK(say("95FE4030DD032403000101") && is("Occupancy", 1) && a.no_end && !strcmp(a.model, "MUE4094RT"));
    CHECK(say("95FE5040F6070101F60738C1A417100478000000") && is("Occupancy", 0) && !a.no_end);
    // Light is told in lux only by those known to count in it.
    CHECK(say("95FE4030DD03240F0003640000") && is("Occupancy", 1) && a.n_v == 1);
    CHECK(say("95FE4030BC0324071003102700") && is("Lux", 10000) && say("95FE40309800240710030A0000") && is("Lux", 10));
    CHECK(!say("95FE40305D0124071003102700"));
    CHECK(!say("95FE5040F6070101F60738C1A417100403000000")); // three seconds aren't nobody
    // Kettles; made up, since nobody has written down what one sent.
    CHECK(say("95FE40208300010510020155") && is("Active", 1) && is("Temperature", 85) && !strcmp(a.model, "YM-K1501"));
    // Buttons: how many there are goes by the model.
    CHECK(say("95FE503053013F7450E94124F8011003040002") && a.buttons == 6 && a.e[0].button == 5 && !strcmp(a.e[0].press, "hold"));
    CHECK(say("95FE504068150101681538C1A4011003000000") && a.n_e == 1 && a.buttons == 1 && !strcmp(a.e[0].press, "single"));
    CHECK(say("95FE504069150101691538C1A4011003020000") && a.n_e == 2 && a.buttons == 2 && a.e[0].button == 1 && a.e[1].button == 2);
    CHECK(say("95FE5040FD0D0101FD0D38C1A4011003060001") && a.n_e == 3 && a.e[2].button == 3 && !strcmp(a.e[0].press, "hold"));
    CHECK(say("95FE5040FD0D0101FD0D38C1A4011003050002") && a.n_e == 2 && a.e[1].button == 3 && !strcmp(a.e[0].press, "double"));
    CHECK(!say("95FE504068150101681538C1A4011003010000")); // it has no second
    CHECK(say("95FE5030E1048E54D3E63053E2011003010000") && a.n_e == 1 && a.buttons == 1 && !strcmp(a.e[0].press, "turn_down") && a.e[0].steps == 1);
    // The scales: standing still, stepped off, not yet.
    CHECK(say("1D18229E43E507040B101301") && is("Weight", 86.55) && !strcmp(a.model, "XMTZC04HM") && a.packet == -1);
    CHECK(say("1D18A22044B20701010A1A15") && !a.n_v && say("1D18821400E507040B101708") && !a.n_v && say("1D18800000E507040B101301") && !a.n_v);
    CHECK(say("1D18234C4AE507040B101301") && is("Weight", 86.27)); // 190.2 pounds
    CHECK(say("1B180226B20705040F0201AC018642") && is("Weight", 85.15) && is("Impedance", 428) && !strcmp(a.model, "XMTZC05HM"));
    CHECK(say("1B180224B20705040F0201AC018642") && is("Weight", 85.15) && a.n_v == 1);
    CHECK(say("1B180204B207010112101A0000A852") && !a.n_v && say("1B180282B20705040F020100000000") && !a.n_v);
    CHECK(!say("1D18229E43E507040B1013") && !say("1B18229E43E507040B101301"));
    // The later plant sensor, and Tuya's others in the same service.
    CHECK(say("50FD0E006E0134A428005B") && is("SoilMoisture", 14) && is("Temperature", 11) && is("Lux", 79012) && is("BatteryPercentage", 40) && is("SoilConductivity", 91));
    CHECK(!say("50FDC8006E0134A428005B") && !say("50FD0E7F6E0134A428005B") && !say("50FD0E006E0134A42800"));
}

static void test_qingping(void)
{
    CHECK(say("CDFD0816A72514342D580104D800BB01020164") && is("Temperature", 21.6) && is("Humidity", 44.3) && is("BatteryPercentage", 100));
    CHECK_STR(a.model, "CGG1");
    CHECK(say("CDFD8818072240342D5801041701CA0002016107027227") && is("Temperature", 27.9) && is("Humidity", 20.2) && is("BatteryPercentage", 97) && is("Pressure", 1009.8));
    CHECK(say("CDFD880ED6888FE6485401040301160212040200020013022502") && is("Temperature", 25.9) && is("Humidity", 53.4) && is("PM25", 2) && is("PM10", 2) && is("CO2", 549));
    CHECK(say("CDFD88336F6C82342D580104EE003D0102015D13028F02") && is("CO2", 655) && !strcmp(a.model, "CGP22C"));
    CHECK(say("CDFD0812CDD560342D580201640F019809043C010000") && is("Lux", 316) && a.packet == 0x98 && !strcmp(a.model, "CGPR1"));
    CHECK(say("CDFD0812005E60342D580804013309010F0134") && is("Occupancy", 1) && is("Lux", 67891));
    CHECK(say("CDFD4812005E60342D580804012714000F0163") && is("Occupancy", 1) && a.n_v == 1); // an event has no light
    CHECK(say("CDFDC8044D3A40342D580401010F01EF") && is("Contact", 0) && say("CDFD48044D3A40342D580401000F01EF") && is("Contact", 1));
    CHECK(say("CDFD0812CDD560342D58110101") && is("Light", 1));
    CHECK(say("CDFD0812CDD560342D58020164FE0100") && a.n_v == 1); // one it doesn't know
    CHECK(!say("CDFD0812CDD560342D580104000000") && !say("CDFD0812") && !say("CDFD88"));
    CHECK(say("CDFD0877CDD560342D58020164") && !strcmp(a.model, "Qingping"));
    // One advertisement with both: Xiaomi's part is encrypted, this one isn't.
    static const uint8_t both[] = {0x0D, 0x16, 0x95, 0xFE, 0x48, 0x59, 0x6F, 0x06, 0x01, 1, 2, 3, 4, 5, 0x11, 0x16, 0xCD, 0xFD, 0x08, 0x10,
                                   1, 2, 3, 4, 5, 6, 0x01, 0x04, 0xD8, 0x00, 0xBB, 0x01};
    CHECK(ble_adv_parse(&a, MAC, -60, both, sizeof(both)) && !a.encrypted && a.n_v == 2);
    CHECK(ble_adv_parse(&a, MAC, -60, both, 14) && a.encrypted && !strcmp(a.model, "CGDK2"));
}

#ifdef USE_BLUETOOTH_KEYS

// What is sealed, with its key: packets from the tests of xiaomi-ble and
// bthome-ble, and what is asked of them there.
static bool open(const uint8_t mac[6], const char *key, const char *hex)
{
    uint8_t k[BLE_KEY];
    from = mac;
    const bool heard = say(hex) && a.encrypted && a.n_sealed;
    from = MAC;
    return heard && ble_key_parse(k, key) && ble_adv_open(&a, k);
}

static bool is_press(int i, int button, const char *how)
{
    return a.n_e > i && a.e[i].button == button && !strcmp(a.e[i].press, how);
}

static void test_sealed(void)
{
    static const uint8_t CGG1[] = {0x5A, 0x58, 0x2D, 0x34, 0x12, 0x5F}, HS1[] = {0xA4, 0xC1, 0x38, 0x05, 0x8E, 0xE9},
                         DOOR[] = {0xE4, 0xAA, 0xEC, 0x81, 0x21, 0xAE}, KNOB[] = {0xF8, 0x24, 0x41, 0xC5, 0x98, 0x8B},
                         S400[] = {0x8C, 0xD0, 0xB2, 0xF6, 0xBE, 0xEF}, KEYS[] = {0x08, 0xB9, 0x5F, 0x20, 0x6E, 0x11},
                         ONE[] = {0x18, 0xC2, 0x3C, 0x24, 0x37, 0x05}, BRUSH[] = {0xED, 0xDE, 0x34, 0x3F, 0x48, 0x0C},
                         BT[] = {0x54, 0x48, 0xE6, 0x8F, 0x80, 0xA5};
    static const char HS1_KEY[] = "7475a4a77584401780ffc3ee62dd353c", KNOB_KEY[] = "b853075158487ca39a5b5ea9",
                      KEYS_KEY[] = "59ba8eef0f5351bb09d6896762d5afa5";
    CHECK(open(CGG1, "814aac74c4f17b6c1581e1ab87816b99", "95FE5858480b685f12342d585a0b1841e2aa000e00a4964fb5") && is("Humidity", 59.6));
    CHECK_STR(a.model, "CGG1-ENCRYPTED");
    CHECK(!a.encrypted && !a.n_sealed && a.packet == 0x68);
    CHECK(open(HS1, HS1_KEY, "95FE5859eb2a9ee98e0538c1a4d07ad3e338000033635d10") && is("BatteryPercentage", 100));
    CHECK(open(HS1, HS1_KEY, "95FE5859eb2ac1e98e0538c1a40759530f8d380000b77a70f8") && is("Occupancy", 0));
    CHECK(open(HS1, HS1_KEY, "95FE4859eb2ac2fce02ca0b43af2380000a2d9f05f") && is("Occupancy", 1) && is("Lux", 228) && !a.no_end);
    CHECK(open(DOOR, "017e52d2684779298709b117c0a75a7b", "95FE58588b09a3ae2181ecaae40e2c553c040000d28a500c") && is("Contact", 1));
    CHECK(open(S400, "0728974d657a4b60964c1b1677f35f7c", "95FE4859d53b0abc078ff2348c844138e930220000009e538599") && is("Weight", 69.9) &&
          is("Impedance", 543.2) && a.n_v == 2);
    CHECK(open(BRUSH, "1330b99cded13258acc391627e9771f7", "95FE48580608c9480ef11281079733fc1400005644db41") && is("Brushing", 0) && is("Score", 83));
    // Buttons: which, and how.
    CHECK(open(KEYS, KEYS_KEY, "95FE5859685951116e205fb908d91bd58502000007cca849") && is_press(0, 2, "double"));
    CHECK(!open(KEYS, KEYS_KEY, "95FE5859685951116e205fb908d91bd585020007cca849")); // a byte is missing
    CHECK(open(KEYS, KEYS_KEY, "95FE5859685952116e205fb9083026548d020000ce31cfc3") && is_press(0, 1, "single") && a.buttons == 2);
    CHECK(open(KEYS, KEYS_KEY, "95FE5859685953116e205fb908f3785181020000eac183f4") && is_press(0, 2, "hold"));
    CHECK(open(ONE, "7202a2d4201bbf82ea5bb3705657c32a", "95FE58598723350537243cc218d67794020000cb2de309") && is_press(0, 1, "single"));
    // The oldest kind, with a short key: a knob.
    CHECK(open(KNOB, KNOB_KEY, "95FE5830b603d28b98c54124f8c3491476757e00000099") && is_press(0, 1, "single") && a.buttons == 2);
    CHECK(open(KNOB, KNOB_KEY, "95FE5830b603368b98c54124f88bb8f2661351000000d6") && is_press(0, 1, "turn_down") && a.e[0].steps == 1);
    CHECK(!open(KNOB, "b853075158487ca39a5b5eaa", "95FE5830b603d28b98c54124f8c3491476757e00000099"));
    // The example of bthome.io.
    CHECK(open(BT, "231d39c1d7cc1ab1aee224cd096db932", "D2FC41a47266c95f730011223378237214") && is("Temperature", 25.06) && is("Humidity", 50.55));
    CHECK_STR(a.model, "BTHome");
    // Another one's key changes nothing, and what was said can still be read.
    uint8_t k[BLE_KEY];
    from = BT;
    CHECK(say("D2FC41a47266c95f730011223378237214") && ble_key_parse(k, "231d39c1d7cc1ab1aee224cd096db933") && !ble_adv_open(&a, k));
    CHECK(a.encrypted && a.n_sealed == 15 && !a.n_v && ble_key_parse(k, "231D39C1D7CC1AB1AEE224CD096DB932") && ble_adv_open(&a, k));
    from = MAC;
    CHECK(say("D2FC4002C40903BF13") && !ble_adv_open(&a, k)); // nothing is sealed in it
    CHECK(!ble_key_parse(k, "") && !ble_key_parse(k, "231d39c1d7cc1ab1aee224cd096db9") && !ble_key_parse(k, "231d39c1d7cc1ab1aee224cd096db93g"));
    // Whatever is on the air, with any key.
    srand(7);
    for (int i = 0; i < 100000; i++) {
        char hex[60];
        int n = snprintf(hex, sizeof(hex), i & 1 ? "95FE%02X%02X" : "D2FC%02X%02X", i & 1 ? 0x48 | (rand() & 0x37) : 0x41 | (rand() & 2), i & 1 ? (rand() % 6) << 4 | 8 : rand() & 255);
        for (int len = rand() % 26; len > 0; len--) {
            n += snprintf(hex + n, sizeof(hex) - (size_t)n, "%02X", rand() & 255);
        }
        for (int b = 0; b < BLE_KEY; b++) {
            k[b] = (uint8_t)rand();
        }
        if (say(hex) && a.encrypted) {
            ble_adv_open(&a, k);
        }
    }
}

#endif

int main(void)
{
    test_mi();
    test_qingping();
#ifdef USE_BLUETOOTH_KEYS
    test_sealed();
#endif
    test_who();
    test_real();
    test_bthome();
    test_atc();
    test_xiaomi();
    test_others();
    return report("test_ble_adv");
}
