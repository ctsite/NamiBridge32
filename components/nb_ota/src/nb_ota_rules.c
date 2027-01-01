// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_ota_rules.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

// One numeric part: its value, or -1 when the text doesn't start with a
// digit. Parts longer than nine digits are capped, which no version needs.
static long part(const char **p)
{
    if (!isdigit((unsigned char)**p)) {
        return -1;
    }
    long v = 0;
    while (isdigit((unsigned char)**p)) {
        if (v < 100000000L) {
            v = v * 10 + (**p - '0');
        }
        (*p)++;
    }
    return v;
}

// Two suffixes: numbers in them as numbers, the rest as text.
static int suffix_compare(const char *a, const char *b)
{
    while (*a && *b) {
        const long x = part(&a), y = part(&b);
        if (x != y) {
            return x < 0 || y < 0 ? (x < 0 ? 1 : -1) : (x < y ? -1 : 1); // a number before a word
        }
        if (x < 0) {
            if (*a != *b) {
                return (unsigned char)*a < (unsigned char)*b ? -1 : 1;
            }
            a++;
            b++;
        }
    }
    return *a ? 1 : *b ? -1 : 0;
}

int otar_version_compare(const char *a, const char *b)
{
    if (!a || !b) {
        return a ? 1 : (b ? -1 : 0);
    }
    // Each round reads one part of each side; a side without one reads 0
    // and stays where it is, so the loop ends once neither has more.
    for (;;) {
        long x = part(&a), y = part(&b);
        long xv = x < 0 ? 0 : x, yv = y < 0 ? 0 : y;
        if (xv != yv) {
            return xv < yv ? -1 : 1;
        }
        bool more_a = x >= 0 && a[0] == '.' && isdigit((unsigned char)a[1]);
        bool more_b = y >= 0 && b[0] == '.' && isdigit((unsigned char)b[1]);
        if (!more_a && !more_b) {
            break;
        }
        a += more_a;
        b += more_b;
    }
    // Equal numbers: a pre-release ("-rc1") comes before the release.
    // Anything else after the numbers ("+build") doesn't count.
    bool pa = *a == '-', pb = *b == '-';
    if (pa != pb) {
        return pa ? -1 : 1;
    }
    return pa ? suffix_compare(a, b) : 0;
}

int otar_next_record(const otar_record_t r[2], uint32_t slots, uint32_t want, uint32_t *seq)
{
    const int newest = r[0].usable && (!r[1].usable || r[0].seq >= r[1].seq) ? 0 : r[1].usable ? 1 : -1;
    if (newest < 0) {
        *seq = want + 1;
        return 0;
    }
    *seq = r[newest].seq;
    if ((*seq - 1) % slots == want) {
        return newest; // it says so already, and the other may be the way back
    }
    while ((*seq - 1) % slots != want) {
        ++*seq;
    }
    return !newest;
}

const char *otar_channel(const char *stored, bool beta_offered)
{
    return stored && beta_offered && strcmp(stored, "beta") == 0 ? "beta" : "stable";
}

bool otar_channel_offered(const char *id, bool beta_offered)
{
    return id && (strcmp(id, "stable") == 0 || (beta_offered && strcmp(id, "beta") == 0));
}

const char *otar_tag_version(const char *tag)
{
    if (!tag) {
        return "";
    }
    return (tag[0] == 'v' || tag[0] == 'V') && isdigit((unsigned char)tag[1]) ? tag + 1 : tag;
}

bool otar_asset_name(char *out, size_t len, const char *version, const char *build)
{
    if (!len) {
        return false;
    }
    out[0] = '\0';
    if (!version || !build || !version[0] || !build[0]) {
        return false;
    }
    // Only characters a version has, so a tag can't name another file.
    for (const char *p = version; *p; p++) {
        if (!isalnum((unsigned char)*p) && *p != '.' && *p != '-' && *p != '+') {
            return false;
        }
    }
    int n = snprintf(out, len, "namibridge32-%s-%s.bin", version, build);
    if (n < 0 || (size_t)n >= len) {
        out[0] = '\0';
        return false;
    }
    return true;
}

void otar_source_name(const char *url, char *out, size_t len)
{
    if (!len) {
        return;
    }
    out[0] = '\0';
    if (!url) {
        return;
    }
    const char *u = strstr(url, "://");
    u = u ? u + 3 : url;
    size_t n = strcspn(u, "?#");
    // Drop the file name: the last part of the path, when it has a dot.
    const char *path = memchr(u, '/', n);
    if (path) {
        const char *last = path;
        for (const char *p = path; p < u + n; p++) {
            if (*p == '/') {
                last = p;
            }
        }
        if (memchr(last, '.', (size_t)(u + n - last))) {
            n = (size_t)(last - u);
        }
    }
    while (n && u[n - 1] == '/') {
        n--;
    }
    snprintf(out, len, "%.*s", (int)n, u);
}

int otar_bullets(const char *body, int max, size_t line_len, otar_bullet_cb cb, void *ctx)
{
    int found = 0;
    if (!body || line_len < 2) {
        return 0;
    }
    char line[256];
    if (line_len > sizeof(line)) {
        line_len = sizeof(line);
    }
    while (*body && found < max) {
        size_t n = strcspn(body, "\r\n");
        const char *b = body;
        while (n && (*b == ' ' || *b == '\t')) {
            b++;
            n--;
        }
        if (n > 2 && (b[0] == '-' || b[0] == '*') && b[1] == ' ') {
            const char *t = b + 2;
            size_t l = n - 2;
            while (l && (*t == ' ' || *t == '\t')) {
                t++;
                l--;
            }
            while (l && (t[l - 1] == ' ' || t[l - 1] == '\t')) {
                l--;
            }
            if (l) {
                if (l > line_len - 1) {
                    // Cut at a character boundary, not inside a UTF-8 sequence.
                    l = line_len - 1;
                    while (l && ((unsigned char)t[l] & 0xC0) == 0x80) {
                        l--;
                    }
                }
                memcpy(line, t, l);
                line[l] = '\0';
                if (cb) {
                    cb(line, ctx);
                }
                found++;
            }
        }
        body = b + n;
        while (*body == '\r' || *body == '\n') {
            body++;
        }
    }
    return found;
}
