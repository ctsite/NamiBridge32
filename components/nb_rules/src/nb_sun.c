// SPDX-License-Identifier: GPL-3.0-or-later
//
// The sunrise equation, good to about a minute or two away from the poles.

#include <math.h>

#include "nb_rules.h"

#define RAD (3.14159265358979323846 / 180)

bool nb_sun(double lat, double lon, int64_t utc, int32_t utc_offset, int *rise, int *set)
{
    // Days since 2000-01-01 12:00 UTC, of local noon.
    double day = floor((double)(utc + utc_offset) / 86400) - 10957;
    double noon = day - lon / 360;                                      // mean solar noon
    double m = fmod(357.5291 + 0.98560028 * noon, 360);                 // mean anomaly
    double c = 1.9148 * sin(m * RAD) + 0.02 * sin(2 * m * RAD) + 0.0003 * sin(3 * m * RAD);
    double l = fmod(m + c + 180 + 102.9372, 360);                       // ecliptic longitude
    double transit = noon + 0.0053 * sin(m * RAD) - 0.0069 * sin(2 * l * RAD);
    double sin_d = sin(l * RAD) * sin(23.4397 * RAD);                   // declination
    double cos_w = (sin(-0.833 * RAD) - sin(lat * RAD) * sin_d) / (cos(lat * RAD) * sqrt(1 - sin_d * sin_d));
    if (!(cos_w > -1 && cos_w < 1)) {
        return false;
    }
    double w = acos(cos_w) / RAD / 360;
    // transit counts from 12:00 UTC.
    double mid = (transit - day) * 1440 + 720 + utc_offset / 60.0;
    int r = (int)lround(mid - w * 1440), s = (int)lround(mid + w * 1440);
    *rise = (r % 1440 + 1440) % 1440;
    *set = (s % 1440 + 1440) % 1440;
    return true;
}
