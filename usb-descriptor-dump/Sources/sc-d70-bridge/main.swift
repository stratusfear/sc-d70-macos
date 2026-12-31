// Gives Mac apps CoreMIDI ports for the Roland SC-D70. Runs until stopped with Ctrl-C.
//
// It waits for the device, sends SET_CONFIGURATION(1) if macOS has left it unconfigured,
// and reconnects after the device is unplugged or turned off. The ports stay visible to
// apps the whole time. MIDI only; it never touches the audio interfaces.

import DescriptorParser
import Foundation
import IOKit
import IOUSBHost
import USBSupport

setvbuf(stdout, nil, _IOLBF, 0)

let output = USBOutput()
let ports = VirtualPorts { output.send($0, cable: $1) }

var lastStatus = ""
func report(_ status: String) {
    guard status != lastStatus else { return }
    lastStatus = status
    print(status)
}

/// Bridges until the device goes away or a transfer fails.
func run(_ interface: IOUSBHostInterface) throws {
    let inputPipe = try interface.copyPipe(withAddress: 0x82)
    let outputPipe = try interface.copyPipe(withAddress: 0x02)
    output.connect(outputPipe) { try? inputPipe.__abort(with: .synchronous) }
    defer {
        output.disconnect()
        // A failed pipe stays halted until cleared. This fails harmlessly after an unplug.
        try? inputPipe.clearStall()
        try? outputPipe.clearStall()
    }
    report("connected; apps can use the SC-D70 ports")

    let buffer = NSMutableData(length: 32)!
    while true {
        try autoreleasepool {
            var received = 0
            try inputPipe.__sendIORequest(with: buffer, bytesTransferred: &received, completionTimeout: 0)
            for event in USBMIDI.decode(Array((buffer as Data).prefix(received))) {
                ports.receive(event.bytes, cable: Int(event.cable))
            }
        }
    }
}

/// Configures the device if it is connected and unconfigured.
func configureIfNeeded() throws {
    let service = findDevice(scd70)
    guard service != 0 else { return report("waiting for the SC-D70") }
    defer { IOObjectRelease(service) }
    let device = try IOUSBHostDevice(__ioService: service, options: [], queue: nil, interestHandler: nil)
    defer { device.destroy() }
    guard device.configurationDescriptor == nil else { return }
    try device.__configure(withValue: 1, matchInterfaces: true)
    report("configured the SC-D70")
}

Thread.detachNewThread {
    while true {
        autoreleasepool {
            do {
                if let interface = try openSCD70MIDIInterfaceIfPresent() {
                    defer { interface.destroy() }
                    try run(interface)
                } else {
                    try configureIfNeeded()
                }
            } catch {
                report("not connected: \(error.localizedDescription)")
            }
        }
        Thread.sleep(forTimeInterval: 0.5)
    }
}
RunLoop.main.run()
