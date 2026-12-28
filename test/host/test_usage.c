// SPDX-License-Identifier: GPL-3.0-or-later
//
// Usage statistics: what a report holds, when one is due, the starts it counts,
// and what kind of device the bridge takes one for.

#include <stdlib.h>

#include "cJSON.h"
#include "check.h"
#include "nb_usage_report.h"
#include "zb_dev.h"

static void check_int(int line, long long got, long long want)
{
    checks++;
    if (got != want) {
        failed++;
        printf("%s:%d:\n  got  %lld\n  want %lld\n", __FILE__, line, got, want);
    }
}
#define CHECK_INT(got, want) check_int(__LINE__, (long long)(got), (long long)(want))

static cJSON *file(const char *path)
{
    static char text[32768];
    FILE *f = fopen(path, "rb");
    const size_t n = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    if (f) {
        fclose(f);
    }
    text[n] = 0;
    return cJSON_Parse(text);
}

// ---- The report -------------------------------------------------------------

static usage_report_t sample(void)
{
    usage_report_t r = {
        .id = "1804289383.846930886",
        .firmware = "0.11.0",
        .official = true,
        .updated_from = "0.10.0",
        .board = "zbbpro",
        .channel = "stable",
        .layout = "single",
        .psram = true,
        .network = "wifi",
        .zigbee = "online",
        .radio = "Z-Stack 20250321",
        .bluetooth = true,
        .mqtt = true,
        .uptime_s = 17 * 3600 + 3599,
        .starts = {.n = {[NB_START_PLANNED] = 1, [NB_START_CRASH] = 2},
                   .crash_after_h = 5,
                   .crash_at = {0x400d8b2e, 0x400d91c4, 0x40085a10}},
        .triggers = 12,
        .links = 2,
        .groups = 3,
        .circuits = 1,
    };
    // In no order, as devices are added over time.
    usage_add_device(&r, "wifi", "lamp", "Yeelight", "a lamp");
    usage_add_device(&r, "zigbee", "lamp", "_TZ3000_abcdefgh", "TS0502B");
    usage_add_device(&r, "zigbee", "door", "", "Front door: left");
    usage_add_device(&r, "zigbee", "switch", "_TZ3000_abcdefgh", "TS0002");
    usage_add_device(&r, "bluetooth", "climate", "Xiaomi", "LYWSDCGQ");
    usage_add_device(&r, "zigbee", "switch", "_TZ3000_abcdefgh", " TS0002 ");
    for (int i = 0; i < 3; i++) {
        usage_add_device(&r, "zigbee", "lamp", "_TZ3000_abcdefgh", "TS0502B");
    }
    return r;
}

// As cJSON writes it; the report itself has to be good JSON for that.
static char *again(char *text)
{
    cJSON *o = cJSON_Parse(text);
    CHECK(o != NULL);
    free(text);
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    return s;
}

// The relay's tests read the same files, so both sides agree on the format.
static void check_fixture(const char *path, usage_kind_t kind)
{
    cJSON *o = file(path);
    char *want = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    usage_report_t r = sample();
    char *got = again(usage_report_text(&r, kind));
    CHECK_STR(got, want);
    free(want);
    free(got);
}

static void test_report(void)
{
    check_fixture("../fixtures/usage/report.json", USAGE_DAILY);
    check_fixture("../fixtures/usage/update.json", USAGE_UPDATE);

    usage_report_t r = sample();
    char *s = usage_report_text(&r, USAGE_FIRST);
    CHECK(strstr(s, "\"report\":\"first\"") != NULL);
    CHECK(strstr(s, "updated_from") == NULL);
    free(s);

    // A new bridge: nothing on it, no number yet.
    static usage_report_t none = {.id = "", .firmware = "0.11.0", .board = "zbgw03", .channel = "beta", .layout = "two", .network = "ethernet",
                                  .zigbee = "off", .radio = ""};
    s = usage_report_text(&none, USAGE_DAILY);
    CHECK_STR(s, "{\"schema\":1,\"report\":\"daily\",\"id\":null,\"firmware\":\"0.11.0\",\"official\":false,\"board\":\"zbgw03\","
                 "\"channel\":\"beta\",\"layout\":\"two\",\"psram\":false,\"network\":\"ethernet\",\"zigbee\":\"off\",\"radio\":null,"
                 "\"bluetooth\":false,\"mqtt\":false,\"uptime_h\":0,\"restarts\":{\"power\":0,\"planned\":0,\"rollback\":0,"
                 "\"low_voltage\":0,\"crash\":0,\"watchdog\":0,\"zigbee\":0,\"other\":0},\"crash_after_h\":null,\"crash_at\":null,"
                 "\"triggers\":0,\"links\":0,\"zigbee_groups\":0,\"circuits\":0,\"devices\":0,\"models\":[]}");
    free(s);

    // Nobody can look up the addresses of a build of one's own.
    r = sample();
    r.official = false;
    s = usage_report_text(&r, USAGE_DAILY);
    CHECK(strstr(s, "\"crash_after_h\":5,\"crash_at\":null") != NULL);
    free(s);
    // A place without a crash would have the relay refuse the report.
    r = sample();
    r.starts.n[NB_START_CRASH] = 0;
    s = usage_report_text(&r, USAGE_DAILY);
    CHECK(strstr(s, "\"crash_after_h\":null,\"crash_at\":null") != NULL);
    free(s);
    static const char *const RADIOS[][2] = {{"EmberZNet 9.1.2.0", "\"EmberZNet 9.1.2.0\""}, {"EZSP 8", "\"EZSP 8\""}, {"ZNP 2.7.1", "\"ZNP 2.7.1\""},
                                            {"Z-Stack ", "null"}, {"Z-Stack 20250321 by me", "null"}, {"EmberZNet 1234567890123456", "null"}, {"Ember", "null"}};
    for (size_t i = 0; i < sizeof(RADIOS) / sizeof(RADIOS[0]); i++) {
        char want[48];
        r.radio = RADIOS[i][0];
        snprintf(want, sizeof(want), "\"radio\":%s,", RADIOS[i][1]);
        s = usage_report_text(&r, USAGE_DAILY);
        CHECK(strstr(s, want) != NULL);
        free(s);
    }
}

static void test_limits(void)
{
    static usage_report_t r = {.id = "2147483647.2147483647", .firmware = "100.100.100-beta.100", .updated_from = "100.100.100-beta.100",
                               .board = "zbbpro", .channel = "stable", .layout = "single", .network = "ethernet", .zigbee = "repeater",
                               .radio = "EmberZNet 123.123.123.123", .official = true, .uptime_s = INT64_MAX,
                               .starts = {.crash_after_h = NB_CRASH_AFTER_UNKNOWN - 1}, .triggers = 5000, .links = 5000, .groups = 5000, .circuits = 5000};
    for (int i = 0; i < NB_START_CAUSES; i++) {
        r.starts.n[i] = UINT16_MAX;
    }
    for (int i = 0; i < NB_CRASH_AT; i++) {
        r.starts.crash_at[i] = UINT32_MAX;
    }
    for (int i = 0; i < 200; i++) {
        char name[40];
        snprintf(name, sizeof(name), "abcdefghijklmnopqrstuvwxyz___%03d", i % 100);
        usage_add_device(&r, "zigbee", "curtain", name, name);
    }
    CHECK_INT(r.n_models, USAGE_MODELS_MAX);
    CHECK_INT(r.devices, 200); // those that found no place are counted all the same
    char *s = usage_report_text(&r, USAGE_UPDATE);
    CHECK(strlen(s) < USAGE_BODY_MAX - 1000);
    cJSON *o = cJSON_Parse(s);
    CHECK_INT(cJSON_GetArraySize(cJSON_GetObjectItem(o, "models")), USAGE_MODELS_MAX);
    CHECK_INT(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(o, "models"), 0), "devices")->valueint, 2);
    CHECK_INT(cJSON_GetObjectItem(o, "devices")->valueint, 200);
    CHECK_INT(cJSON_GetObjectItem(o, "uptime_h")->valueint, USAGE_HOURS_MAX);
    CHECK_INT(cJSON_GetObjectItem(o, "triggers")->valueint, USAGE_COUNT_MAX);
    CHECK_INT(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "restarts"), "crash")->valueint, USAGE_COUNT_MAX);
    cJSON_Delete(o);
    free(s);
}

static void test_name(void)
{
    static const char *const CASES[][2] = {
        {"TS0601", "TS0601"}, {"_TZE200_81isopgh", "_TZE200_81isopgh"}, {"lumi.sensor_ht.agl02", "lumi.sensor_ht.agl02"},
        {"TRADFRI bulb E27 WS opal 980lm", "TRADFRI bulb E27 WS opal 980lm"}, {"frient A/S", "frient A/S"}, {"929001953101", "929001953101"},
        {"  CCT (warm)+ ", "CCT (warm)+"}, {"ghijklmnopqrstuvwxyzGHIJKLMNOPQR", "ghijklmnopqrstuvwxyzGHIJKLMNOPQR"},
        {"", "unknown"}, {"   ", "unknown"},
        // Not what a maker writes, or what could be somebody's own.
        {"客廳", "other"}, {"K\xC3\xBC" "che", "other"}, {"a\"b", "other"}, {"a\\b", "other"}, {"me@example.com", "other"}, {"a\nb", "other"}, {"-x", "other"},
        {"xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "other"}, // 33
        {"00124B00DEADBEEF", "other"}, {"plug 00124b00deadbeef", "other"}, {"00124B00DEADBEE", "00124B00DEADBEE"},
    };
    for (size_t i = 0; i < sizeof(CASES) / sizeof(CASES[0]); i++) {
        char out[USAGE_NAME_LEN];
        usage_name(CASES[i][0], out);
        CHECK_STR(out, CASES[i][1]);
    }
    CHECK(strlen(CASES[7][0]) == 32);
}

// ---- Starts and crashes --------------------------------------------------------

static const uint32_t WHERE[NB_CRASH_AT] = {0x400d0100, 0x400d0200};

#define COUNT(cause, img, reason, ran)                                                                                 \
    do {                                                                                                               \
        const uint16_t was = r.image == (img) ? r.n[cause] : 0;                                                        \
        nb_starts_count(&r, img, reason, ran, WHERE);                                                                  \
        CHECK_INT(r.n[cause], was + 1);                                                                                \
    } while (0)

static int starts_in(const nb_starts_t *r)
{
    int sum = 0;
    for (int i = 0; i < NB_START_CAUSES; i++) {
        sum += r->n[i];
    }
    return sum;
}

static void test_starts(void)
{
    nb_starts_t r = {0};
    // Every reason nb_sys_restart_reason() may give.
    COUNT(NB_START_POWER, 7, "power_on", -1);
    COUNT(NB_START_POWER, 7, "reset_button", -1);
    COUNT(NB_START_PLANNED, 7, "restart", -1);
    COUNT(NB_START_PLANNED, 7, "update", -1);
    COUNT(NB_START_PLANNED, 7, "move", -1);
    COUNT(NB_START_PLANNED, 7, "wifi_needed", -1);
    COUNT(NB_START_PLANNED, 7, "no_network", -1);
    COUNT(NB_START_ROLLBACK, 7, "rollback", -1);
    COUNT(NB_START_LOW_VOLTAGE, 7, "brownout", -1);
    COUNT(NB_START_ZIGBEE, 7, "zigbee_silent", -1);
    COUNT(NB_START_OTHER, 7, "unknown", -1);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN);
    CHECK_INT(r.crash_at[0], 0);
    COUNT(NB_START_CRASH, 7, "crash", 3599);
    CHECK_INT(r.crash_after_h, 0);
    CHECK_INT(r.crash_at[1], 0x400d0200);
    // The last crash counts, and nothing is known about this one.
    nb_starts_count(&r, 7, "crash", -1, NULL);
    CHECK_INT(r.crash_at[0], 0);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN);
    COUNT(NB_START_WATCHDOG, 7, "watchdog", 50 * 3600);
    CHECK_INT(r.crash_after_h, 50);
    COUNT(NB_START_CRASH, 7, "crash", INT64_MAX);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN - 1);
    CHECK_INT(starts_in(&r), 15);

    // Another version doesn't answer for the crashes of the one before.
    COUNT(NB_START_PLANNED, 8, "update", -1);
    CHECK_INT(starts_in(&r), 1);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN);
    CHECK_INT(r.crash_at[0], 0);
    // It crashed during its self-test, and the bootloader went back.
    COUNT(NB_START_ROLLBACK, 7, "crash", 20);
    CHECK_INT(starts_in(&r), 1);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN);
    CHECK_INT(r.crash_at[0], 0);
    // Nothing was counted before the first start: its crash is its own.
    nb_starts_t first = {0};
    nb_starts_count(&first, 7, "crash", 4, WHERE);
    CHECK_INT(first.n[NB_START_CRASH], 1);

    r.n[NB_START_POWER] = UINT16_MAX;
    nb_starts_count(&r, 7, "power_on", -1, NULL);
    CHECK_INT(r.n[NB_START_POWER], UINT16_MAX);
    // Told: the hours of a crash go with it, or the relay refuses the next report.
    nb_starts_count(&r, 7, "crash", 5 * 3600, WHERE);
    CHECK_INT(r.crash_after_h, 5);
    nb_starts_clear(&r);
    CHECK_INT(starts_in(&r), 0);
    CHECK_INT(r.crash_after_h, NB_CRASH_AFTER_UNKNOWN);
    CHECK_INT(r.crash_at[0], 0);
    CHECK_INT(r.image, 7);
}

static bool code(uint32_t a)
{
    return a >= 0x400d0000 && a < 0x40200000;
}

static void check_where(const uint32_t *trace, int n, uint32_t first, uint32_t second)
{
    uint32_t at[NB_CRASH_AT + 1];
    memset(at, 0xff, sizeof(at));
    nb_crash_where(at, trace, n, code);
    CHECK_INT(at[0], first);
    CHECK_INT(at[1], second);
    CHECK_INT(at[NB_CRASH_AT], UINT32_MAX);
}

static void test_where(void)
{
    static const uint32_t GOOD[12] = {0x400d0001, 0x400d0002, 0x400d0003, 0x400d0004, 0x400d0005, 0x400d0006,
                                      0x400d0007, 0x400d0008, 0x400d0009, 0x400d000a, 0x400d000b, 0x400d000c};
    check_where(GOOD, 12, 0x400d0001, 0x400d0002);
    // A damaged stack: text from it isn't taken, nor what lies behind it.
    static const uint32_t TEXT[4] = {0x400d0001, 0x73736170, 0x400d0003};
    check_where(TEXT, 4, 0x400d0001, 0);
    // A jump to nowhere: who jumped is what counts.
    static const uint32_t NOWHERE[4] = {0xfffffffd, 0x400d0002, 0x400d0003};
    check_where(NOWHERE, 4, 0x400d0002, 0x400d0003);
    static const uint32_t NONE[12] = {0};
    check_where(NONE, 12, 0, 0);
}

// ---- What a device is ------------------------------------------------------------

// The page's test reads the same file, so that a report counts a device as what
// the page shows it as.
static void test_kinds(void)
{
    cJSON *all = file("../fixtures/kinds.json");
    CHECK(cJSON_GetArraySize(all) > 30);
    cJSON *o;
    cJSON_ArrayForEach(o, all)
    {
        cJSON_AddStringToObject(o, "ieee", "00124B00DEADBEEF");
        zb_dev_t *d = zb_dev_from_json(o);
        CHECK(d != NULL);
        if (d) {
            const char *want = cJSON_GetObjectItem(o, "kind")->valuestring;
            if (strcmp(zb_dev_kind(d), want)) {
                char *s = cJSON_PrintUnformatted(o);
                printf("%s\n", s);
                free(s);
            }
            CHECK_STR(zb_dev_kind(d), want);
            zb_dev_free(d);
        }
    }
    cJSON_Delete(all);
}

// ---- Versions and numbers ----------------------------------------------------------

static void test_version(void)
{
    static const struct {
        const char *version, *told;
    } cases[] = {
        {"1.0.0", "1.0.0"},
        {"12.34.567", "12.34.567"},
        {"1.1.0-beta.2", "1.1.0-beta.2"},
        {"999.999.999-beta.999", "999.999.999-beta.999"},
        // What somebody added to a build of their own stays with them.
        {"1.0.0-somebody", "1.0.0"},
        {"1.0.0-beta.2-living-room", "1.0.0-beta.2"},
        {"1.0.0-beta.x", "1.0.0"},
        {"1.0.0-beta.1234", "1.0.0"},
        {"1.0.0+3", "1.0.0"},
        {"1.0", "0.0.0"},
        {"1.0.", "0.0.0"},
        {"1.0.1234", "0.0.0"},
        {"v1.0.0", "0.0.0"},
        {"my-build", "0.0.0"},
        {"", "0.0.0"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char out[USAGE_VERSION_LEN];
        usage_version(cases[i].version, out);
        CHECK_STR(out, cases[i].told);
    }
}

static void test_id(void)
{
    char id[USAGE_ID_LEN];
    usage_make_id(0, 0, id);
    CHECK_STR(id, "1.1"); // never zero
    usage_make_id(2147483646u, 2147483647u, id);
    CHECK_STR(id, "2147483647.1");
    usage_make_id(UINT32_MAX, 846930885u, id);
    CHECK_STR(id, "2.846930886");
}

// ---- When ------------------------------------------------------------------------

#define H 3600
#define D (24 * H)
// 2026-12-26 00:00 in UTC+8.
#define MIDNIGHT 1798214400LL

static usage_when_t shared(void)
{
    return (usage_when_t){
        .share = true,
        .ready = true,
        .version = "1.0.0",
        .sent_version = "1.0.0",
        .sent_at = MIDNIGHT - 10 * H,
        .sent_uptime_s = -1,
        .now = MIDNIGHT + 9 * H,
        .uptime_s = 2 * H,
    };
}

#define DUE(want, ...)                                                                   \
    do {                                                                                 \
        usage_when_t w = shared();                                                       \
        __VA_ARGS__;                                                                     \
        CHECK_INT(usage_due(&w), want);                                                  \
    } while (0)

static void test_due(void)
{
    DUE(USAGE_DAILY, (void)w);
    // Nothing without the choice to share, whatever else is due.
    DUE(USAGE_NONE, w.share = false);
    DUE(USAGE_NONE, w.share = false, w.sent_version = "");
    DUE(USAGE_NONE, w.share = false, w.sent_version = "0.10.0");
    DUE(USAGE_NONE, w.ready = false);
    DUE(USAGE_NONE, w.refused = true);
    DUE(USAGE_DAILY, w.failures = USAGE_MAX_FAILURES - 1);
    DUE(USAGE_NONE, w.failures = USAGE_MAX_FAILURES);

    // Right after the choice; it needs no clock.
    DUE(USAGE_FIRST, w.sent_version = "", w.sent_at = 0);
    DUE(USAGE_FIRST, w.sent_version = "", w.sent_at = 0, w.now = 0, w.uptime_s = 20);
    // Another version, newer or older, before that day's report.
    DUE(USAGE_UPDATE, w.sent_version = "0.10.0");
    DUE(USAGE_UPDATE, w.sent_version = "1.1.0", w.sent_at = w.now - 60);
    DUE(USAGE_UPDATE, w.sent_version = "1.0.0-beta.1");

    // One a day, and the day changes at midnight in UTC+8.
    DUE(USAGE_NONE, w.sent_at = MIDNIGHT, w.now = MIDNIGHT + D - 1);
    DUE(USAGE_DAILY, w.sent_at = MIDNIGHT, w.now = MIDNIGHT + D);
    DUE(USAGE_DAILY, w.sent_at = MIDNIGHT - 1, w.now = MIDNIGHT);
    DUE(USAGE_NONE, w.sent_at = MIDNIGHT - 2, w.now = MIDNIGHT - 1);
    // The time of the last report got lost.
    DUE(USAGE_DAILY, w.sent_at = 0);

    // Without a clock: after an hour, then every 24 hours of uptime.
    DUE(USAGE_NONE, w.now = 0, w.uptime_s = H - 1);
    DUE(USAGE_DAILY, w.now = 0, w.uptime_s = H);
    DUE(USAGE_NONE, w.now = 0, w.sent_uptime_s = H, w.uptime_s = H + D - 1);
    DUE(USAGE_DAILY, w.now = 0, w.sent_uptime_s = H, w.uptime_s = H + D);
    // The clock is set after a report went out without one: still that day's.
    DUE(USAGE_NONE, w.sent_at = MIDNIGHT - 5 * D, w.sent_uptime_s = H, w.uptime_s = 3 * H);
    DUE(USAGE_DAILY, w.sent_at = MIDNIGHT - 5 * D, w.sent_uptime_s = H, w.uptime_s = 11 * H);
}

static void test_day(void)
{
    CHECK_INT(usage_day(MIDNIGHT, 5) - usage_day(MIDNIGHT - 1, 5), 1);
    CHECK_INT(usage_day(MIDNIGHT, 0), usage_day(MIDNIGHT + D - 1, 9 * D));
    // Failures counted before the clock was set don't carry over.
    CHECK_INT(usage_day(0, 0), -1);
    CHECK_INT(usage_day(0, D - 1), -1);
    CHECK_INT(usage_day(0, D), -2);
}

static void test_result(void)
{
    CHECK_INT(usage_result(204), USAGE_SENT);
    CHECK_INT(usage_result(200), USAGE_SENT);
    CHECK_INT(usage_result(400), USAGE_REFUSED);
    CHECK_INT(usage_result(403), USAGE_REFUSED);
    CHECK_INT(usage_result(404), USAGE_REFUSED);
    CHECK_INT(usage_result(429), USAGE_FAILED);
    CHECK_INT(usage_result(0), USAGE_FAILED);
    CHECK_INT(usage_result(302), USAGE_FAILED);
    CHECK_INT(usage_result(503), USAGE_FAILED);
}

static void test_host(void)
{
    char h[64];
    usage_host("https://namibridge32.ctsite.cc/usage/v1", h, sizeof(h));
    CHECK_STR(h, "namibridge32.ctsite.cc");
    usage_host("http://192.0.2.1:8080/usage/v1", h, sizeof(h));
    CHECK_STR(h, "192.0.2.1");
    usage_host("", h, sizeof(h));
    CHECK_STR(h, "");

    // A yes is for one host.
    const char *ours = "https://namibridge32.ctsite.cc/usage/v1";
    CHECK(usage_covers("namibridge32.ctsite.cc", ours));
    CHECK(usage_covers("NamiBridge32.ctsite.cc", ours));
    CHECK(usage_covers("namibridge32.ctsite.cc", "https://namibridge32.ctsite.cc:8443/usage/v2"));
    CHECK(!usage_covers("namibridge32.ctsite.cc", "https://usage.example.net/usage/v1"));
    CHECK(!usage_covers("namibridge32.ctsite.cc", "https://namibridge32.ctsite.cc.example.net/usage/v1"));
    CHECK(!usage_covers("namibridge32.ctsite.cc", "https://namibridge32.ctsite.c/usage/v1"));
    CHECK(!usage_covers("namibridge32.ctsite.cc", "https://example.net/namibridge32.ctsite.cc"));
    CHECK(!usage_covers("namibridge32.ctsite.cc", ""));
    CHECK(!usage_covers("", ours));
}

int main(void)
{
    test_report();
    test_limits();
    test_name();
    test_starts();
    test_where();
    test_kinds();
    test_version();
    test_id();
    test_due();
    test_day();
    test_result();
    test_host();
    return report("usage");
}
