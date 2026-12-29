// SPDX-License-Identifier: GPL-3.0-or-later

#include "nb_web_news.h"

void news_begin(news_t *w, uint32_t since, uint32_t seconds, uint32_t now_ms)
{
    *w = (news_t){.since = since, .begun_ms = now_ms,
                  .wait_ms = (seconds < NEWS_WAIT_MAX_S ? seconds : NEWS_WAIT_MAX_S) * 1000};
}

bool news_due(news_t *w, const nb_bridge_news_t *is, uint32_t now_ms)
{
    // From before a restart, or a device was taken off the list: all of it.
    if (w->since < is->full || w->since > is->rev || is->press > w->since) {
        return true;
    }
    if (!w->news && is->news > w->since) {
        w->news = true;
        w->news_ms = now_ms;
    }
    return (w->news && now_ms - w->news_ms >= NEWS_GATHER_MS) || now_ms - w->begun_ms >= w->wait_ms;
}
