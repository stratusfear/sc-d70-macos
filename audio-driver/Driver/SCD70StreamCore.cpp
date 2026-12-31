#include "SCD70StreamCore.h"

#include "SCD70USBDevice.h"

SCD70FrameClass SCD70ClassifyFrameStatus(int32_t status) {
    switch ((uint32_t)status) {
    case 0x00000000:  // kIOReturnSuccess
    case 0xE00002E7:  // kIOReturnUnderrun
        return SCD70FrameGood;
    case 0xE00002E8:  // kIOReturnOverrun
    case 0xE0004001:  // kIOUSBCRCErr
    case 0xE0004002:  // kIOUSBBitstufErr
    case 0xE0004003:  // kIOUSBDataToggleErr
    case 0xE0004006:  // kIOUSBPIDCheckErr
    case 0xE0004007:  // kIOUSBWrongPIDErr
    case 0xE000400C:  // kIOUSBBufferOverrunErr
    case 0xE000400D:  // kIOUSBBufferUnderrunErr
    case 0xE000400E:  // kIOUSBNotSent1Err
    case 0xE000400F:  // kIOUSBNotSent2Err
    case 0xE0004010:  // kIOUSBLinkErr
        return SCD70FrameLost;
    default: return SCD70FrameTerminal;
    }
}

SCD70FrameClass SCD70WorstFrameStatus(const SCD70IsocFrame *frames, uint32_t numFrames,
                                      int32_t *firstStatus) {
    SCD70FrameClass worst = SCD70FrameGood;
    if (firstStatus != nullptr) *firstStatus = 0;
    if (frames == nullptr) return SCD70FrameTerminal;
    for (uint32_t i = 0; i < numFrames; i++) {
        const SCD70FrameClass c = SCD70ClassifyFrameStatus(frames[i].status);
        if (c > worst) {
            worst = c;
            if (firstStatus != nullptr) *firstStatus = frames[i].status;
        }
    }
    return worst;
}

SCD70CaptureResult SCD70ExtractCapture(const uint8_t *buffer, uint32_t bufferBytes,
                                       const SCD70IsocFrame *frames, uint32_t numFrames,
                                       SCD70CaptureSink sink, void *ctx) {
    SCD70CaptureResult r = {};
    if (buffer == nullptr || frames == nullptr || sink == nullptr) return r;
    if (numFrames > kSCD70MaxTransferFrames) numFrames = kSCD70MaxTransferFrames;

    uint64_t offset = 0;
    for (uint32_t i = 0; i < numFrames; i++) {
        const SCD70IsocFrame &f = frames[i];
        const uint64_t slotEnd  = offset + f.reqCount;
        const bool fits         = slotEnd <= bufferBytes;
        if (fits && SCD70FrameAcceptable(f.status, f.reqCount, f.actCount, kSCD70BytesPerFrame)) {
            const uint32_t n = f.actCount / kSCD70BytesPerFrame;
            if (n > 0) sink(ctx, i, buffer + offset, n);
            r.sampleFrames += n;
        } else {
            sink(ctx, i, nullptr, 0);
            r.lostPackets++;
        }
        r.packets++;
        offset = slotEnd;
    }
    return r;
}

int64_t SCD70PredictPosition(int64_t positionAfter, uint64_t lastFrame, uint64_t frame,
                             uint32_t sampleRate) {
    int64_t frames = (int64_t)(frame - (lastFrame + 1));
    // One bus frame per millisecond, so a difference beyond a day is a bogus
    // observation rather than a long gap. Multiplying one out would overflow.
    constexpr int64_t kMaxDelta = 86400000;
    if (frames > kMaxDelta) frames = kMaxDelta;
    if (frames < -kMaxDelta) frames = -kMaxDelta;
    // Rounded half away from zero.
    const int64_t scaled = frames * (int64_t)sampleRate;
    return positionAfter + (scaled >= 0 ? (scaled + 500) / 1000 : (scaled - 500) / 1000);
}

uint32_t SCD70PlaybackFrames(uint32_t nominal, int64_t position, int64_t target,
                             uint32_t maxFrames) {
    constexpr int64_t kDeadBand = 2;
    int64_t n                   = nominal;
    if (target - position > kDeadBand) n += 1;
    if (position - target > kDeadBand) n -= 1;
    if (n < 1) n = 1;
    if (n > maxFrames) n = maxFrames;
    return (uint32_t)n;
}
