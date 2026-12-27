// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host tests for the admin password's PBKDF2-HMAC-SHA256
// (components/nb_web/src/nb_web_pbkdf2.c): RFC 7914 section 11, and the
// admin password's own parameters, which must give what the earlier
// mbedTLS PBKDF2 stored. HMAC-SHA256 from RFC 4231 cases 2 and 6.

#include <stdio.h>
#include <string.h>

#include "nb_web_pbkdf2.h"

static int checks, failed;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failed++;                                                                                                  \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                          \
        }                                                                                                              \
    } while (0)

#define CHECK_HEX(bytes, n, want)                                                                                      \
    do {                                                                                                               \
        char text_[129];                                                                                               \
        hex(bytes, n, text_);                                                                                          \
        checks++;                                                                                                      \
        if (strcmp(text_, want) != 0) {                                                                                \
            failed++;                                                                                                  \
            printf("%s:%d: got %s\n  want %s\n", __FILE__, __LINE__, text_, want);                                     \
        }                                                                                                              \
    } while (0)

static void hex(const uint8_t *p, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        snprintf(out + 2 * i, 3, "%02x", p[i]);
    }
}

static void test_rfc7914(void)
{
    uint8_t dk[64];
    CHECK(nb_pbkdf2_sha256("passwd", 6, (const uint8_t *)"salt", 4, 1, dk, 64));
    CHECK_HEX(dk, 64, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                      "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    CHECK(nb_pbkdf2_sha256("Password", 8, (const uint8_t *)"NaCl", 4, 80000, dk, 64));
    CHECK_HEX(dk, 64, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"
                      "a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
}

// As nb_web_auth.c stores the admin password: 10000 rounds, a 16-byte
// salt, 32 bytes, a UTF-8 password; also an empty one and one longer than
// HMAC's block.
static void test_admin(void)
{
    uint8_t salt[16], dk[32];
    for (int i = 0; i < 16; i++) {
        salt[i] = (uint8_t)i;
    }
    static const char pw[] = "correct horse \xe9\x9b\xbb\xe6\xb1\xa0";
    CHECK(nb_pbkdf2_sha256(pw, strlen(pw), salt, sizeof(salt), 10000, dk, 32));
    CHECK_HEX(dk, 32, "93434cc49eb65ceccbf2d32bbd053a382d26a52e8059dba39030113527f40c3a");
    CHECK(nb_pbkdf2_sha256("", 0, salt, sizeof(salt), 10000, dk, 32));
    CHECK_HEX(dk, 32, "e418c26f08c4729d239abd46eb0b96554467e23dfb06f2ae503f27e8793af0c0");
    char longpw[101];
    memset(longpw, 'x', 100);
    longpw[100] = '\0';
    CHECK(nb_pbkdf2_sha256(longpw, 100, salt, sizeof(salt), 10000, dk, 32));
    CHECK_HEX(dk, 32, "52c9d9b7e61c8f97ddfe693fba86501f1a34e503d7150a63daddb47850db1ac1");
    CHECK(!nb_pbkdf2_sha256("p", 1, salt, sizeof(salt), 0, dk, 32));
    uint8_t big[65] = {0};
    CHECK(!nb_pbkdf2_sha256("p", 1, big, sizeof(big), 1, dk, 32));
}

static void test_hmac(void)
{
    uint8_t mac[32], key[131];
    static const char msg[] = "what do ya want for nothing?";
    nb_hmac_t *h = nb_hmac_sha256_new((const uint8_t *)"Jefe", 4);
    CHECK(nb_hmac_sha256_run(h, msg, strlen(msg), mac));
    CHECK_HEX(mac, 32, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    nb_hmac_sha256_free(h);
    memset(key, 0xaa, sizeof(key));
    static const char big[] = "Test Using Larger Than Block-Size Key - Hash Key First";
    h = nb_hmac_sha256_new(key, sizeof(key));
    CHECK(nb_hmac_sha256_run(h, big, strlen(big), mac));
    CHECK_HEX(mac, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    CHECK(nb_hmac_sha256_run(h, big, strlen(big), mac)); // the same key, again
    CHECK_HEX(mac, 32, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    nb_hmac_sha256_free(h);
}

int main(void)
{
    test_rfc7914();
    test_admin();
    test_hmac();
    printf("test_pbkdf2: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
