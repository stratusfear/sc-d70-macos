import DescriptorParser
import Foundation
import IOKit
import IOUSBHost

public func fail(_ message: String) -> Never {
    FileHandle.standardError.write(Data((message + "\n").utf8))
    exit(1)
}

/// Returns 0 if the device is not connected. The caller releases the service.
public func findDevice(_ id: DeviceID) -> io_service_t {
    let matching = IOServiceMatching("IOUSBHostDevice") as NSMutableDictionary
    matching["idVendor"] = Int(id.vendor)
    matching["idProduct"] = Int(id.product)
    return IOServiceGetMatchingService(kIOMainPortDefault, matching)
}

/// Opens a device normally, without capturing it from other drivers. Exits on failure.
public func openDevice(_ id: DeviceID) -> IOUSBHostDevice {
    let service = findDevice(id)
    guard service != 0 else { fail("device not found") }
    defer { IOObjectRelease(service) }
    do {
        return try IOUSBHostDevice(__ioService: service, options: [], queue: nil, interestHandler: nil)
    } catch {
        fail("could not open device: \(error)")
    }
}
