// SPDX-License-Identifier: GPL-3.0-or-later
//
// PBKDF2-HMAC-SHA256 for the admin password. ESP-IDF 6's mbedTLS 4 keeps
// no public PBKDF2 or HMAC of its own, so the loop is plain C
// (nb_web_pbkdf2.c) over an HMAC the firmware runs on PSA Crypto
// (nb_web_hmac.c) and the host tests on a reference SHA-256.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NB_SHA256_LEN 32

// HMAC-SHA256 with a key set once, for many messages.
typedef struct nb_hmac nb_hmac_t;
nb_hmac_t *nb_hmac_sha256_new(const uint8_t *key, size_t key_len);
bool nb_hmac_sha256_run(nb_hmac_t *h, const void *msg, size_t len, uint8_t out[NB_SHA256_LEN]);
void nb_hmac_sha256_free(nb_hmac_t *h);

// PBKDF2-HMAC-SHA256 (RFC 8018), the salt at most 64 bytes.
bool nb_pbkdf2_sha256(const void *password, size_t password_len, const uint8_t *salt, size_t salt_len,
                       uint32_t iterations, uint8_t *out, size_t out_len);
