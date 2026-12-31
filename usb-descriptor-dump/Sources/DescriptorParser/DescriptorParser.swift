// Splits a USB descriptor block and names what is in it.
// Written from the USB 2.0 (chapter 9) and USB Audio Class 1.0 descriptor layouts.

public struct Descriptor: Equatable {
    public let offset: Int
    public let bytes: [UInt8]
}

public struct SplitResult: Equatable {
    public let descriptors: [Descriptor]
    /// Bytes left over when a length field was malformed.
    public let trailing: [UInt8]
}

public func splitDescriptors(_ data: [UInt8]) -> SplitResult {
    var descriptors: [Descriptor] = []
    var offset = 0
    while offset < data.count {
        let length = Int(data[offset])
        guard length >= 2, offset + length <= data.count else { break }
        descriptors.append(Descriptor(offset: offset, bytes: Array(data[offset..<offset + length])))
        offset += length
    }
    return SplitResult(descriptors: descriptors, trailing: Array(data[offset...]))
}

/// One line per descriptor. Class-specific descriptors depend on the interface or
/// endpoint before them, so the whole list is described in order.
public func describeDescriptors(_ descriptors: [Descriptor]) -> [String] {
    var inStreamingInterface = false
    var afterIsochronousEndpoint = false

    return descriptors.map { descriptor in
        let b = descriptor.bytes
        switch b[1] {
        case 0x02 where b.count >= 9:
            return "CONFIGURATION value=\(b[5]) interfaces=\(b[4]) totalLength=\(le16(b, 2)) "
                + "selfPowered=\(b[7] & 0x40 != 0) maxPower=\(Int(b[8]) * 2)mA"
        case 0x04 where b.count >= 9:
            // Audio or vendor class with the AudioStreaming subclass.
            inStreamingInterface = (b[5] == 0x01 || b[5] == 0xFF) && b[6] == 0x02
            afterIsochronousEndpoint = false
            return "INTERFACE \(b[2]) alt=\(b[3]) endpoints=\(b[4]) class=\(hex(b[5]))/\(hex(b[6]))/\(hex(b[7]))"
        case 0x05 where b.count >= 7:
            afterIsochronousEndpoint = b[3] & 0x03 == 1
            return describeEndpoint(b)
        case 0x24 where b.count >= 3:
            return (inStreamingInterface ? describeFormat(b) : nil)
                ?? "class-specific interface descriptor, subtype 0x\(hex(b[2]))"
        case 0x25 where b.count >= 3:
            if afterIsochronousEndpoint, b[2] == 0x01, b.count >= 7 {
                return "UAC1 ENDPOINT rateControl=\(b[3] & 0x01 != 0) pitchControl=\(b[3] & 0x02 != 0)"
            }
            return "class-specific endpoint descriptor, subtype 0x\(hex(b[2]))"
        default:
            return "unknown descriptor type 0x\(hex(b[1]))"
        }
    }
}

public func hex(_ byte: UInt8) -> String {
    let s = String(byte, radix: 16, uppercase: true)
    return s.count == 1 ? "0" + s : s
}

private func describeEndpoint(_ b: [UInt8]) -> String {
    let transfer = ["control", "isochronous", "bulk", "interrupt"][Int(b[3] & 0x03)]
    let sync = b[3] & 0x03 == 1 ? ["/none", "/async", "/adaptive", "/sync"][Int(b[3] >> 2 & 0x03)] : ""
    return "ENDPOINT 0x\(hex(b[2])) \(b[2] & 0x80 != 0 ? "IN" : "OUT") \(transfer)\(sync) "
        + "maxPacket=\(le16(b, 4) & 0x7FF) interval=\(b[6])"
}

/// UAC1 Type I format descriptor, or nil if it is something else or too short.
private func describeFormat(_ b: [UInt8]) -> String? {
    guard b[2] == 0x02, b.count >= 8, b[3] == 0x01 else { return nil }
    let count = Int(b[7])
    let rateFields = count == 0 ? 2 : count
    guard b.count >= 8 + rateFields * 3 else { return nil }
    let rates = (0..<rateFields).map { i -> String in
        let p = 8 + i * 3
        return String(Int(b[p]) | Int(b[p + 1]) << 8 | Int(b[p + 2]) << 16)
    }
    return "UAC1 FORMAT_TYPE type=1 channels=\(b[4]) bytesPerSample=\(b[5]) bits=\(b[6]) "
        + "rates=\(rates.joined(separator: count == 0 ? "-" : ","))"
}

private func le16(_ b: [UInt8], _ i: Int) -> Int { Int(b[i]) | Int(b[i + 1]) << 8 }
