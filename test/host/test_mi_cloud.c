// SPDX-License-Identifier: GPL-3.0-or-later
//
// How Xiaomi's cloud is asked. The answers known here were made with the
// functions of xiaomi-ble's cloud.py, not with ours.

#include "hmac_sha256_host.c"

#include "check.h"
#include "mi_cloud.h"

void mi_sha256(uint8_t out[32], const void *data, size_t len)
{
    sha256(data, len, out);
}

static uint32_t rol(uint32_t x, int n)
{
    return x << n | x >> (32 - n);
}

void mi_sha1(uint8_t out[20], const void *data, size_t len) // FIPS 180-4
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const size_t all = (len + 9 + 63) / 64 * 64;
    uint8_t *m = calloc(1, all);
    memcpy(m, data, len);
    m[len] = 0x80;
    for (int i = 0; i < 8; i++) {
        m[all - 1 - (size_t)i] = (uint8_t)((uint64_t)len * 8 >> 8 * i);
    }
    for (size_t at = 0; at < all; at += 64) {
        uint32_t w[80], v[5];
        for (int i = 0; i < 80; i++) {
            const uint8_t *p = m + at + 4 * i;
            w[i] = i < 16 ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                          : rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        memcpy(v, h, sizeof(v));
        for (int i = 0; i < 80; i++) {
            const uint32_t f = i < 20   ? ((v[1] & v[2]) | (~v[1] & v[3])) + 0x5A827999
                               : i < 40 ? (v[1] ^ v[2] ^ v[3]) + 0x6ED9EBA1
                               : i < 60 ? ((v[1] & v[2]) | (v[1] & v[3]) | (v[2] & v[3])) + 0x8F1BBCDC
                                        : (v[1] ^ v[2] ^ v[3]) + 0xCA62C1D6;
            const uint32_t t = rol(v[0], 5) + f + v[4] + w[i];
            v[4] = v[3];
            v[3] = v[2];
            v[2] = rol(v[1], 30);
            v[1] = v[0];
            v[0] = t;
        }
        for (int i = 0; i < 5; i++) {
            h[i] += v[i];
        }
    }
    free(m);
    for (int i = 0; i < 20; i++) {
        out[i] = (uint8_t)(h[i / 4] >> (24 - 8 * (i % 4)));
    }
}

#define SECRET "AQIDBAUGBwgJCgsMDQ4PEA=="

static void test_query(void)
{
    static const uint8_t RANDOM[8] = {0xF0, 0x9A, 3, 4, 5, 6, 7, 8};
    uint8_t nonce[MI_NONCE], key[32], sum[20];
    mi_sha1(sum, "abc", 3);
    CHECK(sum[0] == 0xA9 && sum[1] == 0x99 && sum[19] == 0x9D);
    mi_nonce(nonce, RANDOM, 29801234);
    char *q = mi_query(key, SECRET, "/v2/homeroom/gethome",
                       "{\"fg\":true,\"fetch_share\":true,\"fetch_share_dev\":true,\"limit\":300,\"app_ver\":7}", nonce);
    CHECK_STR(q, "data=xz7uLr5eIgdtCYTE4m%2BeSSQSukoKh0aPLWfdVMmDOE5LXi32XtOMAjNWFa%2FAP4i%2BKrJZ4tw0h8pjsqTFTlLqOHn5CVFiVWWbVvbADgQ%3D"
                 "&rc4_hash__=7DfPDahXHANOIp68znOZaB8sikEZ2nKGZ0rEHA%3D%3D&signature=3qrRIbKnD%2Boif3hBC5%2BsMhYCgpQ%3D"
                 "&ssecurity=AQIDBAUGBwgJCgsMDQ4PEA%3D%3D&_nonce=8JoDBAUGBwgBxrsS");
    free(q);
    CHECK(key[0] == 0x80 && key[1] == 0x2B && key[31] == 0xBE);
    q = mi_query(key, SECRET, "/v2/device/blt_get_beaconkey", "{\"did\":\"blt.3.1abcdefghij00\",\"pdid\":1}", nonce);
    CHECK_STR(q, "data=xz7sIPhGbFd6ANzItyTbSy4urUcNkkvEfSOfA4CNakxHTmykMN0%3D&rc4_hash__=%2F3jjD842ICRXO5vU%2FVqhThsMmlgxpRXgRFGXHA%3D%3D"
                 "&signature=k2vcBXA0mWgoFiW%2BjRNaxqKbRC8%3D&ssecurity=AQIDBAUGBwgJCgsMDQ4PEA%3D%3D&_nonce=8JoDBAUGBwgBxrsS");
    free(q);
    CHECK(!mi_query(key, "", "/", "{}", nonce) && !mi_query(key, "no base64!", "/", "{}", nonce));

    char answer[] = "xz7rJvgBdE84XITGpniPWTkhvQBR1ViPeXLCRI6VOgrLhOx7uhPGT2ERKK7EKsXqNaVVpco2yZM+6uHVRlLpPGHuXRckPSTGHO3DWBg1a+Ant+"
                    "SvW5d4RF0P";
    CHECK(mi_answer(answer, key));
    CHECK_STR(answer, "{\"code\": 0, \"result\": {\"name\": \"客廳\", \"beaconkey\": \"00112233445566778899aabbccddeeff\"}}");
    char no[] = "xz7rJvgBdE84", html[] = "<html>", none[] = "";
    CHECK(!mi_answer(no, (const uint8_t *)"another key, of 32 bytes as well.") && !mi_answer(html, key) && !mi_answer(none, key));
}

static void test_words(void)
{
    char v[24];
    CHECK(mi_cookie(v, sizeof(v), "serviceToken=ab+/c==; Path=/; HttpOnly", "serviceToken") && !strcmp(v, "ab+/c=="));
    CHECK(mi_cookie(v, sizeof(v), "serviceToken=\"q\"", "serviceToken") && !strcmp(v, "q"));
    CHECK(!mi_cookie(v, sizeof(v), "serviceToken=; Path=/", "serviceToken"));
    CHECK(!mi_cookie(v, sizeof(v), "xserviceToken=a", "serviceToken") && !mi_cookie(v, sizeof(v), "serviceTokenx=a", "serviceToken"));
    CHECK(!mi_cookie(v, sizeof(v), "serviceToken=0123456789012345678901234", "serviceToken")); // not cut off
    char out[40];
    CHECK(mi_escape(out, "a b&=+/~客") == 27 && !strcmp(out, "a%20b%26%3D%2B%2F~%E5%AE%A2"));

    CHECK(mi_url("https://account.xiaomi.com/pass/qr/login?ticket=lp_1&dc=sgp") && mi_url("https://sts.api.io.mi.com/sts?d=1"));
    static const char *const OTHERS[] = {
        "http://account.xiaomi.com/", "https://xiaomi.com.example.org/", "https://example.org/.xiaomi.com/", "https://evilxiaomi.com/",
        "https://a@b.xiaomi.com/",    "https://account.xiaomi.com",      "javascript:alert(1)//.mi.com/",    "https://a.mi.com/\"><script>",
        "https://example.org?.mi.com/", "https://example.org\\.mi.com/", "",
    };
    for (size_t i = 0; i < sizeof(OTHERS) / sizeof(OTHERS[0]); i++) {
        CHECK(!mi_url(OTHERS[i]));
    }
}

int main(void)
{
    test_query();
    test_words();
    return report("test_mi_cloud");
}
