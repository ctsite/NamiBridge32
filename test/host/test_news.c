// SPDX-License-Identifier: GPL-3.0-or-later
//
// When somebody who waits for news of the devices gets an answer
// (nb_web_news.c). The rest, with real connections, is in the emulator's test.

#include "check.h"
#include "nb_web_news.h"

// After how long it is time, asked every 20 ms as the bridge's task does; -1
// when not within 40 seconds. What happens meanwhile is in `then`, from
// `then_ms` on.
static int after(news_t *w, uint32_t begun, const nb_bridge_news_t *is, const nb_bridge_news_t *then, uint32_t then_ms)
{
    for (uint32_t t = 0; t < 40000; t += 20) {
        if (news_due(w, then && t >= then_ms ? then : is, begun + t)) {
            return (int)t;
        }
    }
    return -1;
}

static void from(uint32_t begun)
{
    const nb_bridge_news_t is = {.rev = 500, .full = 400, .news = 490, .press = 450};
    news_t w;
    // Nothing happens: when the time is up, and never later than 25 seconds.
    news_begin(&w, 500, 3, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 3000);
    news_begin(&w, 500, 25, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 25000);
    news_begin(&w, 500, 26, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 25000);
    news_begin(&w, 500, 4294967295u, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 25000);
    // What was heard only is there already, or comes: nobody is woken.
    news_begin(&w, 490, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 5000);
    const nb_bridge_news_t heard = {.rev = 540, .full = 400, .news = 490, .press = 450};
    news_begin(&w, 500, 5, begun);
    CHECK(after(&w, begun, &is, &heard, 1000) == 5000);
    // News: a moment later, since more may come with it.
    const nb_bridge_news_t news = {.rev = 501, .full = 400, .news = 501, .press = 450};
    news_begin(&w, 500, 5, begun);
    CHECK(after(&w, begun, &is, &news, 1000) == 1100);
    // There before somebody began to wait.
    news_begin(&w, 489, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 100);
    // Never later because more and more comes.
    news_begin(&w, 500, 25, begun);
    int t = 0;
    for (nb_bridge_news_t more = news; !news_due(&w, &more, begun + (uint32_t)t) && t < 30000; t += 20) {
        more.news = ++more.rev;
    }
    CHECK(t == 100);
    // Its time is up while it waits for more.
    news_begin(&w, 500, 1, begun);
    CHECK(after(&w, begun, &is, &news, 960) == 1000);
    // A press goes at once, news waiting or not.
    const nb_bridge_news_t press = {.rev = 502, .full = 400, .news = 502, .press = 502};
    news_begin(&w, 500, 5, begun);
    CHECK(after(&w, begun, &is, &press, 1000) == 1000);
    news_begin(&w, 500, 5, begun);
    CHECK(!news_due(&w, &news, begun) && news_due(&w, &press, begun + 20));
    news_begin(&w, 449, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 0);
    news_begin(&w, 450, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 100);
    // A device was removed, or the bridge started anew: everything, at once.
    const nb_bridge_news_t gone = {.rev = 501, .full = 501, .news = 490, .press = 450};
    news_begin(&w, 500, 5, begun);
    CHECK(after(&w, begun, &is, &gone, 1000) == 1000);
    news_begin(&w, 399, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 0);
    news_begin(&w, 501, 5, begun);
    CHECK(after(&w, begun, &is, NULL, 0) == 0);
}

int main(void)
{
    from(1000);
    from(0);
    from(0xFFFFFFF0u);  // the clock begins again at 0 after 49.7 days
    from(0xFFFFFFFFu - 1050);
    return report("test_news");
}
