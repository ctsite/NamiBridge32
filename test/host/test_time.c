// SPDX-License-Identifier: GPL-3.0-or-later
//
// Time zones as the page writes them, the next change of the clock, and
// sunrise and sunset on both sides of one.

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "check.h"
#include "nb_net_rules.h"
#include "nb_rules.h"

#define CHECK_INT(got, want)                                                                                           \
    do {                                                                                                               \
        long long g_ = (long long)(got), w_ = (long long)(want);                                                       \
        checks++;                                                                                                      \
        if (g_ != w_) {                                                                                                \
            failed++;                                                                                                  \
            printf("%s:%d: %lld, not %lld\n", __FILE__, __LINE__, g_, w_);                                             \
        }                                                                                                              \
    } while (0)

static void zone(const char *rule)
{
    CHECK(netr_tz_rule(rule));
    setenv("TZ", rule, 1);
    tzset();
}

// 2026 in Berlin, New York, on Lord Howe Island (half an hour) and in Sydney,
// where summer goes over the turn of the year.
#define BERLIN "<+01>-1<+02>,M3.5.0,M10.5.0/3"

static void change(const char *rule, int64_t now, int was, int64_t want, int offset)
{
    int64_t at = 0;
    int to = 0;
    zone(rule);
    CHECK_INT(netr_tz_offset(now), was);
    CHECK(netr_tz_change(now, &at, &to));
    CHECK_INT(at, want);
    CHECK_INT(to, offset);
    CHECK_INT(netr_tz_offset(at - 1), was);
    CHECK_INT(netr_tz_offset(at), offset);
}

int main(void)
{
    int64_t at;
    int to, rise, set;
    // The bridge's name, with its capitals as they were typed.
    char name[NETR_HOST_MAX + 1];
    CHECK(netr_hostname("NamiBridge-A1", name) && !strcmp(name, "NamiBridge-A1"));
    CHECK(netr_hostname("z", name) && netr_hostname("ABCDEFGHIJKLMNOPQRSTUVWXYZ012345", name));
    CHECK(!netr_hostname("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456", name) && !netr_hostname("", name) && !netr_hostname(NULL, name));
    CHECK(!netr_hostname("-a", name) && !netr_hostname("a-", name) && !netr_hostname("a b", name) && !netr_hostname("a_b", name));
    CHECK(!netr_hostname("a.b", name) && !netr_hostname("caf\xC3\xA9", name));
    zone("<+08>-8");
    CHECK_INT(netr_tz_offset(1798070400), 480);
    CHECK(!netr_tz_change(1798070400, &at, &to));
    zone("<-0330>3:30");
    CHECK_INT(netr_tz_offset(1798070400), -210);

    change(BERLIN, 1767225600, 60, 1774746000, 120);                 // 2026-03-29 01:00 UTC
    change(BERLIN, 1774745999, 60, 1774746000, 120);                 // one second before
    change(BERLIN, 1774746000, 120, 1792890000, 60);                 // 2026-10-25 01:00 UTC
    change(BERLIN, 1792890000, 60, 1806195600, 120);                 // 2027-03-28
    change("<-05>5<-04>,M3.2.0,M11.1.0", 1767225600, -300, 1772953200, -240);
    change("<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", 1767225600, 660, 1775314800, 630);
    change("<+10>-10<+11>,M10.1.0,M4.1.0/3", 1798070400, 660, 1806768000, 600);

    // Sunrise in Berlin the day before and the day after: an hour later by
    // the clock, less the two or three minutes the day has grown.
    int before, after, dusk;
    zone(BERLIN);
    CHECK(nb_sun(52.5, 13.4, 1774695600, netr_tz_offset(1774695600) * 60, &before, &dusk)); // 28 March, noon
    CHECK(nb_sun(52.5, 13.4, 1774778400, netr_tz_offset(1774778400) * 60, &after, &set));   // 29 March, noon
    CHECK(before >= 5 * 60 + 47 && before <= 5 * 60 + 53);
    CHECK(after - before >= 56 && after - before <= 59);
    CHECK(set - dusk >= 60 && set - dusk <= 63);
    // Taipei in midwinter: 06:35 and 17:09.
    CHECK(nb_sun(25.03, 121.56, 1798084800, 8 * 3600, &rise, &set));
    CHECK(abs(rise - (6 * 60 + 35)) <= 2 && abs(set - (17 * 60 + 9)) <= 2);
    CHECK(!nb_sun(69.65, 18.96, 1798084800, 3600, &rise, &set)); // Tromsø has no day then

    CHECK(!netr_tz_rule("") && !netr_tz_rule("CST-8; rm") && !netr_tz_rule(NULL));
    CHECK(netr_tz_name("America/Argentina/Buenos_Aires") && !netr_tz_name("<b>"));
    return report("test_time");
}
