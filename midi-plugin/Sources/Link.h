// Keeps the unit connected and carries MIDI both ways. Knows neither CoreMIDI
// nor IOKit: the plug-in supplies the USB side, and tests supply a fake one.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { kUSBOpen, kUSBAbsent, kUSBNotReady } USBResult;

// All are called without the caller's locks, except abort. open and close come
// from one thread; read and write block, on a thread each.
typedef struct {
    USBResult (*open)(void *context);
    bool (*write)(void *context, const uint8_t *bytes, size_t count);
    long (*read)(void *context, uint8_t *bytes, size_t size);  // Negative: failed.
    // Makes a waiting read and write fail. Must not call back into the link.
    void (*abort)(void *context);
    void (*close)(void *context);
    void *context;
} USB;

typedef struct {
    void (*received)(void *context, int cable, const uint8_t *midi, size_t count);
    void (*activity)(void *context);
    void (*log)(void *context, const char *text);
    void *context;
} LinkEvents;

typedef struct {
    int cables;
    uint16_t activeOut, activeIn;  // A bit for each cable whose MIDI counts as activity.
    // Seconds: how long to hold MIDI for a unit that is still connecting, how
    // often to look for it then and later, and how long Stop may go on sending.
    double hold, retryHolding, retry, drain;
} LinkSetup;

typedef struct Link Link;

Link *LinkCreate(USB usb, LinkEvents events, LinkSetup setup);
bool LinkStart(Link *link);
// Safe on a real-time thread: it only encodes and queues.
void LinkSend(Link *link, int cable, const uint8_t *midi, size_t count);
void LinkStop(Link *link);
void LinkDestroy(Link *link);
