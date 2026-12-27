// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_BLUETOOTH

#include "ble_adv.h"

#include <stdio.h>
#include <string.h>

#define UUID_ATC 0x181A
#define UUID_XIAOMI 0xFE95
#define UUID_BTHOME 0xFCD2
#define UUID_SCALE_2 0x181B
#define UUID_SCALE 0x181D
#define UUID_QINGPING 0xFDCD
#define UUID_TUYA 0xFD50

static uint32_t le(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 8 | p[n];
    }
    return v;
}

static int32_t sle(const uint8_t *p, int n)
{
    uint32_t v = le(p, n), top = 1u << (8 * n - 1);
    return n == 4 ? (int32_t)v : (int32_t)(v ^ top) - (int32_t)top;
}

const ble_value_t *ble_adv_value(const ble_adv_t *a, const char *name)
{
    for (int i = 0; i < a->n_v; i++) {
        if (!strcmp(a->v[i].name, name)) {
            return &a->v[i];
        }
    }
    return NULL;
}

// The first of a kind counts: a second temperature is another place's.
static void put(ble_adv_t *a, const char *name, double value)
{
    if (a->n_v < BLE_VALUES && !ble_adv_value(a, name)) {
        a->v[a->n_v++] = (ble_value_t){name, value};
    }
}

static void press(ble_adv_t *a, uint8_t button, const char *what, uint8_t steps)
{
    if (what && a->n_e < BLE_EVENTS) {
        a->e[a->n_e++] = (ble_press_t){button, what, steps};
    }
    a->buttons = button > a->buttons ? button : a->buttons;
}

// ---- BTHome v2 --------------------------------------------------------------------

// Every object of the format, since the length of an unknown one can't be
// skipped. Without a name it is left out.
static const struct {
    uint8_t id;
    int8_t size;                // negative: signed
    uint16_t per;               // divide by it
    const char *name;
} OBJECTS[] = {
    {0x00, 1, 1, NULL},
    {0x01, 1, 1, "BatteryPercentage"},
    {0x02, -2, 100, "Temperature"},
    {0x03, 2, 100, "Humidity"},
    {0x04, 3, 100, "Pressure"},
    {0x05, 3, 100, "Lux"},
    {0x06, 2, 100, "Weight"},
    {0x07, 2, 1, NULL},
    {0x08, -2, 1, NULL},
    {0x09, 1, 1, NULL},
    {0x0A, 3, 1000, "EnergyTotal"},
    {0x0B, 3, 100, "ActivePower"},
    {0x0C, 2, 1000, "BatteryVoltage"},
    {0x0D, 2, 1, "PM25"},
    {0x0E, 2, 1, "PM10"},
    {0x0F, 1, 1, NULL},
    {0x10, 1, 1, NULL},
    {0x11, 1, 1, "Contact"},
    {0x12, 2, 1, "CO2"},
    {0x13, 2, 1, NULL},
    {0x14, 2, 100, "SoilMoisture"},
    {0x15, 1, 1, NULL},
    {0x16, 1, 1, NULL},
    {0x17, 1, 1, NULL},
    {0x18, 1, 1, NULL},
    {0x19, 1, 1, NULL},
    {0x1A, 1, 1, "Contact"},
    {0x1B, 1, 1, "Contact"},
    {0x1C, 1, 1, NULL},
    {0x1D, 1, 1, NULL},
    {0x1E, 1, 1, "Light"},
    {0x1F, 1, 1, NULL},
    {0x20, 1, 1, "Water"},
    {0x21, 1, 1, "Occupancy"},
    {0x22, 1, 1, NULL},
    {0x23, 1, 1, "Occupancy"},
    {0x24, 1, 1, NULL},
    {0x25, 1, 1, "Occupancy"},
    {0x26, 1, 1, NULL},
    {0x27, 1, 1, NULL},
    {0x28, 1, 1, NULL},
    {0x29, 1, 1, "Fire"},
    {0x2A, 1, 1, NULL},
    {0x2B, 1, 1, NULL},
    {0x2C, 1, 1, NULL},
    {0x2D, 1, 1, "Contact"},
    {0x2E, 1, 1, "Humidity"},
    {0x2F, 1, 1, "SoilMoisture"},
    {0x3A, 1, 1, NULL},
    {0x3B, 1, 1, NULL},
    {0x3C, 2, 1, NULL},
    {0x3D, 2, 1, NULL},
    {0x3E, 4, 1, NULL},
    {0x3F, 2, 1, NULL},
    {0x40, 2, 1, NULL},
    {0x41, 2, 1, NULL},
    {0x42, 3, 1, NULL},
    {0x43, 2, 1000, "RMSCurrent"},
    {0x44, 2, 1, NULL},
    {0x45, -2, 10, "Temperature"},
    {0x46, 1, 1, NULL},
    {0x47, 2, 1, NULL},
    {0x48, 2, 1, NULL},
    {0x49, 2, 1, NULL},
    {0x4A, 2, 10, "RMSVoltage"},
    {0x4B, 3, 1, NULL},
    {0x4C, 4, 1, NULL},
    {0x4D, 4, 1000, "EnergyTotal"},
    {0x4E, 4, 1, NULL},
    {0x4F, 4, 1, NULL},
    {0x50, 4, 1, NULL},
    {0x51, 2, 1, NULL},
    {0x52, 2, 1, NULL},
    {0x55, 4, 1, NULL},
    {0x56, 2, 1, "SoilConductivity"},
    {0x57, -1, 1, "Temperature"},
    {0x59, 1, 1, NULL},
    {0x5A, 2, 1, NULL},
    {0x5B, 4, 1, NULL},
    {0x5C, -4, 100, "ActivePower"},
    {0x5D, -2, 1000, "RMSCurrent"},
    {0x5E, 2, 1, NULL},
    {0x5F, 2, 1, NULL},
    {0x60, 1, 1, NULL},
    {0x61, 2, 1, NULL},
    {0x62, 4, 1, NULL},
    {0x63, 4, 1, NULL},
    {0x64, 1, 1, NULL},
    {0x65, 1, 1, NULL},
    {0x66, 2, 1, NULL},
    {0x67, 1, 1, NULL},
    {0xF0, 2, 1, NULL},
    {0xF1, 4, 1, NULL},
    {0xF2, 3, 1, NULL},
};

// Kept as it is, for ble_adv_open().
static bool seal(ble_adv_t *a, const uint8_t *p, size_t n, bool bthome)
{
    a->encrypted = true;
#ifdef USE_BLUETOOTH_KEYS
    if (n <= BLE_SEALED) {
        memcpy(a->sealed, p, n);
        a->n_sealed = (uint8_t)n;
        a->bthome = bthome;
    }
#else
    (void)p;
    (void)n;
    (void)bthome;
#endif
    return true;
}

static void bthome_objects(ble_adv_t *a, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        const uint8_t id = p[i++];
        if (id == 0x53 || id == 0x54) { // text, raw: their length comes first
            i += i < n ? 1u + p[i] : 1;
            continue;
        }
        if (id == 0x58) { // steps of 0.35 °C
            if (i < n) {
                put(a, "Temperature", (int8_t)p[i] * 35 / 100.0);
            }
            i++;
            continue;
        }
        size_t k = 0;
        while (k < sizeof(OBJECTS) / sizeof(OBJECTS[0]) && OBJECTS[k].id != id) {
            k++;
        }
        const int size = k < sizeof(OBJECTS) / sizeof(OBJECTS[0]) ? OBJECTS[k].size : 0;
        const size_t len = (size_t)(size < 0 ? -size : size);
        if (!len || i + len > n) {
            break; // newer than this list, or cut off: what came before counts
        }
        if (id == 0x00) {
            a->packet = p[i];
        } else if (id == 0x3A) {
            static const char *const WHAT[] = {NULL, "single", "double", "triple", "hold", "hold", "hold"};
            press(a, (uint8_t)(a->buttons + 1), p[i] < 7 ? WHAT[p[i]] : p[i] == 0x80 ? "hold" : NULL, 0);
        } else if (id == 0x3C) {
            press(a, 1, p[i] == 1 ? "turn_down" : p[i] == 2 ? "turn_up" : NULL, p[i + 1]);
        } else if (OBJECTS[k].name) {
            put(a, OBJECTS[k].name, (size < 0 ? (double)sle(p + i, (int)len) : (double)le(p + i, (int)len)) / OBJECTS[k].per);
        }
        i += len;
    }
}

static bool bthome(ble_adv_t *a, const uint8_t *p, size_t n)
{
    if (n < 1 || p[0] >> 5 != 2) {
        return false;
    }
    strcpy(a->model, "BTHome");
    if (p[0] & 1) {
        return seal(a, p, n, true);
    }
    const size_t at = p[0] & 2 ? 7 : 1; // it may say its address first
    if (at < n) {
        bthome_objects(a, p + at, n - at);
    }
    return a->n_v || a->buttons;
}

// ---- ATC and pvvx -----------------------------------------------------------------

static bool atc(ble_adv_t *a, const uint8_t *p, size_t n)
{
    // Both begin with the address, each in its own order.
    uint8_t rev[6];
    for (int i = 0; i < 6; i++) {
        rev[i] = a->mac[5 - i];
    }
    if (n == 13 && !memcmp(p, a->mac, 6)) {
        put(a, "Temperature", (int16_t)(p[6] << 8 | p[7]) / 10.0);
        put(a, "Humidity", p[8]);
        put(a, "BatteryPercentage", p[9]);
        put(a, "BatteryVoltage", (p[10] << 8 | p[11]) / 1000.0);
        a->packet = p[12];
    } else if (n == 15 && !memcmp(p, rev, 6)) {
        put(a, "Temperature", sle(p + 6, 2) / 100.0);
        put(a, "Humidity", le(p + 8, 2) / 100.0);
        put(a, "BatteryPercentage", p[12]);
        put(a, "BatteryVoltage", le(p + 10, 2) / 1000.0);
        a->packet = p[13];
    } else if (n == 8 || n == 11) {
        a->encrypted = true;
    } else {
        return false;
    }
    strcpy(a->model, "ATC");
    return true;
}

// ---- Xiaomi MiBeacon ----------------------------------------------------------------

typedef struct {
    uint16_t id;
    uint8_t keys;               // of a remote
    const char *model;
} mi_model_t;

static const mi_model_t *mi_model(uint16_t product)
{
    static const mi_model_t MODELS[] = {
        {0x0C3C, 0, "CGC1"}, {0x0576, 0, "CGD1"}, {0x066F, 0, "CGDK2"}, {0x0347, 0, "CGG1"}, {0x0B48, 0, "CGG1-ENCRYPTED"},
        {0x03D6, 0, "CGH1"}, {0x78D1, 0, "MC-COMM"}, {0x0A83, 0, "CGPR1"}, {0x03BC, 0, "GCLS002"}, {0x0098, 0, "HHCCJCY01"},
        {0x015D, 0, "HHCCPOT002"}, {0x02DF, 0, "JQJCY01YM"}, {0x0997, 0, "JTYJGD03MI"}, {0x1568, 1, "K9B-1BTN"},
        {0x1569, 2, "K9B-2BTN"}, {0x0DFD, 3, "K9B-3BTN"}, {0x1C10, 1, "K9BB-1BTN"}, {0x3A61, 4, "KS1"}, {0x3E17, 4, "KS1BP"},
        {0x1889, 0, "MS1BB"}, {0x2AEB, 0, "HS1BB"}, {0x3F0F, 0, "RS1BB"}, {0x3F4C, 0, "PS1BB"}, {0x01AA, 0, "LYWSDCGQ"},
        {0x045B, 0, "LYWSD02"}, {0x16E4, 0, "LYWSD02MMC"}, {0x2542, 0, "LYWSD02MMC"}, {0x055B, 0, "LYWSD03MMC"},
        {0x2832, 0, "MJWSD05MMC"}, {0x4C47, 0, "MJWSD05MMC"}, {0x55B5, 0, "MJWSD06MMC"}, {0x5BEA, 0, "MJWSD06MMC"},
        {0x5DB1, 0, "MBS17"}, {0x7712, 0, "zhiee.flood.sj01"}, {0x78DB, 0, "ESM787"}, {0x098B, 0, "MCCGQ02HL"},
        {0x06D3, 0, "MHO-C303"}, {0x0387, 0, "MHO-C401"}, {0x07F6, 0, "MJYD02YL"}, {0x04E9, 0, "MJZNMSQ01YD"},
        {0x00DB, 0, "MMC-T201-1"}, {0x0391, 0, "MMC-W505"}, {0x03DD, 0, "MUE4094RT"}, {0x0489, 0, "M1S-T500"},
        {0x0806, 0, "T700"}, {0x1790, 0, "T700"}, {0x0A8D, 0, "RTCGQ02LM"}, {0x3531, 0, "XMPIRO2SXS"},
        {0x4C60, 0, "XMPIRO2GSXS"}, {0x4683, 0, "XMOSB01XS"}, {0x0863, 0, "SJWS01LM"}, {0x6375, 0, "SJWS02LM"},
        {0x045C, 0, "V-SK152"}, {0x040A, 0, "WX08ZM"}, {0x04E1, 1, "XMMF01JQD"}, {0x1203, 0, "XMWSDJ04MMC"},
        {0x1949, 2, "XMWXKG01YL"}, {0x2387, 1, "XMWXKG01LM"}, {0x098C, 0, "XMZNMST02YD"}, {0x09B0, 0, "loock.safe.v1"},
        {0x0599, 0, "MJZNMS03LM"}, {0x0784, 0, "XMZNMS04LM"}, {0x0E39, 0, "XMZNMS08LM"}, {0x07BF, 1, "YLAI003"},
        {0x38BB, 0, "PTX_YK1_QMIMB"}, {0x78A3, 1, "AFWXKG220000"}, {0x0153, 6, "YLYK01YL"}, {0x068E, 6, "YLYK01YL-FANCL"},
        {0x04E6, 6, "YLYK01YL-VENFAN"}, {0x03BF, 9, "YLYB01YL-BHFRC"}, {0x03B6, 2, "YLKG07YL"}, {0x0083, 0, "YM-K1501"},
        {0x0113, 0, "YM-K1501EU"}, {0x069E, 0, "ZNMS16LM"}, {0x069F, 0, "ZNMS17LM"}, {0x0380, 0, "DSL-C08"},
        {0x11C2, 0, "Lockin-SV40"}, {0x0DE7, 0, "SU001-T"}, {0x30D9, 0, "MJTZC01YM"}, {0x3BD5, 0, "MJTZC01YM"},
        {0x45C9, 0, "MJTZC02YM"}, {0x48CF, 0, "MJTZC01YM"}, {0x4C04, 0, "MJTZC02YM"}, {0x4D36, 0, "MJTZC02YM"},
        {0x4DCB, 0, "MJTZC02YM"}, {0x4B05, 0, "MJTZC03YM"}, {0x78BD, 0, "MJTZC03YM"}, {0x4FC2, 0, "MJTZC01YM"},
        {0x4F59, 0, "CGDK3"}, {0x50FB, 0, "ES3"}, {0x520B, 1, "KS2BB"}, {0x5968, 2, "XMWS01XS"}, {0x59FA, 0, "M2457B1"},
        {0x59FB, 0, "M2456B1"}, {0x59FC, 0, "M2456B1"}, {0x6188, 0, "M2456B1"}, {0x6A0F, 0, "ES5BB"},
        {0x6BDF, 0, "MHO-H413"}, {0x6C4F, 0, "ptkj.sensor_ht.t1"}, {0x6E57, 2, "XMWS01XS"}, {0x8C98, 0, "MJTZC05YM"},
    };
    for (size_t k = 0; k < sizeof(MODELS) / sizeof(MODELS[0]); k++) {
        if (MODELS[k].id == product) {
            return &MODELS[k];
        }
    }
    return NULL;
}

const char *ble_adv_xiaomi(uint16_t product)
{
    const mi_model_t *m = mi_model(product);
    return m ? m->model : NULL;
}

// Those that don't mean by an object what the others do.
#define MJYD02YL 0x07F6
#define CGPR1 0x0A83
#define HHCCJCY01 0x0098
#define GCLS002 0x03BC
#define RTCGQ02LM 0x0A8D
#define MCCGQ02HL 0x098B
#define XMMF01JQD 0x04E1
#define LOOCK_SAFE 0x09B0
#define K9B_1 0x1568
#define K9B_2 0x1569
#define K9B_3 0x0DFD
#define YLKG07YL 0x03B6
#define KS1 0x3A61
#define KS1BP 0x3E17
#define K9BB 0x1C10
#define XMWXKG01YL 0x1949
#define XMWS01XS 0x5968
#define XMWS01XS_2 0x6E57
#define SJWS02LM 0x6375
#define XMOSB01XS 0x4683

static void mi_press(ble_adv_t *a, uint16_t product, uint16_t button, uint8_t how)
{
    if (product == XMMF01JQD) { // a cube, turned to one side or the other
        press(a, 1, button ? "turn_down" : "turn_up", 1);
        return;
    }
    if (product == K9B_1 || product == K9B_2 || product == K9B_3) {
        // A wall switch: several of its keys at once have a number of their own.
        static const char *const WHAT[] = {"single", "hold", "double"};
        static const uint8_t TWO[] = {1, 2, 3}, THREE[] = {1, 2, 4, 3, 6, 5, 7};
        const uint8_t mask = product == K9B_1 ? button == 0 : product == K9B_2 ? (button < 3 ? TWO[button] : 0) : button < 7 ? THREE[button] : 0;
        for (uint8_t b = 0; b < 3; b++) {
            if (mask >> b & 1) {
                press(a, b + 1, how < 3 ? WHAT[how] : NULL, 0);
            }
        }
        return;
    }
    static const char *const WHAT[] = {"single", "double", "hold", "triple"};
#ifdef USE_BLUETOOTH_KEYS
    if (product == YLKG07YL) {
        // A knob: pressed so many times or for long, or turned so far; turned
        // while it is held down it counts as a second one.
        const uint8_t kind = (uint8_t)button, value = (uint8_t)(button >> 8);
        if (how == 3) {
            press(a, 1, kind == 1 ? "hold" : value == 1 ? "single" : value == 2 ? "double" : value == 3 ? "triple" : NULL, 0);
        } else if (how == 4) {
            const int8_t steps = (int8_t)(kind ? kind : value);
            press(a, kind ? 2 : 1, steps < 0 ? "turn_down" : "turn_up", (uint8_t)(steps < 0 ? -steps : steps));
        }
        return;
    }
#endif
    press(a, (uint8_t)(button + 1), how < 4 ? WHAT[how] : NULL, 0);
}

// The baby thermometer sends what its two sides measure; this is how its app
// makes a body's temperature of them, without what that remembers of earlier
// readings.
static double mi_body(double skin, double outer)
{
    if (outer < 0.001 || skin < 4.86445 / (2 * 0.07764)) {
        return skin;
    }
    const double lost = skin - outer < 1.5 ? skin - outer : 1.5;
    const double body = 110.975 - 4.86445 * skin + 0.07764 * skin * skin + 0.454376 * lost;
    return (int)((body > skin ? body : skin) * 100 + 0.5) / 100.0;
}

static void mi_object(ble_adv_t *a, uint16_t product, uint16_t id, const uint8_t *p, int n)
{
    switch (id) {
    case 0x0003:
        if (n >= 1 && p[0]) {
            put(a, "Occupancy", 1);
            a->no_end = true;
        }
        break;
    case 0x0007: // a lock's door: open, closed, left open, knocked at, forced, stuck
        if (n >= 1 && p[0] <= 5) {
            put(a, "Contact", !(p[0] & 1));
        }
        break;
    case 0x000A:
        if (n == 2 && le(p, 2)) {
            put(a, "Temperature", sle(p, 2) / 100.0);
        }
        break;
    case 0x000B: // a lock's bolt, with who and when, which stays here
        if (n == 9) {
            const uint8_t what = p[0] & 0x0F;
            if (what == 1 || what == 5 || what == 8) {
                put(a, "LockState", 1); // as a Zigbee lock says it
            } else if (what == 0 || what == 4 || what == 15) {
                put(a, "LockState", 2);
            }
        }
        break;
    case 0x000F:
        if (n == 3) {
            put(a, "Occupancy", 1);
            if (product == MJYD02YL || product == RTCGQ02LM) {
                put(a, "Light", le(p, 3) >= 100);
            } else if (product == CGPR1) { // from others nobody knows what it counts
                put(a, "Lux", le(p, 3));
            }
        }
        break;
    case 0x0010: // a toothbrush starts, or ends and says how well it went
        if (n >= 1) {
            put(a, "Brushing", p[0] == 0);
            if (p[0] && n >= 2) {
                put(a, "Score", p[1]);
            }
        }
        break;
    case 0x1001:
        if (n == 3) {
            mi_press(a, product, (uint16_t)le(p, 2), p[2]);
        }
        break;
    case 0x1004:
        if (n == 2) {
            put(a, "Temperature", sle(p, 2) / 10.0);
        }
        break;
    case 0x1005: // a kettle
        if (n == 2) {
            put(a, "Active", p[0] != 0);
            put(a, "Temperature", p[1]);
        }
        break;
    case 0x1006:
        if (n == 2) {
            put(a, "Humidity", le(p, 2) / 10.0);
        }
        break;
    case 0x1007:
        if (n == 3 && (product == MJYD02YL || product == MCCGQ02HL)) {
            put(a, "Light", le(p, 3) == 100);
        } else if (n == 3 && (product == HHCCJCY01 || product == GCLS002)) {
            put(a, "Lux", le(p, 3));
        }
        break;
    case 0x1008:
        if (n == 1) {
            put(a, "SoilMoisture", p[0]);
        }
        break;
    case 0x1009:
        if (n == 2) {
            put(a, "SoilConductivity", le(p, 2));
        }
        break;
    case 0x100A:
        if (n == 1) {
            put(a, "BatteryPercentage", p[0]);
        }
        break;
    case 0x100D:
        if (n == 4) {
            put(a, "Temperature", sle(p, 2) / 10.0);
            put(a, "Humidity", le(p + 2, 2) / 10.0);
        }
        break;
    case 0x100F: // a safe's door
        if (n == 1 && product == LOOCK_SAFE && p[0] < 2) {
            put(a, "Contact", !p[0]);
        }
        break;
    case 0x1010:
        if (n == 2) {
            put(a, "Formaldehyde", le(p, 2) / 100.0);
        }
        break;
    case 0x1012:
        if (n == 1) {
            put(a, "Active", p[0] != 0);
        }
        break;
    case 0x1013:
        if (n == 1) {
            put(a, "Consumable", p[0]);
        }
        break;
    case 0x1014:
        if (n == 1) {
            put(a, "Water", p[0] != 0);
        }
        break;
    case 0x1015:
        if (n == 1) {
            put(a, "Fire", p[0] != 0);
        }
        break;
    case 0x1017: // nobody moved for so many seconds; it says so after three, too
        if (n == 4 && le(p, 4) > 30) {
            put(a, "Occupancy", 0);
        }
        break;
    case 0x1018:
        if (n == 1) {
            put(a, "Light", p[0] != 0);
        }
        break;
    case 0x1019:
        if (n == 1 && p[0] < 3) {
            put(a, "Contact", p[0] != 1); // 0 open, 1 closed, 2 open for long
        }
        break;
    case 0x101B:
        put(a, "Occupancy", 0);
        break;
    case 0x2000: // from 0x7FF0 on they are errors
        if (n == 5) {
            const uint32_t skin = le(p, 2), outer = le(p + 2, 2);
            if (skin < 0x7FF0) {
                put(a, "Temperature", mi_body(skin / 100.0, outer < 0x7FF0 ? outer / 100.0 : 0));
            }
            put(a, "BatteryPercentage", p[4]);
        }
        break;
    case 0x3003: // the toothbrush of 0x0010, with the time as well
        if (n >= 5 && p[0] < 2) {
            put(a, "Brushing", !p[0]);
            if (p[0] && n == 6) {
                put(a, "Score", p[5]);
            }
        }
        break;
    default:
        break;
    }
}

#ifdef USE_BLUETOOTH_KEYS

// What the later devices say, all of them only sealed.
static void mi_object_5(ble_adv_t *a, uint16_t product, uint16_t id, const uint8_t *p, int n)
{
    // Those that are a number and nothing else.
    static const struct {
        uint16_t id;
        int8_t size;            // 4: a float
        const char *name;
    } PLAIN[] = {
        {0x4801, 4, "Temperature"}, {0x4802, 1, "Humidity"}, {0x4803, 1, "BatteryPercentage"}, {0x4805, 4, "Lux"},
        {0x4808, 4, "Humidity"}, {0x4C01, 4, "Temperature"}, {0x4C02, 1, "Humidity"}, {0x4C03, 1, "BatteryPercentage"},
        {0x4C08, 4, "Humidity"}, {0x4C1D, 2, "CO2"}, {0x5003, 1, "BatteryPercentage"},
    };
    for (size_t k = 0; k < sizeof(PLAIN) / sizeof(PLAIN[0]); k++) {
        if (PLAIN[k].id == id && PLAIN[k].size == n) {
            double v = le(p, n);
            if (n == 4) {
                float f;
                memcpy(&f, p, 4);
                if (!(f > -1e6f && f < 1e6f)) {
                    return; // no number
                }
                v = (int)((double)f * 100 + (f < 0 ? -0.5 : 0.5)) / 100.0;
            }
            put(a, PLAIN[k].name, v);
            return;
        }
    }
    const uint8_t first = n ? p[0] : 0xFF; // a button may say only that it was pressed
    switch (id) {
    case 0x4804: // 1 open, 2 closed: how it is, and that it was moved
    case 0x4A12:
        if (first == 1 || first == 2) {
            put(a, "Contact", first == 1);
        }
        break;
    case 0x480C:
        if (first < 2) {
            put(a, "Contact", !first);
        }
        break;
    case 0x4A0F: // torn off, and open for long
    case 0x4A1A:
        if (first == 1) {
            put(a, "Contact", 1);
        }
        break;
    case 0x4806:
        if (n) {
            put(a, "Water", first != 0);
        }
        break;
    case 0x487B: // drops on its upper side, which is not the floor's water
        if (n && product == SJWS02LM) {
            put(a, "Splash", first != 0);
        }
        break;
    case 0x4A68:
        if (product == SJWS02LM && first < 4) {
            put(a, first < 2 ? "Water" : "Splash", !(first & 1));
        }
        break;
    case 0x4818: // nobody moved for so many seconds
        if (n == 2) {
            put(a, "Occupancy", le(p, 2) <= 30);
        }
        break;
    case 0x483C:
    case 0x484E:
        if (n) {
            put(a, "Occupancy", product == XMOSB01XS ? first == 1 : first != 0);
        }
        break;
    case 0x4A08:
        if (n == 4) {
            put(a, "Occupancy", 1);
            mi_object_5(a, product, 0x4805, p, n);
        }
        break;
    case 0x4A13:
        press(a, 1, first == 1 ? "single" : NULL, 0);
        break;
    case 0x4A0C: // pressed once, twice or for long
    case 0x4A0D:
    case 0x4A0E:
    case 0x4E0C:
    case 0x4E0D:
    case 0x4E0E:
    case 0x560C:
    case 0x560D:
    case 0x560E: {
        static const char *const HOW[] = {"single", "double", "hold"};
        const char *how = HOW[(id & 0xFF) - 0x0C];
        if (product == XMWXKG01YL && id >> 8 == 0x4E) { // a bit for each of its two keys
            for (uint8_t b = 0; b < 2; b++) {
                if (first >> b & 1) {
                    press(a, b + 1, how, 0);
                }
            }
        } else if (product == XMWS01XS || product == XMWS01XS_2) {
            press(a, first < 2 ? first + 1 : 1, first < 2 ? how : NULL, 0);
        } else if ((product == KS1 || product == KS1BP) && id >> 8 == 0x56) {
            press(a, first >= 1 && first <= 4 ? first : 1, first >= 1 && first <= 4 ? how : NULL, 0);
        } else if (product == K9BB && id >> 8 == 0x4E) { // it says all three by the same object
            press(a, 1, first == 1 ? "single" : first == 8 ? "hold" : first == 15 ? "double" : NULL, 0);
        } else {
            press(a, 1, how, 0);
        }
        break;
    }
    case 0x4E16: // scales, which say it once it stands still
        if (n == 9 && le(p + 1, 4)) {
            put(a, "Weight", le(p + 1, 4) / 100.0);
        }
        break;
    case 0x6E16: { // with the pulse in between, which stays here
        const uint32_t v = n == 9 ? le(p + 1, 4) : 0, kg = v & 0x7FF;
        if (kg && kg != 0x7FF) {
            put(a, "Weight", kg / 10.0);
            if (v >> 18) {
                put(a, "Impedance", (v >> 18) / 10.0);
            }
        }
        break;
    }
    default:
        break;
    }
}

#endif // USE_BLUETOOTH_KEYS

// False when it doesn't end where its last object does.
static bool mi_objects(ble_adv_t *a, const mi_model_t *m, uint16_t product, const uint8_t *p, size_t n)
{
    size_t i = 0;
    while (i + 3 <= n && i + 3 + p[i + 2] <= n) {
        const uint16_t id = (uint16_t)le(p + i, 2);
        mi_object(a, product, id, p + i + 3, p[i + 2]);
#ifdef USE_BLUETOOTH_KEYS
        mi_object_5(a, product, id, p + i + 3, p[i + 2]);
#endif
        i += 3u + p[i + 2];
    }
    if (a->n_e && m && m->keys > a->buttons) {
        a->buttons = m->keys;
    }
    return i == n;
}

// Where its objects start.
static size_t mi_start(const uint8_t *p, size_t n)
{
    size_t i = p[0] & 0x10 ? 11 : 5; // with its address
    if (p[0] & 0x20) {
        i += i < n && p[i] & 0x20 ? 2 : 1;
    }
    return i;
}

static bool xiaomi(ble_adv_t *a, const uint8_t *p, size_t n)
{
    if (n < 5) {
        return false;
    }
    const uint16_t control = (uint16_t)le(p, 2), product = (uint16_t)le(p + 2, 2);
    a->packet = p[4];
    const size_t i = mi_start(p, n);
    const mi_model_t *m = mi_model(product);
    strcpy(a->model, m ? m->model : "Xiaomi");
    if (!(control & 0x40)) {
        return false; // only says that it is there
    }
    if (control & 0x08) {
        return seal(a, p, n, false);
    }
    if (i < n) {
        mi_objects(a, m, product, p + i, n - i);
    }
    return a->n_v || a->n_e;
}

// ---- Others of Xiaomi's house, with a format of their own -----------------------------

// The scales. They tell a weight all the while; it counts once it stands
// still, and until its owner steps off. Two bytes come before the time in the
// newer one, which measures the body's resistance as well.
static bool scale(ble_adv_t *a, const uint8_t *p, size_t n, bool newer)
{
    if (n != (newer ? 13 : 10)) {
        return false;
    }
    strcpy(a->model, newer ? "XMTZC05HM" : "XMTZC04HM");
    const uint8_t flags = newer ? p[1] : p[0];
    // Kilograms, and the Chinese pound of half a one, both come in 200ths.
    const bool pounds = p[0] & 1;
    const double raw = le(newer ? p + 11 : p + 1, 2);
    if (flags & 0x20 && !(flags & 0x80) && raw) {
        const double kg = pounds ? raw * 0.0045359237 : raw / 200;
        put(a, "Weight", (int)(kg * 100 + 0.5) / 100.0);
        if (newer && p[1] & 0x02 && le(p + 9, 2)) {
            put(a, "Impedance", le(p + 9, 2));
        }
    }
    return true;
}

static bool qingping(ble_adv_t *a, const uint8_t *p, size_t n)
{
    static const struct {
        uint8_t id;
        const char *model;
    } MODELS[] = {
        {0x01, "CGG1"},  {0x04, "CGH1"},   {0x07, "CGG1"},  {0x09, "CGP1W"},  {0x0C, "CGD1"},   {0x0E, "CGDN1"},  {0x0F, "CGM1"},
        {0x10, "CGDK2"}, {0x12, "CGPR1"},  {0x15, "CGF1W"}, {0x16, "CGG1"},   {0x18, "CGP23W"}, {0x1E, "CGC1"},   {0x24, "CGDN1"},
        {0x26, "CGP23W"}, {0x33, "CGP22C"}, {0x4F, "CGG3"}, {0x5D, "CGP22C"}, {0x52, "CGR1PC"}, {0x62, "CGR1PC"},
    };
    if (n < 10) {
        return false;
    }
    strcpy(a->model, "Qingping");
    for (size_t k = 0; k < sizeof(MODELS) / sizeof(MODELS[0]); k++) {
        if (MODELS[k].id == p[1]) {
            strcpy(a->model, MODELS[k].model);
        }
    }
    const bool event = p[0] & 0x40;
    // Its address stands before what it says.
    for (size_t i = 8; i + 2 <= n && i + 2 + p[i + 1] <= n; i += 2u + p[i + 1]) {
        const uint8_t *v = p + i + 2;
        switch (p[i] << 8 | p[i + 1]) {
        case 0x0104:
            put(a, "Temperature", sle(v, 2) / 10.0);
            put(a, "Humidity", le(v + 2, 2) / 10.0);
            break;
        case 0x0201:
            put(a, "BatteryPercentage", v[0] > 100 ? 100 : v[0]); // 255: on the mains
            break;
        case 0x0401: // 0 open, 1 closed, 2 open for long
            if (v[0] < 3) {
                put(a, "Contact", v[0] != 1);
            }
            break;
        case 0x0702:
            put(a, "Pressure", le(v, 2) / 10.0);
            break;
        case 0x0804:
            put(a, "Occupancy", v[0] != 0);
            if (!event) { // then they aren't the light
                put(a, "Lux", le(v + 1, 3));
            }
            break;
        case 0x0904:
            put(a, "Lux", le(v, 4));
            break;
        case 0x0F01:
            a->packet = v[0];
            break;
        case 0x1101:
            put(a, "Light", v[0] != 0);
            break;
        case 0x1204:
            put(a, "PM25", le(v, 2));
            put(a, "PM10", le(v + 2, 2));
            break;
        case 0x1302:
            put(a, "CO2", le(v, 2));
            break;
        default:
            break;
        }
    }
    return a->n_v > 0;
}

// The later plant sensor. The service is Tuya's, so what it says has to make
// sense as well.
static bool plant(ble_adv_t *a, const uint8_t *p, size_t n)
{
    const int t = n == 9 ? (int16_t)(p[1] << 8 | p[2]) : 9999;
    if (t < -400 || t > 850 || p[0] > 100 || p[6] > 100) {
        return false;
    }
    strcpy(a->model, "HHCCJCY10");
    put(a, "SoilMoisture", p[0]);
    put(a, "Temperature", t / 10.0);
    put(a, "Lux", p[3] << 16 | p[4] << 8 | p[5]);
    put(a, "BatteryPercentage", p[6]);
    put(a, "SoilConductivity", p[7] << 8 | p[8]);
    return true;
}

// ---- The advertisement ----------------------------------------------------------------

static bool service(ble_adv_t *a, uint16_t uuid, const uint8_t *p, size_t n)
{
    switch (uuid) {
    case UUID_BTHOME:
        return bthome(a, p, n);
    case UUID_ATC:
        return atc(a, p, n);
    case UUID_XIAOMI:
        return xiaomi(a, p, n);
    case UUID_SCALE:
    case UUID_SCALE_2:
        return scale(a, p, n, uuid == UUID_SCALE_2);
    case UUID_QINGPING:
        return qingping(a, p, n);
    case UUID_TUYA:
        return plant(a, p, n);
    default:
        return false;
    }
}

bool ble_adv_parse(ble_adv_t *a, const uint8_t mac[6], int8_t rssi, const uint8_t *data, size_t len)
{
    memset(a, 0, sizeof(*a));
    memcpy(a->mac, mac, 6);
    a->rssi = rssi;
    a->packet = -1;
    bool ok = false;
    for (size_t i = 0; i + 1 < len && data[i] && i + 1 + data[i] <= len; i += 1u + data[i]) {
        const uint8_t *p = data + i + 2;
        const size_t n = data[i] - 1u;
        if (data[i + 1] == 0x08 || data[i + 1] == 0x09) {
            snprintf(a->name, sizeof(a->name), "%.*s", (int)n, (const char *)p);
        } else if (data[i + 1] == 0x16 && n > 2 && (!ok || a->encrypted)) {
            // Some say the same twice, for Xiaomi's app encrypted.
            const bool secret = a->encrypted;
            a->encrypted = false;
            const bool read = service(a, (uint16_t)le(p, 2), p + 2, n - 2);
            a->encrypted |= secret && !read;
            ok |= read;
        }
    }
    return ok;
}

// ---- What is sealed ---------------------------------------------------------------------

#ifdef USE_BLUETOOTH_KEYS

// AES-CCM (RFC 3610) over what fits an advertisement, with four bytes to check
// it by, or with none.
static bool ccm(const uint8_t key[16], const uint8_t *nonce, size_t n_nonce, const uint8_t *known, uint8_t *data, size_t n,
                const uint8_t *check)
{
    const size_t wide = 15 - n_nonce; // of the counter
    uint8_t at[16] = {(uint8_t)(wide - 1)}, pad[16], mac[16];
    memcpy(at + 1, nonce, n_nonce);
    for (size_t i = 0; i < n; i++) {
        if (i % 16 == 0) {
            at[15]++;
            ble_aes(key, at, pad);
        }
        data[i] ^= pad[i % 16];
    }
    if (!check) {
        return true;
    }
    memcpy(mac, at, 16);
    mac[0] |= (known ? 0x40 : 0) | (4 - 2) / 2 << 3;
    mac[15] = (uint8_t)n;
    ble_aes(key, mac, mac);
    if (known) { // one byte, after its length in two
        mac[1] ^= 1;
        mac[2] ^= *known;
        ble_aes(key, mac, mac);
    }
    for (size_t i = 0; i < n; i++) {
        mac[i % 16] ^= data[i];
        if (i % 16 == 15 || i == n - 1) {
            ble_aes(key, mac, mac);
        }
    }
    at[15] = 0;
    ble_aes(key, at, pad);
    uint8_t wrong = 0;
    for (int i = 0; i < 4; i++) {
        wrong |= mac[i] ^ pad[i] ^ check[i];
    }
    return !wrong;
}

bool ble_adv_open(ble_adv_t *a, const uint8_t key[BLE_KEY])
{
    const uint8_t *p = a->sealed;
    const size_t n = a->n_sealed;
    uint8_t nonce[13], open[BLE_SEALED], rev[6];
    static const uint8_t KNOWN = 0x11;
    ble_adv_t x = *a;
    x.encrypted = false;
    x.n_sealed = 0;
    for (int i = 0; i < 6; i++) {
        rev[i] = a->mac[5 - i];
    }
    if (a->bthome) {
        const size_t at = n && p[0] & 2 ? 7 : 1;
        if (n < at + 9) {
            return false;
        }
        memcpy(nonce, a->mac, 6);
        nonce[6] = UUID_BTHOME & 0xFF;
        nonce[7] = UUID_BTHOME >> 8;
        nonce[8] = p[0];
        memcpy(nonce + 9, p + n - 8, 4);
        memcpy(open, p + at, n - 8 - at);
        if (!ccm(key, nonce, 13, NULL, open, n - 8 - at, p + n - 4)) {
            return false;
        }
        x.packet = p[n - 8]; // unless it says one inside
        bthome_objects(&x, open, n - 8 - at);
    } else {
        const size_t at = n > 5 ? mi_start(p, n) : n;
        const bool old = n > 1 && p[1] >> 4 < 4;
        const size_t end = old ? 4 : 7; // a longer counter, and the check
        if (n < at + end + 1) {
            return false;
        }
        if (old) {
            memcpy(nonce, p, 5);
            memcpy(nonce + 5, p + n - 4, 3);
            memcpy(nonce + 8, rev, 5);
        } else {
            memcpy(nonce, rev, 6);
            memcpy(nonce + 6, p + 2, 3);
            memcpy(nonce + 9, p + n - 7, 3);
        }
        const size_t len = n - end - at;
        memcpy(open, p + at, len);
        const uint16_t product = (uint16_t)le(p + 2, 2);
        if (!ccm(key, nonce, old ? 13 : 12, &KNOWN, open, len, old ? NULL : p + n - 4) ||
            (!mi_objects(&x, mi_model(product), product, open, len) && old) || (old && open[1] > 0x20)) {
            return false;
        }
    }
    *a = x;
    return true;
}

bool ble_key_parse(uint8_t key[BLE_KEY], const char *hex)
{
    static const uint8_t OLD[] = {0x8D, 0x3D, 0x3C, 0x97}; // stands in the middle of a shorter one
    const size_t len = strlen(hex), n = len / 2;
    if ((len != 32 && len != 24) || strspn(hex, "0123456789abcdefABCDEF") != len) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned x;
        sscanf(hex + 2 * i, "%2x", &x);
        key[i + (n == 12 && i >= 6 ? 4 : 0)] = (uint8_t)x;
    }
    if (n == 12) {
        memcpy(key + 6, OLD, 4);
    }
    return true;
}

#endif // USE_BLUETOOTH_KEYS

#ifdef USE_BLUETOOTH_AROUND

void ble_adv_who(ble_who_t *out, const uint8_t *data, size_t len)
{
    memset(out, 0, sizeof(*out));
    uint16_t listed = 0;
    for (size_t i = 0; i + 1 < len && data[i] && i + 1 + data[i] <= len; i += 1u + data[i]) {
        const uint8_t *p = data + i + 2;
        const size_t n = data[i] - 1u;
        switch (data[i + 1]) {
        case 0x02: // services of 16 bits, some and all
        case 0x03:
            listed = listed || n < 2 ? listed : (uint16_t)le(p, 2);
            break;
        case 0x08: // the short name and the whole
        case 0x09:
            snprintf(out->name, sizeof(out->name), "%.*s", (int)n, (const char *)p);
            break;
        case 0x16:
            if (n >= 2 && !out->service) {
                out->service = (uint16_t)le(p, 2);
                out->product = out->service == UUID_XIAOMI && n >= 6 ? (uint16_t)le(p + 4, 2) : 0;
            }
            break;
        case 0xFF:
            out->company = out->company || n < 2 ? out->company : (uint16_t)le(p, 2);
            break;
        default:
            break;
        }
    }
    out->service = out->service ? out->service : listed;
}

#endif // USE_BLUETOOTH_AROUND
#endif // USE_BLUETOOTH
