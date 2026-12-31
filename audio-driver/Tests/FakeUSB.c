// Fake USB backend linked into the host-side plug-in test in place of the real
// IOKit implementation, so `make test` never touches hardware. Tests drive the
// held state and play the stream engine's part through the hooks at the end.

#include "../Driver/SCD70USBDevice.h"
#include "../Driver/SCD70USBStream.h"
#include "../Sources/SCD70Clock.h"

#include <mach/mach_time.h>
#include <stddef.h>
#include <string.h>

SCD70USBDevice *SCD70USBDeviceFind(void) { return NULL; }
int SCD70USBDeviceEnsureConfigured(SCD70USBDevice *dev) {
    (void)dev;
    return SCD70_ERR;
}
int SCD70USBDeviceOpenInterfaces(SCD70USBDevice *dev) {
    (void)dev;
    return SCD70_ERR;
}
bool SCD70USBDeviceHasInterfaces(const SCD70USBDevice *dev) {
    (void)dev;
    return false;
}
void SCD70USBDeviceFree(SCD70USBDevice *dev) { (void)dev; }

static int gMonitorToken;
static SCD70USBHeldChanged gHeldChanged;
static void *gHeldContext;
static bool gHeld;
static uint32_t gRate = 48000;
static bool gHeldAtStart;
static int gStartResult     = SCD70_OK;
static bool gPublishOnStart = true;
static bool gStreaming;
static bool gAnnounced;
static SCD70StreamConfig gConfig;
static SCD70StreamOwner gOwner;
static bool gWantStream;
static int gStreamStarts, gStreamStops, gPrepares;

SCD70USBMonitor *SCD70USBMonitorStart(void *q, SCD70USBHeldChanged cb, void *ctx) {
    (void)q;
    gHeldChanged = cb;
    gHeldContext = ctx;
    // The real monitor finds a unit that is already attached before it returns.
    if (gHeldAtStart) {
        gHeld = true;
        cb(true, gRate, ctx);
    }
    return (SCD70USBMonitor *)&gMonitorToken;
}

void SCD70USBMonitorStop(SCD70USBMonitor *m) { (void)m; }

// Mirrors the monitor: a started stream that was announced reports its end.
static void EndStream(void) {
    if (!gStreaming) return;
    gStreaming = false;
    gStreamStops++;
    if (gAnnounced) {
        gAnnounced = false;
        if (gOwner.stateChanged != NULL) gOwner.stateChanged(gOwner.context, false);
    }
}

// Mirrors the monitor's start: prepare, publish the first timestamp, announce.
static int StartStream(void) {
    if (!gHeld) return SCD70_ERR;
    if (gOwner.prepare != NULL) {
        gPrepares++;
        if (!gOwner.prepare(gOwner.context)) return SCD70_ERR;
    }
    if (gStartResult != SCD70_OK) return SCD70_ERR;
    gStreaming = true;
    gStreamStarts++;
    if (!gPublishOnStart || gConfig.timeStamp == NULL) {
        EndStream();
        return SCD70_ERR;
    }
    SCD70TimeStampPublish(gConfig.timeStamp, 0, mach_absolute_time());
    if (gOwner.stateChanged != NULL && !gOwner.stateChanged(gOwner.context, true)) {
        EndStream();
        return SCD70_ERR;
    }
    gAnnounced = true;
    return SCD70_OK;
}

int SCD70USBMonitorSetStream(SCD70USBMonitor *m, const SCD70StreamConfig *config,
                             const SCD70StreamOwner *owner) {
    (void)m;
    gWantStream = false;
    EndStream();
    if (config == NULL) return SCD70_OK;
    gConfig = *config;
    memset(&gOwner, 0, sizeof gOwner);
    if (owner != NULL) gOwner = *owner;
    gWantStream = true;
    return StartStream();
}

// ---- test hooks ----

// The rate the unit reports at its next arrival.
void FakeUSBSetRate(uint32_t rate) { gRate = rate; }
void FakeUSBSetHeldAtStart(bool held) { gHeldAtStart = held; }

void FakeUSBSetHeld(bool held) {
    gHeld = held;
    // The real monitor stops the stream on removal, and starts one again after
    // it reacquires the device, when an owner still wants one.
    if (!held) EndStream();
    if (gHeldChanged != NULL) gHeldChanged(held, held ? gRate : 0, gHeldContext);
    if (held && gWantStream) StartStream();
}

// An engine fault: the monitor stops the stream on its queue.
void FakeUSBFault(void) { EndStream(); }

// Reports running again, as a start that lost a race with StopIO would.
bool FakeUSBAnnounceAgain(void) {
    return gOwner.stateChanged != NULL && gOwner.stateChanged(gOwner.context, true);
}

int FakeUSBPrepares(void) { return gPrepares; }

void FakeUSBSetStartResult(int result) { gStartResult = result; }
void FakeUSBSetPublishOnStart(bool publish) { gPublishOnStart = publish; }
bool FakeUSBStreaming(void) { return gStreaming; }
const SCD70StreamConfig *FakeUSBConfig(void) { return &gConfig; }
int FakeUSBStreamStarts(void) { return gStreamStarts; }
int FakeUSBStreamStops(void) { return gStreamStops; }
