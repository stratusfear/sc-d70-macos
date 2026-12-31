#include "SCD70USBDevice.h"
#include "SCD70USBInternal.h"
#include "SCD70USBStream.h"
#include "../Sources/USBAudioFormat.h"

#include <CoreFoundation/CoreFoundation.h>
#include <Block.h>
#include <dispatch/dispatch.h>
#include <IOKit/IOMessage.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>
#include <os/log.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define USB_LOG(fmt, ...) os_log(OS_LOG_DEFAULT, "SCD70USB: " fmt, ##__VA_ARGS__)

namespace {

constexpr uint16_t kVendorRoland     = 0x0582;
constexpr uint16_t kProductSCD70     = 0x000C;
constexpr uint8_t kInterfaceAudioOut = 0;
constexpr uint8_t kInterfaceAudioIn  = 1;

int MapReturn(IOReturn kr) {
    if (kr == kIOReturnSuccess) return SCD70_OK;
    if (kr == kIOReturnExclusiveAccess) return SCD70_BUSY;
    return SCD70_ERR;
}

}  // namespace

// ---- Pure decision logic ----

SCD70ConfigPlan SCD70PlanConfiguration(int interfaceCount, uint8_t descriptorValue) {
    SCD70ConfigPlan plan = {false, false, 0};

    // A configuration value of 0 is the unconfigured state, never a target.
    if (descriptorValue == 0) return plan;

    plan.valid = true;
    plan.value = descriptorValue;
    // Instantiate interfaces only when none exist. Setting the configuration
    // when nubs are already present would destroy and recreate them, dropping
    // another owner's open session.
    plan.configure = (interfaceCount == 0);
    return plan;
}

SCD70InterfaceRole SCD70RoleForInterface(uint8_t bInterfaceNumber) {
    switch (bInterfaceNumber) {
    case kInterfaceAudioOut: return SCD70RoleAudioOut;
    case kInterfaceAudioIn: return SCD70RoleAudioIn;
    default: return SCD70RoleNone;
    }
}

// Five attempts spanning about 3 seconds, which covers another owner
// instantiating the interfaces without retrying forever on a dead device.
enum { kMaxAcquireAttempts = 5 };

// How long starting a stream waits for its first captured audio.
enum { kFirstTimeStampWaitMs = 500 };

// Immediate restarts before a faulted stream waits between attempts, that wait,
// and the run that earns the immediate ones back.
enum { kQuickFaultRestarts = 3, kSlowRestartMs = 1000, kFaultForgivenMs = 10000 };

unsigned SCD70PlanFaultRestart(uint64_t ranMs, int *spent) {
    if (ranMs >= kFaultForgivenMs) *spent = 0;
    if (*spent >= kQuickFaultRestarts) return kSlowRestartMs;
    *spent += 1;
    return 0;
}

SCD70RetryPlan SCD70PlanRetry(int attempt, int lastResult) {
    SCD70RetryPlan plan = {false, 0};
    if (lastResult == SCD70_OK) return plan;
    if (attempt < 0 || attempt >= kMaxAcquireAttempts) return plan;

    plan.retry = true;
    // 100 ms doubling per attempt. The attempt bound above caps the last delay
    // at 1600 ms, so no separate ceiling is needed.
    plan.delayMs = 100u << (unsigned)attempt;
    return plan;
}

// ---- Testable control flow over injectable operations ----

int SCD70ConfigureVia(const SCD70DeviceOps *ops) {
    if (ops == nullptr) return SCD70_ERR;

    const int opened = ops->open(ops->ctx);
    if (opened == SCD70_BUSY) return SCD70_OK;  // another owner configures
    if (opened != SCD70_OK) return opened;

    int result      = SCD70_OK;
    const int count = ops->count_interfaces(ops->ctx);
    if (count < 0) {
        // A failed count must never authorize configuring, which would destroy
        // another process's interfaces.
        ops->close(ops->ctx);
        return SCD70_ERR;
    }

    uint8_t descValue          = 0;
    const bool haveDesc        = ops->desc_value(ops->ctx, &descValue) == SCD70_OK;
    const SCD70ConfigPlan plan = SCD70PlanConfiguration(count, haveDesc ? descValue : 0);

    if (!plan.valid) {
        result = SCD70_NOTFOUND;
    } else if (plan.configure) {
        result = ops->set_config(ops->ctx, plan.value);
    }
    ops->close(ops->ctx);
    return result;
}

int SCD70OpenInterfaceVia(const SCD70InterfaceOps *ops, SCD70InterfaceRole *outRole) {
    *outRole = SCD70RoleNone;
    if (ops == nullptr) return SCD70_ERR;

    uint8_t number = 0xFF;
    if (ops->number(ops->ctx, &number) != SCD70_OK) return SCD70_ERR;
    const SCD70InterfaceRole role = SCD70RoleForInterface(number);
    if (role == SCD70RoleNone) return SCD70_ERR;  // not ours, never open it

    // Reject any interface that is not on alt 0 without switching it, so this
    // checkpoint never touches the isochronous setting.
    uint8_t alt = 0xFF;
    if (ops->alt_setting(ops->ctx, &alt) != SCD70_OK) return SCD70_ERR;
    if (alt != 0) return SCD70_ERR;

    if (ops->open(ops->ctx) != SCD70_OK) return SCD70_ERR;

    // Read the setting again. Another process can switch it between the first
    // read and the open, and the open does not report that.
    if (ops->alt_setting(ops->ctx, &alt) != SCD70_OK || alt != 0) {
        ops->close(ops->ctx);
        return SCD70_ERR;
    }

    uint8_t endpoints = 0xFF;
    if (ops->num_endpoints(ops->ctx, &endpoints) != SCD70_OK) {
        ops->close(ops->ctx);
        return SCD70_ERR;
    }
    // Alt 0 is the vendor marker interface and reports zero endpoints, which is expected.

    *outRole = role;
    return SCD70_OK;
}

// ---- Checkpoint 4a ----

namespace {

constexpr uint8_t kSpeedFull = 1;  // kUSBDeviceSpeedFull
constexpr uint8_t kTypeIsoc  = 1;  // kUSBIsoc
constexpr uint8_t kSyncNone  = 0;  // kUSBNoSynchronizationIsocSyncType

// Return to alt 0 and read it back.
int RestoreAlt0(const SCD70StreamOps *ops) {
    if (ops->set_alt(ops->ctx, 0) != SCD70_OK) return SCD70_ALT_UNKNOWN;
    uint8_t alt = 0xFF;
    if (ops->alt_setting(ops->ctx, &alt) != SCD70_OK || alt != 0) return SCD70_ALT_UNKNOWN;
    return SCD70_OK;
}

}  // namespace

bool SCD70PipeFitsRole(SCD70InterfaceRole role, uint8_t deviceSpeed, const SCD70PipeInfo *p) {
    if (p == nullptr || deviceSpeed != kSpeedFull) return false;

    if (role != SCD70RoleAudioOut && role != SCD70RoleAudioIn) return false;
    const uint8_t direction = role == SCD70RoleAudioIn ? 1 : 0;
    return p->alt == 1 && p->direction == direction && p->endpointNumber == 1 &&
           p->transferType == kTypeIsoc && p->syncType == kSyncNone && p->usageType == 0 &&
           p->interval == 1 && p->maxPacketSize != 0 && p->maxPacketSize <= kSCD70PipeBytes;
}

bool SCD70PipeCarriesRate(uint16_t maxPacketSize, uint32_t sampleRate) {
    if (sampleRate == 0) return false;
    const uint32_t frames = (sampleRate + 999) / 1000 + 1;
    return maxPacketSize >= frames * 6;
}

int SCD70EnableStreamVia(const SCD70StreamOps *ops, SCD70InterfaceRole role, uint8_t deviceSpeed,
                         SCD70PipeInfo *outPipe) {
    if (ops == nullptr || outPipe == nullptr) return SCD70_ERR;
    if (role != SCD70RoleAudioOut && role != SCD70RoleAudioIn) return SCD70_ERR;
    if (deviceSpeed != kSpeedFull) return SCD70_ERR;

    bool ok = ops->set_alt(ops->ctx, 1) == SCD70_OK;

    uint8_t alt = 0xFF;
    if (ok) ok = ops->alt_setting(ops->ctx, &alt) == SCD70_OK && alt == 1;

    uint8_t endpoints = 0xFF;
    if (ok) ok = ops->num_endpoints(ops->ctx, &endpoints) == SCD70_OK && endpoints == 1;

    if (ok) {
        ok = ops->pipe_props(ops->ctx, kSCD70PipeRef, outPipe) == SCD70_OK &&
             SCD70PipeFitsRole(role, deviceSpeed, outPipe);
    }

    if (ok) return SCD70_OK;
    return RestoreAlt0(ops) == SCD70_OK ? SCD70_ERR : SCD70_ALT_UNKNOWN;
}

int SCD70DisableStreamVia(const SCD70StreamOps *ops) {
    if (ops == nullptr) return SCD70_ALT_UNKNOWN;
    return RestoreAlt0(ops);
}

int SCD70EnableStreamsVia(const SCD70StreamOps *out, const SCD70StreamOps *in, uint8_t deviceSpeed,
                          SCD70PipeInfo pipes[2]) {
    if (out == nullptr || in == nullptr || pipes == nullptr) return SCD70_ERR;

    const int outResult = SCD70EnableStreamVia(out, SCD70RoleAudioOut, deviceSpeed, &pipes[0]);
    if (outResult != SCD70_OK) return outResult;

    const int inResult = SCD70EnableStreamVia(in, SCD70RoleAudioIn, deviceSpeed, &pipes[1]);
    if (inResult == SCD70_OK) return SCD70_OK;

    const int outRestore = RestoreAlt0(out);
    if (inResult == SCD70_ALT_UNKNOWN || outRestore != SCD70_OK) return SCD70_ALT_UNKNOWN;
    return SCD70_ERR;
}

// ---- Checkpoint 4b ----

bool SCD70PlanRead(uint16_t pipeCapacity, uint32_t numFrames, SCD70ReadPlan *out) {
    if (out == nullptr || pipeCapacity == 0) return false;
    if (numFrames == 0 || numFrames > kSCD70MaxReadFrames) return false;
    out->reqPerFrame = pipeCapacity;
    out->numFrames   = numFrames;
    out->bufferBytes = (uint32_t)pipeCapacity * numFrames;  // at most 65535 * 64
    return true;
}

bool SCD70FrameStart(uint64_t currentFrame, uint32_t leadFrames, uint64_t *out) {
    if (out == nullptr || leadFrames == 0 || leadFrames > kSCD70MaxLeadFrames) return false;
    if (currentFrame > UINT64_MAX - leadFrames) return false;
    *out = currentFrame + leadFrames;
    return true;
}

namespace {
constexpr int32_t kReturnUnderrun = (int32_t)0xE00002E7;  // kIOReturnUnderrun
}  // namespace

bool SCD70FrameAcceptable(int32_t status, uint16_t reqCount, uint16_t actCount,
                          uint32_t bytesPerFrame) {
    if (status != 0 && status != kReturnUnderrun) return false;
    if (bytesPerFrame == 0 || actCount > reqCount) return false;
    return actCount % bytesPerFrame == 0;
}

bool SCD70ReadAccepted(const SCD70ReadReport *r, uint32_t bytesPerFrame) {
    if (r == nullptr || r->outcome != SCD70ReadCompleted) return false;
    if (r->completionReturn != 0 && r->completionReturn != kReturnUnderrun) return false;
    if (r->numFrames > kSCD70MaxReadFrames) return false;
    uint32_t received = 0;
    for (uint32_t i = 0; i < r->numFrames; i++) {
        if (!SCD70FrameAcceptable(r->frameStatus[i], r->frameReq[i], r->frameAct[i], bytesPerFrame))
            return false;
        received += r->frameAct[i];
    }
    return received > 0;
}

SCD70ReadOutcome SCD70ReadOnceVia(const SCD70ReadOps *ops, unsigned waitMs, unsigned abortWaitMs) {
    if (ops == nullptr) return SCD70ReadRejected;
    if (ops->submit(ops->ctx) != SCD70_OK) return SCD70ReadRejected;
    if (ops->wait(ops->ctx, waitMs)) return SCD70ReadCompleted;

    // AbortPipe's result is ignored: an error there does not prove that nothing
    // is outstanding, so the completion is awaited either way.
    (void)ops->abort(ops->ctx);
    return ops->wait(ops->ctx, abortWaitMs) ? SCD70ReadAborted : SCD70ReadAbandoned;
}

// ---- Live USB owner ----

struct SCD70USBDevice {
    io_service_t service;
    IOUSBDeviceInterface650 **device;
    IOUSBInterfaceInterface650 **audioOut;  // IF 0
    IOUSBInterfaceInterface650 **audioIn;   // IF 1
    uint32_t sampleRate;
    uint16_t pipeBytes[2];  // IF 0, IF 1
};

namespace {

// Device ops backed by an IOUSBDeviceInterface650.

int DevOpen(void *ctx) {
    IOUSBDeviceInterface650 **d = (IOUSBDeviceInterface650 **)ctx;
    return MapReturn((*d)->USBDeviceOpen(d));
}
int DevCountInterfaces(void *ctx) {
    IOUSBDeviceInterface650 **d   = (IOUSBDeviceInterface650 **)ctx;
    IOUSBFindInterfaceRequest req = {kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare,
                                     kIOUSBFindInterfaceDontCare, kIOUSBFindInterfaceDontCare};
    io_iterator_t it              = 0;
    if ((*d)->CreateInterfaceIterator(d, &req, &it) != kIOReturnSuccess) return SCD70_ERR;
    int n = 0;
    io_service_t s;
    while ((s = IOIteratorNext(it)) != 0) {
        n++;
        IOObjectRelease(s);
    }
    // IOIteratorNext returns 0 both at the end and when the iteration was
    // disrupted. A disrupted count must not read as zero, which would wrongly
    // authorize SetConfiguration and destroy another owner's interfaces.
    const boolean_t valid = IOIteratorIsValid(it);
    IOObjectRelease(it);
    return valid ? n : SCD70_ERR;
}
int DevDescValue(void *ctx, uint8_t *out) {
    IOUSBDeviceInterface650 **d          = (IOUSBDeviceInterface650 **)ctx;
    IOUSBConfigurationDescriptorPtr desc = nullptr;
    if ((*d)->GetConfigurationDescriptorPtr(d, 0, &desc) != kIOReturnSuccess || desc == nullptr) {
        return SCD70_ERR;
    }
    *out = desc->bConfigurationValue;
    return SCD70_OK;
}
int DevSetConfig(void *ctx, uint8_t value) {
    IOUSBDeviceInterface650 **d = (IOUSBDeviceInterface650 **)ctx;
    const int r                 = MapReturn((*d)->SetConfiguration(d, value));
    USB_LOG("SetConfiguration(%u) -> %d", value, r);
    return r;
}
void DevClose(void *ctx) {
    IOUSBDeviceInterface650 **d = (IOUSBDeviceInterface650 **)ctx;
    (*d)->USBDeviceClose(d);
}

// Interface ops backed by an IOUSBInterfaceInterface650.

int IfNumber(void *ctx, uint8_t *out) {
    IOUSBInterfaceInterface650 **i = (IOUSBInterfaceInterface650 **)ctx;
    UInt8 v                        = 0xFF;
    const int r                    = MapReturn((*i)->GetInterfaceNumber(i, &v));
    *out                           = v;
    return r;
}
int IfAltSetting(void *ctx, uint8_t *out) {
    IOUSBInterfaceInterface650 **i = (IOUSBInterfaceInterface650 **)ctx;
    UInt8 v                        = 0xFF;
    const int r                    = MapReturn((*i)->GetAlternateSetting(i, &v));
    *out                           = v;
    return r;
}
int IfOpen(void *ctx) {
    IOUSBInterfaceInterface650 **i = (IOUSBInterfaceInterface650 **)ctx;
    return MapReturn((*i)->USBInterfaceOpen(i));
}
int IfNumEndpoints(void *ctx, uint8_t *out) {
    IOUSBInterfaceInterface650 **i = (IOUSBInterfaceInterface650 **)ctx;
    UInt8 v                        = 0xFF;
    const int r                    = MapReturn((*i)->GetNumEndpoints(i, &v));
    *out                           = v;
    return r;
}
void IfClose(void *ctx) {
    IOUSBInterfaceInterface650 **i = (IOUSBInterfaceInterface650 **)ctx;
    (*i)->USBInterfaceClose(i);
}

IOUSBInterfaceInterface650 **MakeInterface(io_service_t service) {
    IOCFPlugInInterface **plugIn = nullptr;
    SInt32 score                 = 0;
    if (IOCreatePlugInInterfaceForService(service, kIOUSBInterfaceUserClientTypeID,
                                          kIOCFPlugInInterfaceID, &plugIn,
                                          &score) != kIOReturnSuccess ||
        plugIn == nullptr) {
        return nullptr;
    }
    IOUSBInterfaceInterface650 **intf = nullptr;
    (*plugIn)->QueryInterface(plugIn, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID650),
                              (LPVOID *)&intf);
    (*plugIn)->Release(plugIn);
    return intf;
}

// Open an audio interface (IF 0 or IF 1) on alt 0. Returns the opened
// interface and its role, or NULL and SCD70RoleNone.
IOUSBInterfaceInterface650 **OpenAudioInterface(io_service_t service, SCD70InterfaceRole *outRole) {
    *outRole                          = SCD70RoleNone;
    IOUSBInterfaceInterface650 **intf = MakeInterface(service);
    if (intf == nullptr) return nullptr;

    SCD70InterfaceOps ops = {IfNumber, IfAltSetting, IfOpen, IfNumEndpoints, IfClose, intf};
    if (SCD70OpenInterfaceVia(&ops, outRole) != SCD70_OK) {
        (*intf)->Release(intf);  // never opened, or opened then closed by the core
        return nullptr;
    }
    return intf;
}

void CloseInterface(IOUSBInterfaceInterface650 **intf) {
    if (intf == nullptr) return;
    (*intf)->USBInterfaceClose(intf);
    (*intf)->Release(intf);
}

}  // namespace

static CFMutableDictionaryRef SCD70MatchingDict(void) {
    CFMutableDictionaryRef match = IOServiceMatching(kIOUSBDeviceClassName);
    if (match == nullptr) return nullptr;

    const SInt32 vid   = kVendorRoland;
    const SInt32 pid   = kProductSCD70;
    CFNumberRef vidRef = CFNumberCreate(nullptr, kCFNumberSInt32Type, &vid);
    CFNumberRef pidRef = CFNumberCreate(nullptr, kCFNumberSInt32Type, &pid);
    // CFDictionarySetValue with a null value aborts the process.
    if (vidRef == nullptr || pidRef == nullptr) {
        if (vidRef != nullptr) CFRelease(vidRef);
        if (pidRef != nullptr) CFRelease(pidRef);
        CFRelease(match);
        return nullptr;
    }
    CFDictionarySetValue(match, CFSTR(kUSBVendorID), vidRef);
    CFDictionarySetValue(match, CFSTR(kUSBProductID), pidRef);
    CFRelease(vidRef);
    CFRelease(pidRef);
    return match;
}

// Build the owner around an already-matched service. The service reference is
// consumed on success and on failure.
static SCD70USBDevice *SCD70USBDeviceAdopt(io_service_t service);

SCD70USBDevice *SCD70USBDeviceFind(void) {
    CFMutableDictionaryRef match = SCD70MatchingDict();
    if (match == nullptr) return nullptr;

    // IOServiceGetMatchingService consumes one reference to the dictionary.
    io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, match);
    if (service == 0) {
        USB_LOG("device 0582:000c not found");
        return nullptr;
    }
    return SCD70USBDeviceAdopt(service);
}

static SCD70USBDevice *SCD70USBDeviceAdopt(io_service_t service) {
    IOCFPlugInInterface **plugIn = nullptr;
    SInt32 score                 = 0;
    if (IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID,
                                          kIOCFPlugInInterfaceID, &plugIn,
                                          &score) != kIOReturnSuccess ||
        plugIn == nullptr) {
        USB_LOG("no device plug-in interface");
        IOObjectRelease(service);
        return nullptr;
    }

    IOUSBDeviceInterface650 **device = nullptr;
    (*plugIn)->QueryInterface(plugIn, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID650),
                              (LPVOID *)&device);
    (*plugIn)->Release(plugIn);
    if (device == nullptr) {
        USB_LOG("no device interface");
        IOObjectRelease(service);
        return nullptr;
    }

    SCD70USBDevice *dev = (SCD70USBDevice *)calloc(1, sizeof(SCD70USBDevice));
    if (dev == nullptr) {
        (*device)->Release(device);
        IOObjectRelease(service);
        return nullptr;
    }
    dev->service = service;
    dev->device  = device;

    // The kernel caches this descriptor at enumeration, so reading it needs no
    // configured device and no request to the unit.
    IOUSBConfigurationDescriptorPtr config = nullptr;
    if ((*device)->GetConfigurationDescriptorPtr(device, 0, &config) != kIOReturnSuccess ||
        config == nullptr ||
        !SCD70ConfigurationRate((const uint8_t *)config, USBToHostWord(config->wTotalLength),
                                &dev->sampleRate)) {
        USB_LOG("no usable sample rate in the configuration descriptor");
        SCD70USBDeviceFree(dev);
        return nullptr;
    }
    USB_LOG("found device 0582:000c at %u Hz", dev->sampleRate);
    return dev;
}

int SCD70USBDeviceEnsureConfigured(SCD70USBDevice *dev) {
    if (dev == nullptr || dev->device == nullptr) return SCD70_ERR;
    SCD70DeviceOps ops = {DevOpen,      DevCountInterfaces, DevDescValue,
                          DevSetConfig, DevClose,           dev->device};
    return SCD70ConfigureVia(&ops);
}

int SCD70USBDeviceOpenInterfaces(SCD70USBDevice *dev) {
    if (dev == nullptr || dev->device == nullptr) return SCD70_ERR;
    IOUSBDeviceInterface650 **device = dev->device;

    IOUSBFindInterfaceRequest req;
    req.bInterfaceClass    = kIOUSBFindInterfaceDontCare;
    req.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
    req.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
    req.bAlternateSetting  = kIOUSBFindInterfaceDontCare;

    io_iterator_t iter = 0;
    if ((*device)->CreateInterfaceIterator(device, &req, &iter) != kIOReturnSuccess) {
        USB_LOG("CreateInterfaceIterator failed");
        return SCD70_NOTFOUND;
    }

    io_service_t service;
    while ((service = IOIteratorNext(iter)) != 0) {
        SCD70InterfaceRole role           = SCD70RoleNone;
        IOUSBInterfaceInterface650 **intf = OpenAudioInterface(service, &role);
        IOObjectRelease(service);
        if (intf == nullptr) continue;

        if (role == SCD70RoleAudioOut && dev->audioOut == nullptr) {
            dev->audioOut = intf;
        } else if (role == SCD70RoleAudioIn && dev->audioIn == nullptr) {
            dev->audioIn = intf;
        } else {
            CloseInterface(intf);  // duplicate role
        }
    }
    IOObjectRelease(iter);

    if (dev->audioOut == nullptr || dev->audioIn == nullptr) {
        USB_LOG("did not open both audio interfaces (out %p, in %p)", (void *)dev->audioOut,
                (void *)dev->audioIn);
        return SCD70_NOTFOUND;
    }
    USB_LOG("holding IF0 and IF1 on alt 0");
    return SCD70_OK;
}

bool SCD70USBDeviceHasInterfaces(const SCD70USBDevice *dev) {
    return dev != nullptr && dev->audioOut != nullptr && dev->audioIn != nullptr;
}

uint32_t SCD70USBDeviceSampleRate(const SCD70USBDevice *dev) {
    return dev != nullptr ? dev->sampleRate : 0;
}

uint16_t SCD70USBDevicePipeBytes(const SCD70USBDevice *dev, SCD70InterfaceRole role) {
    if (dev == nullptr || role == SCD70RoleNone) return 0;
    return dev->pipeBytes[role == SCD70RoleAudioIn ? 1 : 0];
}

IOUSBInterfaceInterface650 **SCD70USBDeviceInterface(SCD70USBDevice *dev, SCD70InterfaceRole role) {
    if (dev == nullptr) return nullptr;
    if (role == SCD70RoleAudioOut) return dev->audioOut;
    if (role == SCD70RoleAudioIn) return dev->audioIn;
    return nullptr;
}

// ---- Checkpoint 4a live ----

namespace {

// Stream ops backed by an IOUSBInterfaceInterface650. The first raw IOReturn
// is kept, because MapReturn folds bandwidth and scheduling errors into one.
struct StreamCtx {
    IOUSBInterfaceInterface650 **intf;
    IOReturn firstError;
};

int Track(StreamCtx *c, IOReturn kr) {
    if (kr != kIOReturnSuccess && c->firstError == kIOReturnSuccess) c->firstError = kr;
    return kr == kIOReturnSuccess ? SCD70_OK : SCD70_ERR;
}

int StSetAlt(void *ctx, uint8_t alt) {
    StreamCtx *c = (StreamCtx *)ctx;
    return Track(c, (*c->intf)->SetAlternateInterface(c->intf, alt));
}
int StAlt(void *ctx, uint8_t *out) {
    StreamCtx *c = (StreamCtx *)ctx;
    UInt8 v      = 0xFF;
    const int r  = Track(c, (*c->intf)->GetAlternateSetting(c->intf, &v));
    *out         = v;
    return r;
}
int StEndpoints(void *ctx, uint8_t *out) {
    StreamCtx *c = (StreamCtx *)ctx;
    UInt8 v      = 0xFF;
    const int r  = Track(c, (*c->intf)->GetNumEndpoints(c->intf, &v));
    *out         = v;
    return r;
}
int PipeProps(IOUSBInterfaceInterface650 **intf, uint8_t pipeRef, SCD70PipeInfo *out,
              IOReturn *outReturn) {
    IOUSBEndpointProperties props;
    memset(&props, 0, sizeof props);
    props.bVersion    = kUSBEndpointPropertiesVersion3;
    const IOReturn kr = (*intf)->GetPipePropertiesV3(intf, pipeRef, &props);
    *outReturn        = kr;
    if (kr != kIOReturnSuccess) return SCD70_ERR;
    out->alt            = props.bAlternateSetting;
    out->direction      = props.bDirection;
    out->endpointNumber = props.bEndpointNumber;
    out->transferType   = props.bTransferType;
    out->syncType       = props.bSyncType;
    out->usageType      = props.bUsageType;
    out->interval       = props.bInterval;
    out->maxPacketSize  = props.wMaxPacketSize;
    return SCD70_OK;
}
int StPipeProps(void *ctx, uint8_t pipeRef, SCD70PipeInfo *out) {
    StreamCtx *c = (StreamCtx *)ctx;
    IOReturn kr  = kIOReturnSuccess;
    PipeProps(c->intf, pipeRef, out, &kr);
    return Track(c, kr);
}

}  // namespace

int SCD70USBDeviceEnableStreams(SCD70USBDevice *dev, SCD70StreamReport *report) {
    if (report == nullptr) return SCD70_ERR;
    memset(report, 0, sizeof *report);
    report->result = SCD70_NOTFOUND;
    if (!SCD70USBDeviceHasInterfaces(dev) || dev->device == nullptr) return report->result;

    UInt8 speed = 0xFF;
    if ((*dev->device)->GetDeviceSpeed(dev->device, &speed) != kIOReturnSuccess) {
        report->result = SCD70_ERR;
        return report->result;
    }
    report->speed = speed;

    StreamCtx outCtx      = {dev->audioOut, kIOReturnSuccess};
    StreamCtx inCtx       = {dev->audioIn, kIOReturnSuccess};
    SCD70StreamOps outOps = {StSetAlt, StAlt, StEndpoints, StPipeProps, &outCtx};
    SCD70StreamOps inOps  = {StSetAlt, StAlt, StEndpoints, StPipeProps, &inCtx};
    report->result        = SCD70EnableStreamsVia(&outOps, &inOps, speed, report->pipes);
    report->firstError[0] = outCtx.firstError;
    report->firstError[1] = inCtx.firstError;
    if (report->result == SCD70_OK) {
        for (int i = 0; i < 2; i++) {
            dev->pipeBytes[i] = report->pipes[i].maxPacketSize;
            if (!SCD70PipeCarriesRate(dev->pipeBytes[i], dev->sampleRate)) {
                USB_LOG("IF%d takes %u bytes, too few for %u Hz", i, dev->pipeBytes[i],
                        dev->sampleRate);
                report->result = SCD70_ERR;
            }
        }
        if (report->result != SCD70_OK && SCD70USBDeviceDisableStreams(dev) != SCD70_OK)
            report->result = SCD70_ALT_UNKNOWN;
    }
    return report->result;
}

int SCD70USBDeviceDisableStreams(SCD70USBDevice *dev) {
    if (!SCD70USBDeviceHasInterfaces(dev)) return SCD70_ALT_UNKNOWN;
    StreamCtx outCtx      = {dev->audioOut, kIOReturnSuccess};
    StreamCtx inCtx       = {dev->audioIn, kIOReturnSuccess};
    SCD70StreamOps outOps = {StSetAlt, StAlt, StEndpoints, StPipeProps, &outCtx};
    SCD70StreamOps inOps  = {StSetAlt, StAlt, StEndpoints, StPipeProps, &inCtx};
    const int in          = SCD70DisableStreamVia(&inOps);
    const int out         = SCD70DisableStreamVia(&outOps);
    return (in == SCD70_OK && out == SCD70_OK) ? SCD70_OK : SCD70_ALT_UNKNOWN;
}

// ---- Checkpoint 4b live ----

namespace {

// Everything the completion can reach. It lives on the heap so an abandoned
// read can leave it allocated after this function returns.
struct ReadCtx {
    IOUSBInterfaceInterface650 **intf;
    uint8_t *buffer;
    IOUSBIsocFrame *frames;
    uint32_t numFrames;
    uint32_t leadFrames;
    uint64_t busFrame;
    uint64_t frameStart;
    IOReturn submitReturn;
    IOReturn completionReturn;
    bool completed;
};

void ReadCompleted(void *refcon, IOReturn result, void *arg0) {
    (void)arg0;
    ReadCtx *c          = (ReadCtx *)refcon;
    c->completionReturn = result;
    c->completed        = true;
}

int ReadSubmit(void *ctx) {
    ReadCtx *c   = (ReadCtx *)ctx;
    UInt64 frame = 0;
    AbsoluteTime at;
    IOReturn kr = (*c->intf)->GetBusFrameNumber(c->intf, &frame, &at);
    if (kr != kIOReturnSuccess) {
        c->submitReturn = kr;
        return SCD70_ERR;
    }
    uint64_t start = 0;
    if (!SCD70FrameStart(frame, c->leadFrames, &start)) {
        c->submitReturn = kIOReturnBadArgument;
        return SCD70_ERR;
    }
    // Nothing runs between reading the frame and submitting.
    kr = (*c->intf)->ReadIsochPipeAsync(c->intf, kSCD70PipeRef, c->buffer, start, c->numFrames,
                                        c->frames, ReadCompleted, c);
    c->busFrame     = frame;
    c->frameStart   = start;
    c->submitReturn = kr;
    return kr == kIOReturnSuccess ? SCD70_OK : SCD70_ERR;
}

bool ReadWait(void *ctx, unsigned ms) {
    ReadCtx *c = (ReadCtx *)ctx;
    const uint64_t deadline =
        clock_gettime_nsec_np(CLOCK_UPTIME_RAW) + (uint64_t)ms * NSEC_PER_MSEC;
    // A return from the run loop is not a completion. Only the flag is.
    while (!c->completed) {
        const uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
        if (now >= deadline) break;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, (double)(deadline - now) / NSEC_PER_SEC, true);
    }
    return c->completed;
}

int ReadAbort(void *ctx) {
    ReadCtx *c = (ReadCtx *)ctx;
    return MapReturn((*c->intf)->AbortPipe(c->intf, kSCD70PipeRef));
}

}  // namespace

int SCD70USBDeviceReadOnce(SCD70USBDevice *dev, uint32_t numFrames, uint32_t leadFrames,
                           unsigned waitMs, SCD70ReadReport *report) {
    if (report == nullptr) return SCD70_ERR;
    memset(report, 0, sizeof *report);
    report->outcome = SCD70ReadRejected;
    if (!SCD70USBDeviceHasInterfaces(dev) || dev->device == nullptr) return SCD70_NOTFOUND;
    IOUSBInterfaceInterface650 **intf = dev->audioIn;

    // Validate the live pipe right before use. A checkpoint 4a result from
    // earlier says nothing about the pipe now.
    UInt8 speed = 0xFF;
    UInt8 alt   = 0xFF;
    SCD70PipeInfo pipe;
    memset(&pipe, 0, sizeof pipe);
    IOReturn kr = (*dev->device)->GetDeviceSpeed(dev->device, &speed);
    if (kr != kIOReturnSuccess) {
        report->setupFailure = "device speed";
        report->setupReturn  = kr;
        return SCD70_ERR;
    }
    kr = (*intf)->GetAlternateSetting(intf, &alt);
    if (kr != kIOReturnSuccess || alt != 1) {
        report->setupFailure = "alt 1";
        report->setupReturn  = kr;
        return SCD70_ERR;
    }
    if (PipeProps(intf, kSCD70PipeRef, &pipe, &kr) != SCD70_OK ||
        !SCD70PipeFitsRole(SCD70RoleAudioIn, speed, &pipe)) {
        report->setupFailure = "pipe properties";
        report->setupReturn  = kr;
        return SCD70_ERR;
    }

    SCD70ReadPlan plan;
    if (!SCD70PlanRead(pipe.maxPacketSize, numFrames, &plan)) {
        report->setupFailure = "read plan";
        return SCD70_ERR;
    }

    // Create retains the source for the caller in every case, so it is
    // released after removal.
    CFRunLoopSourceRef source = nullptr;
    kr                        = (*intf)->CreateInterfaceAsyncEventSource(intf, &source);
    if (kr != kIOReturnSuccess || source == nullptr) {
        report->setupFailure = "async event source";
        report->setupReturn  = kr;
        return SCD70_ERR;
    }

    ReadCtx *c             = (ReadCtx *)calloc(1, sizeof(ReadCtx));
    uint8_t *buffer        = (uint8_t *)malloc(plan.bufferBytes);
    IOUSBIsocFrame *frames = (IOUSBIsocFrame *)calloc(plan.numFrames, sizeof(IOUSBIsocFrame));
    if (c == nullptr || buffer == nullptr || frames == nullptr) {
        free(c);
        free(buffer);
        free(frames);
        CFRelease(source);
        report->setupFailure = "allocation";
        return SCD70_ERR;
    }

    memset(buffer, kSCD70ReadFill, plan.bufferBytes);
    for (uint32_t i = 0; i < plan.numFrames; i++) {
        frames[i].frStatus   = kIOReturnNotReady;
        frames[i].frReqCount = plan.reqPerFrame;
        frames[i].frActCount = 0;
    }
    c->intf       = intf;
    c->buffer     = buffer;
    c->frames     = frames;
    c->numFrames  = plan.numFrames;
    c->leadFrames = leadFrames;

    CFRunLoopAddSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    SCD70ReadOps ops = {ReadSubmit, ReadWait, ReadAbort, c};
    report->outcome  = SCD70ReadOnceVia(&ops, waitMs, waitMs);

    report->submitReturn     = c->submitReturn;
    report->completionReturn = c->completionReturn;
    report->busFrame         = c->busFrame;
    report->frameStart       = c->frameStart;
    report->numFrames        = plan.numFrames;
    report->buffer           = buffer;
    report->bufferBytes      = plan.bufferBytes;

    if (report->outcome == SCD70ReadAbandoned) {
        // The kernel may still write the buffer and frame list. Keep all of it.
        return SCD70_ERR;
    }

    CFRunLoopRemoveSource(CFRunLoopGetCurrent(), source, kCFRunLoopDefaultMode);
    CFRelease(source);
    for (uint32_t i = 0; i < plan.numFrames; i++) {
        report->frameStatus[i] = frames[i].frStatus;
        report->frameReq[i]    = frames[i].frReqCount;
        report->frameAct[i]    = frames[i].frActCount;
    }
    free(frames);
    free(c);
    return report->outcome == SCD70ReadRejected ? SCD70_ERR : SCD70_OK;
}

void SCD70USBDeviceFree(SCD70USBDevice *dev) {
    if (dev == nullptr) return;
    CloseInterface(dev->audioOut);
    CloseInterface(dev->audioIn);
    if (dev->device != nullptr) (*dev->device)->Release(dev->device);
    if (dev->service != 0) IOObjectRelease(dev->service);
    free(dev);
}

// ---- Arrival and removal monitor ----

struct SCD70USBMonitor {
    dispatch_queue_t queue;
    IONotificationPortRef port;
    io_iterator_t arrivals;
    io_object_t termination;
    SCD70USBDevice *device;
    SCD70USBHeldChanged onChange;
    void *ctx;
    // Bumped on every release. A retry queued against an older attachment
    // carries the old value and drops itself.
    uint64_t generation;
    bool held;
    // The scheduled retry, held so teardown can cancel it. Without this a
    // pending block outlives the monitor and dereferences freed memory.
    dispatch_block_t pendingRetry;
    SCD70Stream *stream;
    SCD70StreamConfig streamConfig;
    SCD70StreamOwner owner;
    bool announced;  // the owner accepted running true for this stream
    // Bumped for every stream start and stop. A fault reported for an older
    // stream carries an older token and is ignored.
    uint64_t streamToken;
    // An engine that could not be joined may still have transfers in the
    // kernel and can still call back into this monitor. Permanent: the device
    // is never streamed again or closed, and the monitor is never freed.
    bool abandoned;
    // An interface left on an unknown setting. This belongs to the attachment,
    // not to the process: a removal retires it, because the next arrival
    // enumerates fresh interfaces on alt 0.
    bool altUnknown;
    // Set while an owner wants a stream, so one starts again after the unit
    // is unplugged and plugged back in.
    bool wantStream;
    // Immediate restarts spent, see SCD70PlanFaultRestart. Cleared when the
    // owner asks again and when the attachment retires.
    int faultRestarts;
    uint64_t streamStartedNs;
};

namespace {

void MonitorTryAcquire(SCD70USBMonitor *m, int attempt);
bool MonitorStartStream(SCD70USBMonitor *m);
void MonitorScheduleRestart(SCD70USBMonitor *m, unsigned delayMs);

void MonitorReport(SCD70USBMonitor *m, bool held) {
    if (m->held == held) return;
    m->held = held;
    if (m->onChange != nullptr)
        m->onChange(held, held ? SCD70USBDeviceSampleRate(m->device) : 0, m->ctx);
}

void MonitorCancelRetry(SCD70USBMonitor *m) {
    if (m->pendingRetry == nullptr) return;
    dispatch_block_cancel(m->pendingRetry);
    Block_release(m->pendingRetry);
    m->pendingRetry = nullptr;
}

// SCD70_OK when nothing runs any more and both interfaces are confirmed on alt 0.
// A removed device has nothing to restore and nothing to quarantine: its
// interfaces are gone, and the next arrival enumerates fresh ones on alt 0.
int MonitorStopStream(SCD70USBMonitor *m, bool deviceGone) {
    if (m->stream == nullptr) return m->abandoned || m->altUnknown ? SCD70_ERR : SCD70_OK;
    m->streamToken++;
    SCD70StreamStats stats;
    int result = SCD70_OK;
    if (SCD70StreamStop(&m->stream, &stats) != SCD70_OK) {
        USB_LOG("stream abandoned, quarantining the device");
        m->abandoned = true;
        result       = SCD70_ERR;
    } else if (deviceGone) {
        USB_LOG("stream stopped by removal");
    } else if (SCD70USBDeviceDisableStreams(m->device) != SCD70_OK) {
        // A removal can reach this first, through a faulted engine, so this
        // state must not outlive the attachment.
        USB_LOG("alt 0 unconfirmed after stop");
        m->altUnknown = true;
        result        = SCD70_ERR;
    } else {
        USB_LOG("stream stopped: %llu frames captured, %llu played, worst delay %llu ms, "
                "error 0x%08x",
                (unsigned long long)stats.capturedFrames, (unsigned long long)stats.playedFrames,
                (unsigned long long)stats.maxLatencyFrames, (uint32_t)stats.firstError);
    }
    if (m->announced) {
        m->announced = false;
        if (m->owner.stateChanged != nullptr) m->owner.stateChanged(m->owner.context, false);
    }
    return result;
}

// Start the stream an owner wants, and keep trying while it cannot start. The
// HAL does not repeat StartIO, so nothing else would.
bool MonitorStartOrRetry(SCD70USBMonitor *m) {
    if (MonitorStartStream(m)) return true;
    MonitorScheduleRestart(m, kSlowRestartMs);
    return false;
}

// Shares the retry slot with acquisition, which only waits while no device is
// held. This only waits while one is.
void MonitorScheduleRestart(SCD70USBMonitor *m, unsigned delayMs) {
    if (!m->held || m->abandoned || m->altUnknown) return;
    const uint64_t generation = m->generation;
    MonitorCancelRetry(m);
    m->pendingRetry = dispatch_block_create(DISPATCH_BLOCK_ASSIGN_CURRENT, ^{
        if (m->generation != generation) return;  // a removal superseded this
        MonitorCancelRetry(m);
        if (m->wantStream && m->stream == nullptr) MonitorStartOrRetry(m);
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)delayMs * NSEC_PER_MSEC), m->queue,
                   m->pendingRetry);
}

// Engine thread. The stop runs on the monitor queue, behind whatever is there.
void MonitorEngineFaulted(void *ctx, uint64_t token) {
    SCD70USBMonitor *m = (SCD70USBMonitor *)ctx;
    dispatch_async(m->queue, ^{
        if (m->stream == nullptr || m->streamToken != token) return;
        const uint64_t ranMs =
            (clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - m->streamStartedNs) / NSEC_PER_MSEC;
        USB_LOG("stream faulted after %llu ms, stopping", (unsigned long long)ranMs);
        MonitorStopStream(m, false);
        if (!m->wantStream) return;
        const unsigned delayMs = SCD70PlanFaultRestart(ranMs, &m->faultRestarts);
        if (delayMs == 0) {
            MonitorStartOrRetry(m);
        } else {
            MonitorScheduleRestart(m, delayMs);
        }
    });
}

bool MonitorStartStream(SCD70USBMonitor *m) {
    if (m->stream != nullptr) return true;
    if (m->device == nullptr || m->abandoned || m->altUnknown) return false;
    if (m->owner.prepare != nullptr && !m->owner.prepare(m->owner.context)) return false;
    SCD70StreamReport report;
    const int enabled = SCD70USBDeviceEnableStreams(m->device, &report);
    if (enabled != SCD70_OK) {
        USB_LOG("enable streams failed: %d", enabled);
        if (enabled == SCD70_ALT_UNKNOWN) m->altUnknown = true;
        return false;
    }

    m->streamToken++;
    m->streamStartedNs       = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    SCD70StreamConfig config = m->streamConfig;
    config.faulted           = MonitorEngineFaulted;
    config.faultContext      = m;
    config.faultToken        = m->streamToken;
    bool startAbandoned      = false;
    m->stream                = SCD70StreamStart(m->device, &config, &startAbandoned);
    if (m->stream == nullptr) {
        if (startAbandoned) {
            // Restoring alt 0 under an engine the kernel still owns is the one
            // thing that must never happen.
            USB_LOG("stream start did not settle, quarantining the device");
            m->abandoned = true;
        } else if (SCD70USBDeviceDisableStreams(m->device) != SCD70_OK) {
            m->altUnknown = true;
        }
        return false;
    }

    // Wait for the first timestamp here, so a removal or fault queued meanwhile
    // runs only after this start has either committed or backed out.
    bool published = config.timeStamp == nullptr;
    for (int waited = 0; !published && waited < kFirstTimeStampWaitMs; waited += 2) {
        SCD70StreamStats stats;
        SCD70StreamGetStats(m->stream, &stats);
        if (!stats.running) break;
        int64_t sample;
        uint64_t host;
        published = SCD70TimeStampRead(config.timeStamp, &sample, &host);
        if (!published) usleep(2000);
    }
    if (!published) {
        USB_LOG("no timestamp from the stream, stopping it");
        MonitorStopStream(m, false);
        return false;
    }
    if (m->owner.stateChanged != nullptr && !m->owner.stateChanged(m->owner.context, true)) {
        MonitorStopStream(m, false);
        return false;
    }
    m->announced = true;
    return true;
}

void MonitorRelease(SCD70USBMonitor *m, bool deviceGone) {
    m->generation += 1;
    MonitorCancelRetry(m);
    MonitorStopStream(m, deviceGone);
    if (m->termination != 0) {
        IOObjectRelease(m->termination);
        m->termination = 0;
    }
    if (m->device != nullptr && !m->abandoned) SCD70USBDeviceFree(m->device);
    m->device = nullptr;
    // The interfaces this belonged to are gone with the attachment.
    m->altUnknown    = false;
    m->faultRestarts = 0;
    MonitorReport(m, false);
}

void TerminationCallback(void *refcon, io_service_t service, uint32_t type, void *arg) {
    (void)service;
    (void)arg;
    if (type != kIOMessageServiceIsTerminated) return;
    SCD70USBMonitor *m = (SCD70USBMonitor *)refcon;
    USB_LOG("device removed, releasing interfaces");
    MonitorRelease(m, true);
    // An arrival that landed while the old attachment was still held was
    // discarded, so nothing else would look for the unit now.
    if (!m->abandoned) MonitorTryAcquire(m, 0);
}

void MonitorTryAcquire(SCD70USBMonitor *m, int attempt) {
    if (m->held) return;

    // Enumerate fresh on every attempt. A snapshot taken before another owner
    // instantiated the interfaces would stay empty forever.
    int result          = SCD70_NOTFOUND;
    SCD70USBDevice *dev = SCD70USBDeviceFind();
    if (dev != nullptr) {
        result = SCD70USBDeviceEnsureConfigured(dev);
        if (result == SCD70_OK) result = SCD70USBDeviceOpenInterfaces(dev);
        if (result != SCD70_OK) {
            SCD70USBDeviceFree(dev);
            dev = nullptr;
        }
    }

    if (result == SCD70_OK) {
        // Without this notification a removal is invisible, and the monitor
        // would hold interfaces that no longer exist for the life of the
        // process. Treat it as a failed acquisition and retry.
        if (IOServiceAddInterestNotification(m->port, dev->service, kIOGeneralInterest,
                                             TerminationCallback, m,
                                             &m->termination) != kIOReturnSuccess) {
            m->termination = 0;
            SCD70USBDeviceFree(dev);
            result = SCD70_ERR;
        } else {
            m->device = dev;
            USB_LOG("acquired IF0 and IF1 on attempt %d", attempt);
            MonitorReport(m, true);
            // The owner still wants a stream after a replug, and it cannot ask
            // for one from here: its request would wait on this queue.
            if (m->wantStream) MonitorStartOrRetry(m);
            return;
        }
    }

    const SCD70RetryPlan plan = SCD70PlanRetry(attempt, result);
    if (!plan.retry) {
        USB_LOG("giving up acquisition after attempt %d", attempt);
        return;
    }
    const uint64_t generation = m->generation;
    MonitorCancelRetry(m);
    m->pendingRetry = dispatch_block_create(DISPATCH_BLOCK_ASSIGN_CURRENT, ^{
        if (m->generation != generation) return;  // a removal superseded this
        MonitorCancelRetry(m);
        MonitorTryAcquire(m, attempt + 1);
    });
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)plan.delayMs * NSEC_PER_MSEC),
                   m->queue, m->pendingRetry);
}

void ArrivalCallback(void *refcon, io_iterator_t iterator) {
    SCD70USBMonitor *m = (SCD70USBMonitor *)refcon;
    io_service_t service;
    bool arrived = false;
    // The iterator must be drained or the notification never re-arms.
    while ((service = IOIteratorNext(iterator)) != 0) {
        IOObjectRelease(service);
        arrived = true;
    }
    if (arrived && !m->held) MonitorTryAcquire(m, 0);
}

}  // namespace

SCD70USBMonitor *SCD70USBMonitorStart(void *serialQueue, SCD70USBHeldChanged onChange, void *ctx) {
    if (serialQueue == nullptr) return nullptr;

    SCD70USBMonitor *m = (SCD70USBMonitor *)calloc(1, sizeof(SCD70USBMonitor));
    if (m == nullptr) return nullptr;
    m->queue    = (dispatch_queue_t)serialQueue;
    m->onChange = onChange;
    m->ctx      = ctx;

    m->port = IONotificationPortCreate(kIOMainPortDefault);
    if (m->port == nullptr) {
        free(m);
        return nullptr;
    }
    IONotificationPortSetDispatchQueue(m->port, m->queue);

    CFMutableDictionaryRef match = SCD70MatchingDict();
    if (match == nullptr) {
        IONotificationPortDestroy(m->port);
        free(m);
        return nullptr;
    }
    // IOServiceAddMatchingNotification consumes the dictionary reference.
    if (IOServiceAddMatchingNotification(m->port, kIOFirstMatchNotification, match, ArrivalCallback,
                                         m, &m->arrivals) != kIOReturnSuccess) {
        IONotificationPortDestroy(m->port);
        free(m);
        return nullptr;
    }
    // Draining arms the notification and handles a device already attached. It
    // runs on the monitor queue because that queue is already delivering
    // notifications: a drain on this thread would race a removal that lands
    // while acquisition is still opening the interfaces.
    dispatch_sync(m->queue, ^{
        ArrivalCallback(m, m->arrivals);
    });
    return m;
}

int SCD70USBMonitorSetStream(SCD70USBMonitor *m, const SCD70StreamConfig *config,
                             const SCD70StreamOwner *owner) {
    if (m == nullptr) return SCD70_ERR;
    __block int result = SCD70_ERR;
    dispatch_sync(m->queue, ^{
        m->wantStream     = false;
        m->faultRestarts  = 0;
        const int stopped = MonitorStopStream(m, false);
        if (config == nullptr) {
            result = stopped;
            return;
        }
        m->streamConfig = *config;
        m->owner        = owner != nullptr ? *owner : SCD70StreamOwner{};
        m->wantStream   = true;
        // Acquisition gives up after a few seconds and then waits for an
        // arrival. A restart of coreaudiod produces exactly the case that
        // outlives it: the previous host still holds the interfaces, and the
        // unit is never unplugged, so no arrival ever comes. A client asking
        // for audio is the other moment worth trying.
        if (!m->held && !m->abandoned) MonitorTryAcquire(m, 0);
        // Acquiring may have started it already.
        result = stopped == SCD70_OK && (m->stream != nullptr || MonitorStartOrRetry(m))
                     ? SCD70_OK
                     : SCD70_ERR;
    });
    return result;
}

void SCD70USBMonitorStop(SCD70USBMonitor *m) {
    if (m == nullptr) return;
    // Tear down on the monitor's own queue so no callback or retry is running
    // or can start, then free once that queue is past this block.
    dispatch_sync(m->queue, ^{
        m->wantStream = false;
        MonitorRelease(m, false);
        if (m->arrivals != 0) {
            IOObjectRelease(m->arrivals);
            m->arrivals = 0;
        }
        if (m->port != nullptr) {
            IONotificationPortDestroy(m->port);
            m->port = nullptr;
        }
    });
    // A fault reported while the stream was stopping queued a block that
    // references the monitor. A joined stream queues nothing after this flush.
    // An abandoned one still might, so its monitor stays allocated.
    dispatch_sync(m->queue, ^{
                  });
    if (!m->abandoned) free(m);
}
