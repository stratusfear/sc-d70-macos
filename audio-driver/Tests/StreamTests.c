#include "../Driver/SCD70StreamCore.h"

#include <stdio.h>
#include <string.h>

static int gChecks   = 0;
static int gFailures = 0;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        gChecks++;                                                                                 \
        if (!(cond)) {                                                                             \
            gFailures++;                                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                        \
        }                                                                                          \
    } while (0)

enum { kUnderrun = (int32_t)0xE00002E7, kOverrun = (int32_t)0xE00002E8 };

// Records what the sink receives: a flat copy of the audio, a count of lost
// packet marks, and each call's first byte so offsets are checkable.
typedef struct {
    uint8_t audio[64 * 288];
    uint32_t frames;
    uint32_t calls;
    int silentCalls;
    uint8_t firstByte[64];
    uint32_t index[64];
} Sink;

static void Record(void *ctx, uint32_t index, const uint8_t *bytes, uint32_t frames) {
    Sink *s = ctx;
    if (s->calls < 64) s->index[s->calls] = index;
    const uint32_t n = frames * kSCD70BytesPerFrame;
    if (bytes != NULL)
        memcpy(s->audio + s->frames * kSCD70BytesPerFrame, bytes, n);
    else if (frames == 0)
        s->silentCalls++;
    if (s->calls < 64) s->firstByte[s->calls] = bytes != NULL ? bytes[0] : 0;
    s->frames += frames;
    s->calls++;
}

// Slot i holds bytes of value i + 1 up to act, and 0xA5 after it, like the
// probe's prefilled capture buffer.
static void FillSlots(uint8_t *buf, SCD70IsocFrame *frames, uint32_t n, const uint16_t *act) {
    uint32_t off = 0;
    for (uint32_t i = 0; i < n; i++) {
        frames[i].status   = kUnderrun;
        frames[i].reqCount = 288;
        frames[i].actCount = act[i];
        memset(buf + off, 0xA5, 288);
        memset(buf + off, (int)(i + 1), act[i]);
        off += 288;
    }
}

static void TestExtract(void) {
    uint8_t buf[8 * 288];
    SCD70IsocFrame frames[8];
    uint16_t act[8] = {264, 264, 270, 264, 264, 264, 264, 264};
    FillSlots(buf, frames, 8, act);

    Sink s;
    memset(&s, 0, sizeof s);
    SCD70CaptureResult r = SCD70ExtractCapture(buf, sizeof buf, frames, 8, Record, &s);
    CHECK(r.sampleFrames == 7 * 44 + 45 && s.frames == r.sampleFrames);
    CHECK(r.lostPackets == 0 && r.packets == 8 && s.silentCalls == 0);
    // Each packet starts at its own slot, and no fill byte leaks into audio.
    CHECK(s.firstByte[0] == 1 && s.firstByte[2] == 3 && s.firstByte[7] == 8);
    bool noFill = true;
    for (uint32_t i = 0; i < s.frames * kSCD70BytesPerFrame; i++)
        noFill = noFill && s.audio[i] != 0xA5;
    CHECK(noFill);

    // A lost packet is marked, not invented, and the next slot still lines up.
    FillSlots(buf, frames, 8, act);
    frames[1].status = kOverrun;
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, sizeof buf, frames, 8, Record, &s);
    CHECK(r.lostPackets == 1 && s.silentCalls == 1 && s.frames == 6 * 44 + 45);
    CHECK(s.firstByte[1] == 0 && s.firstByte[2] == 3);
    CHECK(s.index[1] == 1 && s.index[2] == 2 && s.index[7] == 7);
    CHECK(r.sampleFrames == 6 * 44 + 45);

    // Partial sample frames and oversize counts are lost packets, not audio.
    FillSlots(buf, frames, 8, act);
    frames[3].actCount = 265;
    frames[4].actCount = 294;
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, sizeof buf, frames, 8, Record, &s);
    CHECK(r.lostPackets == 2 && s.firstByte[5] == 6);

    // Success status passes like underrun. An empty packet sends nothing.
    FillSlots(buf, frames, 8, act);
    frames[0].status   = 0;
    frames[6].actCount = 0;
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, sizeof buf, frames, 8, Record, &s);
    CHECK(r.lostPackets == 0 && r.sampleFrames == 6 * 44 + 45 && s.calls == 7);
    // The call after the empty packet still names its own packet.
    CHECK(s.index[5] == 5 && s.index[6] == 7);

    // A frame list that claims more than the buffer holds never reads past it.
    FillSlots(buf, frames, 8, act);
    frames[7].reqCount = 289;
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, 7 * 288 + 288, frames, 8, Record, &s);
    CHECK(r.lostPackets == 1 && s.firstByte[7] == 0);
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, 4 * 288, frames, 8, Record, &s);
    CHECK(r.lostPackets == 4 && r.packets == 8);

    // More frames than the result can describe are capped.
    SCD70IsocFrame many[kSCD70MaxTransferFrames + 8];
    memset(many, 0, sizeof many);
    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(buf, sizeof buf, many, kSCD70MaxTransferFrames + 8, Record, &s);
    CHECK(r.packets == kSCD70MaxTransferFrames);

    memset(&s, 0, sizeof s);
    r = SCD70ExtractCapture(NULL, sizeof buf, frames, 8, Record, &s);
    CHECK(r.packets == 0 && s.calls == 0);
    r = SCD70ExtractCapture(buf, sizeof buf, NULL, 8, Record, &s);
    CHECK(r.packets == 0);
    r = SCD70ExtractCapture(buf, sizeof buf, frames, 8, NULL, &s);
    CHECK(r.packets == 0);
}

static void TestClassify(void) {
    CHECK(SCD70ClassifyFrameStatus(0) == SCD70FrameGood);
    CHECK(SCD70ClassifyFrameStatus(kUnderrun) == SCD70FrameGood);
    CHECK(SCD70ClassifyFrameStatus(kOverrun) == SCD70FrameLost);
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE0004001) == SCD70FrameLost);      // CRC
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE0004010) == SCD70FrameLost);      // link
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE00002EE) == SCD70FrameTerminal);  // IsoTooOld
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE00002EF) == SCD70FrameTerminal);  // IsoTooNew
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE00002EB) == SCD70FrameTerminal);  // Aborted
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE00002C0) == SCD70FrameTerminal);  // NoDevice
    CHECK(SCD70ClassifyFrameStatus((int32_t)0xE00002D8) ==
          SCD70FrameTerminal);  // NotReady, never written
    CHECK(SCD70ClassifyFrameStatus(12345) == SCD70FrameTerminal);

    SCD70IsocFrame f[4] = {{0, 288, 264}, {kUnderrun, 288, 264}, {kOverrun, 288, 0}, {0, 288, 264}};
    int32_t first       = -1;
    CHECK(SCD70WorstFrameStatus(f, 4, &first) == SCD70FrameLost && first == kOverrun);
    f[3].status = (int32_t)0xE00002EE;
    CHECK(SCD70WorstFrameStatus(f, 4, &first) == SCD70FrameTerminal &&
          first == (int32_t)0xE00002EE);
    f[2].status = 0;
    f[3].status = 0;
    CHECK(SCD70WorstFrameStatus(f, 4, &first) == SCD70FrameGood && first == 0);
    // The first status of the worst class, not the last one.
    f[1].status = (int32_t)0xE00002C0;
    f[3].status = (int32_t)0xE00002EB;
    CHECK(SCD70WorstFrameStatus(f, 4, &first) == SCD70FrameTerminal &&
          first == (int32_t)0xE00002C0);
    CHECK(SCD70WorstFrameStatus(NULL, 4, &first) == SCD70FrameTerminal);
    CHECK(SCD70WorstFrameStatus(f, 0, NULL) == SCD70FrameGood);
}

static void TestPredict(void) {
    // Just past the last captured frame the prediction is the position itself.
    CHECK(SCD70PredictPosition(1000, 99, 100, 44100) == 1000);
    // 44.1 frames per bus frame, rounded.
    CHECK(SCD70PredictPosition(1000, 99, 101, 44100) == 1044);
    CHECK(SCD70PredictPosition(1000, 99, 110, 44100) == 1441);
    CHECK(SCD70PredictPosition(1000, 99, 105, 44100) == 1221);  // 220.5 rounds up
    CHECK(SCD70PredictPosition(1000, 99, 95, 44100) == 779);    // -220.5 rounds away from zero
    // A difference beyond a day is clamped, so the multiply cannot overflow.
    CHECK(SCD70PredictPosition(0, 0, 1ULL << 62, 44100) == 3810240000);
    CHECK(SCD70PredictPosition(1000, 99, 1100, 44100) == 1000 + 44100);
    // Behind the last captured frame the prediction runs backwards.
    CHECK(SCD70PredictPosition(1000, 99, 90, 44100) == 1000 - 441);
    CHECK(SCD70PredictPosition(1000, 99, 99, 44100) == 956);
    // 48 kHz is exactly 48 frames per bus frame, both ways.
    CHECK(SCD70PredictPosition(1000, 99, 100, 48000) == 1000);
    CHECK(SCD70PredictPosition(1000, 99, 101, 48000) == 1048);
    CHECK(SCD70PredictPosition(1000, 99, 1100, 48000) == 1000 + 48000);
    CHECK(SCD70PredictPosition(1000, 99, 90, 48000) == 1000 - 480);
}

static void TestPlaybackFrames(void) {
    CHECK(SCD70PlaybackFrames(44, 1000, 1000, 52) == 44);
    CHECK(SCD70PlaybackFrames(45, 1000, 1002, 52) == 45);  // inside the dead band
    CHECK(SCD70PlaybackFrames(44, 1000, 998, 52) == 44);
    CHECK(SCD70PlaybackFrames(44, 1000, 1003, 52) == 45);  // behind: send one more
    CHECK(SCD70PlaybackFrames(44, 1000, 997, 52) == 43);   // ahead: send one fewer
    CHECK(SCD70PlaybackFrames(52, 0, 5000, 52) == 52);     // never above the endpoint
    CHECK(SCD70PlaybackFrames(48, 1000, 1003, 52) == 49);
    CHECK(SCD70PlaybackFrames(48, 1000, 997, 52) == 47);
    CHECK(SCD70PlaybackFrames(48, 0, 5000, 48) == 48);  // a smaller endpoint holds too
    CHECK(SCD70PlaybackFrames(1, 5000, 0, 52) == 1);    // never empty
}

int main(void) {
    TestExtract();
    TestClassify();
    TestPredict();
    TestPlaybackFrames();
    printf("%d checks, %d failures\n", gChecks, gFailures);
    return gFailures ? 1 : 0;
}
