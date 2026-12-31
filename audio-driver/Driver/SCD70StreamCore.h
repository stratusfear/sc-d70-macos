// Pure logic of the SC-D70 stream engine, free of IOKit so it is unit testable.
// The live engine in SCD70USBStream.cpp drives it from the USB thread.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The queue of each direction. A thread that wakes later than all but one of the
// transfers, less 2 ms, has let the queue run dry and the stream must restart.
// The plug-in's safety offsets follow from these.
enum { kSCD70Transfers = 16, kSCD70TransferMs = 4 };

enum {
    kSCD70BytesPerFrame     = 6,  // 2 channels, 24 bit
    kSCD70MaxTransferFrames = 64,
};

// The fields of IOUSBIsocFrame, without IOKit. The engine copies into it.
typedef struct {
    int32_t status;
    uint16_t reqCount;
    uint16_t actCount;
} SCD70IsocFrame;

typedef enum {
    SCD70FrameGood = 0,  // success, or underrun for a short packet
    SCD70FrameLost,      // a transient bus or host controller error for one packet
    SCD70FrameTerminal,  // scheduling, cancellation, removal, or anything unknown
} SCD70FrameClass;

// Unknown statuses are terminal, so a surprise stops the stream instead of
// being concealed as silence.
SCD70FrameClass SCD70ClassifyFrameStatus(int32_t status);

// The most severe class among the frames, and the first status of that class.
SCD70FrameClass SCD70WorstFrameStatus(const SCD70IsocFrame *frames, uint32_t numFrames,
                                      int32_t *firstStatus);

// Receives captured audio in bus-frame order. index is the packet's position
// in the frame list. A NULL bytes with zero frames marks a lost packet, whose
// length is unknown. The receiver decides how much silence stands in for it.
typedef void (*SCD70CaptureSink)(void *ctx, uint32_t index, const uint8_t *bytes, uint32_t frames);

typedef struct {
    uint32_t sampleFrames;  // received, estimates for lost packets excluded
    uint32_t lostPackets;
    uint32_t packets;
} SCD70CaptureResult;

// Walk a completed input frame list. Frame i starts at the sum of the earlier
// frames' reqCount.
SCD70CaptureResult SCD70ExtractCapture(const uint8_t *buffer, uint32_t bufferBytes,
                                       const SCD70IsocFrame *frames, uint32_t numFrames,
                                       SCD70CaptureSink sink, void *ctx);

// ---- Playback aligned to the capture timeline ----

// Beyond this distance playback jumps to its target instead of drifting back.
enum { kSCD70RealignFrames = 480 };

// The capture sample position at the start of bus frame frame, extrapolated at
// sampleRate / 1000 frames per bus frame from positionAfter, the position just
// past the last captured frame lastFrame.
int64_t SCD70PredictPosition(int64_t positionAfter, uint64_t lastFrame, uint64_t frame,
                             uint32_t sampleRate);

// Sample frames to send in one bus frame: the pacer's nominal count, moved by
// one toward target when playback is more than two frames away from it. Never more
// than maxFrames, which is what the endpoint carries.
uint32_t SCD70PlaybackFrames(uint32_t nominal, int64_t position, int64_t target,
                             uint32_t maxFrames);

#ifdef __cplusplus
}
#endif
