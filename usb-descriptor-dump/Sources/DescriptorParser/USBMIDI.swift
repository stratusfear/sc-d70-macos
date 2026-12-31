/// USB-MIDI 1.0 event packets. Cable and channel are zero-based.
public enum USBMIDI {
    public static func noteOn(cable: UInt8, channel: UInt8, note: UInt8, velocity: UInt8) -> [UInt8] {
        packet(cable: cable, code: 0x9, channel: channel, note, velocity)
    }

    public static func noteOff(cable: UInt8, channel: UInt8, note: UInt8) -> [UInt8] {
        packet(cable: cable, code: 0x8, channel: channel, note, 64)
    }

    public struct Event: Equatable {
        public let cable: UInt8
        public let bytes: [UInt8]
    }

    public static func programChange(cable: UInt8, channel: UInt8, program: UInt8) -> [UInt8] {
        packet(cable: cable, code: 0xC, channel: channel, program, 0)
    }

    /// Splits received data into MIDI messages, or fragments of a SysEx message.
    /// Empty packets and an incomplete final packet are ignored.
    public static func decode(_ data: [UInt8]) -> [Event] {
        stride(from: 0, to: data.count - 3, by: 4).compactMap { i in
            let length = messageLength(code: data[i] & 0x0F)
            guard length > 0 else { return nil }
            return Event(cable: data[i] >> 4, bytes: Array(data[i + 1..<i + 1 + length]))
        }
    }

    /// MIDI bytes carried for each code index number (USB-MIDI 1.0, table 4-1).
    private static func messageLength(code: UInt8) -> Int {
        switch code {
        case 0x0, 0x1: return 0          // reserved
        case 0x5, 0xF: return 1          // single byte
        case 0x2, 0x6, 0xC, 0xD: return 2
        default: return 3
        }
    }

    /// For channel messages the code index number equals the status high nibble.
    private static func packet(cable: UInt8, code: UInt8, channel: UInt8, _ d1: UInt8, _ d2: UInt8) -> [UInt8] {
        [cable << 4 | code, code << 4 | channel & 0x0F, d1 & 0x7F, d2 & 0x7F]
    }
}
