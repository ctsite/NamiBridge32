// SPDX-License-Identifier: GPL-3.0-or-later
//
// zb_twins.c alone: what a device says comes over Zigbee and by its router, in
// any order and a while apart, and each word of it counts once.

#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "zb_twins.h"
#include "zb_zcl.h"

static const uint8_t DEV[8] = {1, 2, 3, 4, 5, 6, 7, 8};

// A report of Power, with the device's own number.
static bool word(uint8_t ep, uint8_t seq, uint8_t on, uint32_t at_ms, bool relayed, bool keep)
{
    const uint8_t zcl[] = {0x18, seq, ZCL_REPORT, 0, 0, 0x10, on};
    tw_said_t m = {.ep = ep, .cluster = 6, .zcl = zcl, .len = sizeof(zcl), .at_ms = at_ms};
    memcpy(m.ieee, DEV, 8);
    return tw_news(&m, relayed, keep);
}

static void plain(void)
{
    tw_reset();
    CHECK(word(1, 10, 1, 1000, false, true));
    CHECK(!word(1, 10, 1, 1040, true, true));       // the same by the router
    CHECK(!word(1, 10, 1, 1400, true, true));       // and told again
    CHECK(word(2, 10, 1, 1040, true, true));        // another key
    CHECK(word(1, 11, 0, 3000, true, true));        // now the router is first
    CHECK(!word(1, 11, 0, 3000, false, true));
    CHECK(word(1, 12, 1, 5000, false, true));
    CHECK(!word(1, 11, 0, 4900, true, true));       // older than what was used
    CHECK(word(1, 13, 1, 5100, false, true));       // pressed twice, the same twice: by one way both count
    CHECK(word(1, 13, 1, 5200, false, true));
    // One of the two was held up.
    CHECK(word(1, 20, 0, 7000, true, true) && !word(1, 20, 0, 10800, false, true));
    CHECK(word(1, 21, 1, 12000, false, true) && !word(1, 21, 1, 8000, true, true));
    // Only asked, it counts as not yet used.
    CHECK(word(1, 22, 0, 13000, true, false) && word(1, 22, 0, 13000, true, true) && !word(1, 22, 0, 13000, true, true));
    // The number begins anew after 255.
    CHECK(word(1, 255, 1, 40000, false, true) && word(1, 0, 0, 40100, true, true) && !word(1, 255, 1, 40200, false, true));
    // After a restart of the device its numbers are anything.
    CHECK(word(1, 200, 1, 60000, false, true) && word(1, 3, 0, 90000, true, true));
    tw_reset();
    CHECK(word(1, 3, 0, 90000, true, false));
}

// A key pressed at random. The two ways lose, delay and repeat what it says,
// each keeping its order. Whatever is used has to go forward, each word once.
static void any(unsigned seed)
{
    srand(seed);
    tw_reset();
    enum { WORDS = 40, COPIES = WORDS * 3 };
    typedef struct { uint32_t due, at; int word; bool relayed; } copy_t;
    copy_t c[COPIES];
    int n = 0;
    uint32_t t = 100000, due[2] = {0, 0};
    uint8_t first = (uint8_t)rand();
    for (int i = 0; i < WORDS; i++) {
        t += 80 + (uint32_t)rand() % 3000;
        for (int way = 0; way < 2; way++) {
            if (rand() % 6 == 0) {
                continue;
            }
            // Over Zigbee it may take three tries.
            const uint32_t d = t + (uint32_t)rand() % (!way && rand() % 8 == 0 ? 4800 : 900);
            due[way] = d > due[way] ? d : due[way] + 1;
            c[n++] = (copy_t){.due = due[way], .at = t, .word = i, .relayed = way};
            if (way && rand() % 4 == 0) {
                due[way] += 1 + (uint32_t)rand() % 300;
                c[n++] = (copy_t){.due = due[way], .at = t, .word = i, .relayed = true};
            }
        }
    }
    int last = -1, used = 0;
    for (int done = 0; done < n; done++) {
        int k = -1;
        for (int i = 0; i < n; i++) {
            k = c[i].word >= 0 && (k < 0 || c[i].due < c[k].due) ? i : k;
        }
        // One over Zigbee has the time it came, one by the router when it was said.
        if (word(1, (uint8_t)(first + c[k].word), c[k].word & 1, c[k].relayed ? c[k].at : c[k].due, c[k].relayed, true)) {
            CHECK(c[k].word > last);
            last = c[k].word;
            used++;
        }
        c[k].word = -1;
    }
    CHECK(used > WORDS / 2);
}

// A door says "open", and nothing for weeks, until 2^31 ms are over and more: what
// it says then is news, whichever way it comes first.
static void weeks(void)
{
    for (uint32_t h = 1; h <= 1300; h++) {
        for (int way = 0; way < 2; way++) {
            uint32_t t = 5000;
            tw_reset();
            CHECK(word(1, 10, 1, t, !way, true));
            for (uint32_t i = 0; i < h; i++) {
                t += 3600000;
                tw_tick(t);
            }
            CHECK(word(1, 11, 0, t - 300, way, true) && !word(1, 11, 0, t, !way, true));
        }
    }
    // Within the minute that a router keeps something, nothing is forgotten.
    tw_reset();
    CHECK(word(1, 10, 1, 1000, false, true));
    tw_tick(100000);
    CHECK(!word(1, 9, 0, 500, true, true));
}

// Many keys: the table is full, and nothing of that breaks. And odd messages.
static void much(void)
{
    tw_reset();
    for (int i = 0; i < 4000; i++) {
        const int len = rand() % 12;
        uint8_t *zcl = malloc(len ? (size_t)len : 1);
        for (int k = 0; k < len; k++) {
            zcl[k] = (uint8_t)rand();
        }
        tw_said_t m = {.ep = (uint8_t)(rand() % 50), .cluster = (uint16_t)(rand() % 3), .zcl = zcl, .len = (uint8_t)len, .at_ms = (uint32_t)rand()};
        tw_news(&m, rand() & 1, rand() & 1);
        free(zcl);
    }
    tw_reset();
}

int main(void)
{
    plain();
    for (unsigned i = 1; i <= 4000; i++) {
        any(i);
    }
    weeks();
    much();
    return report("test_twins");
}
