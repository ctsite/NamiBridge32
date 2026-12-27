// SPDX-License-Identifier: GPL-3.0-or-later
//
// PBKDF2 over the keyed HMAC of nb_web_pbkdf2.h, in plain C, built for
// the firmware and for the host tests alike.

#include "nb_web_pbkdf2.h"

#include <string.h>

bool nb_pbkdf2_sha256(const void *password, size_t password_len, const uint8_t *salt, size_t salt_len,
                       uint32_t iterations, uint8_t *out, size_t out_len)
{
    uint8_t block[64 + 4], u[NB_SHA256_LEN], t[NB_SHA256_LEN];
    if (!iterations || salt_len > 64) {
        return false;
    }
    nb_hmac_t *h = nb_hmac_sha256_new((const uint8_t *)password, password_len);
    bool ok = h != NULL;
    memcpy(block, salt, salt_len);
    for (uint32_t i = 1; ok && out_len; i++) {
        // T_i = U_1 ^ ... ^ U_c, U_1 = PRF(P, S || INT(i)), U_j = PRF(P, U_j-1)
        block[salt_len] = (uint8_t)(i >> 24);
        block[salt_len + 1] = (uint8_t)(i >> 16);
        block[salt_len + 2] = (uint8_t)(i >> 8);
        block[salt_len + 3] = (uint8_t)i;
        ok = nb_hmac_sha256_run(h, block, salt_len + 4, u);
        memcpy(t, u, sizeof(t));
        for (uint32_t j = 1; ok && j < iterations; j++) {
            uint8_t prev[NB_SHA256_LEN];
            memcpy(prev, u, sizeof(prev));
            ok = nb_hmac_sha256_run(h, prev, sizeof(prev), u);
            for (size_t k = 0; k < sizeof(t); k++) {
                t[k] ^= u[k];
            }
        }
        size_t take = out_len < sizeof(t) ? out_len : sizeof(t);
        memcpy(out, t, take);
        out += take;
        out_len -= take;
    }
    nb_hmac_sha256_free(h);
    memset(u, 0, sizeof(u));
    memset(t, 0, sizeof(t));
    return ok;
}
