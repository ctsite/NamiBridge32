// SPDX-License-Identifier: GPL-3.0-or-later
//
// The ring that keeps the log and MQTT's messages, against a plain list.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "nb_ring.h"

#define MANY 5000

static struct {
    char tag[256], msg[600];
    char level;
} was[MANY + 1];

static char text[1000];

// Reads on from `after` as a page does, and says how many lines there were.
static uint32_t read_on(const nb_ring_t *r, uint32_t after)
{
    nb_log_line_t l;
    uint32_t n = 0, seq = after;
    if (after > r->seq) { // a number from before a restart: all of them
        CHECK(nb_ring_next(r, after, &l, text, sizeof(text)) == (r->count > 0));
        after = seq = 0;
    }
    while (nb_ring_next(r, seq, &l, text, sizeof(text))) {
        if (n || after + 1 >= r->seq - r->count + 1) {
            CHECK(l.seq == seq + 1);
        }
        seq = l.seq;
        n++;
        CHECK(l.level == was[seq].level && !strcmp(l.tag, was[seq].tag) && !strcmp(l.msg, was[seq].msg));
        CHECK(l.uptime_s == seq * 3 && l.epoch == 4000000000u);
    }
    CHECK(seq == (r->seq > after ? r->seq : after));
    return n;
}

static void like_a_list(size_t size)
{
    nb_ring_t r = {0};
    nb_log_line_t l;
    nb_ring_add(&r, 'I', 0, 0, "x", 1, "y", 1);
    CHECK(!r.seq && !nb_ring_next(&r, 0, &l, text, sizeof(text)));
    nb_ring_move(&r, malloc(size), size);
    CHECK(!nb_ring_next(&r, 0, &l, text, sizeof(text)) && read_on(&r, 0) == 0);
    for (uint32_t i = 1; i <= MANY; i++) {
        size_t a = (size_t)rand() % 20, b = (size_t)rand() % (size > 700 ? 500 : 60);
        for (size_t k = 0; k < a; k++) {
            was[i].tag[k] = (char)('a' + rand() % 26);
        }
        for (size_t k = 0; k < b; k++) {
            was[i].msg[k] = (char)(' ' + rand() % 90);
        }
        was[i].tag[a] = was[i].msg[b] = '\0';
        was[i].level = "IWERSrs"[rand() % 7];
        nb_ring_add(&r, was[i].level, i * 3, 4000000000u, was[i].tag, a, was[i].msg, b);
        CHECK(r.seq == i && r.count && r.used <= r.size && r.head < r.size && r.tail < r.size);
        if (i % 7 == 0) {
            CHECK(read_on(&r, 0) == r.count);
            uint32_t from = (uint32_t)rand() % (i + 3);
            uint32_t n = read_on(&r, from);
            CHECK(n == (from > i || i - from > r.count ? r.count : i - from));
        }
        if (i == MANY / 2) {
            // On to more room, with everything in it.
            uint8_t *old = r.buf;
            uint32_t n = r.count;
            nb_ring_move(&r, malloc(size * 2 + 5), size * 2 + 5);
            free(old);
            CHECK(r.count == n && read_on(&r, 0) == n);
        }
    }
    // Larger than all of it: left out, and nothing else is lost.
    uint32_t n = r.count, seq = r.seq;
    char *big = calloc(1, 70000);
    nb_ring_add(&r, 'I', 0, 0, "x", 1, big, r.size);
    nb_ring_add(&r, 'I', 0, 0, "x", 1, big, 70000);
    nb_ring_add(&r, 'I', 0, 0, big, 300, "y", 1);
    CHECK(r.count == n && r.seq == seq && read_on(&r, 0) == n);
    free(big);
    // Off and on again: the numbers go on, or a page would wait for old ones.
    uint8_t *old = r.buf;
    nb_ring_move(&r, NULL, 0);
    free(old);
    CHECK(!nb_ring_next(&r, 0, &l, text, sizeof(text)) && r.seq == seq);
    nb_ring_move(&r, malloc(size), size);
    nb_ring_add(&r, 'I', 1, 0, "x", 1, "y", 1);
    CHECK(nb_ring_next(&r, 0, &l, text, sizeof(text)) && l.seq == seq + 1 && l.epoch == 0 && !strcmp(l.msg, "y"));
    // Somebody who read on before a restart, when the numbers were higher.
    CHECK(!nb_ring_next(&r, r.seq, &l, text, sizeof(text)));
    CHECK(nb_ring_next(&r, r.seq + 1, &l, text, sizeof(text)) && l.seq == seq + 1);
    CHECK(nb_ring_next(&r, UINT32_MAX, &l, text, sizeof(text)) && l.seq == seq + 1);
    free(r.buf);
}

int main(void)
{
    static const size_t SIZE[] = {101, 256, 1000, 4096, 16384};
    for (size_t i = 0; i < sizeof(SIZE) / sizeof(SIZE[0]); i++) {
        like_a_list(SIZE[i]);
    }

    // What is written to MQTT may be anything.
    uint8_t buf[200];
    nb_ring_t r = {0};
    nb_log_line_t l;
    nb_ring_move(&r, buf, sizeof(buf));
    nb_ring_add(&r, 'R', 0, 0, "a\nb", 3, "1\0" "2\t3\x7F\xFF", 7);
    CHECK(nb_ring_next(&r, 0, &l, text, sizeof(text)) && !strcmp(l.tag, "a b") && !strcmp(l.msg, "1 2 3 \xFF"));
    // Too little room for the reader: cut, never beyond its end.
    for (size_t room = 0; room < 14; room++) {
        memset(text, 'x', sizeof(text));
        bool found = nb_ring_next(&r, 0, &l, text, room);
        CHECK(found == (room >= 2) && text[room] == 'x');
        CHECK(!found || strlen(l.tag) + strlen(l.msg) + 2 == (room > 12 ? 12 : room));
    }

    CHECK(nb_utf8_cut("abc", 3, 5) == 3 && nb_utf8_cut("abc", 3, 2) == 2);
    CHECK(nb_utf8_cut("\xE4\xBD\xA0\xE5\xA5\xBD", 6, 5) == 3 && nb_utf8_cut("\xE4\xBD\xA0\xE5\xA5\xBD", 6, 3) == 3);
    CHECK(nb_utf8_cut("\x80\x80\x80", 3, 2) == 0);
    return report("test_ring");
}
