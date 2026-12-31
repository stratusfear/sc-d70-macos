import DescriptorParser
import Foundation
import IOKit
import IOUSBHost

public let scd70 = DeviceID(vendor: 0x0582, product: 0x000C)

/// Opens one interface, or returns nil if the SC-D70 is missing or not configured.
/// It sends no SET_INTERFACE request, so the interface keeps its current altsetting.
public func openSCD70InterfaceIfPresent(_ number: Int, queue: DispatchQueue? = nil) throws -> IOUSBHostInterface? {
    let matching = IOServiceMatching("IOUSBHostInterface") as NSMutableDictionary
    matching["idVendor"] = Int(scd70.vendor)
    matching["idProduct"] = Int(scd70.product)
    matching["bInterfaceNumber"] = number
    matching["bConfigurationValue"] = 1
    let service = IOServiceGetMatchingService(kIOMainPortDefault, matching)
    guard service != 0 else { return nil }
    defer { IOObjectRelease(service) }
    return try IOUSBHostInterface(__ioService: service, options: [], queue: queue, interestHandler: nil)
}

public func openSCD70MIDIInterfaceIfPresent() throws -> IOUSBHostInterface? {
    try openSCD70InterfaceIfPresent(2)
}

public func openSCD70MIDIInterface() throws -> IOUSBHostInterface {
    guard let interface = try openSCD70MIDIInterfaceIfPresent() else {
        fail("MIDI interface not found; is the SC-D70 connected and configured?")
    }
    return interface
}

public func send(_ packet: [UInt8], on pipe: IOUSBHostPipe) throws {
    var sent = 0
    let data = NSMutableData(bytes: packet, length: packet.count)
    try pipe.__sendIORequest(with: data, bytesTransferred: &sent, completionTimeout: 2)
    print("sent \(packet.map(hex).joined(separator: " ")) (\(sent) of \(packet.count) bytes accepted)")
}
