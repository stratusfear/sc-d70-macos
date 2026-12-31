#include "Queue.h"
#include <string.h>

void QueueClear(Queue *q) { q->start = q->count = 0; }

bool QueuePut(Queue *q, const uint8_t *bytes, size_t count) {
    if (count > kQueueSize - q->count) return false;
    const size_t at    = (q->start + q->count) % kQueueSize;
    const size_t first = count < kQueueSize - at ? count : kQueueSize - at;
    memcpy(q->bytes + at, bytes, first);
    memcpy(q->bytes, bytes + first, count - first);
    q->count += count;
    return true;
}

size_t QueueTake(Queue *q, uint8_t *bytes, size_t max) {
    const size_t count = max < q->count ? max : q->count;
    const size_t first = count < kQueueSize - q->start ? count : kQueueSize - q->start;
    memcpy(bytes, q->bytes + q->start, first);
    memcpy(bytes + first, q->bytes, count - first);
    q->start = (q->start + count) % kQueueSize;
    q->count -= count;
    return count;
}
