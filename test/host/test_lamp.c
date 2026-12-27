// SPDX-License-Identifier: GPL-3.0-or-later
//
// The LampSmart Pro lamps' advertisements. The frames are from ha-ble-adv's
// tests/codecs (MIT; THIRD_PARTY_NOTICES.md).

#include "check.h"
#include "lamp_codec.h"

#include <stdlib.h>

static size_t frame(uint8_t *out, uint8_t type, const char *hex)
{
    size_t n = 0;
    unsigned x;
    for (; sscanf(hex, "%2x", &x) == 1; hex += hex[2] == '.' ? 3 : 2) {
        out[2 + n++] = (uint8_t)x;
        if (!hex[2]) {
            break;
        }
    }
    out[0] = (uint8_t)(n + 1);
    out[1] = type;
    return n + 2;
}

static void known(void)
{
    static const struct {
        uint8_t type;
        const char *hex;
        uint8_t kind, index, tx;
        uint32_t id;
        lamp_light_t light;
    } F[] = {
        {3, "77.F8.B6.5F.2B.5E.00.FC.31.51.CC.AF.92.1D.2E.4A.1B.FC.EC.A1.F4.57.3E.64.04.58", LAMP_V1, 0, 4, 0xF950A8, {LAMP_PAIR, 0, 0}},
        {3, "F0.08.30.82.36.3C.FD.5A.1B.3E.A5.75.1A.7D.77.0F.91.80.FF.0C.8F.C6.53.2B.8C.CA", LAMP_V3, 0, 21, 0x2CCC5FA8, {LAMP_PAIR, 0, 0}},
        {3, "F9.08.49.13.F0.69.25.4E.31.51.BA.AE.25.02.99.C1.BA.7C.71.94.84.55.18.CA.EC.4C", LAMP_VI1, 0, 1, 0xE250BD, {LAMP_PAIR, 0, 0}},
        {3, "F0.08.21.80.0B.B5.DA.CF.F3.B5.A7.A0.3B.E9.1C.FC.27.A9.3A.34.0E.2D.3F.57.B9.81", LAMP_V3, 0, 47, 0x8AA952BD, {LAMP_OFF, 0, 0}},
        {3, "F0.08.31.82.36.6a.fd.5a.67.3f.05.8f.18.74.77.0f.91.7f.00.ca.fb.c6.53.2b.3b.00", LAMP_V3, 2, 67, 0xD66C5ED4, {LAMP_LEVELS, 255, 255}},
        {3, "77.F8.B6.5F.2B.5E.00.FC.31.51.9C.FE.D2.DE.6E.34.A9.FC.6B.05.F4.F3.34.89.B2.3D", LAMP_V1, 2, 73, 0x3D5022, {LAMP_NONE, 0, 0}},
        {3, "F0083082367AFD5A553140281A76770F9180FFFCBDC6532BA5A9", LAMP_V3, 0, 83, 0x712950E6, {LAMP_NIGHT, 0, 0}},
        // Remotes, under another type.
        {0x16, "F0.08.10.00.EA.44.8A.9E.16.71.9D.AB.3F.D0.3A.70.1E.AB.BB.7F.86.41.8D.BE.E9.57", LAMP_V3, 0, 83, 0x01FB1E1B, {LAMP_PAIR, 0, 0}},
        {0x16, "F0.08.10.80.0B.9B.DA.CF.BE.B3.DD.56.3B.E9.1C.FC.27.A9.3A.A5.38.2D.3F.D4.6A.50", LAMP_V2, 0, 1, 0x7CD354F0, {LAMP_OFF, 0, 0}},
        {0x16, "F0.08.10.80.33.BC.2E.B0.49.EA.58.76.C0.1D.99.5E.9C.D6.B8.0E.6E.14.2B.A5.30.A9", LAMP_V3, 0, 1, 0xBFF3D365, {LAMP_OFF, 0, 0}},
    };
    for (size_t i = 0; i < sizeof(F) / sizeof(F[0]); i++) {
        uint8_t b[40];
        lamp_sender_t s;
        lamp_light_t l;
        const size_t n = frame(b, F[i].type, F[i].hex);
        const bool ok = lamp_decode(b, n, &s, &l);
        CHECK(ok);
        CHECK(ok && s.kind == F[i].kind && s.index == F[i].index && s.tx == F[i].tx && s.id == F[i].id);
        CHECK(ok && l.op == F[i].light.op && l.cold == F[i].light.cold && l.warm == F[i].light.warm);
        // Any flipped bit is noticed.
        for (size_t k = 16; k < 8 * n && ok; k++) {
            b[k / 8] ^= (uint8_t)(1 << k % 8);
            lamp_sender_t s2;
            if (lamp_decode(b, n, &s2, &l)) {
                CHECK(false);
            }
            b[k / 8] ^= (uint8_t)(1 << k % 8);
        }
    }
    // Other brands' lamps, which this isn't for.
    static const char *const OTHERS[] = {
        "77.F8.B6.5F.2B.5E.00.FC.31.51.50.FE.D2.08.24.0A.73.FC.08.66.F4.90.14.AF.B4.E5",
        "77.F8.B6.5F.2B.5E.00.FC.31.51.CC.FE.D2.4C.2E.0A.33.FC.7E.10.F4.E6.C0.1C.7B.74",
        "F0.08.10.80.B8.52.E1.22.C6.F2.D3.A7.67.7C.A4.9F.67.F6.B6.A2.22.8B.53.2B.01.6B",
        "F0.08.20.82.36.38.FD.5F.91.3D.7A.8B.1B.7D.77.0F.91.80.FF.FF.A5.C6.53.2B.D5.2A",
        "F9.08.49.13.F0.69.25.4E.31.51.BA.32.08.0A.24.CB.3B.7C.71.DC.8B.B8.97.08.D0.4C",
    };
    for (size_t i = 0; i < sizeof(OTHERS) / sizeof(OTHERS[0]); i++) {
        uint8_t b[40];
        lamp_sender_t s;
        lamp_light_t l;
        CHECK(!lamp_decode(b, frame(b, 3, OTHERS[i]), &s, &l));
    }
}

static void written(void)
{
    // What the app itself sends to pair.
    uint8_t out[LAMP_ADV_MAX], want[40];
    const lamp_sender_t app = {.kind = LAMP_V3, .tx = 238, .id = 0xB7405727};
    const lamp_light_t pair = {.op = LAMP_PAIR};
    const size_t n = lamp_encode(out, &app, &pair);
    const size_t w = frame(want, 3, "F0.08.20.82.FD.02.93.5C.89.FD.9B.F1.D8.DF.08.52.B2.EA.71.77.D7.69.3F.57.DE.AD");
    CHECK(n == w + 3 && !memcmp(out, "\x02\x01\x19", 3) && !memcmp(out + 3, want, w));

    for (uint8_t k = 0; k < LAMP_KINDS; k++) {
        for (uint8_t op = LAMP_PAIR; op <= LAMP_NIGHT; op++) {
            for (int i = 0; i < 200; i++) {
                const lamp_sender_t s = {.kind = k, .index = 1, .tx = (uint8_t)(i % 125), .id = 0x100 + (uint32_t)i * 300};
                const lamp_light_t l = {.op = op, .cold = op == LAMP_LEVELS ? (uint8_t)i : 0, .warm = op == LAMP_LEVELS ? (uint8_t)(255 - i) : 0};
                lamp_sender_t s2;
                lamp_light_t l2;
                const size_t len = lamp_encode(out, &s, &l);
                if (len != 31 || !lamp_decode(out, len, &s2, &l2) || !lamp_same(&s, &s2) || s2.tx != s.tx || l2.op != l.op ||
                    l2.cold != l.cold || l2.warm != l.warm) {
                    CHECK(false);
                }
            }
        }
        checks++;
    }
    lamp_sender_t bad = {.kind = LAMP_KINDS};
    lamp_light_t none = {0};
    CHECK(!lamp_encode(out, &bad, &pair) && !lamp_encode(out, &app, &none));
}

static void levels(void)
{
    lamp_light_t l;
    lamp_levels(&l, 254, LAMP_CT_MIN);
    CHECK(l.cold == 255 && l.warm <= 2);
    lamp_levels(&l, 254, LAMP_CT_MAX);
    CHECK(l.warm == 255 && l.cold <= 2);
    lamp_levels(&l, 254, 217);
    CHECK(l.warm >= 253 && l.cold >= 253);
    lamp_levels(&l, 254, 0);
    CHECK(l.cold == 255 && !l.warm);
    // There and back, close enough for a slider.
    for (int d = 3; d <= 254; d++) {
        for (int ct = LAMP_CT_MIN; ct <= LAMP_CT_MAX; ct += 6) {
            uint8_t d2;
            uint16_t ct2;
            lamp_levels(&l, (uint8_t)d, (uint16_t)ct);
            lamp_from_levels(&l, &d2, &ct2);
            if (abs(d - d2) > 1 || (d > 60 && abs(ct - ct2) > 6)) {
                printf("%d %d: %d %d\n", d, ct, d2, ct2);
                CHECK(false);
            }
        }
    }
    uint8_t d;
    uint16_t ct;
    lamp_from_levels(&(lamp_light_t){.op = LAMP_LEVELS}, &d, &ct);
    CHECK(d == 0 && ct >= LAMP_CT_MIN && ct <= LAMP_CT_MAX);
}

static void noise(void)
{
    // The neighbourhood's advertisements: nothing may crash or be taken for a lamp.
    uint8_t b[40];
    lamp_sender_t s;
    lamp_light_t l;
    srand(1);
    int taken = 0;
    for (int i = 0; i < 300000; i++) {
        const size_t n = (size_t)(rand() % 32);
        for (size_t k = 0; k < n; k++) {
            b[k] = (uint8_t)rand();
        }
        if (n == 31 && i % 2) { // with a head that fits
            memcpy(b, "\x02\x01\x19\x1B\x03\xF0\x08", 7);
        }
        taken += lamp_decode(b, n, &s, &l);
    }
    CHECK(taken <= 1);
}

int main(void)
{
    known();
    written();
    levels();
    noise();
    return report("test_lamp");
}
