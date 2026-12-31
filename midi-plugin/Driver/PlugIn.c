// The CoreMIDI side: a version 2 MIDI driver, loaded by macOS's MIDI server.
// Written from Apple's CoreMIDI/MIDIDriver.h. The server calls everything here on
// its main thread except Send.
#include "../Sources/Link.h"
#include "../Sources/Unit.h"
#include "USB.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreMIDI/CoreMIDI.h>
#include <CoreMIDI/MIDIDriver.h>
#include <mach/mach_time.h>
#include <notify.h>
#include <os/log.h>
#include <stdatomic.h>
#include <stdlib.h>

// Also in Info.plist.
#define kFactoryID                                                                                 \
    CFUUIDGetConstantUUIDWithBytes(NULL, 0x36, 0x2D, 0xEB, 0x0D, 0x7E, 0xC3, 0x46, 0x12, 0x90,     \
                                   0xB9, 0x70, 0x1F, 0xF4, 0xC3, 0x6D, 0xCF)

typedef struct {
    MIDIDriverInterface *table;  // First: this is what CFPlugIn's callers expect.
    atomic_int references;
    USB usb;
    Link *link;
    MIDIEndpointRef sources[kCables];
} PlugIn;

static void Log(void *context, const char *text) {
    (void)context;
    static os_log_t log;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        log = os_log_create(kPlugInID, "driver");
    });
    os_log(log, "%{public}s", text);
}

static void LogError(const char *what, OSStatus status) {
    char text[128];
    snprintf(text, sizeof text, "%s: error %d", what, (int)status);
    Log(NULL, text);
}

// MARK: MIDI

static void Received(void *context, int cable, const uint8_t *midi, size_t count) {
    PlugIn *p = context;
    MIDIPacketList list;
    MIDIPacketListAdd(&list, sizeof list, MIDIPacketListInit(&list), mach_absolute_time(), count,
                      midi);
    MIDIReceived(p->sources[cable], &list);
}

static void Active(void *context) {
    (void)context;
    notify_post(kActivityNotification);
}

static OSStatus Send(MIDIDriverRef self, const MIDIPacketList *list, void *cable, void *unused) {
    (void)unused;
    PlugIn *p                = (PlugIn *)self;
    const MIDIPacket *packet = &list->packet[0];
    for (UInt32 i = 0; i < list->numPackets; i++, packet = MIDIPacketNext(packet))
        LinkSend(p->link, (int)(intptr_t)cable, packet->data, packet->length);
    return noErr;
}

// MARK: The device

static CFStringRef Text(const char *text) {
    return CFStringCreateWithCString(NULL, text, kCFStringEncodingUTF8);
}

static bool HasOurShape(MIDIDeviceRef device) {
    if (MIDIDeviceGetNumberOfEntities(device) != kPorts) return false;
    for (ItemCount i = 0; i < kPorts; i++) {
        const MIDIEntityRef entity = MIDIDeviceGetEntity(device, i);
        if (MIDIEntityGetNumberOfSources(entity) != (kUnitPorts[i].sourceID != 0) ||
            MIDIEntityGetNumberOfDestinations(entity) != (kUnitPorts[i].destinationID != 0))
            return false;
    }
    return true;
}

static MIDIDeviceRef MakeDevice(MIDIDriverRef self) {
    MIDIDeviceRef device = 0;
    CFStringRef name = Text(kUnitName), maker = Text(kUnitMaker);
    OSStatus status = MIDIDeviceCreate(self, name, maker, name, &device);
    CFRelease(name);
    CFRelease(maker);
    for (int i = 0; status == noErr && i < kPorts; i++) {
        const UnitPort *port = &kUnitPorts[i];
        MIDIEntityRef entity;
        name   = Text(port->name);
        status = MIDIDeviceAddEntity(device, name, false, port->sourceID != 0,
                                     port->destinationID != 0, &entity);
        CFRelease(name);
    }
    if (status == noErr) status = MIDISetupAddDevice(device);
    if (status == noErr) return device;
    LogError("could not add the device", status);
    if (device) MIDIDeviceDispose(device);
    return 0;
}

// Apps remember ports by ID. Without ours they still find them by name.
static void GiveID(MIDIEndpointRef endpoint, int32_t id) {
    SInt32 current = 0;
    if (MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyUniqueID, &current) == noErr &&
        current == id)
        return;
    const OSStatus status = MIDIObjectSetIntegerProperty(endpoint, kMIDIPropertyUniqueID, id);
    if (status != noErr) LogError("could not set a port's ID", status);
}

static OSStatus Start(MIDIDriverRef self, MIDIDeviceListRef remembered) {
    PlugIn *p = (PlugIn *)self;
    // Take the device remembered from last time. Never leave two.
    MIDIDeviceRef device = 0;
    for (ItemCount i = 0, n = MIDIDeviceListGetNumberOfDevices(remembered); i < n; i++) {
        const MIDIDeviceRef old = MIDIDeviceListGetDevice(remembered, i);
        if (device == 0 && HasOurShape(old))
            device = old;
        else
            MIDISetupRemoveDevice(old);
    }
    if (device == 0) device = MakeDevice(self);
    if (device == 0) return kMIDIUnknownError;
    // Listed even while the unit is off, so that players do not lose their port.
    MIDIObjectSetIntegerProperty(device, kMIDIPropertyOffline, 0);

    for (int i = 0; i < kPorts; i++) {
        const UnitPort *port       = &kUnitPorts[i];
        const MIDIEntityRef entity = MIDIDeviceGetEntity(device, (ItemCount)i);
        if (port->sourceID) {
            p->sources[port->cable] = MIDIEntityGetSource(entity, 0);
            GiveID(p->sources[port->cable], port->sourceID);
        }
        if (port->destinationID) {
            const MIDIEndpointRef destination = MIDIEntityGetDestination(entity, 0);
            MIDIEndpointSetRefCons(destination, (void *)(intptr_t)port->cable, NULL);
            GiveID(destination, port->destinationID);
        }
    }
    if (!LinkStart(p->link)) return kMIDIUnknownError;
    Log(NULL, "started");
    return noErr;
}

static OSStatus Stop(MIDIDriverRef self) {
    LinkStop(((PlugIn *)self)->link);
    Log(NULL, "stopped");
    return noErr;
}

// MARK: What we do not need

static OSStatus FindDevices(MIDIDriverRef self, MIDIDeviceListRef list) {
    (void)self, (void)list;
    return noErr;
}
static OSStatus Configure(MIDIDriverRef self, MIDIDeviceRef device) {
    (void)self, (void)device;
    return noErr;
}
static OSStatus EnableSource(MIDIDriverRef self, MIDIEndpointRef source, Boolean enabled) {
    (void)self, (void)source, (void)enabled;
    return noErr;
}
// The server does the scheduling; what reached us is due.
static OSStatus Flush(MIDIDriverRef self, MIDIEndpointRef destination, void *a, void *b) {
    (void)self, (void)destination, (void)a, (void)b;
    return noErr;
}
static OSStatus Monitor(MIDIDriverRef self, MIDIEndpointRef destination,
                        const MIDIPacketList *list) {
    (void)self, (void)destination, (void)list;
    return noErr;
}

// MARK: CFPlugIn

static HRESULT QueryInterface(void *self, REFIID bytes, LPVOID *out) {
    CFUUIDRef id    = CFUUIDCreateFromUUIDBytes(NULL, bytes);
    const bool ours = CFEqual(id, kMIDIDriverInterface2ID) || CFEqual(id, IUnknownUUID);
    CFRelease(id);
    *out = ours ? self : NULL;
    if (!ours) return E_NOINTERFACE;
    atomic_fetch_add(&((PlugIn *)self)->references, 1);
    return S_OK;
}

static ULONG AddRef(void *self) {
    return (ULONG)atomic_fetch_add(&((PlugIn *)self)->references, 1) + 1;
}

static ULONG Release(void *self) {
    PlugIn *p      = self;
    const int left = atomic_fetch_sub(&p->references, 1) - 1;
    if (left == 0) {
        LinkDestroy(p->link);
        USBDestroy(p->usb);
        free(p);
        CFPlugInRemoveInstanceForFactory(kFactoryID);
    }
    return (ULONG)left;
}

static MIDIDriverInterface gTable = {
    .QueryInterface = QueryInterface,
    .AddRef         = AddRef,
    .Release        = Release,
    .FindDevices    = FindDevices,
    .Start          = Start,
    .Stop           = Stop,
    .Configure      = Configure,
    .Send           = Send,
    .EnableSource   = EnableSource,
    .Flush          = Flush,
    .Monitor        = Monitor,
};

// Named in Info.plist.
__attribute__((visibility("default"))) void *CreatePlugIn(CFAllocatorRef allocator, CFUUIDRef type);
void *CreatePlugIn(CFAllocatorRef allocator, CFUUIDRef type) {
    (void)allocator;
    if (!CFEqual(type, kMIDIDriverTypeID)) return NULL;
    PlugIn *p = calloc(1, sizeof *p);
    if (p == NULL) return NULL;
    p->table = &gTable;
    p->usb   = USBCreate(Log);
    p->link  = LinkCreate(p->usb, (LinkEvents){Received, Active, Log, p},
                          (LinkSetup){.cables       = kCables,
                                      .activeOut    = kSoundingOut,
                                      .activeIn     = kSoundingIn,
                                      .hold         = 3,
                                      .retryHolding = 0.05,
                                      .retry        = 0.5,
                                      .drain        = 5});
    if (p->link == NULL) {
        USBDestroy(p->usb);
        free(p);
        return NULL;
    }
    atomic_store(&p->references, 1);
    CFPlugInAddInstanceForFactory(kFactoryID);
    return p;
}
