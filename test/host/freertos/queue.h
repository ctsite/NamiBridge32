// SPDX-License-Identifier: GPL-3.0-or-later
//
// In place of FreeRTOS: a queue for one thread.

#pragma once

#include <stdlib.h>
#include <string.h>

typedef struct {
    size_t size, n, max;
    unsigned char data[];
} *QueueHandle_t;

static inline QueueHandle_t xQueueCreate(size_t max, size_t size)
{
    QueueHandle_t q = calloc(1, sizeof(*q) + max * size);
    if (q) {
        q->size = size;
        q->max = max;
    }
    return q;
}

static inline int xQueueSend(QueueHandle_t q, const void *item, int wait)
{
    (void)wait;
    if (q->n == q->max) {
        return 0;
    }
    memcpy(q->data + q->n++ * q->size, item, q->size);
    return 1;
}

static inline int xQueueReceive(QueueHandle_t q, void *item, int wait)
{
    (void)wait;
    if (!q->n) {
        return 0;
    }
    memcpy(item, q->data, q->size);
    memmove(q->data, q->data + q->size, --q->n * q->size);
    return 1;
}
