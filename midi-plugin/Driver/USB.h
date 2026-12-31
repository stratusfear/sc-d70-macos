#pragma once
#include "../Sources/Link.h"

// The unit's MIDI interface. log receives problems worth knowing, once each.
USB USBCreate(void (*log)(void *context, const char *text));
void USBDestroy(USB usb);
