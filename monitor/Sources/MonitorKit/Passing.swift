import CoreMIDI
import Foundation

/// Sends everything that arrives at one MIDI port to another.
///
/// This program does it, not the MIDI server. The server can, with a thru connection, but on macOS 27.3 it goes on
/// after the program that asked for it has quit or crashed, although Apple's header says it ends.
final class Passing {
    private let destination: MIDIEndpointRef
    private var input = MIDIPortRef()
    private var output = MIDIPortRef()
    private let lock = NSLock()
    private var hasEnded = false

    /// Nil if a port is missing or refuses.
    init?(client: MIDIClientRef, from: MIDIUniqueID, to: MIDIUniqueID) {
        guard let source = Self.endpoint(from), let destination = Self.endpoint(to) else { return nil }
        self.destination = destination
        guard MIDIOutputPortCreate(client, "Pass on" as CFString, &output) == noErr else { return nil }
        let made = MIDIInputPortCreateWithBlock(client, "Pass on" as CFString, &input) { [weak self] list, _ in
            self?.send(list)
        }
        guard made == noErr, MIDIPortConnectSource(input, source, nil) == noErr else {
            end(silence: false)
            return nil
        }
    }

    /// With `silence`, also lets go of the pedal and of all notes at the destination: a key may be down.
    func end(silence: Bool) {
        lock.lock()
        hasEnded = true
        lock.unlock()
        if input != 0 { MIDIPortDispose(input) }
        if silence { release() }
        MIDIPortDispose(output)
    }

    private func send(_ list: UnsafePointer<MIDIPacketList>) {
        lock.lock()
        defer { lock.unlock() }
        // A note that comes after the release would hang.
        if !hasEnded { MIDISend(output, destination, list) }
    }

    private func release() {
        let bytes = (0..<16).flatMap { channel in [0xB0 | channel, 64, 0, 0xB0 | channel, 123, 0] as [UInt8] }
        var list = MIDIPacketList()
        withUnsafeMutablePointer(to: &list) {
            let first = MIDIPacketListInit($0)
            _ = MIDIPacketListAdd($0, MemoryLayout<MIDIPacketList>.size, first, 0, bytes.count, bytes)
            MIDISend(output, destination, $0)
        }
    }

    private static func endpoint(_ id: MIDIUniqueID) -> MIDIEndpointRef? {
        var object = MIDIObjectRef(), type = MIDIObjectType.other
        return MIDIObjectFindByUniqueID(id, &object, &type) == noErr ? object : nil
    }
}
