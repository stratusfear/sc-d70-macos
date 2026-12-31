// Loads the built bundle as the MIDI server does, in this process. Starts
// nothing: no CoreMIDI calls, no USB.
#include "Check.h"
#include "../Sources/Unit.h"
#include <CoreMIDI/MIDIDriver.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[argc - 1],
                                                           (CFIndex)strlen(argv[argc - 1]), true);
    CFPlugInRef plugin = CFPlugInCreate(NULL, url);
    CFRelease(url);
    CHECK(plugin != NULL);
    if (plugin == NULL) exit(Report("load"));
    CHECK(CFEqual(CFBundleGetIdentifier(plugin), CFSTR(kPlugInID)));
    CFArrayRef factories = CFPlugInFindFactoriesForPlugInTypeInPlugIn(kMIDIDriverTypeID, plugin);
    CHECK(factories != NULL && CFArrayGetCount(factories) == 1);
    CFUUIDRef factory = CFArrayGetValueAtIndex(factories, 0);
    CHECK(CFPlugInInstanceCreate(NULL, factory, IUnknownUUID) == NULL);  // Another kind of plug-in.

    IUnknownVTbl **unknown = CFPlugInInstanceCreate(NULL, factory, kMIDIDriverTypeID);
    CHECK(unknown != NULL);
    if (unknown == NULL) exit(Report("load"));
    MIDIDriverRef driver = NULL;
    void *none           = &driver;
    CHECK((*unknown)->QueryInterface(unknown, CFUUIDGetUUIDBytes(kMIDIDriverInterface3ID), &none) !=
              S_OK &&
          none == NULL);
    CHECK((*unknown)->QueryInterface(unknown, CFUUIDGetUUIDBytes(kMIDIDriverInterface2ID),
                                     (LPVOID *)&driver) == S_OK &&
          driver != NULL);
    CHECK((*unknown)->Release(unknown) == 1);
    if (driver == NULL) exit(Report("load"));
    const MIDIDriverInterface *t = *driver;
    CHECK(t->FindDevices && t->Start && t->Stop && t->Configure && t->Send && t->EnableSource &&
          t->Flush && t->Monitor);
    CHECK(t->Stop(driver) == noErr);  // Without a start.
    CHECK((*driver)->Release(driver) == 0);
    CFRelease(factories);
    CFRelease(plugin);
    exit(Report("load"));
}
