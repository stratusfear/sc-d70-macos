import XCTest
@testable import DescriptorParser

// Expected bytes follow the USB-MIDI 1.0 event packet: cable number and code index
// number in byte 0, then the three MIDI bytes.
final class USBMIDITests: XCTestCase {
    func testNoteOnPutsCableInHighNibble() {
        XCTAssertEqual(USBMIDI.noteOn(cable: 2, channel: 3, note: 60, velocity: 100), [0x29, 0x93, 60, 100])
    }

    func testNoteOffUsesNoteOffStatusAndCode() {
        XCTAssertEqual(USBMIDI.noteOff(cable: 1, channel: 0, note: 60), [0x18, 0x80, 60, 64])
    }

    func testProgramChangeIsPaddedToFourBytes() {
        XCTAssertEqual(USBMIDI.programChange(cable: 1, channel: 0, program: 56), [0x1C, 0xC0, 56, 0])
    }

    func testDecodeSplitsPacketsAndTrimsPadding() {
        XCTAssertEqual(USBMIDI.decode([0x29, 0x90, 60, 100, 0x0C, 0xC1, 5, 0]),
                       [USBMIDI.Event(cable: 2, bytes: [0x90, 60, 100]),
                        USBMIDI.Event(cable: 0, bytes: [0xC1, 5])])
    }

    func testDecodeSkipsEmptyPacketsAndIncompleteTail() {
        XCTAssertEqual(USBMIDI.decode([0, 0, 0, 0, 0x2F, 0xFE, 0, 0, 0x29, 0x90]),
                       [USBMIDI.Event(cable: 2, bytes: [0xFE])])
    }
}
