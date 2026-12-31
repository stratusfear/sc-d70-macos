// Makes the Mac forget the device. Run it after the plug-in is gone; otherwise
// the plug-in would add it again. Left behind, it would keep the port IDs.
#include "../Sources/Unit.h"
#include <CoreMIDI/CoreMIDI.h>
#include <stdio.h>

int main(void) {
    int removed = 0;
    for (ItemCount i = MIDIGetNumberOfDevices(); i-- > 0;) {
        const MIDIDeviceRef device = MIDIGetDevice(i);
        CFStringRef owner          = NULL;
        MIDIObjectGetStringProperty(device, kMIDIPropertyDriverOwner, &owner);
        if (owner != NULL && CFEqual(owner, CFSTR(kPlugInID))) {
            const OSStatus status = MIDISetupRemoveDevice(device);
            if (status != noErr)
                return printf("could not remove the device: error %d\n", (int)status), 1;
            removed++;
        }
        if (owner != NULL) CFRelease(owner);
    }
    printf("removed %d remembered device%s\n", removed, removed == 1 ? "" : "s");
    return 0;
}
