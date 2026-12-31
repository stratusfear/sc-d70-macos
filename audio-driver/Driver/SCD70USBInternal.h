// IOKit-typed access to an owned device, for the stream engine only.

#pragma once

#include <IOKit/usb/IOUSBLib.h>

#include "SCD70USBDevice.h"

// The opened interface for a role, or NULL when it is not held.
IOUSBInterfaceInterface650 **SCD70USBDeviceInterface(SCD70USBDevice *dev, SCD70InterfaceRole role);
