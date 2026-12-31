// Sends one SET_CONFIGURATION request to an unconfigured USB device, then exits.
// It refuses a device that is already configured, because reconfiguring would terminate
// the interfaces in use. Unplugging the device undoes the change.
//
// Usage: usb-configure vid:pid value     (for the Roland SC-D70: 0582:000c 1)

import DescriptorParser
import IOUSBHost
import USBSupport

let arguments = CommandLine.arguments
guard arguments.count == 3, let id = DeviceID(arguments[1]),
      let value = Int(arguments[2]), (1...255).contains(value) else {
    fail("usage: usb-configure vid:pid value")
}

let device = openDevice(id)
guard device.configurationDescriptor == nil else {
    device.destroy()
    fail("device is already configured; nothing sent")
}
do {
    try device.__configure(withValue: value, matchInterfaces: true)
    print("configured with value \(value)")
    device.destroy()
} catch {
    device.destroy()
    fail("configuration failed: \(error)")
}
