// Everything that is particular to the Roland SC-D70, and the names under which
// this plug-in appears on the Mac. For another unit, start here.
//
// Where the facts come from is in ../../SUMMARY.md.
#pragma once
#include <stdint.h>

// Identifiers others see. Changing them makes the Mac treat the device as new.
#define kPlugInID             "io.github.stratusfear.sc-d70-midi"  // Also CFBundleIdentifier in Info.plist.
#define kActivityNotification "io.github.stratusfear.sc-d70.midi-activity"

#define kUnitName  "SC-D70"
#define kUnitMaker "Roland"

enum {
    kVendorID      = 0x0582,
    kProductID     = 0x000C,
    kConfiguration = 1,
    kInterface     = 2,  // MIDI, in altsetting 0. The audio driver has 0 and 1.
    kPipeOut       = 0x02,
    kPipeIn        = 0x82,
    kCables        = 3,
};

// A port as apps see it, "SC-D70 Synth A". Apps remember ports by these IDs,
// which are arbitrary; 0 means the port has no such direction.
typedef struct {
    const char *name;
    int cable;
    int32_t destinationID, sourceID;
} UnitPort;

enum { kPorts = 4 };
static const UnitPort kUnitPorts[kPorts] = {
    {"Synth A", 0, 0x5CD70A01, 0x5CD70B01},
    {"Synth B", 1, 0x5CD70A02, 0x5CD70B02},
    {"MIDI Out", 2, 0x5CD70A03, 0},
    {"MIDI In", 2, 0, 0x5CD70B03},
};

// Cables whose MIDI makes the unit sound: to either synth part, or from a
// keyboard on its MIDI In.
enum { kSoundingOut = 1 << 0 | 1 << 1, kSoundingIn = 1 << 2 };
