// Tests the SC-D70's MIDI paths. The device must already be configured.
//
//   parts            piano on Part A, then trumpet on Part B (Part B returns to piano)
//   out              one note to the MIDI OUT port
//   listen seconds   print incoming MIDI; stops 15 s after the last message
//   loop             with a cable from MIDI OUT to MIDI IN, send a note and print what returns

import DescriptorParser
import Foundation
import IOUSBHost
import USBSupport

setvbuf(stdout, nil, _IOLBF, 0)

let partA: UInt8 = 0, partB: UInt8 = 1, midiPort: UInt8 = 2

func play(note: UInt8, cable: UInt8, on pipe: IOUSBHostPipe) throws {
    try send(USBMIDI.noteOn(cable: cable, channel: 0, note: note, velocity: 100), on: pipe)
    Thread.sleep(forTimeInterval: 1.5)
    try send(USBMIDI.noteOff(cable: cable, channel: 0, note: note), on: pipe)
}

func listen(on pipe: IOUSBHostPipe, seconds: Double, extendAfterMessage: Bool = true) {
    var deadline = Date().addingTimeInterval(seconds)
    var messages = 0, timingMessages = 0
    while deadline.timeIntervalSinceNow > 0 {
        let buffer = NSMutableData(length: 32)!
        var received = 0
        do {
            try pipe.__sendIORequest(with: buffer, bytesTransferred: &received,
                                     completionTimeout: deadline.timeIntervalSinceNow)
        } catch {
            if deadline.timeIntervalSinceNow > 0.5 { fail("read failed: \(error)") }
            break
        }
        for event in USBMIDI.decode(Array(Data(buffer as Data).prefix(received))) {
            // Clock and active sensing repeat constantly, so only count them.
            if event.bytes == [0xF8] || event.bytes == [0xFE] { timingMessages += 1; continue }
            print("received cable \(event.cable): \(event.bytes.map(hex).joined(separator: " "))")
            messages += 1
            if extendAfterMessage { deadline = Date().addingTimeInterval(15) }
        }
    }
    print("done: \(messages) messages, \(timingMessages) clock or active-sensing messages")
}

let arguments = CommandLine.arguments
do {
    let interface = try openSCD70MIDIInterface()
    defer { interface.destroy() }
    switch (arguments.dropFirst().first, arguments.count) {
    case ("parts", 2):
        let output = try interface.copyPipe(withAddress: 0x02)
        try send(USBMIDI.programChange(cable: partB, channel: 0, program: 56), on: output)
        defer { try? send(USBMIDI.programChange(cable: partB, channel: 0, program: 0), on: output) }
        Thread.sleep(forTimeInterval: 0.5)
        try play(note: 60, cable: partA, on: output)
        Thread.sleep(forTimeInterval: 1)
        try play(note: 60, cable: partB, on: output)
    case ("out", 2):
        try play(note: 60, cable: midiPort, on: try interface.copyPipe(withAddress: 0x02))
    case ("listen", 3):
        guard let seconds = Double(arguments[2]), seconds > 0 else { fail("seconds must be positive") }
        print("listening for up to \(Int(seconds)) s")
        listen(on: try interface.copyPipe(withAddress: 0x82), seconds: seconds)
    case ("loop", 2):
        let input = try interface.copyPipe(withAddress: 0x82)
        let output = try interface.copyPipe(withAddress: 0x02)
        let listening = DispatchGroup()
        // Fixed time limit, so a feedback loop in the unit cannot keep this running.
        DispatchQueue.global().async(group: listening) {
            listen(on: input, seconds: 6, extendAfterMessage: false)
        }
        Thread.sleep(forTimeInterval: 1.5)
        try send(USBMIDI.noteOn(cable: midiPort, channel: 10, note: 67, velocity: 45), on: output)
        Thread.sleep(forTimeInterval: 1)
        try send(USBMIDI.noteOff(cable: midiPort, channel: 10, note: 67), on: output)
        listening.wait()
    default:
        fail("usage: sc-d70-midi-test parts | out | listen seconds | loop")
    }
} catch {
    fail("MIDI test failed: \(error)")
}
