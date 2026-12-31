// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of mbedTLS's: as much as nb_relay.c needs, by hmac_sha256_host.c.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "nb_web_pbkdf2.h"

typedef int psa_status_t;
typedef nb_hmac_t *psa_key_id_t;
typedef struct {
    int unused;
} psa_key_attributes_t;

#define PSA_SUCCESS 0
#define PSA_KEY_ID_NULL NULL
#define PSA_KEY_ATTRIBUTES_INIT {0}
#define PSA_KEY_TYPE_HMAC 0
#define PSA_KEY_USAGE_SIGN_MESSAGE 0
#define PSA_ALG_SHA_256 0
#define PSA_ALG_HMAC(x) (x)
#define psa_set_key_type(a, x) ((void)(a))
#define psa_set_key_usage_flags(a, x) ((void)(a))
#define psa_set_key_algorithm(a, x) ((void)(a))

static inline psa_status_t psa_crypto_init(void)
{
    return PSA_SUCCESS;
}

static inline psa_status_t psa_import_key(const psa_key_attributes_t *a, const uint8_t *key, size_t len, psa_key_id_t *id)
{
    (void)a;
    *id = nb_hmac_sha256_new(key, len);
    return *id ? PSA_SUCCESS : -1;
}

static inline psa_status_t psa_mac_compute(psa_key_id_t id, int alg, const void *text, size_t len, uint8_t *out, size_t size, size_t *n)
{
    (void)alg;
    *n = size;
    return nb_hmac_sha256_run(id, text, len, out) ? PSA_SUCCESS : -1;
}

static inline psa_status_t psa_destroy_key(psa_key_id_t id)
{
    nb_hmac_sha256_free(id);
    return PSA_SUCCESS;
}
