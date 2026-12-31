#include "Link.h"
#include "Activity.h"
#include "Packets.h"
#include "Queue.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <time.h>

// One full-speed bulk packet: eight MIDI events.
enum { kChunk = 32, kMaxCables = 16 };
// Seconds that a last chunk may take when Stop finds nothing else to send, and
// how often to repeat an abort, which ends only requests already waiting.
static const double kLastChunk = 0.5, kAbortAgain = 0.05;

struct Link {
    USB usb;
    LinkEvents events;
    LinkSetup setup;
    pthread_t worker, reader;

    pthread_mutex_t lock;
    pthread_cond_t changed;
    // Protected by the lock.
    bool started, finished, stopping, giveUp;
    bool holding, connected, failed, readerDone, writing;
    bool full, tell;  // Full: some MIDI did not fit. Tell: log that once.
    double holdEnd, stopBy;
    Activity activity;
    Encoder encoders[kMaxCables];
    Queue queue;
};

static double Now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

// Call with the lock.
static void WaitUntil(Link *l, double when) {
    const double wait = when - Now();
    if (wait <= 0) return;
    if (wait > 3600) {
        pthread_cond_wait(&l->changed, &l->lock);
        return;
    }
    const struct timespec t = {(time_t)wait, (long)((wait - (double)(time_t)wait) * 1e9)};
    pthread_cond_timedwait_relative_np(&l->changed, &l->lock, &t);
}

static void Say(Link *l, const char *text) {
    pthread_mutex_unlock(&l->lock);
    l->events.log(l->events.context, text);
    pthread_mutex_lock(&l->lock);
}

static void Forget(Link *l) {
    QueueClear(&l->queue);
    for (int i = 0; i < l->setup.cables; i++)
        EncoderReset(&l->encoders[i]);
}

// MARK: Sending

void LinkSend(Link *l, int cable, const uint8_t *midi, size_t count) {
    if (cable < 0 || cable >= l->setup.cables) return;
    pthread_mutex_lock(&l->lock);
    if (l->setup.activeOut >> cable & 1 && ActivityIn(midi, count)) ActivityMark(&l->activity);
    if (l->connected || l->holding) {
        if (4 * count + 4 > kQueueSize - l->queue.count) {
            // Drop the rest of its message too, not just this part.
            EncoderReset(&l->encoders[cable]);
            if (!l->full) l->tell = true;
            l->full = true;
        } else {
            uint8_t usb[4 * 64 + 4];
            for (size_t at = 0; at < count; at += 64) {
                const size_t n = count - at < 64 ? count - at : 64;
                const size_t size =
                    EncoderEncode(&l->encoders[cable], (uint8_t)cable, midi + at, n, usb);
                QueuePut(&l->queue, usb, size);
            }
        }
    }
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->lock);
}

// MARK: Receiving

static void *Reader(void *context) {
    Link *l = context;
    for (;;) {
        uint8_t usb[kChunk];
        const long size = l->usb.read(l->usb.context, usb, sizeof usb);
        if (size < 0) break;
        bool active = false;
        for (long i = 0; i + 4 <= size; i += 4) {
            uint8_t cable, midi[3];
            const size_t count = PacketDecode(usb + i, &cable, midi);
            if (count == 0 || cable >= l->setup.cables) continue;
            l->events.received(l->events.context, cable, midi, count);
            active = active || (l->setup.activeIn >> cable & 1 && ActivityIn(midi, count));
        }
        if (active) {
            pthread_mutex_lock(&l->lock);
            ActivityMark(&l->activity);
            pthread_cond_broadcast(&l->changed);
            pthread_mutex_unlock(&l->lock);
        }
    }
    pthread_mutex_lock(&l->lock);
    l->failed = l->readerDone = true;
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

// MARK: The worker

static bool NewThread(pthread_t *thread, void *(*run)(void *), Link *l) {
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_set_qos_class_np(&a, QOS_CLASS_USER_INTERACTIVE, 0);
    const bool ok = pthread_create(thread, &a, run, l) == 0;
    pthread_attr_destroy(&a);
    return ok;
}

// Call with the lock.
static void Disconnect(Link *l) {
    l->connected = false;
    while (!l->readerDone) {
        l->usb.abort(l->usb.context);
        WaitUntil(l, Now() + kAbortAgain);
    }
    Forget(l);
    pthread_mutex_unlock(&l->lock);
    pthread_join(l->reader, NULL);
    l->usb.close(l->usb.context);
    pthread_mutex_lock(&l->lock);
}

// Call with the lock.
static void EndHolding(Link *l, bool absent) {
    const bool lost = l->queue.count > 0;
    l->holding      = false;
    Forget(l);
    if (absent) Say(l, "waiting for the unit");
    if (lost) Say(l, "the unit did not connect in time; MIDI dropped");
}

// Call with the lock.
static void Connect(Link *l) {
    pthread_mutex_unlock(&l->lock);
    const USBResult result = l->usb.open(l->usb.context);
    pthread_mutex_lock(&l->lock);
    if (result == kUSBOpen) {
        l->failed = l->readerDone = false;
        if (NewThread(&l->reader, Reader, l)) {
            l->connected = true;
            l->holding   = false;
            Say(l, "connected");
        } else {
            pthread_mutex_unlock(&l->lock);
            l->usb.close(l->usb.context);
            pthread_mutex_lock(&l->lock);
        }
    } else if (l->holding && (result == kUSBAbsent || Now() >= l->holdEnd)) {
        EndHolding(l, result == kUSBAbsent);
    }
}

static void *Worker(void *context) {
    Link *l         = context;
    double nextOpen = 0;
    pthread_mutex_lock(&l->lock);
    while (!l->stopping || (!l->giveUp && l->queue.count > 0 && (l->connected || l->holding) &&
                            Now() < l->stopBy)) {
        const double activity = ActivityWait(&l->activity, Now());
        if (activity == 0) {
            ActivityPosted(&l->activity, Now());
            pthread_mutex_unlock(&l->lock);
            l->events.activity(l->events.context);
            pthread_mutex_lock(&l->lock);
            continue;
        }
        if (l->tell) {
            l->tell = false;
            Say(l, "too much MIDI at once; some of it dropped");
            continue;
        }
        double wake = activity > 0 ? Now() + activity : INFINITY;
        if (!l->connected) {
            if (Now() >= nextOpen) {
                Connect(l);
                nextOpen = Now() + (l->holding ? l->setup.retryHolding : l->setup.retry);
                continue;
            }
            WaitUntil(l, nextOpen < wake ? nextOpen : wake);
        } else if (l->failed) {
            Disconnect(l);
            Say(l, "connection lost");
            // Not at once: a pipe that fails every time must not keep the Mac busy.
            nextOpen = Now() + l->setup.retry;
        } else if (l->queue.count > 0) {
            uint8_t chunk[kChunk];
            const size_t count = QueueTake(&l->queue, chunk, sizeof chunk);
            if (l->queue.count < kQueueSize / 2) l->full = false;
            l->writing = true;
            pthread_mutex_unlock(&l->lock);
            const bool ok = l->usb.write(l->usb.context, chunk, count);
            pthread_mutex_lock(&l->lock);
            l->writing = false;
            if (!ok) l->failed = true;
        } else {
            WaitUntil(l, wake);
        }
    }
    const bool lost = l->queue.count > 0 || l->giveUp;
    if (l->connected) Disconnect(l);
    if (lost) Say(l, "stopped before all MIDI was sent; the rest dropped");
    l->holding  = false;
    l->finished = true;
    pthread_cond_broadcast(&l->changed);
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

// MARK: Life

Link *LinkCreate(USB usb, LinkEvents events, LinkSetup setup) {
    if (setup.cables < 1 || setup.cables > kMaxCables) return NULL;
    Link *l = calloc(1, sizeof *l);
    if (l == NULL) return NULL;
    l->usb    = usb;
    l->events = events;
    l->setup  = setup;
    // A real-time thread that waits for the lock lends its priority.
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
    pthread_mutex_init(&l->lock, &a);
    pthread_mutexattr_destroy(&a);
    pthread_cond_init(&l->changed, NULL);
    return l;
}

bool LinkStart(Link *l) {
    pthread_mutex_lock(&l->lock);
    if (!l->started) {
        l->stopping = l->giveUp = l->finished = l->failed = l->full = l->tell = false;
        Forget(l);
        l->holding = true;
        l->holdEnd = Now() + l->setup.hold;
        l->started = NewThread(&l->worker, Worker, l);
        if (!l->started) l->holding = false;
    }
    const bool ok = l->started;
    pthread_mutex_unlock(&l->lock);
    return ok;
}

void LinkStop(Link *l) {
    pthread_mutex_lock(&l->lock);
    if (!l->started) {
        pthread_mutex_unlock(&l->lock);
        return;
    }
    const double start = Now();
    l->stopping        = true;
    l->stopBy          = start + l->setup.drain;
    pthread_cond_broadcast(&l->changed);
    while (!l->finished) {
        const double by = l->queue.count > 0 ? l->stopBy : fmin(l->stopBy, start + kLastChunk);
        if (Now() < by) {
            WaitUntil(l, fmin(by, Now() + kAbortAgain));
        } else {
            if (l->writing) l->giveUp = true;
            if (l->connected) l->usb.abort(l->usb.context);
            WaitUntil(l, Now() + kAbortAgain);
        }
    }
    l->started = false;
    pthread_mutex_unlock(&l->lock);
    pthread_join(l->worker, NULL);
}

void LinkDestroy(Link *l) {
    if (l == NULL) return;
    LinkStop(l);
    pthread_cond_destroy(&l->changed);
    pthread_mutex_destroy(&l->lock);
    free(l);
}
