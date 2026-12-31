// Stands in for Apple's audio host: loads the built bundle in this process,
// starts IO, and runs real-time IO cycles timed from GetZeroTimeStamp. It plays
// a quiet noise pattern and compares it with what the unit records, sample by
// sample. Nothing is installed.
//
// Needs the SC-D70 in INST+WAVE with USB AUDIO LEVEL up, no MIDI
// playing, and the plug-in not installed.
//
//   host_sim <bundle> <seconds> [frames per cycle] [stall ms]

#include <CoreAudio/AudioServerPlugIn.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { kDevice = 2, kStreamIn = 3, kStreamOut = 4, kFrameBytes = 6, kMaxCycle = 4096 };
enum { kSearch = 2000, kLockFrames = 64 };

static AudioServerPlugInDriverRef gRef;
static double gTicksPerSecond;

static OSStatus PropertiesChanged(AudioServerPlugInHostRef h, AudioObjectID o, UInt32 n,
                                  const AudioObjectPropertyAddress *a) {
    (void)h, (void)o, (void)n, (void)a;
    return 0;
}
static OSStatus CopyFromStorage(AudioServerPlugInHostRef h, CFStringRef k, CFPropertyListRef *o) {
    (void)h, (void)k;
    *o = NULL;
    return 0;
}
static OSStatus WriteToStorage(AudioServerPlugInHostRef h, CFStringRef k, CFPropertyListRef v) {
    (void)h, (void)k, (void)v;
    return 0;
}
static OSStatus DeleteFromStorage(AudioServerPlugInHostRef h, CFStringRef k) {
    (void)h, (void)k;
    return 0;
}
static OSStatus RequestChange(AudioServerPlugInHostRef h, AudioObjectID o, UInt64 a, void *i) {
    (void)h, (void)o, (void)i;
    printf("host asked to change rate to %llu\n", (unsigned long long)a);
    return 0;
}
static AudioServerPlugInHostInterface gHost = {PropertiesChanged, CopyFromStorage, WriteToStorage,
                                               DeleteFromStorage, RequestChange};

static AudioObjectPropertyAddress Addr(AudioObjectPropertySelector s, AudioObjectPropertyScope c) {
    return (AudioObjectPropertyAddress){s, c, kAudioObjectPropertyElementMain};
}
static OSStatus Get(AudioObjectPropertySelector s, AudioObjectPropertyScope c, UInt32 n,
                    void *out) {
    const AudioObjectPropertyAddress a = Addr(s, c);
    return (*gRef)->GetPropertyData(gRef, kDevice, 0, &a, 0, NULL, n, &n, out);
}
static void PrintDiagnostics(void) {
    CFStringRef text = NULL;
    if (Get('SCdg', kAudioObjectPropertyScopeGlobal, sizeof text, &text) != 0 || !text) return;
    char b[512];
    CFStringGetCString(text, b, sizeof b, kCFStringEncodingUTF8);
    printf("plug-in: %s\n", b);
    CFRelease(text);
}

// Noise of +-4095 out of 8388608, a pure function of the sample position.
static void Pattern(int64_t position, UInt32 frames, uint8_t *out) {
    for (UInt32 i = 0; i < frames; i++) {
        uint64_t x = (uint64_t)(position + i) * 0x9E3779B97F4A7C15ull;
        x ^= x >> 29;
        x *= 0xBF58476D1CE4E5B9ull;
        x ^= x >> 32;
        const int32_t v[2] = {(int32_t)(x & 8191) - 4096, (int32_t)((x >> 16) & 8191) - 4096};
        for (int c = 0; c < 2; c++) {
            *out++ = (uint8_t)v[c];
            *out++ = (uint8_t)(v[c] >> 8);
            *out++ = (uint8_t)(v[c] >> 16);
        }
    }
}

static struct {
    double rate;
    UInt32 cycle, safetyIn, safetyOut, period;
    int seconds, stallMs;
} gRun;

// Results, written by the IO thread, read after it ends or for progress.
static _Atomic int64_t gCompared, gWrong, gBursts, gDelay = -1, gLate, gSeedChanges, gErrors,
                                                   gMoves;
static _Atomic double gLastWrongAt, gFirstLockAt, gRelockAt;

// USB AUDIO LEVEL scales the loopback by a whole number of 64ths, rounded down.
// 64, the middle, is an exact copy. 127 is the maximum.
enum { kUnityGain = 64, kMaxGain = 127 };
static _Atomic int gGain = kUnityGain;

static int32_t Sample(const uint8_t *p) {
    return (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
}

static void Scale(uint8_t *bytes, UInt32 frames, int gain) {
    if (gain == kUnityGain) return;
    for (uint8_t *p = bytes; p < bytes + frames * kFrameBytes; p += 3) {
        const int32_t v = (int32_t)(((int64_t)Sample(p) * gain) >> 6);
        p[0]            = (uint8_t)v;
        p[1]            = (uint8_t)(v >> 8);
        p[2]            = (uint8_t)(v >> 16);
    }
}

// Finds the delay, and the gain with it. Every byte must match.
static int64_t FindDelay(const uint8_t *in, int64_t position) {
    uint8_t plain[kLockFrames * kFrameBytes], want[kLockFrames * kFrameBytes];
    for (int64_t d = 0; d < kSearch; d++) {
        Pattern(position - d, kLockFrames, plain);
        for (int gain = kMaxGain; gain > 0; gain--) {
            // One sample rules out nearly every candidate.
            if ((int32_t)(((int64_t)Sample(plain) * gain) >> 6) != Sample(in)) continue;
            memcpy(want, plain, sizeof want);
            Scale(want, kLockFrames, gain);
            if (memcmp(in, want, sizeof want) != 0) continue;
            gGain = gain;
            return d;
        }
    }
    return -1;
}

static void *IOThread(void *arg) {
    (void)arg;
    thread_time_constraint_policy_data_t p;
    p.period      = (uint32_t)(gTicksPerSecond * gRun.cycle / gRun.rate);
    p.computation = p.period / 8;
    p.constraint  = p.period / 2;
    p.preemptible = true;
    thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                      (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);

    static uint8_t in[kMaxCycle * kFrameBytes], out[kMaxCycle * kFrameBytes],
        want[kMaxCycle * kFrameBytes];
    const uint64_t begin = mach_absolute_time();
    const uint64_t end   = begin + (uint64_t)(gRun.seconds * gTicksPerSecond);
    const double nominal = gTicksPerSecond / gRun.rate;

    Float64 zeroSample = 0, lastSample = 0;
    UInt64 zeroHost = 0, lastHost = 0, seed = 0, lastSeed = 0;
    double ticksPerFrame = nominal;
    int64_t next         = 0;
    bool stalled = gRun.stallMs == 0, wrongBefore = false;

    while (mach_absolute_time() < end) {
        if ((*gRef)->GetZeroTimeStamp(gRef, kDevice, 1, &zeroSample, &zeroHost, &seed) != 0) {
            gErrors++;
            usleep(1000);
            continue;
        }
        if (seed != lastSeed) {
            // A new timeline, as after a restart of the stream.
            if (lastSeed != 0) gSeedChanges++;
            lastSeed      = seed;
            ticksPerFrame = nominal;
            const double now =
                zeroSample + (double)(int64_t)(mach_absolute_time() - zeroHost) / nominal;
            next   = ((int64_t)now / gRun.cycle + 2) * gRun.cycle;
            gDelay = -1;
        } else if (zeroSample > lastSample) {
            ticksPerFrame = (double)(zeroHost - lastHost) / (zeroSample - lastSample);
        }
        lastSample = zeroSample;
        lastHost   = zeroHost;

        const uint64_t wake = zeroHost + (int64_t)(((double)next - zeroSample) * ticksPerFrame);
        if (mach_absolute_time() > wake + (uint64_t)(gRun.cycle * nominal)) {
            gLate++;
            next += gRun.cycle *
                    (1 + (int64_t)((double)(mach_absolute_time() - wake) / (gRun.cycle * nominal)));
            continue;
        }
        mach_wait_until(wake);

        AudioServerPlugInIOCycleInfo c;
        memset(&c, 0, sizeof c);
        c.mInputTime.mSampleTime  = (Float64)(next - gRun.safetyIn - gRun.cycle);
        c.mOutputTime.mSampleTime = (Float64)(next + gRun.safetyOut);
        const int64_t inAt        = (int64_t)c.mInputTime.mSampleTime;
        // The latest moment the host may write: right at the safety offset.
        Pattern((int64_t)c.mOutputTime.mSampleTime, gRun.cycle, out);
        if ((*gRef)->DoIOOperation(gRef, kDevice, kStreamOut, 1,
                                   kAudioServerPlugInIOOperationWriteMix, gRun.cycle, &c, out,
                                   NULL) != 0 ||
            (*gRef)->DoIOOperation(gRef, kDevice, kStreamIn, 1,
                                   kAudioServerPlugInIOOperationReadInput, gRun.cycle, &c, in,
                                   NULL) != 0)
            gErrors++;
        next += gRun.cycle;

        const double at = (double)(mach_absolute_time() - begin) / gTicksPerSecond;
        if (gDelay < 0) {
            gDelay = FindDelay(in, inAt);
            if (gDelay >= 0) {
                if (gFirstLockAt == 0) gFirstLockAt = at;
                gRelockAt   = at;
                wrongBefore = false;
            }
        } else {
            Pattern(inAt - gDelay, gRun.cycle, want);
            Scale(want, gRun.cycle, gGain);
            int64_t wrong = 0;
            UInt32 first = 0, last = 0;
            for (UInt32 i = 0; i < gRun.cycle; i++) {
                if (memcmp(in + i * kFrameBytes, want + i * kFrameBytes, kFrameBytes) == 0)
                    continue;
                if (wrong++ == 0) first = i;
                last = i;
            }
            if (wrong != 0 && !wrongBefore && gBursts < 60) {
                static const uint8_t zero[kFrameBytes];
                printf("  wrong at %.3f s: frames %u to %u of %u, %s\n", at, first, last,
                       gRun.cycle,
                       memcmp(in + first * kFrameBytes, zero, kFrameBytes) == 0 ? "silent"
                                                                                : "other audio");
            }
            gCompared += gRun.cycle;
            gWrong += wrong;
            if (wrong != 0) {
                if (!wrongBefore) gBursts++;
                gLastWrongAt = at;
            }
            wrongBefore = wrong != 0;
            // The unit can come out of a gap with another delay. Say so, and
            // compare at the new one, or every later sample counts as wrong.
            const int64_t moved = wrong == gRun.cycle ? FindDelay(in, inAt) : -1;
            if (moved >= 0 && moved != gDelay) {
                printf("  delay moved from %lld to %lld at %.3f s\n", (long long)gDelay,
                       (long long)moved, at);
                gDelay = moved;
                gMoves++;
            }
        }
        if (!stalled && at > gRun.seconds / 2.0) {
            stalled = true;
            printf("stalling this thread for %d ms\n", gRun.stallMs);
            usleep((useconds_t)gRun.stallMs * 1000);
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 3) return printf("usage: host_sim <bundle> <seconds> [cycle] [stall ms]\n"), 2;
    gRun.seconds = atoi(argv[2]);
    gRun.cycle   = argc > 3 ? (UInt32)atoi(argv[3]) : 512;
    gRun.stallMs = argc > 4 ? atoi(argv[4]) : 0;
    if (gRun.cycle < kLockFrames || gRun.cycle > kMaxCycle) return printf("bad cycle\n"), 2;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    gTicksPerSecond = 1e9 * tb.denom / tb.numer;

    CFURLRef url       = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[1],
                                                                 (CFIndex)strlen(argv[1]), true);
    CFPlugInRef plugIn = CFPlugInCreate(NULL, url);
    if (plugIn == NULL) return printf("cannot load %s\n", argv[1]), 1;
    CFArrayRef factories =
        CFPlugInFindFactoriesForPlugInTypeInPlugIn(kAudioServerPlugInTypeUUID, plugIn);
    if (factories == NULL || CFArrayGetCount(factories) == 0) return printf("no factory\n"), 1;
    IUnknownVTbl **unknown = CFPlugInInstanceCreate(NULL, CFArrayGetValueAtIndex(factories, 0),
                                                    kAudioServerPlugInTypeUUID);
    if (unknown == NULL) return printf("factory failed\n"), 1;
    (*unknown)->QueryInterface(unknown, CFUUIDGetUUIDBytes(kAudioServerPlugInDriverInterfaceUUID),
                               (LPVOID *)&gRef);
    if (gRef == NULL || (*gRef)->Initialize(gRef, &gHost) != 0) return printf("init failed\n"), 1;

    UInt32 alive = 0, latIn = 0, latOut = 0;
    Get(kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 8, &gRun.rate);
    Get(kAudioDevicePropertyDeviceIsAlive, kAudioObjectPropertyScopeGlobal, 4, &alive);
    Get(kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeInput, 4, &gRun.safetyIn);
    Get(kAudioDevicePropertySafetyOffset, kAudioObjectPropertyScopeOutput, 4, &gRun.safetyOut);
    Get(kAudioDevicePropertyLatency, kAudioObjectPropertyScopeInput, 4, &latIn);
    Get(kAudioDevicePropertyLatency, kAudioObjectPropertyScopeOutput, 4, &latOut);
    printf("rate %.0f, alive %u, safety %u in %u out, latency %u + %u, %u-frame cycles\n",
           gRun.rate, alive, gRun.safetyIn, gRun.safetyOut, latIn, latOut, gRun.cycle);
    if (!alive) return printf("the unit is not attached or its interfaces are in use\n"), 1;

    const uint64_t t0 = mach_absolute_time();
    if ((*gRef)->StartIO(gRef, kDevice, 1) != 0) return printf("StartIO failed\n"), 1;
    printf("StartIO took %.0f ms\n", (double)(mach_absolute_time() - t0) / gTicksPerSecond * 1e3);

    pthread_t thread;
    pthread_create(&thread, NULL, IOThread, NULL);
    for (int s = 60; s < gRun.seconds; s += 60) {
        sleep(60);
        printf("%4d s: compared %lld wrong %lld bursts %lld restarts %lld late %lld\n", s,
               (long long)gCompared, (long long)gWrong, (long long)gBursts, (long long)gSeedChanges,
               (long long)gLate);
    }
    pthread_join(thread, NULL);
    PrintDiagnostics();
    const uint64_t t1   = mach_absolute_time();
    const OSStatus stop = (*gRef)->StopIO(gRef, kDevice, 1);
    printf("StopIO %d in %.0f ms\n", (int)stop,
           (double)(mach_absolute_time() - t1) / gTicksPerSecond * 1e3);
    printf("delay %lld frames, gain %d/64, first match at %.2f s, last at %.2f s\n",
           (long long)gDelay, gGain, gFirstLockAt, gRelockAt);
    printf("compared %lld frames, wrong %lld in %lld bursts (last at %.2f s), restarts %lld, "
           "late cycles %lld, errors %lld\n",
           (long long)gCompared, (long long)gWrong, (long long)gBursts, gLastWrongAt,
           (long long)gSeedChanges, (long long)gLate, (long long)gErrors);
    const bool exact =
        gCompared > 0 && gWrong == 0 && gSeedChanges == 0 && gErrors == 0 && gMoves == 0;
    printf("RESULT: %s\n", exact ? "EXACT" : "not exact");
    return exact ? 0 : 1;
}
