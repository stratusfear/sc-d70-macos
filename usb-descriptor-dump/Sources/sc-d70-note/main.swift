// Plays one middle C for one second on the SC-D70's Part A (cable 0, MIDI channel 1).
// The device must already be configured (see usb-configure). It leaves the MIDI
// interface in its current altsetting.

import DescriptorParser
import Foundation
import USBSupport

do {
    let interface = try openSCD70MIDIInterface()
    defer { interface.destroy() }
    print("opened interface 2, altsetting \(interface.interfaceDescriptor.pointee.bAlternateSetting)")
    let output = try interface.copyPipe(withAddress: 0x02)
    try send(USBMIDI.noteOn(cable: 0, channel: 0, note: 60, velocity: 100), on: output)
    Thread.sleep(forTimeInterval: 1)
    try send(USBMIDI.noteOff(cable: 0, channel: 0, note: 60), on: output)
} catch {
    fail("MIDI send failed: \(error)")
}
