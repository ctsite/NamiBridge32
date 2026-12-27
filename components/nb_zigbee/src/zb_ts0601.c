// SPDX-License-Identifier: GPL-3.0-or-later

#include "zb_ts0601.h"

#ifdef USE_TUYA_DEVICES

#include <string.h>

typedef struct {
    uint8_t dp, kind;
} row_t;

enum {
    K_SWITCH1, K_SWITCH2, K_SWITCH3, K_SWITCH4, K_SWITCH5, K_SWITCH6, K_SWITCH7, K_SWITCH8,
    K_PRESS1, K_PRESS2, K_PRESS3, K_PRESS4, K_PRESS5, K_PRESS6, K_PRESS7, K_PRESS8,
    K_LEVEL1, K_LEVEL2, K_LEVEL3,
    K_SHADE_OSC, K_SHADE_CSO, K_SHADE_OCS, K_SHADE_SCO, K_LIFT_OPEN, K_LIFT_CLOSED,
    K_TEMP1, K_TEMP10, K_TEMP100, K_LOCAL1, K_LOCAL10, K_TARGET1, K_TARGET2, K_TARGET10, K_VALVE1, K_VALVE10,
    K_HUM1, K_HUM10, K_SOIL, K_LUX1, K_LUX10, K_BATTERY, K_CO2, K_PM25, K_PM10, K_HCHO,
    K_HERE_IS1, K_HERE_IS0, K_HERE_NOT0, K_OPEN_IS1, K_OPEN_IS0, K_FIRE_IS1, K_FIRE_IS0, K_GAS_IS1, K_GAS_IS0,
    K_WATER_IS1, K_WATER_IS0, K_MOVES_IS1, K_MOVES_IS0,
    K_KWH1, K_KWH10, K_KWH100, K_KWH1000, K_WATT1, K_WATT10, K_VOLT1, K_VOLT10, K_AMP10, K_AMP100, K_AMP1000,
    K_WATT_A1, K_WATT_A10, K_WATT_B1, K_WATT_B10, K_WATT_C1, K_WATT_C10, K_VOLT_A10, K_VOLT_B10, K_VOLT_C10,
    K_AMP_A1000, K_AMP_B1000, K_AMP_C1000, K_PHASE_A, K_PHASE_A_ALSO, K_PHASE_B, K_PHASE_C,
};

typedef struct {
    uint16_t cluster, attr;
    const char *name;
    uint16_t mul, div;
    uint8_t how;
} kind_t;

// attr is as in Tasmota's table, which has the names (zb_attr_table.inc). Keys
// and levels are taken from their first, see kind().
static const kind_t KINDS[] = {
    [K_SWITCH1] = {0x0006, 0x0000, NULL, 0, 1, TS_NOT},
    [K_PRESS1] = {0x0006, 0x0000, "LidlPower", 1, 1, TS_PRESS}, // what other Tuya buttons send
    [K_LEVEL1] = {0x0008, 0x0000, NULL, 254, 1000, TS_LEVEL},
    [K_SHADE_OSC] = {0x0102, 0xFFFF, NULL, 0x012, 1, TS_SHADE},
    [K_SHADE_CSO] = {0x0102, 0xFFFF, NULL, 0x210, 1, TS_SHADE},
    [K_SHADE_OCS] = {0x0102, 0xFFFF, NULL, 0x021, 1, TS_SHADE},
    [K_SHADE_SCO] = {0x0102, 0xFFFF, NULL, 0x201, 1, TS_SHADE},
    [K_LIFT_OPEN] = {0x0102, 0x0008, NULL, 1, 1, TS_LEFT},
    [K_LIFT_CLOSED] = {0x0102, 0x0008, NULL, 1, 1, TS_NUM},
    [K_TEMP1] = {0x0402, 0x0000, NULL, 100, 1, TS_DEGREES},
    [K_TEMP10] = {0x0402, 0x0000, NULL, 10, 1, TS_DEGREES},
    [K_TEMP100] = {0x0402, 0x0000, NULL, 1, 1, TS_DEGREES},
    [K_LOCAL1] = {0x0201, 0x0000, NULL, 100, 1, TS_DEGREES},
    [K_LOCAL10] = {0x0201, 0x0000, NULL, 10, 1, TS_DEGREES},
    [K_TARGET1] = {0x0201, 0x0012, NULL, 100, 1, TS_NUM},
    [K_TARGET2] = {0x0201, 0x0012, NULL, 50, 1, TS_NUM},
    [K_TARGET10] = {0x0201, 0x0012, NULL, 10, 1, TS_NUM},
    [K_VALVE1] = {0x0201, 0x0008, NULL, 1, 1, TS_NUM},
    [K_VALVE10] = {0x0201, 0x0008, NULL, 1, 10, TS_NUM},
    [K_HUM1] = {0x0405, 0x0000, NULL, 100, 1, TS_NUM},
    [K_HUM10] = {0x0405, 0x0000, NULL, 10, 1, TS_NUM},
    [K_SOIL] = {0x0408, 0x0000, "SoilMoisture", 1, 1, TS_NUM},
    [K_LUX1] = {0x0400, 0x0000, "Lux", 1, 1, TS_NUM},
    [K_LUX10] = {0x0400, 0x0000, "Lux", 1, 10, TS_NUM},
    [K_BATTERY] = {0x0001, 0x0021, NULL, 2, 1, TS_NUM},
    [K_CO2] = {0x040D, 0x0000, "CO2", 1, 1, TS_NUM},
    [K_PM25] = {0x042A, 0x0000, "PM25", 1, 1, TS_NUM},
    [K_PM10] = {0x042D, 0x0000, "PM10", 1, 1, TS_NUM},
    [K_HCHO] = {0x042B, 0x0000, "Formaldehyde", 1, 100, TS_NUM},
    [K_HERE_IS1] = {0x0406, 0x0000, NULL, 1, 1, TS_IS},
    [K_HERE_IS0] = {0x0406, 0x0000, NULL, 0, 1, TS_IS},
    [K_HERE_NOT0] = {0x0406, 0x0000, NULL, 0, 1, TS_NOT},
    [K_OPEN_IS1] = {0x0500, 0xFFF2, NULL, 1, 1, TS_IS},
    [K_OPEN_IS0] = {0x0500, 0xFFF2, NULL, 0, 1, TS_IS},
    [K_FIRE_IS1] = {0x0500, 0xFFF3, NULL, 1, 1, TS_IS},
    [K_FIRE_IS0] = {0x0500, 0xFFF3, NULL, 0, 1, TS_IS},
    [K_WATER_IS1] = {0x0500, 0xFFF4, NULL, 1, 1, TS_IS},
    [K_WATER_IS0] = {0x0500, 0xFFF4, NULL, 0, 1, TS_IS},
    [K_GAS_IS1] = {0x0500, 0xFFF5, NULL, 1, 1, TS_IS},
    [K_GAS_IS0] = {0x0500, 0xFFF5, NULL, 0, 1, TS_IS},
    [K_MOVES_IS1] = {0x0500, 0xFFF7, NULL, 1, 1, TS_IS},
    [K_MOVES_IS0] = {0x0500, 0xFFF7, NULL, 0, 1, TS_IS},
    [K_KWH1] = {0x0702, 0x0000, "EnergyTotal", 1, 1, TS_NUM},
    [K_KWH10] = {0x0702, 0x0000, "EnergyTotal", 1, 10, TS_NUM},
    [K_KWH100] = {0x0702, 0x0000, "EnergyTotal", 1, 100, TS_NUM},
    [K_KWH1000] = {0x0702, 0x0000, "EnergyTotal", 1, 1000, TS_NUM},
    [K_WATT1] = {0x0B04, 0x050B, NULL, 1, 1, TS_NUM},
    [K_WATT10] = {0x0B04, 0x050B, NULL, 1, 10, TS_NUM},
    [K_VOLT1] = {0x0B04, 0x0505, NULL, 1, 1, TS_NUM},
    [K_VOLT10] = {0x0B04, 0x0505, NULL, 1, 10, TS_NUM},
    [K_AMP10] = {0x0B04, 0x0508, NULL, 1, 10, TS_NUM},
    [K_AMP100] = {0x0B04, 0x0508, NULL, 1, 100, TS_NUM},
    [K_AMP1000] = {0x0B04, 0x0508, NULL, 1, 1000, TS_NUM},
    // A meter of three phases; the first has names of its own beside a sum.
    [K_WATT_A1] = {0x0B04, 0x050B, "ActivePowerPhA", 1, 1, TS_NUM},
    [K_WATT_A10] = {0x0B04, 0x050B, "ActivePowerPhA", 1, 10, TS_NUM},
    [K_WATT_B1] = {0x0B04, 0x090B, NULL, 1, 1, TS_NUM},
    [K_WATT_B10] = {0x0B04, 0x090B, NULL, 1, 10, TS_NUM},
    [K_WATT_C1] = {0x0B04, 0x0A0B, NULL, 1, 1, TS_NUM},
    [K_WATT_C10] = {0x0B04, 0x0A0B, NULL, 1, 10, TS_NUM},
    [K_VOLT_A10] = {0x0B04, 0x0505, "RMSVoltagePhA", 1, 10, TS_NUM},
    [K_VOLT_B10] = {0x0B04, 0x0905, NULL, 1, 10, TS_NUM},
    [K_VOLT_C10] = {0x0B04, 0x0A05, NULL, 1, 10, TS_NUM},
    [K_AMP_A1000] = {0x0B04, 0x0508, "RMSCurrentPhA", 1, 1000, TS_NUM},
    [K_AMP_B1000] = {0x0B04, 0x0908, NULL, 1, 1000, TS_NUM},
    [K_AMP_C1000] = {0x0B04, 0x0A08, NULL, 1, 1000, TS_NUM},
    [K_PHASE_A] = {0x0B04, 0x0500, NULL, 1, 1, TS_PHASE},
    [K_PHASE_A_ALSO] = {0x0B04, 0x0500, "ActivePowerPhA", 1, 1, TS_PHASE},
    [K_PHASE_B] = {0x0B04, 0x0900, NULL, 1, 1, TS_PHASE},
    [K_PHASE_C] = {0x0B04, 0x0A00, NULL, 1, 1, TS_PHASE},
};

#include "zb_ts0601.inc"

typedef struct {
    const row_t *row;
    int n;
} profile_t;

static uint32_t hash(const char *s)
{
    uint32_t h = 0x811C9DC5;
    while (*s) {
        h = (h ^ (uint8_t)*s++) * 0x01000193;
    }
    return h >> 10;
}

static profile_t profile(const char *model, const char *maker)
{
    if (model && maker && !strcmp(model, "TS0601")) {
        const uint32_t h = hash(maker);
        int a = 0, b = sizeof(MAKERS) / sizeof(MAKERS[0]);
        while (a < b) {
            const int m = (a + b) / 2;
            if (MAKERS[m] >> 10 < h) {
                a = m + 1;
            } else {
                b = m;
            }
        }
        if (a < (int)(sizeof(MAKERS) / sizeof(MAKERS[0])) && MAKERS[a] >> 10 == h) {
            const uint32_t i = MAKERS[a] & 0x3FF;
            return (profile_t){&ROWS[STARTS[i]], STARTS[i + 1] - STARTS[i]};
        }
    }
    return (profile_t){0};
}

static const kind_t *kind(uint8_t k, uint8_t *ep)
{
    const uint8_t first = k < K_PRESS1 ? K_SWITCH1 : k < K_LEVEL1 ? K_PRESS1 : k < K_SHADE_OSC ? K_LEVEL1 : k;
    *ep = (uint8_t)(k - first + 1);
    return &KINDS[first];
}

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--) {
        v = v << 8 | *p++;
    }
    return v;
}

static int phase(const kind_t *k, const uint8_t *p, uint16_t len, ts_value_t *out)
{
    if (len < 8) {
        return 0;
    }
    // What is fed back comes in two ways: below zero in 24 bits, or as what is
    // missing to 0x99999A.
    double w = be(p + 5, 3);
    w -= w > 0x99999A ? 0x1000000 : w >= 0x800000 ? 0x99999A : 0;
    out[0] = (ts_value_t){k->cluster, (uint16_t)(k->attr + 5), NULL, be(p, 2) / 10.0, 1, false};
    out[1] = (ts_value_t){k->cluster, (uint16_t)(k->attr + 8), NULL, be(p + 2, 3) / 1000.0, 1, false};
    out[2] = (ts_value_t){k->cluster, (uint16_t)(k->attr + 11), k->name, w, 1, false};
    return 3;
}

bool ts_point(const char *model, const char *maker, int i, ts_point_t *out)
{
    const profile_t f = profile(model, maker);
    if (i >= f.n) {
        return false;
    }
    uint8_t ep;
    const kind_t *k = kind(f.row[i].kind, &ep);
    *out = (ts_point_t){k->cluster, k->attr, k->mul, f.row[i].dp, ep, k->how};
    return true;
}

int ts_values(const char *model, const char *maker, uint8_t dp, uint8_t type, const uint8_t *p, uint16_t len,
              ts_value_t out[TS_VALUES])
{
    const profile_t f = profile(model, maker);
    int i = 0;
    while (i < f.n && f.row[i].dp != dp) {
        i++;
    }
    if (i == f.n) {
        return 0;
    }
    uint8_t ep;
    const kind_t *k = kind(f.row[i].kind, &ep);
    if (k->how == TS_PHASE) {
        return type == 0 ? phase(k, p, len, out) : 0;
    }
    if (k->how == TS_SHADE || type == 0 || type == 3 || !len || len > 4) {
        return 0;
    }
    double v = be(p, len);
    if (type == 2 && len == 4) {
        v = (int32_t)be(p, 4);
    }
    switch (k->how) {
    case TS_IS:
        v = v == k->mul;
        break;
    case TS_NOT:
        v = v != k->mul;
        break;
    case TS_LEFT:
        v = 100 - v;
        break;
    case TS_LEVEL:
        v = (int)(v * k->mul / k->div + 0.5);
        break;
    case TS_DEGREES:
        v = v > 0x7FFF && v <= 0xFFFF ? v - 0x10000 : v;
        // fall through
    default:
        v = v * k->mul / k->div;
        break;
    }
    out[0] = (ts_value_t){k->cluster, k->attr, k->name, v, ep, k->how == TS_PRESS};
    return 1;
}

#endif
