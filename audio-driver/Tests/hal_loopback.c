// Plays a quiet noise pattern on the installed SC-D70 device through CoreAudio,
// as an app would, and compares it with what the unit records, sample by
// sample. Leaves the Mac's default devices alone.
//
// Needs the plug-in installed, the unit in INST+WAVE with USB AUDIO LEVEL up,
// no MIDI playing, no other app using the device, and permission to use the
// microphone: without it macOS hands every app silence.
//
//   hal_loopback <seconds> [frames per cycle] [play]
//
// With "play" it switches the input off and only checks that macOS runs the
// device on time. macOS asks for the microphone even so (seen on 27.3).

#include <CoreAudio/AudioHardware.h>
#include <mach/mach_time.h>
#include <math.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { kSearch = 2000, kLockFrames = 64, kUnityGain = 64, kMaxGain = 127 };
static const float kFullScale = 8388608.0f;

static _Atomic int64_t gCycles, gCompared, gWrong, gBursts, gMoves, gJumps, gNotSilent, gBadLayout;
static _Atomic int64_t gDelay = -1, gOffset = -1, gWorstError;
static _Atomic int gGain = kUnityGain;
static _Atomic int64_t gOverloads;

// What the last cycle recorded, for the timeline.
enum { kNothing, kSilence, kOtherAudio, kMatching };
static const char *const kStates[] = {"no cycles", "silence", "other audio", "matching"};
static _Atomic int gState          = kNothing;

// SIGTERM ends the run early and still prints the results.
static volatile sig_atomic_t gStop;
static void Stop(int signal) {
    (void)signal;
    gStop = 1;
}

static OSStatus Overloaded(AudioObjectID o, UInt32 n, const AudioObjectPropertyAddress *a,
                           void *context) {
    (void)o, (void)n, (void)a, (void)context;
    gOverloads++;
    return noErr;
}

static OSStatus Get(AudioObjectID o, AudioObjectPropertySelector s, AudioObjectPropertyScope c,
                    UInt32 size, void *out) {
    const AudioObjectPropertyAddress a = {s, c, kAudioObjectPropertyElementMain};
    return AudioObjectGetPropertyData(o, &a, 0, NULL, &size, out);
}

static AudioObjectID FindDevice(void) {
    const AudioObjectPropertyAddress a = {kAudioHardwarePropertyTranslateUIDToDevice,
                                          kAudioObjectPropertyScopeGlobal,
                                          kAudioObjectPropertyElementMain};
    CFStringRef uid                    = CFSTR("io.github.stratusfear.sc-d70");
    AudioObjectID device               = kAudioObjectUnknown;
    UInt32 size                        = sizeof device;
    AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof uid, &uid, &size, &device);
    return device;
}

// Noise of +-4095 out of 8388608, a pure function of the sample position. The
// same pattern as host_sim.c.
static int32_t Pattern(int64_t position, int channel) {
    uint64_t x = (uint64_t)position * 0x9E3779B97F4A7C15ull;
    x ^= x >> 29;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 32;
    return (int32_t)((channel ? x >> 16 : x) & 8191) - 4096;
}

// USB AUDIO LEVEL scales by a whole number of 64ths, rounded down.
static int32_t Expected(int64_t position, int channel, int gain) {
    return (int32_t)(((int64_t)Pattern(position, channel) * gain) >> 6);
}

static int32_t Recorded(const float *in, UInt32 i) { return (int32_t)lrintf(in[i] * kFullScale); }

// Finds the delay, and the gain with it. Every sample must match.
static int64_t FindDelay(const float *in, int64_t position) {
    for (int64_t d = 0; d < kSearch; d++) {
        for (int gain = kMaxGain; gain > 0; gain--) {
            UInt32 i = 0;
            while (i < 2 * kLockFrames &&
                   Recorded(in, i) == Expected(position - d + i / 2, i % 2, gain))
                i++;
            if (i < 2 * kLockFrames) continue;
            gGain = gain;
            return d;
        }
    }
    return -1;
}

static OSStatus Cycle(AudioObjectID device, const AudioTimeStamp *now, const AudioBufferList *input,
                      const AudioTimeStamp *inputTime, AudioBufferList *output,
                      const AudioTimeStamp *outputTime, void *context) {
    (void)device, (void)now;
    const bool playOnly = context != NULL;
    static int64_t nextIn, nextOut;
    static bool wrongBefore;
    if (output->mNumberBuffers != 1 || output->mBuffers[0].mNumberChannels != 2 ||
        (!playOnly && (input->mNumberBuffers != 1 || input->mBuffers[0].mNumberChannels != 2))) {
        gBadLayout++;
        return noErr;
    }
    const int64_t outAt = (int64_t)outputTime->mSampleTime;
    float *out          = output->mBuffers[0].mData;
    const UInt32 frames = output->mBuffers[0].mDataByteSize / (2 * sizeof(float));
    for (UInt32 i = 0; i < 2 * frames; i++)
        out[i] = (float)Pattern(outAt + i / 2, i % 2) / kFullScale;

    if (playOnly) {
        if (gCycles++ != 0 && outAt != nextOut) gJumps++;
        nextOut = outAt + frames;
        return noErr;
    }

    const float *in       = input->mBuffers[0].mData;
    const UInt32 recorded = input->mBuffers[0].mDataByteSize / (2 * sizeof(float));
    const int64_t inAt    = (int64_t)inputTime->mSampleTime;
    if (gCycles++ != 0 && inAt != nextIn) gJumps++;
    nextIn      = inAt + recorded;
    gOffset     = outAt - inAt;
    bool silent = true;
    for (UInt32 i = 0; silent && i < 2 * recorded; i++)
        silent = in[i] == 0;
    if (!silent) gNotSilent++;
    const int unmatched = silent ? kSilence : kOtherAudio;
    if (recorded < kLockFrames) return noErr;
    if (gDelay < 0) {
        gDelay = FindDelay(in, inAt);
        gState = gDelay < 0 ? unmatched : kMatching;
        return noErr;
    }
    int64_t wrong = 0;
    for (UInt32 i = 0; i < 2 * recorded; i++) {
        const int64_t error =
            llabs((int64_t)Recorded(in, i) - Expected(inAt - gDelay + i / 2, i % 2, gGain));
        if (error == 0) continue;
        wrong++;
        if (error > gWorstError) gWorstError = error;
    }
    gCompared += 2 * recorded;
    gWrong += wrong;
    if (wrong != 0 && !wrongBefore) gBursts++;
    wrongBefore = wrong != 0;
    gState      = wrong == 0 ? kMatching : unmatched;
    if (wrong > recorded) {
        const int64_t moved = FindDelay(in, inAt);
        if (moved >= 0 && moved != gDelay) {
            gDelay = moved;
            gMoves++;
        }
    }
    return noErr;
}

// Tells CoreAudio that this IOProc does not want the input stream.
static OSStatus SwitchInputOff(AudioObjectID device, AudioDeviceIOProcID proc) {
    const AudioObjectPropertyAddress a   = {kAudioDevicePropertyIOProcStreamUsage,
                                            kAudioObjectPropertyScopeInput,
                                            kAudioObjectPropertyElementMain};
    AudioHardwareIOProcStreamUsage usage = {(void *)proc, 1, {0}};
    return AudioObjectSetPropertyData(device, &a, 0, NULL, sizeof usage, &usage);
}

static void PrintDiagnostics(AudioObjectID device) {
    CFStringRef text = NULL;
    if (Get(device, 'SCdg', kAudioObjectPropertyScopeGlobal, sizeof text, &text) != 0 || !text)
        return;
    char b[512];
    CFStringGetCString(text, b, sizeof b, kCFStringEncodingUTF8);
    printf("plug-in: %s\n", b);
    CFRelease(text);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (argc < 2) return printf("usage: hal_loopback <seconds> [frames per cycle] [play]\n"), 2;
    const int seconds = atoi(argv[1]);
    static bool playOnly;
    playOnly                   = argc > 3 && strcmp(argv[3], "play") == 0;
    UInt32 frames              = argc > 2 ? (UInt32)atoi(argv[2]) : 512;
    const AudioObjectID device = FindDevice();
    if (device == kAudioObjectUnknown)
        return printf("device io.github.stratusfear.sc-d70 not found\n"), 1;

    AudioObjectPropertyAddress a = {kAudioDevicePropertyBufferFrameSize,
                                    kAudioObjectPropertyScopeGlobal,
                                    kAudioObjectPropertyElementMain};
    OSStatus err = AudioObjectSetPropertyData(device, &a, 0, NULL, sizeof frames, &frames);
    if (err != noErr) return printf("cannot set %u-frame cycles: %d\n", frames, (int)err), 1;
    a.mSelector = kAudioDeviceProcessorOverload;
    AudioObjectAddPropertyListener(device, &a, Overloaded, NULL);

    Float64 rate      = 0;
    UInt32 running    = 0;
    UInt32 latency[2] = {0, 0}, safety[2] = {0, 0};
    const AudioObjectPropertyScope scope[2] = {kAudioObjectPropertyScopeInput,
                                               kAudioObjectPropertyScopeOutput};
    Get(device, kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, sizeof rate,
        &rate);
    Get(device, kAudioDevicePropertyDeviceIsRunningSomewhere, kAudioObjectPropertyScopeGlobal,
        sizeof running, &running);
    Get(device, kAudioDevicePropertyBufferFrameSize, kAudioObjectPropertyScopeGlobal, sizeof frames,
        &frames);
    for (int i = 0; i < 2; i++) {
        Get(device, kAudioDevicePropertyLatency, scope[i], sizeof latency[i], &latency[i]);
        Get(device, kAudioDevicePropertySafetyOffset, scope[i], sizeof safety[i], &safety[i]);
    }
    printf("rate %.0f, %u-frame cycles, safety %u in %u out, latency %u + %u, %s\n", rate, frames,
           safety[0], safety[1], latency[0], latency[1],
           running ? "ALREADY IN USE by another app" : "idle");
    if (running) return 1;

    signal(SIGTERM, Stop);
    AudioDeviceIOProcID proc = NULL;
    err = AudioDeviceCreateIOProcID(device, Cycle, playOnly ? &playOnly : NULL, &proc);
    if (err == noErr && playOnly) err = SwitchInputOff(device, proc);
    if (err == noErr) err = AudioDeviceStart(device, proc);
    if (err != noErr) return printf("cannot start: %d\n", (int)err), 1;
    // Changes are timed to a tenth of a second. Waiting for a set time rather than
    // sleeping for one keeps the timeline right over a long run.
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    const uint64_t tick  = 100000000ull * tb.denom / tb.numer;
    const uint64_t begin = mach_absolute_time();
    int64_t seen         = -1;
    int state            = -1;
    for (int tenth = 1; tenth <= seconds * 10 && !gStop; tenth++) {
        mach_wait_until(begin + (uint64_t)tenth * tick);
        const int64_t cycles = gCycles;
        const int current    = cycles == seen ? kNothing : gState;
        seen                 = cycles;
        if (current != state && !playOnly) {
            printf("  %7.1f s: %s, %lld wrong so far\n", tenth / 10.0, kStates[current],
                   (long long)gWrong);
            state = current;
        }
        if (tenth % 10 != 0) continue;
        const int s = tenth / 10;
        if (s % 60 == 0 && s < seconds)
            printf("%5d s: compared %lld wrong %lld bursts %lld jumps %lld overloads %lld\n", s,
                   (long long)gCompared, (long long)gWrong, (long long)gBursts, (long long)gJumps,
                   (long long)gOverloads);
    }
    PrintDiagnostics(device);
    err = AudioDeviceStop(device, proc);
    AudioDeviceDestroyIOProcID(device, proc);
    printf("stop %d; %lld cycles, %lld with any sound, %lld with a wrong layout\n", (int)err,
           (long long)gCycles, (long long)gNotSilent, (long long)gBadLayout);
    if (playOnly) {
        const bool onTime = gCycles > 0 && gJumps == 0 && gOverloads == 0;
        printf("time jumps %lld, overloads %lld\nRESULT: %s\n", (long long)gJumps,
               (long long)gOverloads, onTime ? "ON TIME" : "not on time");
        return onTime ? 0 : 1;
    }
    printf("loop %lld frames, gain %d/64, app to app %.1f ms\n", (long long)gDelay, gGain,
           (double)(gOffset + gDelay) / rate * 1e3);
    printf("compared %lld samples, wrong %lld in %lld bursts, worst error %lld; "
           "delay moves %lld, time jumps %lld, overloads %lld\n",
           (long long)gCompared, (long long)gWrong, (long long)gBursts, (long long)gWorstError,
           (long long)gMoves, (long long)gJumps, (long long)gOverloads);
    const bool exact = gCompared > 0 && gWrong == 0 && gMoves == 0 && gJumps == 0;
    printf("RESULT: %s\n", exact ? "EXACT" : "not exact");
    return exact ? 0 : 1;
}
