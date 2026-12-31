// Plays a recorded stereo stream on another device's clock, a fixed time later.
//
// One thread writes, one reads. Neither call locks or allocates.

#ifndef MONITOR_CORE_H
#define MONITOR_CORE_H

#include <CoreAudio/AudioHardware.h>
#include <stdint.h>

CF_ASSUME_NONNULL_BEGIN

typedef struct Monitor Monitor;

typedef struct {
    uint64_t framesWritten, framesRead;
    // Times the output ran out of input, and times it was too far from its place.
    uint64_t underruns, resyncs;
    // How far the reader is from its place, in input frames, and the speed it uses.
    double error, speed;
    int playing;
} MonitorStats;

// `delay` is the time from recording a frame to playing it, in seconds.
Monitor *_Nullable MonitorCreate(double inputRate, double outputRate, double delay);
void MonitorDestroy(Monitor *m);

// Linear. Changes glide over a few milliseconds.
void MonitorSetGain(Monitor *m, float gain);

// Interleaved stereo. `time` is when the first frame was recorded or will be
// played, in seconds on one common clock.
void MonitorWrite(Monitor *m, const float *frames, uint32_t count, double time);
void MonitorRead(Monitor *m, float *frames, uint32_t count, double time);

MonitorStats MonitorGetStats(Monitor *m);

// The loudest sample played since the last call.
float MonitorTakePeak(Monitor *m);

// The loudest sample that arrived since the last call, before the gain.
float MonitorTakeInputPeak(Monitor *m);

// IOProcs with the Monitor as client data. The output one plays on the two
// channels given here, counted from 1 across the device's streams, or mixes to
// a device with a single channel.
void MonitorSetOutputChannels(Monitor *m, uint32_t left, uint32_t right);
OSStatus MonitorInputProc(AudioObjectID device, const AudioTimeStamp *now,
                          const AudioBufferList *input, const AudioTimeStamp *inputTime,
                          AudioBufferList *output, const AudioTimeStamp *outputTime,
                          void *_Nullable monitor);
OSStatus MonitorOutputProc(AudioObjectID device, const AudioTimeStamp *now,
                           const AudioBufferList *input, const AudioTimeStamp *inputTime,
                           AudioBufferList *output, const AudioTimeStamp *outputTime,
                           void *_Nullable monitor);

// Tells CoreAudio that an IOProc does not use the device's streams in `scope`,
// so that playing to a headset does not also open its microphone.
void MonitorSkipStreams(AudioObjectID device, AudioDeviceIOProcID proc,
                        AudioObjectPropertyScope scope);

CF_ASSUME_NONNULL_END

#endif
