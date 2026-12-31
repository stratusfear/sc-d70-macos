// Bytes waiting for USB. Not thread safe; the link guards it.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { kQueueSize = 256 * 1024 };

typedef struct {
    uint8_t bytes[kQueueSize];
    size_t start, count;
} Queue;

void QueueClear(Queue *q);

// All or nothing: false when there is no room for all of it.
bool QueuePut(Queue *q, const uint8_t *bytes, size_t count);

// Takes up to max bytes, oldest first.
size_t QueueTake(Queue *q, uint8_t *bytes, size_t max);
