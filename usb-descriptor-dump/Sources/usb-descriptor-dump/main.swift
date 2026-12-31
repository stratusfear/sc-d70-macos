// Reads a USB device's descriptors and prints them. Read-only by design: it opens the
// device without capture and requests descriptors. It never configures the device,
// selects an altsetting, resets it, or transfers data on any other endpoint.
//
// Usage: usb-descriptor-dump [vid:pid]     (hex, default 0582:000c, the Roland SC-D70)

import DescriptorParser
import Foundation
import IOUSBHost
import USBSupport

func hexDump(_ bytes: [UInt8]) -> String {
    bytes.map(hex).joined(separator: " ")
}

guard CommandLine.arguments.count <= 2,
      let id = DeviceID(CommandLine.arguments.dropFirst().first ?? "0582:000c") else {
    fail("usage: usb-descriptor-dump [vid:pid]")
}
let device = openDevice(id)

func readDescriptor(_ type: tIOUSBDescriptorType, index: Int) throws -> [UInt8] {
    var length = 0
    let pointer = try device.__descriptor(with: type, length: &length, index: index, languageID: 0,
                                          requestType: kIOUSBDeviceRequestTypeValueStandard,
                                          requestRecipient: kIOUSBDeviceRequestRecipientValueDevice)
    return Array(UnsafeRawBufferPointer(start: pointer, count: length))
}

do {
    let deviceBytes = try readDescriptor(kIOUSBDescriptorTypeDevice, index: 0)
    print("DEVICE \(hexDump(deviceBytes))")
    let configurationCount = deviceBytes.count >= 18 ? Int(deviceBytes[17]) : 0
    print("configurations: \(configurationCount)")
    print("currently configured: \(device.configurationDescriptor != nil)")

    for index in 0..<configurationCount {
        let bytes = try readDescriptor(kIOUSBDescriptorTypeConfiguration, index: index)
        print("\nCONFIGURATION INDEX \(index) (\(bytes.count) bytes)")
        let split = splitDescriptors(bytes)
        for (descriptor, text) in zip(split.descriptors, describeDescriptors(split.descriptors)) {
            print(String(format: "%04x  ", descriptor.offset) + text)
            print("      " + hexDump(descriptor.bytes))
        }
        if !split.trailing.isEmpty {
            print("MALFORMED, not parsed: \(hexDump(split.trailing))")
        }
    }
    device.destroy()
} catch {
    device.destroy()
    fail("could not read descriptors: \(error)")
}
