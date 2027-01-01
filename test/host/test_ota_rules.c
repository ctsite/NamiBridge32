// SPDX-License-Identifier: GPL-3.0-or-later
//
// Host tests for the update rules (components/nb_ota/src/nb_ota_rules.c).

#include <stdio.h>
#include <string.h>

#include "nb_ota_rules.h"

static int checks, failed;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failed++;                                                                                                  \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #cond);                                                          \
        }                                                                                                              \
    } while (0)

static int sign(int v)
{
    return v < 0 ? -1 : (v > 0 ? 1 : 0);
}

static void cmp(const char *a, const char *b, int want)
{
    int got = sign(otar_version_compare(a, b));
    int back = sign(otar_version_compare(b, a));
    checks += 2;
    if (got != want || back != -want) {
        failed++;
        printf("compare(%s, %s) = %d, back %d; want %d\n", a ? a : "NULL", b ? b : "NULL", got, back, want);
    }
}

// ---- The bootloader's two records, and a bootloader that reads them as ESP-IDF's does ----

enum { IS_NEW, ON_TRIAL, IS_VALID, IS_ABORTED, IS_INVALID };

static struct {
    uint32_t seq;
    int state;
    bool there;
} rec[2];

static bool usable(int i)
{
    return rec[i].there && rec[i].state != IS_ABORTED && rec[i].state != IS_INVALID;
}

static int newest(void)
{
    return usable(0) && (!usable(1) || rec[0].seq >= rec[1].seq) ? 0 : usable(1) ? 1 : -1;
}

// The slot that starts.
static int boots(void)
{
    for (int i = 0; i < 2; i++) { // it was reset before it had proved itself
        rec[i].state = rec[i].there && rec[i].state == ON_TRIAL ? IS_ABORTED : rec[i].state;
    }
    const int n = newest();
    if (n < 0) {
        return 0; // "No factory image, trying OTA 0"
    }
    rec[n].state = rec[n].state == IS_NEW ? ON_TRIAL : rec[n].state;
    return (int)((rec[n].seq - 1) % 2);
}

static void writes(uint32_t slot, int state)
{
    const otar_record_t r[2] = {{rec[0].seq, usable(0)}, {rec[1].seq, usable(1)}};
    uint32_t seq = 0;
    const int at = otar_next_record(r, 2, slot, &seq);
    CHECK(at == 0 || at == 1);
    CHECK((seq - 1) % 2 == slot);
    rec[at].seq = seq;
    rec[at].state = state;
    rec[at].there = true;
    CHECK(newest() == at);
}

// Whatever fails, and however often, the version that worked last starts again.
static void test_records(void)
{
    uint32_t seed = 1;
    for (int home = 0; home < 2000; home++) {
        memset(rec, 0, sizeof(rec));
        int good = 0;                   // as it comes from the installer: no record at all
        CHECK(boots() == good);
        for (int update = 0; update < 12; update++) {
            writes((uint32_t)!good, IS_NEW);
            CHECK(boots() == !good);
            seed = seed * 1103515245u + 12345u;
            const int how = (int)(seed >> 16) % 3, n = newest();
            CHECK(n >= 0 && rec[n].state == ON_TRIAL);
            if (how == 0) {             // it works
                rec[n].state = IS_VALID;
                good = !good;
            } else if (how == 1) {      // its self-test fails
                rec[n].state = IS_INVALID;
            }                           // or it is reset before that
            CHECK(boots() == good);
            CHECK(boots() == good);
        }
    }
    // Back to the other one by hand, which has no record that counts.
    memset(rec, 0, sizeof(rec));
    writes(1, IS_VALID);
    writes(0, IS_NEW);
    CHECK(boots() == 0 && boots() == 1);
    writes(0, IS_VALID);
    CHECK(boots() == 0 && usable(0) && usable(1));
    // What says so already isn't written over the other's.
    writes(0, IS_NEW);
    CHECK(usable(0) && usable(1) && boots() == 0);
    // And with a single slot there is only that.
    const otar_record_t one[2] = {{7, true}, {3, true}};
    uint32_t seq;
    CHECK(otar_next_record(one, 1, 0, &seq) == 0 && seq == 7);
}

static void test_channels(void)
{
    static const struct { const char *stored; bool beta; const char *want; } T[] = {
        {NULL, true, "stable"}, {"", true, "stable"}, {"stable", true, "stable"}, {"beta", true, "beta"},
        {"beta", false, "stable"}, {"Beta", true, "stable"}, {"betas", true, "stable"},
    };
    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++) {
        checks++;
        if (strcmp(otar_channel(T[i].stored, T[i].beta), T[i].want)) {
            failed++;
            printf("channel %s: want %s\n", T[i].stored ? T[i].stored : "NULL", T[i].want);
        }
    }
    checks += 5;
    failed += !otar_channel_offered("stable", false) + !otar_channel_offered("beta", true) + otar_channel_offered("beta", false) +
              otar_channel_offered("nightly", true) + otar_channel_offered(NULL, true);
}

static void test_versions(void)
{
    cmp("0.1.0", "0.1.0", 0);
    cmp("0.1.1", "0.1.0", 1);
    cmp("0.2.0", "0.1.9", 1);
    cmp("0.10.0", "0.9.0", 1);
    cmp("1.0.0", "0.99.99", 1);
    cmp("0.4", "0.4.0", 0);
    cmp("0.4.1", "0.4", 1);
    cmp("0.2.0-rc1", "0.2.0", -1);
    cmp("0.2.0-rc2", "0.2.0-rc1", 1);
    cmp("0.2.0-rc1", "0.1.9", 1);
    cmp("0.10.0-beta.1", "0.10.0", -1);
    cmp("0.10.0-beta.1", "0.9.8", 1);
    cmp("0.10.0-beta.2", "0.10.0-beta.1", 1);
    cmp("0.10.0-beta.10", "0.10.0-beta.9", 1);
    cmp("0.10.0-beta.10", "0.10.0-beta.10", 0);
    cmp("0.10.0-beta", "0.10.0-beta.1", -1);
    cmp("0.10.0-beta.1", "0.10.0-rc.1", -1);
    cmp("0.10.0-1", "0.10.0-beta", -1);
    cmp("0.10.1-beta.1", "0.10.0", 1);
    cmp("0.10.0-beta.1", "0.10.0-beta.x", -1);
    cmp("0.2.0+abc", "0.2.0", 0);
    cmp("0.2.0+abc", "0.2.0+abd", 0);
    cmp("", "0.1.0", -1);
    cmp("junk", "0.0.1", -1);
    cmp("junk", "", 0);
    cmp("0.1.0.", "0.1.0", 0);
    cmp("1..2", "1.0.2", -1);
    cmp(NULL, "0.1.0", -1);
    cmp(NULL, NULL, 0);
    cmp("99999999999999999999.0", "1.0", 1);
}

static void test_names(void)
{
    char out[64];
    CHECK(strcmp(otar_tag_version("v0.2.0"), "0.2.0") == 0);
    CHECK(strcmp(otar_tag_version("0.2.0"), "0.2.0") == 0);
    CHECK(strcmp(otar_tag_version("version"), "version") == 0);
    CHECK(strcmp(otar_tag_version(NULL), "") == 0);

    CHECK(otar_asset_name(out, sizeof(out), "0.2.0", "esp32-4mb"));
    CHECK(strcmp(out, "namibridge32-0.2.0-esp32-4mb.bin") == 0);
    CHECK(otar_asset_name(out, sizeof(out), "0.10.0-beta.1", "zbbpro") && strcmp(out, "namibridge32-0.10.0-beta.1-zbbpro.bin") == 0);
    CHECK(strcmp(otar_tag_version("0.10.0-beta.1"), "0.10.0-beta.1") == 0);
    CHECK(!otar_asset_name(out, sizeof(out), "0.2.0/../x", "esp32-4mb") && out[0] == '\0');
    CHECK(!otar_asset_name(out, sizeof(out), "", "esp32-4mb"));
    CHECK(!otar_asset_name(out, sizeof(out), "0.2.0", ""));
    CHECK(!otar_asset_name(out, 20, "0.2.0", "esp32-4mb") && out[0] == '\0');
    CHECK(!otar_asset_name(out, 0, "0.2.0", "esp32-4mb"));

    otar_source_name("https://example.org/nami/firmware/release.json", out, sizeof(out));
    CHECK(strcmp(out, "example.org/nami/firmware") == 0);
    otar_source_name("http://10.0.0.2:8000/release.json?x=1", out, sizeof(out));
    CHECK(strcmp(out, "10.0.0.2:8000") == 0);
    otar_source_name("https://example.org/updates/", out, sizeof(out));
    CHECK(strcmp(out, "example.org/updates") == 0);
    otar_source_name("https://example.org", out, sizeof(out));
    CHECK(strcmp(out, "example.org") == 0);
    otar_source_name("https://example.org/a/release.json", out, 10);
    CHECK(strcmp(out, "example.o") == 0);
    otar_source_name(NULL, out, sizeof(out));
    CHECK(out[0] == '\0');
}

struct notes {
    char lines[8][40];
    int n;
};

static void add(const char *line, void *ctx)
{
    struct notes *n = ctx;
    if (n->n < 8) {
        snprintf(n->lines[n->n++], sizeof(n->lines[0]), "%s", line);
    }
}

static void test_bullets(void)
{
    struct notes n = {0};
    const char *body = "0.2.0\r\n\r\n- First change.\n  * Second  \nPlain text\n-not a bullet\n-  \n- Third\n";
    CHECK(otar_bullets(body, 12, 40, add, &n) == 3);
    CHECK(n.n == 3);
    CHECK(strcmp(n.lines[0], "First change.") == 0);
    CHECK(strcmp(n.lines[1], "Second") == 0);
    CHECK(strcmp(n.lines[2], "Third") == 0);

    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets(body, 2, 40, add, &n) == 2);

    // Cut to the line length, never inside a UTF-8 character.
    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets("- 智光智光", 12, 8, add, &n) == 1);
    CHECK(strcmp(n.lines[0], "智光") == 0);

    memset(&n, 0, sizeof(n));
    CHECK(otar_bullets("", 12, 40, add, &n) == 0);
    CHECK(otar_bullets(NULL, 12, 40, add, &n) == 0);
    CHECK(otar_bullets("- x", 12, 40, NULL, NULL) == 1);
}

int main(void)
{
    test_records();
    test_versions();
    test_channels();
    test_names();
    test_bullets();
    printf("test_ota_rules: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
