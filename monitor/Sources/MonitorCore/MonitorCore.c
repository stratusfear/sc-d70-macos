#include "MonitorCore.h"

#include <CoreAudio/HostTime.h>
#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

enum { kRing = 1 << 16, kTaps = 96, kHalf = kTaps / 2, kPhases = 512, kChunk = 512 };

// Seconds. A jump in the input's timeline, or a reader this far out of place,
// is not drift. If it lasts, start again at the right place. Until then the
// times may just be wrong for a moment, while the sound itself is whole.
static const double kJump = 0.005;
static const double kLast = 0.25;
static const double kFade = 0.0025;
// Drift is worked off over about this long, at no more than this speed.
static const double kSteer    = 2.0;
static const double kMaxSpeed = 0.001;
// Averages out jitter in the devices' time stamps before steering.
static const double kSmooth = 0.2;

struct Monitor {
    double inputRate, outputRate, delay;
    uint32_t left, right;

    // One ring per channel. The first kTaps frames are repeated at the end, so
    // a filter's worth of input is always in one piece.
    float ring[2][kRing + kTaps];
    float filter[kPhases + 1][kTaps];

    // The writer's position and time, guarded by a sequence number: odd while
    // it changes, and different afterwards.
    _Atomic uint32_t sequence;
    _Atomic uint64_t written;    // Frames so far.
    _Atomic uint64_t segment;    // The first frame since the last jump.
    _Atomic double writtenTime;  // When frame `written` is recorded.

    _Atomic float gain, inputPeak;

    // The reader's own.
    double position, drift, astray;
    int playing;
    float level, fade, envelope;

    _Atomic uint64_t framesRead, underruns, resyncs;
    _Atomic double error, speed;
    _Atomic float peak;
    _Atomic int isPlaying;
};

static double Bessel0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) {
        term *= (x / (2 * k)) * (x / (2 * k));
        sum += term;
    }
    return sum;
}

// A Kaiser-windowed sinc for each fraction of a frame. The band ends a little
// below half the lower rate.
static void MakeFilter(Monitor *m) {
    const double lower = m->inputRate < m->outputRate ? m->inputRate : m->outputRate;
    const double band  = 0.94 * lower / m->inputRate;
    for (int p = 0; p <= kPhases; p++) {
        double sum = 0, c[kTaps];
        for (int k = 0; k < kTaps; k++) {
            const double x = k - (kHalf - 1) - (double)p / kPhases;
            const double w = x / kHalf;
            const double s = x == 0 ? band : sin(M_PI * band * x) / (M_PI * x);
            c[k]           = fabs(w) >= 1 ? 0 : s * Bessel0(9 * sqrt(1 - w * w));
            sum += c[k];
        }
        for (int k = 0; k < kTaps; k++)
            m->filter[p][k] = (float)(c[k] / sum);
    }
}

Monitor *MonitorCreate(double inputRate, double outputRate, double delay) {
    Monitor *m = calloc(1, sizeof *m);
    if (m == NULL) return NULL;
    m->inputRate  = inputRate;
    m->outputRate = outputRate;
    m->delay      = delay;
    m->left       = 1;
    m->right      = 2;
    m->gain       = 1;
    m->level      = -1;
    MakeFilter(m);
    return m;
}

void MonitorDestroy(Monitor *m) { free(m); }

void MonitorSetGain(Monitor *m, float gain) { m->gain = gain; }

void MonitorSetOutputChannels(Monitor *m, uint32_t left, uint32_t right) {
    m->left  = left;
    m->right = right;
}

// MARK: Writer

void MonitorWrite(Monitor *m, const float *frames, uint32_t count, double time) {
    const uint64_t at = atomic_load_explicit(&m->written, memory_order_relaxed);
    const bool jumped = at == 0 || fabs(time - m->writtenTime) > kJump;
    float peak        = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t slot = (uint32_t)((at + i) % kRing);
        for (int c = 0; c < 2; c++) {
            m->ring[c][slot] = frames[2 * i + c];
            peak             = fmaxf(peak, fabsf(frames[2 * i + c]));
            if (slot < kTaps) m->ring[c][kRing + slot] = frames[2 * i + c];
        }
    }
    const uint32_t s = atomic_load_explicit(&m->sequence, memory_order_relaxed);
    atomic_store_explicit(&m->sequence, s + 1, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    if (jumped) atomic_store_explicit(&m->segment, at, memory_order_relaxed);
    atomic_store_explicit(&m->written, at + count, memory_order_relaxed);
    atomic_store_explicit(&m->writtenTime, time + count / m->inputRate, memory_order_relaxed);
    atomic_store_explicit(&m->sequence, s + 2, memory_order_release);
    if (peak > m->inputPeak) m->inputPeak = peak;
}

// MARK: Reader

typedef struct {
    double written, segment, time;
} Place;

static bool GetPlace(Monitor *m, Place *p) {
    for (int attempt = 0; attempt < 16; attempt++) {
        const uint32_t s = atomic_load_explicit(&m->sequence, memory_order_acquire);
        p->written       = (double)atomic_load_explicit(&m->written, memory_order_relaxed);
        p->segment       = (double)atomic_load_explicit(&m->segment, memory_order_relaxed);
        p->time          = atomic_load_explicit(&m->writtenTime, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        if (s % 2 == 0 && atomic_load_explicit(&m->sequence, memory_order_relaxed) == s)
            return p->written > 0;
    }
    return false;
}

static void Interpolate(const Monitor *m, double position, float out[2]) {
#pragma clang fp reassociate(on) contract(fast)
    const uint64_t whole = (uint64_t)position;
    const double phase   = (position - (double)whole) * kPhases;
    const int p          = (int)phase;
    const float a        = (float)(phase - p);
    const uint32_t start = (uint32_t)((whole - (kHalf - 1)) % kRing);
    const float *f0      = m->filter[p];
    const float *f1      = m->filter[p + 1];
    const float *x       = m->ring[0] + start;
    const float *y       = m->ring[1] + start;
    float l = 0, r = 0;
    for (int k = 0; k < kTaps; k++) {
        const float c = f0[k] + a * (f1[k] - f0[k]);
        l += c * x[k];
        r += c * y[k];
    }
    out[0] = l;
    out[1] = r;
}

void MonitorRead(Monitor *m, float *frames, uint32_t count, double time) {
    memset(frames, 0, count * 2 * sizeof *frames);
    m->framesRead += count;
    Place place;
    if (!GetPlace(m, &place)) return;

    const double nominal = m->inputRate / m->outputRate;
    const double wanted  = place.written + (time - m->delay - place.time) * m->inputRate;
    const double fade    = ceil(kFade * m->outputRate);
    // The last frame the filter can reach from here.
    const double end     = place.written - kHalf - 1;
    const double reserve = fade * nominal;
    const bool fits      = wanted + count * nominal * (1 + kMaxSpeed) + reserve <= end;

    bool stopping = false;
    if (!m->playing) {
        if (!fits || wanted - kHalf < place.segment) return;
        m->position = wanted;
        m->drift    = 0;
        m->astray   = 0;
        m->playing  = 1;
        m->fade     = 0;
    }
    const double error = wanted - m->position;
    const bool off     = fabs(error) > kJump * m->inputRate;
    m->astray          = off ? m->astray + count / m->outputRate : 0;
    if (m->astray > kLast) {
        stopping = true;
        m->resyncs++;
    } else if (m->position + count * nominal * (1 + kMaxSpeed) + reserve > end) {
        stopping = true;
        m->underruns++;
    }
    if (!off) m->drift += (error - m->drift) * fmin(1, count / (kSmooth * m->outputRate));
    const double speed  = 1 + fmin(kMaxSpeed, fmax(-kMaxSpeed, m->drift / (kSteer * m->inputRate)));
    const double step   = nominal * speed;
    const float target  = m->gain;
    const float glide   = (float)(1 - exp(-1 / (0.005 * m->outputRate)));
    const float release = (float)exp(-1 / (0.1 * m->outputRate));
    const float fadeStep = (float)(1 / fade);
    float peak           = 0;
    if (m->level < 0) m->level = target;

    for (uint32_t i = 0; i < count; i++) {
        if (m->position > end || m->position - kHalf < place.written - kRing + kChunk) break;
        if (stopping) {
            m->fade -= fadeStep;
            if (m->fade <= 0) break;
        } else if (m->fade < 1) {
            m->fade = fminf(1, m->fade + fadeStep);
        }
        m->level += glide * (target - m->level);
        if (fabsf(target - m->level) < 1e-6f) m->level = target;

        float v[2];
        Interpolate(m, m->position, v);
        m->position += step;
        const float g = m->level * m->fade;
        v[0] *= g;
        v[1] *= g;
        // Turns down only what would pass full scale, both channels alike.
        const float loud  = fmaxf(fabsf(v[0]), fabsf(v[1]));
        m->envelope       = fmaxf(loud, m->envelope * release);
        const float hold  = m->envelope > 1 ? 1 / m->envelope : 1;
        frames[2 * i]     = fmaxf(-1, fminf(1, v[0] * hold));
        frames[2 * i + 1] = fmaxf(-1, fminf(1, v[1] * hold));
        peak              = fmaxf(peak, loud * hold);
    }
    if (stopping) m->playing = 0;
    m->error = error;
    m->speed = speed;
    if (peak > m->peak) m->peak = peak;
    m->isPlaying = m->playing;
}

MonitorStats MonitorGetStats(Monitor *m) {
    return (MonitorStats){.framesWritten = m->written,
                          .framesRead    = m->framesRead,
                          .underruns     = m->underruns,
                          .resyncs       = m->resyncs,
                          .error         = m->error,
                          .speed         = m->speed,
                          .playing       = m->isPlaying};
}

float MonitorTakePeak(Monitor *m) { return atomic_exchange(&m->peak, 0); }

float MonitorTakeInputPeak(Monitor *m) { return atomic_exchange(&m->inputPeak, 0); }

// MARK: IOProcs

static double Seconds(const AudioTimeStamp *t) {
    return (double)AudioConvertHostTimeToNanos(t->mHostTime) * 1e-9;
}

OSStatus MonitorInputProc(AudioObjectID device, const AudioTimeStamp *now,
                          const AudioBufferList *input, const AudioTimeStamp *inputTime,
                          AudioBufferList *output, const AudioTimeStamp *outputTime,
                          void *monitor) {
    (void)device, (void)now, (void)output, (void)outputTime;
    if (input->mNumberBuffers == 0 || !(inputTime->mFlags & kAudioTimeStampHostTimeValid))
        return noErr;
    const AudioBuffer *b = &input->mBuffers[0];
    if (b->mData == NULL || b->mNumberChannels != 2) return noErr;
    MonitorWrite(monitor, b->mData, b->mDataByteSize / (2 * sizeof(float)), Seconds(inputTime));
    return noErr;
}

// Finds a channel, counted from 1, among the device's streams.
static float *Channel(AudioBufferList *list, uint32_t channel, uint32_t *stride, uint32_t *frames) {
    for (uint32_t i = 0; i < list->mNumberBuffers; i++) {
        AudioBuffer *b = &list->mBuffers[i];
        if (channel <= b->mNumberChannels) {
            if (b->mData == NULL) return NULL;
            *stride = b->mNumberChannels;
            *frames = b->mDataByteSize / (b->mNumberChannels * (uint32_t)sizeof(float));
            return (float *)b->mData + channel - 1;
        }
        channel -= b->mNumberChannels;
    }
    return NULL;
}

OSStatus MonitorOutputProc(AudioObjectID device, const AudioTimeStamp *now,
                           const AudioBufferList *input, const AudioTimeStamp *inputTime,
                           AudioBufferList *output, const AudioTimeStamp *outputTime,
                           void *monitor) {
    (void)device, (void)now, (void)input, (void)inputTime;
    Monitor *m = monitor;
    if (!(outputTime->mFlags & kAudioTimeStampHostTimeValid)) return noErr;
    uint32_t leftStride = 0, rightStride = 0, frames = 0, rightFrames = 0;
    float *left  = Channel(output, m->left, &leftStride, &frames);
    float *right = Channel(output, m->right, &rightStride, &rightFrames);
    if (left == NULL || right == NULL || frames != rightFrames) return noErr;

    const double time = Seconds(outputTime);
    float chunk[2 * kChunk];
    for (uint32_t done = 0; done < frames; done += kChunk) {
        const uint32_t n = frames - done < kChunk ? frames - done : kChunk;
        MonitorRead(m, chunk, n, time + done / m->outputRate);
        for (uint32_t i = 0; i < n; i++) {
            const uint32_t at = done + i;
            if (left == right) {
                left[at * leftStride] = (chunk[2 * i] + chunk[2 * i + 1]) / 2;
            } else {
                left[at * leftStride]   = chunk[2 * i];
                right[at * rightStride] = chunk[2 * i + 1];
            }
        }
    }
    return noErr;
}

void MonitorSkipStreams(AudioObjectID device, AudioDeviceIOProcID proc,
                        AudioObjectPropertyScope scope) {
    const AudioObjectPropertyAddress a = {kAudioDevicePropertyIOProcStreamUsage, scope,
                                          kAudioObjectPropertyElementMain};
    UInt32 size                        = 0;
    if (AudioObjectGetPropertyDataSize(device, &a, 0, NULL, &size) != noErr) return;
    if (size <= offsetof(AudioHardwareIOProcStreamUsage, mStreamIsOn)) return;
    AudioHardwareIOProcStreamUsage *usage = calloc(1, size);
    if (usage == NULL) return;
    usage->mIOProc = (void *)proc;
    if (AudioObjectGetPropertyData(device, &a, 0, NULL, &size, usage) == noErr) {
        for (UInt32 i = 0; i < usage->mNumberStreams; i++)
            usage->mStreamIsOn[i] = 0;
        AudioObjectSetPropertyData(device, &a, 0, NULL, size, usage);
    }
    free(usage);
}
