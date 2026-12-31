#include "../Sources/Link.h"
#include "Check.h"
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// MARK: A unit made of memory

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    bool present, isOpen, blocked, aborted;
    int notReady, opens, closes;
    uint8_t out[1 << 20], in[64];
    size_t outCount, inCount;
    // What the link reported.
    uint8_t got[64], gotCable;
    size_t gotCount;
    int activity, drops, logs;
} u = {.lock = PTHREAD_MUTEX_INITIALIZER, .changed = PTHREAD_COND_INITIALIZER};

#define LOCKED(...)                                                                                \
    do {                                                                                           \
        pthread_mutex_lock(&u.lock);                                                               \
        __VA_ARGS__;                                                                               \
        pthread_cond_broadcast(&u.changed);                                                        \
        pthread_mutex_unlock(&u.lock);                                                             \
    } while (0)

static USBResult Open(void *c) {
    (void)c;
    USBResult r;
    LOCKED(r                           = !u.present       ? kUSBAbsent
                                         : u.notReady > 0 ? (u.notReady--, kUSBNotReady)
                                                          : kUSBOpen;
           if (r == kUSBOpen) u.isOpen = true, u.aborted = false, u.opens++);
    return r;
}
static bool Write(void *c, const uint8_t *bytes, size_t count) {
    (void)c;
    pthread_mutex_lock(&u.lock);
    // An abort ends only what is waiting, as on the real thing.
    u.aborted = false;
    while (u.blocked && u.present && !u.aborted)
        pthread_cond_wait(&u.changed, &u.lock);
    const bool ok = u.isOpen && u.present && !u.aborted;
    if (ok) {
        memcpy(u.out + u.outCount, bytes, count);
        u.outCount += count;
    }
    pthread_mutex_unlock(&u.lock);
    return ok;
}
static long Read(void *c, uint8_t *bytes, size_t size) {
    (void)c;
    (void)size;
    pthread_mutex_lock(&u.lock);
    u.aborted = false;
    while (u.inCount == 0 && u.present && !u.aborted)
        pthread_cond_wait(&u.changed, &u.lock);
    const long n = u.present && !u.aborted ? (long)u.inCount : -1;
    if (n > 0) memcpy(bytes, u.in, u.inCount);
    u.inCount = 0;
    pthread_mutex_unlock(&u.lock);
    return n;
}
static void Abort(void *c) {
    (void)c;
    LOCKED(u.aborted = true);
}
static void Close(void *c) {
    (void)c;
    LOCKED(u.isOpen = false; u.closes++);
}
static void Received(void *c, int cable, const uint8_t *midi, size_t count) {
    (void)c;
    LOCKED(u.gotCable = (uint8_t)cable; memcpy(u.got + u.gotCount, midi, count);
           u.gotCount += count);
}
static void Activity(void *c) {
    (void)c;
    LOCKED(u.activity++);
}
static void Log(void *c, const char *text) {
    (void)c;
    LOCKED(u.logs++; if (strstr(text, "dropped")) u.drops++);
}

// MARK: Helpers

static double Now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

#define SOON(cond)                                                                                 \
    do {                                                                                           \
        bool ok = false;                                                                           \
        for (int i = 0; i < 400 && !ok; i++) {                                                     \
            LOCKED(ok = (cond));                                                                   \
            if (!ok) usleep(5000);                                                                 \
        }                                                                                          \
        CHECK(ok && #cond);                                                                        \
    } while (0)
#define NOW(cond)                                                                                  \
    do {                                                                                           \
        bool ok;                                                                                   \
        LOCKED(ok = (cond));                                                                       \
        CHECK(ok && #cond);                                                                        \
    } while (0)

static Link *BeginWith(bool present, int notReady, double hold, double drain) {
    LOCKED(u.present = present; u.notReady = notReady; u.isOpen = u.blocked = u.aborted = false;
           u.opens = u.closes = u.activity = u.drops = u.logs = 0;
           u.outCount = u.inCount = u.gotCount = 0);
    const USB usb           = {Open, Write, Read, Abort, Close, NULL};
    const LinkEvents events = {Received, Activity, Log, NULL};
    const LinkSetup setup   = {.cables       = 3,
                               .activeOut    = 1 << 0 | 1 << 1,
                               .activeIn     = 1 << 2,
                               .hold         = hold,
                               .retryHolding = 0.01,
                               .retry        = 0.05,
                               .drain        = drain};
    Link *link              = LinkCreate(usb, events, setup);
    CHECK(link != NULL && LinkStart(link));
    return link;
}
// Short limits, for tests that reach them.
static Link *Begin(bool present, int notReady) { return BeginWith(present, notReady, 0.3, 0.6); }
// The plug-in's own limits, for tests in which everything must arrive. A slow
// or busy Mac, such as GitHub's, can take longer than the short ones.
static Link *BeginPatient(int notReady) { return BeginWith(true, notReady, 3, 5); }
static void End(Link *link) {
    LinkStop(link);
    LinkDestroy(link);
    NOW(u.opens == u.closes && !u.isOpen);
}
static void Note(Link *link, int cable, uint8_t note) {
    LinkSend(link, cable, (const uint8_t[]){0x90, note, 1}, 3);
}
static bool OutIs(const uint8_t *want, size_t count) {
    return u.outCount == count && memcmp(u.out, want, count) == 0;
}

// MARK: Tests

static void HoldsWhileConnecting(void) {
    Link *link = BeginPatient(5);
    LinkSend(link, 0, (const uint8_t[]){0xF0, 1}, 2);  // Cut in two, as players do.
    LinkSend(link, 0, (const uint8_t[]){2, 0xF7}, 2);
    Note(link, 1, 60);
    static const uint8_t want[] = {0x04, 0xF0, 1, 2, 0x05, 0xF7, 0, 0, 0x19, 0x90, 60, 1};
    SOON(OutIs(want, sizeof want));
    NOW(u.drops == 0);
    End(link);
}

static void SendsEverythingIfStoppedWhileConnecting(void) {
    Link *link = BeginPatient(8);
    Note(link, 0, 60);
    LinkStop(link);
    NOW(u.outCount == 4);
    End(link);
}

static void DropsForAnAbsentUnit(void) {
    Link *link = Begin(false, 0);
    usleep(50000);
    Note(link, 0, 60);
    SOON(u.activity == 1);  // It still counts: someone is playing.
    LOCKED(u.present = true);
    SOON(u.isOpen);
    usleep(20000);
    Note(link, 0, 61);
    SOON(u.outCount == 4 && u.out[2] == 61);
    End(link);
}

static void HoldsOnlyForAWhile(void) {
    Link *link = Begin(true, 1000000);
    Note(link, 0, 60);
    SOON(u.drops == 1);
    LOCKED(u.notReady = 0);
    SOON(u.isOpen);
    usleep(20000);
    Note(link, 0, 61);
    SOON(u.outCount == 4 && u.out[2] == 61);
    End(link);
}

static void RecoversFromAPowerCycle(void) {
    Link *link = Begin(true, 0);
    SOON(u.isOpen);
    usleep(20000);
    LinkSend(link, 0, (const uint8_t[]){0xF0, 1, 2, 3, 4}, 5);
    SOON(u.outCount == 4);
    LOCKED(u.present = false);
    SOON(!u.isOpen && u.closes == 1);
    LinkSend(link, 0, (const uint8_t[]){5, 6}, 2);
    LOCKED(u.present = true; u.outCount = 0);
    SOON(u.isOpen);
    usleep(20000);
    LinkSend(link, 0, (const uint8_t[]){7, 0xF7, 0xC0, 9}, 4);
    SOON(OutIs((const uint8_t[]){0x0C, 0xC0, 9, 0}, 4));  // Nothing of the cut message.
    End(link);
}

static void DropsWhenFull(void) {
    Link *link = Begin(true, 0);
    SOON(u.isOpen);
    LOCKED(u.blocked = true);
    uint8_t big[3000];
    for (size_t i = 0; i < sizeof big; i += 3)
        memcpy(big + i, (const uint8_t[]){0x90, 60, 1}, 3);
    usleep(20000);
    for (int i = 0; i < 100; i++)
        LinkSend(link, 0, big, sizeof big);  // 400,000 bytes of USB data.
    LOCKED(u.blocked = false);
    SOON(u.drops == 1);
    usleep(50000);
    NOW(u.outCount > 200000 && u.outCount <= 256 * 1024 + 32 && u.outCount % 4000 == 0);
    LOCKED(u.outCount = 0);
    Note(link, 2, 62);
    SOON(OutIs((const uint8_t[]){0x29, 0x90, 62, 1}, 4));
    End(link);
}

static void StopSendsWhatIsQueued(void) {
    Link *link = BeginPatient(0);
    SOON(u.isOpen);
    LOCKED(u.blocked = true);
    usleep(20000);
    for (int i = 0; i < 1000; i++)
        Note(link, 0, 60);
    LOCKED(u.blocked = false);
    LinkStop(link);
    NOW(u.outCount == 4000 && u.drops == 0);
    End(link);
}

static void StopGivesUpOnAStuckUnit(void) {
    Link *link = Begin(true, 0);
    SOON(u.isOpen);
    LOCKED(u.blocked = true);
    usleep(20000);
    for (int i = 0; i < 1000; i++)
        Note(link, 0, 60);
    double t = Now();
    LinkStop(link);
    t = Now() - t;
    CHECK(t > 0.5 && t < 1.2);
    NOW(u.drops == 1 && u.outCount == 0);
    End(link);
}

static void StopIsQuickWhenIdle(void) {
    for (int present = 0; present < 2; present++) {
        Link *link = Begin(present, 0);
        if (present) SOON(u.isOpen);
        usleep(50000);
        double t = Now();
        LinkStop(link);
        CHECK(Now() - t < 0.2);
        // The server stops and starts the plug-in around sleep.
        CHECK(LinkStart(link));
        if (present) {
            Note(link, 0, 60);
            SOON(u.outCount == 4);
        }
        End(link);
    }
}

static void ReceivesAndCountsActivity(void) {
    Link *link = Begin(true, 0);
    SOON(u.isOpen);
    LOCKED(memcpy(u.in, (const uint8_t[]){0x19, 0x90, 60, 1, 0x2F, 0xF8, 0, 0}, 8); u.inCount = 8);
    SOON(u.gotCount == 4);
    Note(link, 2, 60);  // Neither MIDI Out nor clock counts, nor what comes from the synth.
    LinkSend(link, 0, (const uint8_t[]){0xF8, 0xFE}, 2);
    usleep(50000);
    NOW(u.activity == 0);
    LOCKED(u.gotCount = 0; memcpy(u.in, (const uint8_t[]){0x29, 0x91, 61, 2, 0, 0, 0, 0}, 8);
           u.inCount  = 8);
    SOON(u.activity == 1 && u.gotCable == 2 && u.gotCount == 3 && u.got[0] == 0x91);
    // More of it is announced a second later, once.
    for (int i = 0; i < 20; i++)
        Note(link, 0, 60);
    usleep(500000);
    NOW(u.activity == 1);
    usleep(700000);
    NOW(u.activity == 2);
    End(link);
}

static void *SendMany(void *p) {
    void **a = p;
    for (int i = 0; i < 5000; i++)
        LinkSend(a[0], (int)(long)a[1], (const uint8_t[]){0xF0, i >> 7 & 127, i & 127, 0xF7}, 4);
    return NULL;
}
static void ThreadsDoNotMixTheirMessages(void) {
    Link *link = BeginPatient(0);
    SOON(u.isOpen);
    pthread_t t[3];
    void *a[3][2];
    for (long i = 0; i < 3; i++) {
        a[i][0] = link;
        a[i][1] = (void *)i;
        pthread_create(&t[i], NULL, SendMany, a[i]);
    }
    for (int i = 0; i < 3; i++)
        pthread_join(t[i], NULL);
    LinkStop(link);
    int next[3] = {0};
    bool ok     = u.outCount == 3 * 5000 * 8;
    for (size_t i = 0; ok && i < u.outCount; i += 4) {
        const int cable = u.out[i] >> 4;
        if ((u.out[i] & 15) == 4) ok = (u.out[i + 2] << 7 | u.out[i + 3]) == next[cable]++;
    }
    CHECK(ok);
    End(link);
}

int main(void) {
    HoldsWhileConnecting();
    SendsEverythingIfStoppedWhileConnecting();
    DropsForAnAbsentUnit();
    HoldsOnlyForAWhile();
    RecoversFromAPowerCycle();
    DropsWhenFull();
    StopSendsWhatIsQueued();
    StopGivesUpOnAStuckUnit();
    StopIsQuickWhenIdle();
    ReceivesAndCountsActivity();
    ThreadsDoNotMixTheirMessages();
    return Report("link");
}
