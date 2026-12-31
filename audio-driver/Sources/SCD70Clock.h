// The device clock seen by the HAL: sample times from captured audio, host
// times from USB bus frames.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ---- Bus frame to host time, and zero timestamps from captured packets ----

typedef struct {
    // Host ticks per bus frame before enough observations exist.
    double nominalTicksPerFrame;
    uint32_t period;  // kAudioDevicePropertyZeroTimeStampPeriod

    bool anchored;
    uint64_t anchorFrame, anchorHost;
    uint64_t latestFrame, latestHost;

    int64_t samples;   // captured sample frames accounted so far
    int64_t nextZero;  // sample time of the next zero timestamp
} SCD70Clock;

void SCD70ClockInit(SCD70Clock *clock, double nominalTicksPerFrame, uint32_t period);

// Record one GetBusFrameNumberWithTime observation. The first one anchors the
// mapping. Later ones only lengthen the baseline the rate is measured over, so
// the header's 200 us jitter shrinks with time instead of moving timestamps.
void SCD70ClockObserve(SCD70Clock *clock, uint64_t frame, uint64_t hostTime);

// Sample frames between zero timestamps. The HAL asks for this as
// kAudioDevicePropertyZeroTimeStampPeriod, and the engine publishes on the same
// boundary, so both sides read it from here.
enum { kSCD70ZeroTimeStampPeriod = 16384 };

// Measured over the baseline once it spans kSCD70ClockMinBaseline frames.
enum { kSCD70ClockMinBaseline = 1000 };
double SCD70ClockTicksPerFrame(const SCD70Clock *clock);
uint64_t SCD70ClockHostOfFrame(const SCD70Clock *clock, uint64_t frame);

// Account the packet received in bus frame frame. When it contains the sample
// at the next period boundary, returns true with that zero timestamp, placed
// inside the frame in proportion to the sample's offset. Sample 0 is the first
// boundary, so the first audio publishes a timestamp at once.
bool SCD70ClockPacket(SCD70Clock *clock, uint64_t frame, uint32_t frames, int64_t *zeroSample,
                      uint64_t *zeroHost);

// ---- Publication to the HAL's real-time thread ----

typedef struct SCD70TimeStamp SCD70TimeStamp;

SCD70TimeStamp *SCD70TimeStampCreate(void);
void SCD70TimeStampDestroy(SCD70TimeStamp *ts);

// One writer thread.
void SCD70TimeStampPublish(SCD70TimeStamp *ts, int64_t sample, uint64_t hostTime);
void SCD70TimeStampClear(SCD70TimeStamp *ts);

// Any thread, never blocks. Returns the newest published timestamp, or the one
// before it while a publication is in progress, so a read never fails once
// something is published. False only when nothing is published since the last
// clear.
bool SCD70TimeStampRead(const SCD70TimeStamp *ts, int64_t *sample, uint64_t *hostTime);

#ifdef __cplusplus
}
#endif
