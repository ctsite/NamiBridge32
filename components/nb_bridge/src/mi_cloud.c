// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_features.h"
#ifdef USE_BLUETOOTH_KEYS

#include "mi_cloud.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char DIGITS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

// Room for the 0 as well.
#define B64(n) (((n) + 2) / 3 * 4 + 1)

static void b64_put(char *out, const uint8_t *p, size_t n)
{
    for (; n; p += 3, n -= n < 3 ? n : 3) {
        const uint32_t v = (uint32_t)p[0] << 16 | (n > 1 ? p[1] << 8 : 0) | (n > 2 ? p[2] : 0);
        *out++ = DIGITS[v >> 18];
        *out++ = DIGITS[v >> 12 & 63];
        *out++ = n > 1 ? DIGITS[v >> 6 & 63] : '=';
        *out++ = n > 2 ? DIGITS[v & 63] : '=';
    }
    *out = 0;
}

// Returns the number of bytes, or -1. In place is fine.
static int b64_get(uint8_t *out, size_t size, const char *text)
{
    uint32_t v = 0;
    int bits = 0, n = 0;
    for (; *text && *text != '='; text++) {
        const char *d = strchr(DIGITS, *text);
        if (!d) {
            if (strchr("\r\n\"", *text)) {
                continue;
            }
            return -1;
        }
        v = v << 6 | (uint32_t)(d - DIGITS);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if ((size_t)n == size) {
                return -1;
            }
            out[n++] = (uint8_t)(v >> bits);
        }
    }
    return n;
}

static void rc4(const uint8_t key[32], uint8_t *data, size_t n)
{
    uint8_t s[256], i = 0, j = 0;
    for (int k = 0; k < 256; k++) {
        s[k] = (uint8_t)k;
    }
    for (int k = 0; k < 256; k++) {
        j = (uint8_t)(j + s[k] + key[k % 32]);
        const uint8_t t = s[k];
        s[k] = s[j];
        s[j] = t;
    }
    j = 0;
    for (size_t k = 0; k < 1024 + n; k++) { // the first 1024 are thrown away
        i++;
        j = (uint8_t)(j + s[i]);
        const uint8_t t = s[i];
        s[i] = s[j];
        s[j] = t;
        if (k >= 1024) {
            data[k - 1024] ^= s[(uint8_t)(s[i] + s[j])];
        }
    }
    memset(s, 0, sizeof(s));
}

void mi_nonce(uint8_t nonce[MI_NONCE], const uint8_t random[8], uint32_t minutes)
{
    memcpy(nonce, random, 8);
    for (int i = 0; i < 4; i++) {
        nonce[8 + i] = (uint8_t)(minutes >> (24 - 8 * i));
    }
}

size_t mi_escape(char *out, const char *text)
{
    size_t n = 0;
    for (; *text; text++) {
        const char c = *text;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || strchr("-_.~", c)) {
            out[n++] = c;
        } else {
            n += (size_t)snprintf(out + n, 4, "%%%02X", (uint8_t)c);
        }
    }
    out[n] = 0;
    return n;
}

// SHA-1 over what is asked and the key.
static void sign(char out[B64(20)], char *work, size_t size, const char *path, const char *data, const char *hash, const char *key)
{
    uint8_t sum[20];
    const int n = snprintf(work, size, "POST&%s&data=%s%s%s&%s", path, data, hash ? "&rc4_hash__=" : "", hash ? hash : "", key);
    mi_sha1(sum, work, (size_t)n);
    b64_put(out, sum, sizeof(sum));
}

char *mi_query(uint8_t key[32], const char *secret, const char *path, const char *json, const uint8_t nonce[MI_NONCE])
{
    uint8_t mix[MI_SECRET + MI_NONCE];
    const int n = b64_get(mix, MI_SECRET, secret);
    if (n <= 0) {
        return NULL;
    }
    memcpy(mix + n, nonce, MI_NONCE);
    mi_sha256(key, mix, (size_t)n + MI_NONCE);
    memset(mix, 0, sizeof(mix));

    const size_t len = strlen(json), work_size = strlen(path) + B64(len) + len + 160;
    const size_t size = 3 * (B64(len) + 3 * B64(28) + strlen(secret)) + 80;
    char key64[B64(32)], hash[B64(20)], hidden[B64(28)], nonce64[B64(MI_NONCE)];
    char *work = malloc(work_size), *data = malloc(B64(len)), *raw = malloc(len + 1), *out = malloc(size);
    if (work && data && raw && out) {
        b64_put(key64, key, 32);
        b64_put(nonce64, nonce, MI_NONCE);
        // Signed as it is, then hidden with its signature, and that signed once more.
        sign(hash, work, work_size, path, json, NULL, key64);
        memcpy(raw, json, len);
        rc4(key, (uint8_t *)raw, len);
        b64_put(data, (uint8_t *)raw, len);
        char *text = hash;
        const size_t hash_len = strlen(text);
        rc4(key, (uint8_t *)text, hash_len);
        b64_put(hidden, (uint8_t *)text, hash_len);
        sign(hash, work, work_size, path, data, hidden, key64);
        const struct {
            const char *name, *value;
        } FIELDS[] = {{"data=", data}, {"&rc4_hash__=", hidden}, {"&signature=", hash}, {"&ssecurity=", secret}, {"&_nonce=", nonce64}};
        size_t at = 0;
        for (size_t i = 0; i < sizeof(FIELDS) / sizeof(FIELDS[0]); i++) {
            strcpy(out + at, FIELDS[i].name);
            at += strlen(FIELDS[i].name);
            at += mi_escape(out + at, FIELDS[i].value);
        }
    } else {
        free(out);
        out = NULL;
    }
    if (work) {
        memset(work, 0, work_size);
    }
    memset(key64, 0, sizeof(key64));
    free(work);
    free(data);
    free(raw);
    return out;
}

bool mi_answer(char *text, const uint8_t key[32])
{
    const size_t len = strlen(text);
    const int n = b64_get((uint8_t *)text, len, text);
    if (n <= 0) {
        return false;
    }
    rc4(key, (uint8_t *)text, (size_t)n);
    text[n] = 0;
    return text[0] == '{';
}

bool mi_cookie(char *out, size_t size, const char *header, const char *name)
{
    const size_t n = strlen(name);
    if (strncmp(header, name, n) || header[n] != '=') {
        return false;
    }
    const char *v = header + n + 1;
    size_t len = strcspn(v, ";");
    if (len > 1 && v[0] == '"' && v[len - 1] == '"') {
        v++;
        len -= 2;
    }
    if (!len || len >= size) {
        return false;
    }
    memcpy(out, v, len);
    out[len] = 0;
    return true;
}

bool mi_url(const char *url)
{
    static const char *const DOMAINS[] = {".xiaomi.com", ".mi.com"};
    if (strncmp(url, "https://", 8)) {
        return false;
    }
    const char *host = url + 8;
    const size_t n = strcspn(host, "/?#");
    if (host[n] != '/' || strcspn(host, "@:\\") < n || strcspn(url, "\"'<> \r\n\\") != strlen(url)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(DOMAINS) / sizeof(DOMAINS[0]); i++) {
        const size_t d = strlen(DOMAINS[i]);
        if (n > d && !strncasecmp(host + n - d, DOMAINS[i], d)) {
            return true;
        }
    }
    return false;
}

#endif // USE_BLUETOOTH_KEYS
