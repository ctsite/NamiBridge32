// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_web_pbkdf2.h's HMAC-SHA256 on PSA Crypto (firmware only), since
// mbedTLS 4 keeps no public HMAC interface of its own.

#include <stdlib.h>
#include <string.h>

#include "nb_web_pbkdf2.h"
#include "psa/crypto.h"

struct nb_hmac {
    psa_key_id_t key;
};

#define HMAC_ALG PSA_ALG_HMAC(PSA_ALG_SHA_256)

nb_hmac_t *nb_hmac_sha256_new(const uint8_t *key, size_t key_len)
{
    nb_hmac_t *h = malloc(sizeof(*h));
    if (!h) {
        return NULL;
    }
    // A key longer than the block is hashed first, as HMAC asks; PSA takes
    // an empty key only as a key of zero bytes it refuses, so it gets one
    // zero byte, which HMAC pads to the same block.
    uint8_t zero = 0, hashed[NB_SHA256_LEN];
    if (key_len > 64) {
        size_t n = 0;
        if (psa_hash_compute(PSA_ALG_SHA_256, key, key_len, hashed, sizeof(hashed), &n) != PSA_SUCCESS ||
            n != sizeof(hashed)) {
            free(h);
            return NULL;
        }
        key = hashed;
        key_len = sizeof(hashed);
    } else if (!key_len) {
        key = &zero;
        key_len = 1;
    }
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attr, HMAC_ALG);
    h->key = PSA_KEY_ID_NULL;
    if (psa_import_key(&attr, key, key_len, &h->key) != PSA_SUCCESS) {
        free(h);
        h = NULL;
    }
    memset(hashed, 0, sizeof(hashed));
    return h;
}

bool nb_hmac_sha256_run(nb_hmac_t *h, const void *msg, size_t len, uint8_t out[NB_SHA256_LEN])
{
    size_t n = 0;
    return h && psa_mac_compute(h->key, HMAC_ALG, msg, len, out, NB_SHA256_LEN, &n) == PSA_SUCCESS &&
           n == NB_SHA256_LEN;
}

void nb_hmac_sha256_free(nb_hmac_t *h)
{
    if (h) {
        psa_destroy_key(h->key);
        free(h);
    }
}
