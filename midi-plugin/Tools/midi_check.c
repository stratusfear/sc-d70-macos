// Tests the unit's ports as an app would use them, whoever provides them: the
// plug-in or the bridge. Nothing here makes the unit sound.
//
//   ports             lists the ports and checks their IDs
//   identity <count>  asks the unit who it is, the first time right after opening MIDI
//   loop              needs a cable from MIDI OUT to MIDI IN; compares every byte
//   busy              questions to the synth while MIDI Out is kept full
#include "../Sources/Unit.h"
#include <CoreMIDI/CoreMIDI.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static MIDIPortRef gOut, gIn;
static MIDIEndpointRef gDestinations[kPorts], gSources[kPorts];
static pthread_mutex_t gLock = PTHREAD_MUTEX_INITIALIZER;
static uint8_t gGot[kPorts][1 << 16];
static size_t gCount[kPorts];
static bool gTestFailed;

static double Now(void) { return (double)clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }

static void Check(bool ok, const char *what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    gTestFailed = gTestFailed || !ok;
}

static void Name(MIDIEndpointRef e, char *name, size_t size) {
    CFStringRef s = NULL;
    strlcpy(name, "?", size);
    if (MIDIObjectGetStringProperty(e, kMIDIPropertyDisplayName, &s) != noErr) return;
    CFStringGetCString(s, name, (CFIndex)size, kCFStringEncodingUTF8);
    CFRelease(s);
}

static MIDIEndpointRef Find(const char *port, bool source) {
    char want[64], name[256];
    snprintf(want, sizeof want, "%s %s", kUnitName, port);
    for (ItemCount i = source ? MIDIGetNumberOfSources() : MIDIGetNumberOfDestinations();
         i-- > 0;) {
        const MIDIEndpointRef e = source ? MIDIGetSource(i) : MIDIGetDestination(i);
        Name(e, name, sizeof name);
        if (strcmp(name, want) == 0) return e;
    }
    return 0;
}

static void Open(void) {
    MIDIClientRef client;
    MIDIClientCreate(CFSTR("midi_check"), NULL, NULL, &client);
    MIDIOutputPortCreate(client, CFSTR("out"), &gOut);
    MIDIInputPortCreateWithBlock(
        client, CFSTR("in"), &gIn, ^(const MIDIPacketList *list, void *port) {
            const MIDIPacket *p = &list->packet[0];
            const intptr_t i    = (intptr_t)port;
            pthread_mutex_lock(&gLock);
            for (UInt32 k = 0; k < list->numPackets; k++, p = MIDIPacketNext(p)) {
                if (gCount[i] + p->length > sizeof gGot[i]) continue;
                memcpy(gGot[i] + gCount[i], p->data, p->length);
                gCount[i] += p->length;
            }
            pthread_mutex_unlock(&gLock);
        });
    for (intptr_t i = 0; i < kPorts; i++) {
        if (kUnitPorts[i].destinationID) gDestinations[i] = Find(kUnitPorts[i].name, false);
        if (kUnitPorts[i].sourceID) gSources[i] = Find(kUnitPorts[i].name, true);
        if (gSources[i]) MIDIPortConnectSource(gIn, gSources[i], (void *)i);
    }
}

// In packets of up to 256 bytes, as many apps do.
static void SendBytes(int port, const uint8_t *midi, size_t count) {
    for (size_t at = 0; at < count; at += 256) {
        MIDIPacketList list;
        const size_t n = count - at < 256 ? count - at : 256;
        MIDIPacketListAdd(&list, sizeof list, MIDIPacketListInit(&list), 0, n, midi + at);
        MIDISend(gOut, gDestinations[port], &list);
    }
}

static void Clear(int port) {
    pthread_mutex_lock(&gLock);
    gCount[port] = 0;
    pthread_mutex_unlock(&gLock);
}

// Waits until the port has received this much; returns the seconds it took, or -1.
static double Await(int port, size_t count, double limit) {
    const double start = Now();
    for (;;) {
        pthread_mutex_lock(&gLock);
        const bool done = gCount[port] >= count;
        pthread_mutex_unlock(&gLock);
        if (done) return Now() - start;
        if (Now() - start > limit) return -1;
        usleep(200);
    }
}

static void Ports(void) {
    for (int i = 0; i < kPorts; i++) {
        for (int source = 0; source < 2; source++) {
            const int32_t id = source ? kUnitPorts[i].sourceID : kUnitPorts[i].destinationID;
            if (id == 0) continue;
            const MIDIEndpointRef e = source ? gSources[i] : gDestinations[i];
            char name[256] = "missing", driver[128] = "a program, not a driver", line[512];
            SInt32 got        = 0;
            CFStringRef owner = NULL;
            if (e) {
                Name(e, name, sizeof name);
                MIDIObjectGetIntegerProperty(e, kMIDIPropertyUniqueID, &got);
                if (MIDIObjectGetStringProperty(e, kMIDIPropertyDriverOwner, &owner) == noErr) {
                    CFStringGetCString(owner, driver, sizeof driver, kCFStringEncodingUTF8);
                    CFRelease(owner);
                }
            }
            snprintf(line, sizeof line, "%-4s %-18s ID %08X from %s", source ? "from" : "to", name,
                     (unsigned)got, driver);
            Check(e != 0 && got == id, line);
        }
    }
}

static const uint8_t kWho[] = {0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};

static bool IsAnswer(int port) {
    pthread_mutex_lock(&gLock);
    const uint8_t *g = gGot[port];
    // From Roland (0x41), as the unit answers.
    const bool ok = gCount[port] == 15 && g[0] == 0xF0 && g[3] == 6 && g[4] == 2 && g[5] == 0x41 &&
                    g[14] == 0xF7;
    pthread_mutex_unlock(&gLock);
    return ok;
}

static int Ask(int count, double limit, double *slowest) {
    int answers = 0;
    for (int i = 0; i < count; i++) {
        Clear(0);
        SendBytes(0, kWho, sizeof kWho);
        double t = Await(0, 15, limit);
        if (t >= 0 && IsAnswer(0)) answers++;
        if (t < 0) t = limit;  // No answer.
        if (t > *slowest) *slowest = t;
    }
    return answers;
}

static void Identity(int count) {
    char line[128];
    double first = 0, slowest = 0;
    const bool ok = Ask(1, 5, &first) == 1;
    snprintf(line, sizeof line, "first question, right after opening MIDI: %s after %.0f ms",
             ok ? "answered" : "no answer", first * 1e3);
    Check(ok, line);
    const int answers = Ask(count, 1, &slowest);
    snprintf(line, sizeof line, "%d of %d questions answered, slowest %.0f ms", answers, count,
             slowest * 1e3);
    Check(answers == count, line);
}

static void Loop(void) {
    enum { kOut = 2, kIn = 3 };
    static uint8_t midi[8192];
    const struct {
        const char *what;
        size_t size;
    } tests[] = {{"a note on and off", 6},
                 {"system exclusive, 300 bytes", 300},
                 {"system exclusive, 5,000 bytes", 5000},
                 {"1,000 controller messages", 3000}};
    for (int t = 0; t < 4; t++) {
        const size_t size = tests[t].size;
        for (size_t i = 0; i < size; i++)
            midi[i] = (uint8_t)((i * 7 + i / 128) & 0x7F);
        if (t == 0) memcpy(midi, (const uint8_t[]){0x90, 60, 100, 0x80, 60, 64}, 6);
        if (t == 1 || t == 2) midi[0] = 0xF0, midi[1] = 0x7D, midi[size - 1] = 0xF7;
        if (t == 3)
            for (size_t i = 0; i < size; i += 3)
                midi[i] = 0xB0, midi[i + 1] = 16, midi[i + 2] = (uint8_t)(i / 3 % 128);
        Clear(kIn);
        const double start = Now();
        if (t == 1 || t == 2)
            SendBytes(kOut, midi, size);
        else
            for (size_t i = 0; i < size; i += 3)
                SendBytes(kOut, midi + i, 3);
        const bool arrived = Await(kIn, size, 10) >= 0;
        const double took  = Now() - start;
        usleep(200000);  // Nothing more may come.
        pthread_mutex_lock(&gLock);
        const bool same = arrived && gCount[kIn] == size && memcmp(gGot[kIn], midi, size) == 0;
        char line[160];
        snprintf(line, sizeof line, "%s: %zu of %zu bytes in %.0f ms", tests[t].what, gCount[kIn],
                 size, took * 1e3);
        pthread_mutex_unlock(&gLock);
        Check(same, line);
    }
}

static void Busy(void) {
    static uint8_t dump[5000];
    memset(dump, 0x11, sizeof dump);
    dump[0] = 0xF0, dump[1] = 0x7D, dump[sizeof dump - 1] = 0xF7;
    for (int i = 0; i < 4; i++)  // About 6 s at the speed of a MIDI cable.
        SendBytes(2, dump, sizeof dump);
    double slowest    = 0;
    const int answers = Ask(20, 8, &slowest);
    char line[128];
    snprintf(line, sizeof line, "with MIDI Out full: %d of 20 answered, slowest %.0f ms", answers,
             slowest * 1e3);
    Check(answers == 20, line);
}

int main(int argc, char **argv) {
    const char *what = argc > 1 ? argv[1] : "ports";
    Open();
    if (strcmp(what, "ports") == 0) {
        Ports();
        return gTestFailed;
    }
    for (int i = 0; i < kPorts; i++)
        if ((kUnitPorts[i].destinationID && !gDestinations[i]) ||
            (kUnitPorts[i].sourceID && !gSources[i]))
            return printf("the ports are missing\n"), 1;
    if (strcmp(what, "identity") == 0) {
        Identity(argc > 2 ? atoi(argv[2]) : 10);
    } else if (strcmp(what, "loop") == 0) {
        Loop();
    } else if (strcmp(what, "busy") == 0) {
        Busy();
    } else {
        return printf("usage: midi_check ports | identity <count> | loop | busy\n"), 1;
    }
    return gTestFailed;
}
