// Tests the SC-D70's USB audio. The device must already be configured; the MIDI bridge
// may keep running.
//
//   record seconds file   save what the SC-D70 sends as raw packed 24-bit stereo
//   silence               one second of silence to the SC-D70
//   tone                  a quiet two-second 440 Hz tone, peaking at -40 dBFS
//   duplex seconds blockMs depth follow|fixed file
//                         play a test pattern while recording it; "follow" sends as many
//                         frames as the SC-D70 delivers, "fixed" always sends 48 per ms

import DescriptorParser
import Foundation
import IOUSBHost
import USBSupport

let maxPacket = 312
let framesPerPacket = 48  // 48 kHz, one packet per millisecond

/// One queued block of packets. The buffers must outlive the transfer.
final class Block {
    static let packets = 50
    let data = NSMutableData(length: Block.packets * maxPacket)!
    let list = UnsafeMutablePointer<IOUSBHostIsochronousTransaction>.allocate(capacity: Block.packets)
    var status: IOReturn = kIOReturnNotReady

    init(packetSize: Int) {
        for i in 0..<Self.packets {
            list[i] = IOUSBHostIsochronousTransaction()
            list[i].requestCount = UInt32(packetSize)
            list[i].offset = UInt32(i * maxPacket)
        }
    }

    deinit { list.deallocate() }
}

/// Selects altsetting 1, streams the blocks back to back, then returns to altsetting 0.
func stream(_ blocks: [Block], interface number: Int, endpoint: Int) throws {
    guard let interface = try openSCD70InterfaceIfPresent(number) else {
        fail("audio interface not found; is the SC-D70 connected and configured?")
    }
    defer { interface.destroy() }
    try interface.selectAlternateSetting(1)
    defer { try? interface.selectAlternateSetting(0) }
    let pipe = try interface.copyPipe(withAddress: endpoint)

    let slots = DispatchSemaphore(value: 6)  // 300 ms queued ahead
    let finished = DispatchGroup()
    var frame = interface.__frameNumber(withTime: nil) + 100
    for block in blocks {
        guard slots.wait(timeout: .now() + 2) == .success else { fail("streaming stalled") }
        finished.enter()
        do {
            try pipe.enqueueIORequest(with: block.data, transactionList: block.list,
                                      transactionListCount: Block.packets, firstFrameNumber: frame,
                                      options: []) { status, _ in
                block.status = status
                slots.signal()
                finished.leave()
            }
        } catch {
            finished.leave()
            throw error
        }
        frame += UInt64(Block.packets)
    }
    guard finished.wait(timeout: .now() + 3) == .success else { fail("streaming did not finish") }
}

func report(_ blocks: [Block]) {
    var statuses: [String: Int] = [:], sizes: [UInt32: Int] = [:]
    for block in blocks {
        for i in 0..<Block.packets {
            statuses[String(format: "0x%08x", UInt32(bitPattern: block.list[i].status)), default: 0] += 1
            sizes[block.list[i].completeCount, default: 0] += 1
        }
    }
    let failedBlocks = blocks.filter { $0.status != kIOReturnSuccess }.count
    print("packets by status: \(statuses.sorted { $0.key < $1.key }.map { "\($0.key): \($0.value)" })")
    print("packets by size:   \(sizes.sorted { $0.key < $1.key }.map { "\($0.key): \($0.value)" })")
    print("blocks failed:     \(failedBlocks) of \(blocks.count)")
}

func play(_ samples: [Int32]) throws {
    let bytes = PCM24.pack(samples), packetSize = framesPerPacket * 6
    let packetCount = bytes.count / packetSize
    let blocks = (0..<(packetCount + Block.packets - 1) / Block.packets).map { _ in Block(packetSize: packetSize) }
    for packet in 0..<packetCount {
        let start = packet * packetSize
        blocks[packet / Block.packets].data.replaceBytes(
            in: NSRange(location: packet % Block.packets * maxPacket, length: packetSize),
            withBytes: Array(bytes[start..<start + packetSize]))
    }
    try stream(blocks, interface: 0, endpoint: 0x01)
    report(blocks)
}

let arguments = CommandLine.arguments
do {
    switch (arguments.dropFirst().first, arguments.count) {
    case ("record", 4):
        guard let seconds = Double(arguments[2]), (0.1...60).contains(seconds) else { fail("seconds must be 0.1 to 60") }
        let blocks = (0..<Int(seconds * 1000) / Block.packets).map { _ in Block(packetSize: maxPacket) }
        try stream(blocks, interface: 1, endpoint: 0x81)
        report(blocks)
        var audio = Data()
        for block in blocks {
            for i in 0..<Block.packets where block.list[i].status == kIOReturnSuccess {
                audio.append(block.data.bytes.assumingMemoryBound(to: UInt8.self) + i * maxPacket,
                             count: Int(block.list[i].completeCount))
            }
        }
        try audio.write(to: URL(fileURLWithPath: arguments[3]))
        print("saved \(audio.count) bytes")
    case ("silence", 2):
        try play([Int32](repeating: 0, count: 48_000 * 2))
    case ("tone", 2):
        let peak = 8_388_607 * pow(10, -40.0 / 20)
        try play(PCM24.stereoTone(frequency: 440, peak: peak, frames: 96_000, fadeFrames: 4_800))
    case ("duplex", 7):
        guard let seconds = Int(arguments[2]), (1...1800).contains(seconds),
              let blockMs = Int(arguments[3]), (1...50).contains(blockMs),
              let depth = Int(arguments[4]), (2...20).contains(depth),
              ["follow", "fixed"].contains(arguments[5]) else { fail("bad duplex arguments") }
        let duplex = Duplex(seconds: seconds, blockMs: blockMs, depth: depth, follow: arguments[5] == "follow")
        try duplex.run()
        print("input errors \(duplex.inErrors), output errors \(duplex.outErrors), queue errors \(duplex.queueErrors.prefix(3))")
        print("recorded packets by size \(duplex.packetSizes.sorted { $0.key < $1.key }.map { "\($0.key): \($0.value)" })")
        // Skip the first second, then compare the unit's frame count with the Mac's clock.
        let clock = duplex.clock.dropFirst(1000 / blockMs)
        if let first = clock.first, let last = clock.last, last.host > first.host {
            var base = mach_timebase_info_data_t()
            mach_timebase_info(&base)
            let elapsed = Double(last.host - first.host) * Double(base.numer) / Double(base.denom) / 1e9
            print(String(format: "unit clock: %.4f Hz by the Mac's clock over %.1f s",
                         Double(last.frames - first.frames) / elapsed, elapsed))
        }
        try duplex.recorded.write(to: URL(fileURLWithPath: arguments[6]))
    default:
        fail("usage: sc-d70-audio-test record seconds file | silence | tone | duplex seconds blockMs depth follow|fixed file")
    }
} catch {
    fail("audio test failed: \(error)")
}
