// SPDX-License-Identifier: GPL-3.0-or-later
//
// When somebody who waits for news of the devices gets an answer: plain C, so
// that the host tests run it.

#pragma once

#include "nb_bridge.h"

#define NEWS_WAIT_MAX_S 25
// One thing seldom comes alone: a lamp says its brightness after its power,
// and a scene is many lamps. A press never waits for others.
#define NEWS_GATHER_MS 100

typedef struct {
    uint32_t since;             // what the one who waits has already
    uint32_t begun_ms, wait_ms;
    bool news;                  // there is some, seen first at
    uint32_t news_ms;
} news_t;

void news_begin(news_t *w, uint32_t since, uint32_t seconds, uint32_t now_ms);
// Asked over and over with how far the list has got; true once it is time.
bool news_due(news_t *w, const nb_bridge_news_t *is, uint32_t now_ms);
