// USB owner for the Roland SC-D70 (0x0582:0x000C), used by the
// AudioServerPlugIn host. Checkpoints 1 to 3: discover the device, configure
// it when unconfigured, and open the two audio interfaces on alt 0. No
// alternate-setting switch and no data transfer happen here. Those belong to
// checkpoint 4, which is hardware gated.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Status codes for the injectable operations, kept free of IOKit so the
// control flow is unit testable. SCD70_OK is 0, which is also kIOReturnSuccess.
enum {
    SCD70_OK          = 0,
    SCD70_ERR         = -1,
    SCD70_BUSY        = -2,  // another owner holds the exclusive session
    SCD70_NOTFOUND    = -3,
    SCD70_ALT_UNKNOWN = -4,  // alt 0 not restored, the caller must close the interface
};

// ---- Pure decision logic, no IOKit, unit tested ----

typedef struct {
    bool configure;  // Call SetConfiguration?
    bool valid;
    uint8_t value;  // The bConfigurationValue to set.
} SCD70ConfigPlan;

// interfaceCount is how many interface nubs the device currently exposes.
// descriptorValue is bConfigurationValue from the configuration descriptor.
// On macOS 26 the SC-D70 reports itself configured yet exposes no interface
// nubs until a client calls SetConfiguration, which instantiates them. So the
// trigger is nub ABSENCE, not the reported configuration value. When nubs are
// already present, never re-set: SetConfiguration destroys and recreates every
// interface object, dropping any owner's open session, including MIDI's.
SCD70ConfigPlan SCD70PlanConfiguration(int interfaceCount, uint8_t descriptorValue);

typedef enum {
    SCD70RoleNone = 0,
    SCD70RoleAudioOut,  // IF 0, isochronous OUT
    SCD70RoleAudioIn,   // IF 1, isochronous IN
} SCD70InterfaceRole;

SCD70InterfaceRole SCD70RoleForInterface(uint8_t bInterfaceNumber);

// ---- Testable control flow over injectable operations ----
// The live path builds these from the IOUSBLib vtable. Tests supply fakes, so
// the operation order, the error handling, and the "never touch IF2" and
// "alt 0 only" rules are verified without hardware.

typedef struct {
    int (*open)(void *ctx);                       // USBDeviceOpen
    int (*count_interfaces)(void *ctx);           // nub count, or SCD70_ERR
    int (*desc_value)(void *ctx, uint8_t *out);   // descriptor bConfigurationValue
    int (*set_config)(void *ctx, uint8_t value);  // SetConfiguration
    void (*close)(void *ctx);                     // USBDeviceClose
    void *ctx;
} SCD70DeviceOps;

// Open the exclusive session, count interface nubs, call SetConfiguration only
// when none exist yet (which instantiates them), and close on every path.
// Counting inside the exclusive session closes the two-process race: a second
// opener sees the nubs the first created and skips. SCD70_BUSY from open means
// another owner is configuring, reported as success. Returns SCD70_OK or the
// first failing code.
int SCD70ConfigureVia(const SCD70DeviceOps *ops);

typedef struct {
    int (*number)(void *ctx, uint8_t *out);         // GetInterfaceNumber
    int (*alt_setting)(void *ctx, uint8_t *out);    // GetAlternateSetting
    int (*open)(void *ctx);                         // USBInterfaceOpen
    int (*num_endpoints)(void *ctx, uint8_t *out);  // GetNumEndpoints
    void (*close)(void *ctx);                       // USBInterfaceClose
    void *ctx;
} SCD70InterfaceOps;

// Read the interface number and reject anything but IF 0 or IF 1 without
// opening it, so the MIDI interface is never stolen. Require alt 0 before and
// after opening, so this never switches a setting. Zero endpoints on alt 0 is
// expected, not an error.
int SCD70OpenInterfaceVia(const SCD70InterfaceOps *ops, SCD70InterfaceRole *outRole);

// ---- Acquisition retry policy, pure, unit tested ----

typedef struct {
    bool retry;
    unsigned delayMs;
} SCD70RetryPlan;

// Decide whether to attempt acquisition again after a failure. Interfaces can
// be absent because another owner is midway through instantiating them, so a
// bounded backoff looks again rather than giving up until the next replug.
// attempt counts from 0.
SCD70RetryPlan SCD70PlanRetry(int attempt, int lastResult);

// How long to wait before starting a faulted stream again, in ms. ranMs is how
// long it ran. The first three quick faults restart at once and later ones wait
// a second, so a unit that faults on every start does not spin. A stream that
// ran for ten seconds clears the count. It never gives up, because the HAL does
// not repeat StartIO and the device would stay silent.
unsigned SCD70PlanFaultRestart(uint64_t ranMs, int *spent);

// ---- Checkpoint 4a: alt-1 switch and pipe validation ----

// Each audio interface has one endpoint on alt 1, so its pipe is always index 1.
// kSCD70PipeBytes is the endpoint size the unit declares at 48 kHz, and the most
// this driver has room for. The live size is read from the pipe.
enum { kSCD70PipeRef = 1, kSCD70PipeBytes = 312 };

// Whether an endpoint of this size carries the rate, with one frame to spare:
// the unit's clock is its own, so a packet can hold one more than the nominal.
bool SCD70PipeCarriesRate(uint16_t maxPacketSize, uint32_t sampleRate);

// The fields of IOUSBEndpointProperties this driver checks.
typedef struct {
    uint8_t alt;
    uint8_t direction;  // kUSBOut 0, kUSBIn 1
    uint8_t endpointNumber;
    uint8_t transferType;  // kUSBIsoc 1
    uint8_t syncType;
    uint8_t usageType;
    uint8_t interval;
    uint16_t maxPacketSize;
} SCD70PipeInfo;

// True only for the pipe the SC-D70 declares for the role, on a full-speed bus.
// Both endpoints are number 1 and declare no synchronization type.
bool SCD70PipeFitsRole(SCD70InterfaceRole role, uint8_t deviceSpeed, const SCD70PipeInfo *p);

typedef struct {
    int (*set_alt)(void *ctx, uint8_t alt);                             // SetAlternateInterface
    int (*alt_setting)(void *ctx, uint8_t *out);                        // GetAlternateSetting
    int (*num_endpoints)(void *ctx, uint8_t *out);                      // GetNumEndpoints
    int (*pipe_props)(void *ctx, uint8_t pipeRef, SCD70PipeInfo *out);  // GetPipePropertiesV3
    void *ctx;
} SCD70StreamOps;

// Switch an open interface to alt 1 and accept only the pipe its role expects.
// On any failure, including a failed switch, return to alt 0 and read it back:
// SCD70_ERR when alt 0 is confirmed, SCD70_ALT_UNKNOWN otherwise. *outPipe holds
// what the pipe reported, also on a mismatch. There is no configuration op, so
// this path can never reconfigure the device.
int SCD70EnableStreamVia(const SCD70StreamOps *ops, SCD70InterfaceRole role, uint8_t deviceSpeed,
                         SCD70PipeInfo *outPipe);

// Return to alt 0 and read it back. SCD70_OK or SCD70_ALT_UNKNOWN.
int SCD70DisableStreamVia(const SCD70StreamOps *ops);

// Enable IF0 then IF1. When IF1 fails, IF0 goes back to alt 0 too. Returns
// SCD70_ALT_UNKNOWN when any restore is unconfirmed.
int SCD70EnableStreamsVia(const SCD70StreamOps *out, const SCD70StreamOps *in, uint8_t deviceSpeed,
                          SCD70PipeInfo pipes[2]);

// ---- Checkpoint 4b: one bounded isochronous read ----

enum { kSCD70MaxReadFrames = 64, kSCD70MaxLeadFrames = 64 };

typedef struct {
    uint16_t reqPerFrame;
    uint32_t numFrames;
    uint32_t bufferBytes;
} SCD70ReadPlan;

// Every frame requests the full pipe capacity. On the asynchronous input the
// device picks the packet size, and a smaller request risks an overrun.
bool SCD70PlanRead(uint16_t pipeCapacity, uint32_t numFrames, SCD70ReadPlan *out);

// currentFrame + leadFrames, refusing a lead outside 1 to kSCD70MaxLeadFrames
// and an overflowing sum.
bool SCD70FrameStart(uint64_t currentFrame, uint32_t leadFrames, uint64_t *out);

typedef enum {
    SCD70ReadRejected = 0,  // submission refused, nothing outstanding
    SCD70ReadCompleted,     // completion arrived before the deadline
    SCD70ReadAborted,       // deadline passed, AbortPipe, then the completion arrived
    SCD70ReadAbandoned,     // no completion even after abort
} SCD70ReadOutcome;

typedef struct {
    int (*submit)(void *ctx);              // bus frame, then ReadIsochPipeAsync
    bool (*wait)(void *ctx, unsigned ms);  // true once the completion arrived
    int (*abort)(void *ctx);               // AbortPipe
    void *ctx;
} SCD70ReadOps;

// A timeout is not a completion. After the deadline this aborts and keeps
// waiting, because the kernel still owns the buffer and frame list until the
// callback runs. On SCD70ReadAbandoned, the caller must not free anything the
// callback can reach. The process must exit instead of tearing down.
SCD70ReadOutcome SCD70ReadOnceVia(const SCD70ReadOps *ops, unsigned waitMs, unsigned abortWaitMs);

// ---- Live USB owner, IOKit, exercised on hardware ----

typedef struct SCD70USBDevice SCD70USBDevice;

// Checkpoint 1. Find 0x0582:0x000C and obtain a device interface. Opens
// nothing and transfers nothing. Returns NULL when the device is absent.
SCD70USBDevice *SCD70USBDeviceFind(void);

// Checkpoint 2. Guarded configuration through SCD70ConfigureVia.
int SCD70USBDeviceEnsureConfigured(SCD70USBDevice *dev);

// Checkpoint 3. Open IF 0 and IF 1 on alt 0 through SCD70OpenInterfaceVia. No
// alternate-setting switch, no transfer.
int SCD70USBDeviceOpenInterfaces(SCD70USBDevice *dev);

bool SCD70USBDeviceHasInterfaces(const SCD70USBDevice *dev);

// 44100 or 48000, as the unit was switched when it powered up. 0 for NULL.
uint32_t SCD70USBDeviceSampleRate(const SCD70USBDevice *dev);

// The live endpoint size, 0 before SCD70USBDeviceEnableStreams succeeded.
uint16_t SCD70USBDevicePipeBytes(const SCD70USBDevice *dev, SCD70InterfaceRole role);

typedef struct {
    // Index 0 is IF0, index 1 is IF1.
    uint8_t speed;
    int result;
    int32_t firstError[2];  // first raw IOReturn, 0 when none
    SCD70PipeInfo pipes[2];
} SCD70StreamReport;

// Checkpoint 4a. Needs checkpoint 3. Reserves isochronous bandwidth, submits no
// transfer.
int SCD70USBDeviceEnableStreams(SCD70USBDevice *dev, SCD70StreamReport *report);
int SCD70USBDeviceDisableStreams(SCD70USBDevice *dev);

typedef struct {
    SCD70ReadOutcome outcome;
    int32_t submitReturn;      // raw IOReturn
    int32_t completionReturn;  // raw IOReturn
    uint64_t busFrame;
    uint64_t frameStart;
    uint32_t numFrames;
    int32_t frameStatus[kSCD70MaxReadFrames];
    uint16_t frameReq[kSCD70MaxReadFrames];
    uint16_t frameAct[kSCD70MaxReadFrames];
    uint8_t *buffer;  // prefilled with kSCD70ReadFill before submission
    uint32_t bufferBytes;
    const char *setupFailure;  // the check that stopped the read before submission, or NULL
    int32_t setupReturn;       // its raw IOReturn, 0 when it was not an IOKit call
} SCD70ReadReport;

enum { kSCD70ReadFill = 0xA5 };

// A frame passes with success or underrun, which is how a short isochronous
// packet reports, and with a whole number of sample frames within the request.
bool SCD70FrameAcceptable(int32_t status, uint16_t reqCount, uint16_t actCount,
                          uint32_t bytesPerFrame);

// The callback arriving is not a passing capture. This also requires a clean
// completion status, every frame acceptable, and some audio received.
bool SCD70ReadAccepted(const SCD70ReadReport *report, uint32_t bytesPerFrame);

// Checkpoint 4b. Needs checkpoint 4a. One ReadIsochPipeAsync on IF1, driven by
// the current thread's run loop. Free report->buffer with free(), except after
// SCD70ReadAbandoned, where the caller must exit without freeing anything.
int SCD70USBDeviceReadOnce(SCD70USBDevice *dev, uint32_t numFrames, uint32_t leadFrames,
                           unsigned waitMs, SCD70ReadReport *report);

// Release interfaces and the device. Safe on a partially built device and on
// NULL.
void SCD70USBDeviceFree(SCD70USBDevice *dev);

// ---- Arrival and removal monitor ----
// Acquires the interfaces when the unit appears and releases them when it
// goes away, so a replug reacquires and an unplug never leaves the owner
// claiming interfaces that no longer exist. Every callback runs on the
// caller's serial queue, which is what serializes the state.

// sampleRate is the attached unit's, 0 when held is false.
typedef void (*SCD70USBHeldChanged)(bool held, uint32_t sampleRate, void *ctx);

typedef struct SCD70USBMonitor SCD70USBMonitor;

SCD70USBMonitor *SCD70USBMonitorStart(void *serialQueue, SCD70USBHeldChanged onChange, void *ctx);
void SCD70USBMonitorStop(SCD70USBMonitor *monitor);

#ifdef __cplusplus
}
#endif
