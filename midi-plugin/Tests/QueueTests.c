#include "../Sources/Activity.h"
#include "../Sources/Queue.h"
#include "Check.h"
#include <stdlib.h>
#include <string.h>

static void TestQueue(void) {
    Queue *q = malloc(sizeof *q);
    QueueClear(q);
    uint8_t out[64];
    CHECK(QueueTake(q, out, 64) == 0);
    CHECK(QueuePut(q, (const uint8_t *)"abcdef", 6));
    CHECK(QueueTake(q, out, 4) == 4 && memcmp(out, "abcd", 4) == 0);
    CHECK(QueueTake(q, out, 64) == 2 && memcmp(out, "ef", 2) == 0);

    // All or nothing, up to the last byte.
    uint8_t *big = calloc(1, kQueueSize + 1);
    CHECK(!QueuePut(q, big, kQueueSize + 1));
    CHECK(QueuePut(q, big, kQueueSize - 1));
    CHECK(!QueuePut(q, big, 2) && QueuePut(q, big, 1) && !QueuePut(q, big, 1));
    QueueClear(q);
    CHECK(QueueTake(q, out, 64) == 0);
    free(big);

    // Long use, across the end of the memory many times.
    uint32_t put = 0, took = 0;
    bool ok = true;
    srandom(1);
    for (int i = 0; i < 100000; i++) {
        uint32_t words[600];
        const size_t n = (size_t)random() % 600;
        for (size_t k = 0; k < n; k++)
            words[k] = put + (uint32_t)k;
        if (QueuePut(q, (uint8_t *)words, 4 * n)) put += (uint32_t)n;
        const size_t got = QueueTake(q, (uint8_t *)words, 4 * ((size_t)random() % 600));
        for (size_t k = 0; k < got / 4; k++)
            ok = ok && words[k] == took++;
    }
    CHECK(ok && took > 20000000);
    free(q);
}

static void TestActivity(void) {
    CHECK(ActivityIn((const uint8_t[]){0x90, 60, 100}, 3));
    CHECK(ActivityIn((const uint8_t[]){0xF0}, 1) && ActivityIn((const uint8_t[]){0xFA}, 1));
    CHECK(!ActivityIn((const uint8_t[]){0xF8, 0xFE, 0xF8}, 3) && !ActivityIn(NULL, 0));
    CHECK(ActivityIn((const uint8_t[]){0xF8, 0x3C}, 2));

    Activity a = {0};
    CHECK(ActivityWait(&a, 0) < 0);
    ActivityMark(&a);
    CHECK(ActivityWait(&a, 0.1) == 0);  // At once, even just after the clock's zero.
    ActivityPosted(&a, 0.1);
    CHECK(ActivityWait(&a, 0.2) < 0);
    ActivityMark(&a);  // Later ones wait out the second, and are not lost.
    CHECK(ActivityWait(&a, 0.35) > 0.74 && ActivityWait(&a, 0.35) < 0.76);
    CHECK(ActivityWait(&a, 1.2) == 0);
    ActivityPosted(&a, 1.2);
    ActivityMark(&a);
    CHECK(ActivityWait(&a, 500) == 0);
}

int main(void) {
    TestQueue();
    TestActivity();
    return Report("queue and activity");
}
