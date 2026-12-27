// SPDX-License-Identifier: GPL-3.0-or-later
//
// nb_ring: lines in a ring of bytes, the oldest making room for the newest.
// Plain C, for the log and for the messages of MQTT; whoever uses it keeps
// others out meanwhile.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t seq;        // increases by one per line, never reused while running
    int64_t epoch;       // Unix time when logged, 0 when the clock was not set
    uint32_t uptime_s;   // seconds since start when logged
    char level;          // 'I', 'W' or 'E'
    const char *tag;
    const char *msg;     // without a trailing newline
} nb_log_line_t;

typedef struct {
    uint8_t *buf;        // NULL: keeps nothing
    size_t size;
    size_t head;         // where the next line starts
    size_t tail;         // the oldest line
    size_t used;
    uint32_t seq;        // of the newest line; goes on when the buffer changes
    uint32_t count;
} nb_ring_t;

// A line that is larger than the whole ring is left out.
void nb_ring_add(nb_ring_t *r, char level, uint32_t uptime_s, uint32_t epoch, const char *tag, size_t tag_len,
                 const char *msg, size_t msg_len);

// The oldest line with a seq above `after` (of all, if there never was one so
// high: whoever asks was reading before a restart), in `text`, which `line` points
// into; what doesn't fit there is cut, and what can't be shown is a space.
// False when there is none.
bool nb_ring_next(const nb_ring_t *r, uint32_t after, nb_log_line_t *line, char *text, size_t text_len);

// On to another buffer, which has room for what is kept, or to none.
void nb_ring_move(nb_ring_t *r, uint8_t *buf, size_t size);

// Cut a string at `max` bytes without splitting a UTF-8 sequence.
size_t nb_utf8_cut(const char *s, size_t len, size_t max);

#ifdef __cplusplus
}
#endif
