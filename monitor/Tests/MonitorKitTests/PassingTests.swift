import CoreMIDI
import XCTest
@testable import MonitorKit

/// With the real MIDI server, between two ports that exist only during the test. Makes no sound.
final class PassingTests: XCTestCase {
    private var client = MIDIClientRef(), source = MIDIEndpointRef(), destination = MIDIEndpointRef()
    private let lock = NSLock()
    private var arrived: [UInt8] = []

    override func setUpWithError() throws {
        XCTAssertEqual(MIDIClientCreateWithBlock("PassingTests" as CFString, &client, nil), noErr)
        XCTAssertEqual(MIDISourceCreate(client, "PassingTests in" as CFString, &source), noErr)
        XCTAssertEqual(MIDIDestinationCreateWithBlock(client, "PassingTests out" as CFString, &destination) { [self] list, _ in
            lock.lock(); defer { lock.unlock() }
            for packet in list.unsafeSequence() { arrived += Array(packet.bytes()) }
        }, noErr)
    }

    override func tearDown() { MIDIClientDispose(client) }

    func testPassesNotesAndLongMessagesOnUnchanged() throws {
        let passing = try XCTUnwrap(Passing(client: client, from: id(source), to: id(destination)))
        let sent = [0x90, 60, 100] + [0xF0] + [UInt8](repeating: 0x55, count: 600) + [0xF7]
        play(sent)
        wait(for: sent)
        passing.end(silence: false)
    }

    func testReleasesHeldNotesAndThenPassesNothing() throws {
        let passing = try XCTUnwrap(Passing(client: client, from: id(source), to: id(destination)))
        play([0x90, 60, 100])
        wait(for: [0x90, 60, 100])
        passing.end(silence: true)
        let released = (0..<16).flatMap { [0xB0 | $0, 64, 0, 0xB0 | $0, 123, 0] as [UInt8] }
        wait(for: [0x90, 60, 100] + released)
        play([0x90, 62, 100])
        usleep(200_000)
        wait(for: [0x90, 60, 100] + released)
    }

    /// The MIDI server keeps its own thru connections after the program that made them has gone, although
    /// Apple's header says otherwise. Seen on macOS 27.3.
    func testLeavesNothingWithTheMIDIServer() throws {
        let before = connections()
        let passing = try XCTUnwrap(Passing(client: client, from: id(source), to: id(destination)))
        XCTAssertEqual(connections(), before)
        passing.end(silence: false)
    }

    func testNeedsBothPorts() {
        XCTAssertNil(Passing(client: client, from: 0x5CD7_0BAD, to: id(destination)))
        XCTAssertNil(Passing(client: client, from: id(source), to: 0x5CD7_0BAD))
    }

    private func connections() -> Int {
        var found = Unmanaged.passRetained(Data() as CFData)
        XCTAssertEqual(MIDIThruConnectionFind("" as CFString, &found), noErr)
        return CFDataGetLength(found.takeRetainedValue())
    }

    private func id(_ endpoint: MIDIEndpointRef) -> MIDIUniqueID {
        var id = MIDIUniqueID()
        MIDIObjectGetIntegerProperty(endpoint, kMIDIPropertyUniqueID, &id)
        return id
    }

    private func play(_ bytes: [UInt8]) {
        let size = 1024, list = UnsafeMutableRawPointer.allocate(byteCount: size, alignment: 8)
        defer { list.deallocate() }
        let packets = list.bindMemory(to: MIDIPacketList.self, capacity: 1)
        _ = MIDIPacketListAdd(packets, size, MIDIPacketListInit(packets), 0, bytes.count, bytes)
        XCTAssertEqual(MIDIReceived(source, packets), noErr)
    }

    private func wait(for bytes: [UInt8], line: UInt = #line) {
        func now() -> [UInt8] { lock.lock(); defer { lock.unlock() }; return arrived }
        let end = Date() + 2
        while now().count < bytes.count, Date() < end { usleep(1000) }
        XCTAssertEqual(now(), bytes, line: line)
    }
}
