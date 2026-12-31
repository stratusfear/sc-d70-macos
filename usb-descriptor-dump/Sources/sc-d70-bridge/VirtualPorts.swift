import CoreMIDI
import USBSupport

/// The CoreMIDI ports other apps see. Array positions are USB-MIDI cable numbers.
struct VirtualPorts {
    private var client = MIDIClientRef()
    private var sources: [MIDIEndpointRef] = []

    // The IDs are arbitrary but must never change: apps use them to remember ports.
    private static let destinations: [(name: String, id: Int32)] = [
        ("SC-D70 Synth A", 0x5CD7_0A01), ("SC-D70 Synth B", 0x5CD7_0A02), ("SC-D70 MIDI Out", 0x5CD7_0A03),
    ]
    private static let sources: [(name: String, id: Int32)] = [
        ("SC-D70 Synth A", 0x5CD7_0B01), ("SC-D70 Synth B", 0x5CD7_0B02), ("SC-D70 MIDI In", 0x5CD7_0B03),
    ]

    init(onSend: @escaping (_ midi: [UInt8], _ cable: Int) -> Void) {
        check(MIDIClientCreateWithBlock("sc-d70-bridge" as CFString, &client, nil), "create MIDI client")

        for (cable, port) in Self.destinations.enumerated() {
            var endpoint = MIDIEndpointRef()
            check(MIDIDestinationCreateWithBlock(client, port.name as CFString, &endpoint) { packets, _ in
                onSend(packets.unsafeSequence().flatMap { $0.sequence() }, cable)
            }, "create destination \(port.name)")
            assign(port.id, to: endpoint)
        }
        for port in Self.sources {
            var endpoint = MIDIEndpointRef()
            check(MIDISourceCreate(client, port.name as CFString, &endpoint), "create source \(port.name)")
            assign(port.id, to: endpoint)
            sources.append(endpoint)
        }
    }

    /// Passes one MIDI message, or part of a SysEx message, to listening apps.
    func receive(_ midi: [UInt8], cable: Int) {
        guard sources.indices.contains(cable) else { return }
        var list = MIDIPacketList()
        withUnsafeMutablePointer(to: &list) { list in
            let packet = MIDIPacketListInit(list)
            _ = MIDIPacketListAdd(list, MemoryLayout<MIDIPacketList>.size, packet,
                                  mach_absolute_time(), midi.count, midi)
            MIDIReceived(sources[cable], list)
        }
    }
}

private func assign(_ id: Int32, to endpoint: MIDIEndpointRef) {
    let status = MIDIObjectSetIntegerProperty(endpoint, kMIDIPropertyUniqueID, id)
    if status == kMIDIIDNotUnique { fail("the SC-D70 ports already exist; is another sc-d70-bridge running?") }
    check(status, "set port ID")
}

private func check(_ status: OSStatus, _ action: String) {
    if status != noErr { fail("could not \(action): CoreMIDI error \(status)") }
}
