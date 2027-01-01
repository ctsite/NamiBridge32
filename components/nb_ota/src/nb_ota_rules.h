// SPDX-License-Identifier: GPL-3.0-or-later
//
// Update rules with no ESP-IDF dependency, host-tested in
// test/host/test_ota_rules.c.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Compare versions ("0.4.1"): <0, 0, >0. Numeric parts compare as numbers;
// a part that isn't a number ends the comparison. A pre-release suffix
// after '-' sorts before the release, numbers in it as numbers ("-beta.10"
// is after "-beta.9"), and "0.4" equals "0.4.0".
int otar_version_compare(const char *a, const char *b);

// A release's tag as a version: "v0.2.0" reads "0.2.0".
const char *otar_tag_version(const char *tag);

// The bootloader keeps two records of which slot to start, and goes by the one
// with the higher number of those it may still use: a version that failed its
// trial leaves one it may not. To start slot `want` of `slots` next, returns
// which of the two to write, and its number in `seq`. The newest usable one is
// left alone, so that whatever is written can fail as well.
typedef struct {
    uint32_t seq;
    bool usable;
} otar_record_t;
int otar_next_record(const otar_record_t r[2], uint32_t slots, uint32_t want, uint32_t *seq);

// The update channel that counts, "stable" or "beta", for what is stored: a
// build without a beta source has only the first.
const char *otar_channel(const char *stored, bool beta_offered);
bool otar_channel_offered(const char *id, bool beta_offered);

// The release file a build installs: "namibridge32-<version>-<build>.bin".
// False when it doesn't fit or the version could make another name.
bool otar_asset_name(char *out, size_t len, const char *version, const char *build);

// The Firmware page's "Update source" for a release URL: the host and
// folder without the scheme, a query or the file name
// ("192.0.2.1/firmware" for http://192.0.2.1/firmware/release.json).
void otar_source_name(const char *url, char *out, size_t len);

// The release notes' bullets ("- " or "* " lines), each trimmed and cut
// to line_len - 1 bytes, at most max of them. Returns how many it found.
typedef void (*otar_bullet_cb)(const char *line, void *ctx);
int otar_bullets(const char *body, int max, size_t line_len, otar_bullet_cb cb, void *ctx);
