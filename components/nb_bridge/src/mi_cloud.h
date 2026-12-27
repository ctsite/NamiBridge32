// SPDX-License-Identifier: GPL-3.0-or-later
//
// How Xiaomi's cloud wants to be asked: a request is encrypted with RC4 and
// signed with a key made of the sign-in's secret and a nonce, and so is the
// answer. Xiaomi doesn't document it; this follows Xiaomi-cloud-tokens-extractor
// by Piotr Machowski (MIT). Plain C, so that the host tests run the same code.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MI_NONCE 12
#define MI_SECRET 64            // of the sign-in, in base64, with its 0

// Eight random bytes, then the minutes since 1970.
void mi_nonce(uint8_t nonce[MI_NONCE], const uint8_t random[8], uint32_t minutes);
// The query of a request for path ("/v2/homeroom/gethome") with this JSON, to be
// freed, and the key its answer comes with. NULL: no memory, or no secret.
char *mi_query(uint8_t key[32], const char *secret, const char *path, const char *json, const uint8_t nonce[MI_NONCE]);
// The answer, in place. False when it isn't one.
bool mi_answer(char *text, const uint8_t key[32]);
// Fills out with percent escapes where they are needed; what it took, without the 0.
size_t mi_escape(char *out, const char *text);
// The value of a cookie in a Set-Cookie header, into out. False: another one, or it is too long.
bool mi_cookie(char *out, size_t size, const char *header, const char *name);
// "https://<host in one of Xiaomi's domains>/...": nothing else is asked, or shown as a link.
bool mi_url(const char *url);

// The platform's.
void mi_sha1(uint8_t out[20], const void *data, size_t len);
void mi_sha256(uint8_t out[32], const void *data, size_t len);
