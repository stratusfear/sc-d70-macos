/// Turns the MIDI byte stream for one cable into USB-MIDI 1.0 event packets.
/// SysEx may arrive in pieces, so the encoder keeps its state between calls.
/// Running status is not supported; CoreMIDI does not allow it.
public struct USBMIDIEncoder {
    private let cable: UInt8
    private var pending: [UInt8] = []
    private var inSysEx = false

    public init(cable: UInt8) {
        self.cable = cable
    }

    public mutating func encode(_ bytes: [UInt8]) -> [UInt8] {
        var output: [UInt8] = []
        for byte in bytes {
            switch byte {
            case 0xF8...0xFF:
                // Real-time messages may appear anywhere, even inside SysEx.
                output += packet(code: 0xF, [byte])
            case 0xF0:
                pending = [byte]
                inSysEx = true
            case 0xF7:
                guard inSysEx else { continue }
                pending.append(byte)
                output += packet(code: 0x4 + UInt8(pending.count), pending)
                pending = []
                inSysEx = false
            case 0x80...0xF6:
                pending = [byte]
                inSysEx = false
                output += flushIfComplete()
            default:
                guard inSysEx || !pending.isEmpty else { continue }
                pending.append(byte)
                output += flushIfComplete()
            }
        }
        return output
    }

    private mutating func flushIfComplete() -> [UInt8] {
        let code: UInt8, length: Int
        if inSysEx {
            (code, length) = (0x4, 3)
        } else {
            switch pending[0] {
            case 0xF1, 0xF3: (code, length) = (0x2, 2)
            case 0xF2: (code, length) = (0x3, 3)
            case 0xF6: (code, length) = (0x5, 1)
            case 0xF4, 0xF5:  // undefined messages
                pending = []
                return []
            case 0xC0...0xDF: (code, length) = (pending[0] >> 4, 2)
            default: (code, length) = (pending[0] >> 4, 3)
            }
        }
        guard pending.count == length else { return [] }
        defer { pending = [] }
        return packet(code: code, pending)
    }

    private func packet(code: UInt8, _ bytes: [UInt8]) -> [UInt8] {
        [cable << 4 | code] + bytes + [UInt8](repeating: 0, count: 3 - bytes.count)
    }
}
