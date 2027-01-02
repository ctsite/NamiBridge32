// SPDX-License-Identifier: GPL-3.0-or-later
#include "zb_home.h"

#include <math.h>

#ifdef USE_HOME

#include <string.h>

// A cluster or a kind of zone promises a reading before the first one comes. One
// with neither is there once it was told.
typedef struct {
    zb_home_what_t what;
    const char *attr;
    uint16_t cluster, zone;     // 0: neither
    bool told;                  // also without a promise, once there is a value
} row_t;
static const row_t ROWS[] = {
    {HM_CONTACT, "Contact", 0, 21, true},
    {HM_MOTION, "Occupancy", 0x0406, 13, true},
    {HM_LEAK, "Water", 0, 42, true},
    {HM_SMOKE, "Fire", 0, 40, true},
    {HM_CO, "CO", 0, 43, true},
    {HM_VIBRATION, "Movement", 0, 45, true},
    // Many a motion sensor or switch tells how warm it is inside as well.
    {HM_TEMPERATURE, "Temperature", 0x0402, 0, false},
    {HM_TEMPERATURE, "LocalTemperature", 0x0201, 0, false},
    {HM_HUMIDITY, "Humidity", 0x0405, 0, false},
    {HM_LUX, "Lux", 0, 0, true},
    {HM_LUX, "Illuminance", 0x0400, 0, false},
    {HM_PRESSURE, "Pressure", 0x0403, 0, false},
    {HM_CO2, "CO2", 0, 0, true},
    {HM_PM25, "PM25", 0, 0, true},
};
#define N_ROWS ((int)(sizeof(ROWS) / sizeof(ROWS[0])))

static bool shows(zb_home_app_t app, zb_home_what_t what)
{
    switch (what) {
    case HM_PRESSURE:
        return app == ZB_MATTER;
    case HM_CO2:
    case HM_PM25:
        return app == ZB_HOMEKIT;
    default:
        return true;
    }
}

// Kinds that either are what their keys are, or have nothing these apps know.
static bool reads(const char *kind)
{
    static const char *const NOT[] = {"lamp", "switch", "plug", "remote", "curtain", "lock", "scale", "brush", "relay"};
    for (size_t i = 0; i < sizeof(NOT) / sizeof(NOT[0]); i++) {
        if (!strcmp(kind, NOT[i])) {
            return false;
        }
    }
    return true;
}

// A radiator's valve has its temperature twice, for one.
static bool listed(const zb_home_part_t *parts, int n, uint8_t ep, zb_home_what_t what)
{
    for (int i = 0; i < n; i++) {
        if (parts[i].ep == ep && parts[i].what == what) {
            return true;
        }
    }
    return false;
}

int zb_home_parts(const zb_dev_t *d, zb_home_app_t app, zb_home_part_t out[ZB_HOME_PARTS])
{
    static const uint8_t KEYS[] = {[ZB_KEY_LAMP] = HM_LAMP, [ZB_KEY_SWITCH] = HM_SWITCH, [ZB_KEY_OUTLET] = HM_OUTLET,
                                   [ZB_KEY_COVER] = HM_COVER, [ZB_KEY_BUTTON] = HM_BUTTON};
    const char *kind = zb_dev_kind(d);
    int n = 0;
    for (int i = 0; i < d->n_ep && n < ZB_HOME_PARTS; i++) {
        const zb_ep_t *e = &d->ep[i];
        const zb_key_t key = zb_key_of(kind, e);
        if (key) {
            const bool lamp = key == ZB_KEY_LAMP && zb_ep_has(e, 0x0300, false);
            out[n++] = (zb_home_part_t){.ep = e->id, .what = KEYS[key],
                                        .flags = (uint8_t)((lamp ? HM_WHITE : 0) | (lamp && zb_key_colours(e) ? HM_COLOUR : 0))};
        }
    }
    for (int k = 0; reads(kind) && k < N_ROWS; k++) {
        const row_t *r = &ROWS[k];
        for (int i = 0; shows(app, r->what) && i < d->n_ep && n < ZB_HOME_PARTS; i++) {
            const zb_ep_t *e = &d->ep[i];
            const bool promised = (r->cluster && zb_ep_has(e, r->cluster, false)) ||
                                  (r->zone && r->zone == d->zone_type && zb_ep_has(e, 0x0500, false));
            if ((promised || (r->told && zb_ep_value(e, r->attr))) && !listed(out, n, e->id, r->what)) {
                out[n++] = (zb_home_part_t){.ep = e->id, .what = (uint8_t)r->what};
            }
        }
    }
    return n;
}

const char *zb_home_why_not(const zb_dev_t *d)
{
    const char *kind = zb_dev_kind(d);
    return !strcmp(kind, "relay") || !strcmp(kind, "other") ? "none" : "kind";
}

bool zb_home_keyed(const zb_home_part_t *parts, int n)
{
    int keys = 0;
    for (int i = 0; i < n; i++) {
        keys += zb_home_is_key(parts[i].what);
    }
    return keys > 1;
}

int zb_home_battery(const zb_dev_t *d)
{
    bool has = false;
    for (int i = 0; i < d->n_ep; i++) {
        has |= d->sleepy && zb_ep_has(&d->ep[i], 1, false);
    }
    return d->battery >= 0 ? (d->battery > 100 ? 100 : d->battery) : has ? -1 : -2;
}

// By the book of sRGB at full brightness, which is what a hue and a saturation
// are of.
void zb_home_xy_to_hs(uint16_t x, uint16_t y, uint8_t *hue, uint8_t *sat)
{
    const double cx = x / 65536.0, cy = y ? y / 65536.0 : 1e-5;
    const double X = cx / cy, Z = (1 - cx - cy) / cy;
    double c[3] = {X * 3.2406 - 1.5372 - Z * 0.4986, -X * 0.9689 + 1.8758 + Z * 0.0415, X * 0.0557 - 0.2040 + Z * 1.0570};
    double most = 0, least = 1;
    for (int i = 0; i < 3; i++) {
        c[i] = c[i] > 0 ? c[i] : 0;
        most = c[i] > most ? c[i] : most;
    }
    for (int i = 0; i < 3; i++) {
        const double l = most > 0 ? c[i] / most : 1;
        c[i] = l <= 0.0031308 ? 12.92 * l : 1.055 * pow(l, 1 / 2.4) - 0.055;
        least = c[i] < least ? c[i] : least;
    }
    const double by = 1 - least;
    double h = 0;
    if (by > 1e-6) {
        h = c[0] >= c[1] && c[0] >= c[2] ? (c[1] - c[2]) / by
          : c[1] >= c[2] ? 2 + (c[2] - c[0]) / by : 4 + (c[0] - c[1]) / by;
        h = h < 0 ? h + 6 : h;
    }
    *hue = (uint8_t)lround(h / 6 * 254);
    *sat = (uint8_t)lround(by * 254);
}

// A device may say anything; what is no number of that range is 0, as unknown.
static uint16_t within(double v, uint16_t max)
{
    return v >= 1 && v <= max ? (uint16_t)v : 0;
}

static void lamp(const zb_ep_t *e, zb_home_state_t *out)
{
    const double mode = zb_ep_number(e, "ColorMode");
    out->dim = (uint8_t)within(zb_ep_number(e, "Dimmer"), 254);
    out->ct = within(zb_ep_number(e, "CT"), 1000);
    out->hue = (uint8_t)within(zb_ep_number(e, "Hue"), 254);
    out->sat = (uint8_t)within(zb_ep_number(e, "Sat"), 254);
    out->x = within(zb_ep_number(e, "X"), 0xFEFF);
    out->y = within(zb_ep_number(e, "Y"), 0xFEFF);
    out->mode = mode == 0 ? 0 : mode == 1 ? 1 : mode == 2 || !out->x ? 2 : 1;
    if (out->mode == 1 && out->x && out->y) {
        zb_home_xy_to_hs(out->x, out->y, &out->hue, &out->sat);
    }
}

// The book has 10000 times the logarithm, plus one; Xiaomi's tell it as it is.
static double lux(const zb_dev_t *d, double v)
{
    return !strcmp(d->manuf, "LUMI") ? v : v >= 1 && v <= 0xFFFE ? pow(10, (v - 1) / 10000) : v == 0 ? 0 : NAN;
}

void zb_home_state(const zb_dev_t *d, const zb_home_part_t *p, bool dark, zb_home_state_t *out)
{
    *out = (zb_home_state_t){0};
    const zb_ep_t *e = NULL;
    for (int i = 0; i < d->n_ep; i++) {
        e = d->ep[i].id == p->ep ? &d->ep[i] : e;
    }
    if (!e) {
        return;
    }
    const double power = dark ? 0 : zb_ep_number(e, "Power"), lift = zb_ep_number(e, "CurrentPositionLiftPercentage");
    switch (p->what) {
    case HM_LAMP:
        lamp(e, out); // what it was at stays while it is off
        // fall through
    case HM_SWITCH:
    case HM_OUTLET:
        out->known = power >= 0;
        out->on = power > 0;
        return;
    case HM_COVER:
        out->known = lift >= 0 && lift <= 100;
        out->value = out->known ? (float)(100 - lift) : 0; // Zigbee counts how far it is closed
        return;
    default:
        break;
    }
    for (int k = 0; k < N_ROWS && !out->known; k++) {
        const cJSON *v = ROWS[k].what == p->what ? zb_ep_value(e, ROWS[k].attr) : NULL;
        double is = v ? zb_ep_number(e, ROWS[k].attr) : NAN;
        if (ROWS[k].cluster == 0x0400) {
            is = lux(d, is);
        }
        if (v && isfinite(is) && fabs(is) < 1e6) {
            out->known = true;
            out->on = is != 0;
            out->value = (float)is;
        }
    }
}

int zb_home_press(const char *press)
{
    static const struct {
        const char *press;
        int is;
    } ALL[] = {{"single", 0}, {"on", 0}, {"toggle", 0}, {"scene", 0}, {"turn_up", 0}, {"press_turn_up", 0},
               {"double", 1}, {"off", 1}, {"turn_down", 1}, {"press_turn_down", 1},
               {"hold", 2}, {"hold_up", 2}, {"hold_down", 2}, {"shake", 2}};
    for (size_t i = 0; i < sizeof(ALL) / sizeof(ALL[0]); i++) {
        if (!strcmp(press, ALL[i].press)) {
            return ALL[i].is;
        }
    }
    return -1;
}

const char *zb_home_cover(const zb_target_t *t, int open)
{
    uint32_t v[3] = {(uint32_t)(100 - open)};
    if (open == ZB_HOME_STOP) {
        return zb_net_command(t, "ShutterStop", v, 0);
    }
    if (open < 0 || open > 100) {
        return "value";
    }
    // One that never said where it is may only know up and down.
    if (!zb_dev_value(t->dev, t->ep, "CurrentPositionLiftPercentage")) {
        return zb_net_command(t, open >= 50 ? "ShutterOpen" : "ShutterClose", v, 0);
    }
    return zb_net_command(t, "ShutterLift", v, 1);
}

#endif

void zb_home_hs_to_xy(uint8_t hue, uint8_t sat, uint16_t *x, uint16_t *y)
{
    const double h = (hue > 254 ? 254 : hue) * 6 / 254.0, s = (sat > 254 ? 254 : sat) / 254.0;
    double c[3];
    for (int i = 0; i < 3; i++) {
        // How far the hue is from red, green and blue, on a circle of 6.
        double away = fabs(h - 2 * i);
        away = away > 3 ? 6 - away : away;
        const double full = away <= 1 ? 1 : away >= 2 ? 0 : 2 - away, v = 1 - s * (1 - full);
        c[i] = v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
    }
    const double X = c[0] * 0.4124 + c[1] * 0.3576 + c[2] * 0.1805, Y = c[0] * 0.2126 + c[1] * 0.7152 + c[2] * 0.0722,
                 Z = c[0] * 0.0193 + c[1] * 0.1192 + c[2] * 0.9505;
    *x = (uint16_t)lround(X / (X + Y + Z) * 65536);
    *y = (uint16_t)lround(Y / (X + Y + Z) * 65536);
}
