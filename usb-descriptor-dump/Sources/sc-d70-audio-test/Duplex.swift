import DescriptorParser
import Foundation
import IOUSBHost
import USBSupport

/// Plays a faint, reproducible noise pattern while recording. With the SC-D70 in INST+WAVE
/// and USB AUDIO LEVEL in the middle, the pattern comes back in the recording, so every sample
/// can be checked. Prototype of the streaming a Mac sound device would need.
final class Duplex {
    private let blockMs: Int, depth: Int, blockCount: Int, follow: Bool
    private let queue = DispatchQueue(label: "sc-d70-duplex", qos: .userInteractive)
    private let done = DispatchSemaphore(value: 0)
    private var inPipe: IOUSBHostPipe!, outPipe: IOUSBHostPipe!
    private var startFrame: UInt64 = 0
    private var playedFrames = 0, completedIn = 0
    private(set) var recorded = Data()
    private(set) var inErrors = 0, outErrors = 0, queueErrors: [String] = []
    private(set) var packetSizes: [Int: Int] = [:]
    /// Host time and recorded frame count at each completed block.
    private(set) var clock: [(host: UInt64, frames: Int)] = []

    private final class Buffer {
        let data: NSMutableData, list: UnsafeMutablePointer<IOUSBHostIsochronousTransaction>
        init(packets: Int) {
            data = NSMutableData(length: packets * maxPacket)!
            list = .allocate(capacity: packets)
            list.initialize(repeating: IOUSBHostIsochronousTransaction(), count: packets)
        }
        deinit { list.deallocate() }
    }

    init(seconds: Int, blockMs: Int, depth: Int, follow: Bool) {
        (self.blockMs, self.depth, self.follow) = (blockMs, depth, follow)
        blockCount = seconds * 1000 / blockMs
        recorded.reserveCapacity(seconds * 48_000 * 6)
    }

    func run() throws {
        guard let input = try openSCD70InterfaceIfPresent(1, queue: queue) else { fail("audio input not found") }
        defer { input.destroy() }
        guard let output = try openSCD70InterfaceIfPresent(0, queue: queue) else { fail("audio output not found") }
        defer { output.destroy() }
        try input.selectAlternateSetting(1)
        defer { try? input.selectAlternateSetting(0) }
        try output.selectAlternateSetting(1)
        defer { try? output.selectAlternateSetting(0) }
        inPipe = try input.copyPipe(withAddress: 0x81)
        outPipe = try output.copyPipe(withAddress: 0x01)

        queue.sync {
            startFrame = input.__frameNumber(withTime: nil) + 30
            for block in 0..<min(depth, blockCount) {
                queueInput(block)
                queueOutput(block, sizes: [Int](repeating: framesPerPacket, count: blockMs))
            }
        }
        let limit = DispatchTime.now() + .milliseconds(blockCount * blockMs + 3000)
        if done.wait(timeout: limit) == .timedOut { queue.sync { queueErrors.append("timed out") } }
        queue.sync {}
    }

    private func queueInput(_ block: Int) {
        let buffer = Buffer(packets: blockMs)
        for i in 0..<blockMs {
            buffer.list[i].requestCount = UInt32(maxPacket)
            buffer.list[i].offset = UInt32(i * maxPacket)
        }
        submit(buffer, on: inPipe, block: block) { [self] in
            let now = mach_absolute_time()
            var sizes: [Int] = []
            let bytes = buffer.data.bytes.assumingMemoryBound(to: UInt8.self)
            for i in 0..<blockMs {
                let count = Int(buffer.list[i].completeCount)
                if buffer.list[i].status != kIOReturnSuccess { inErrors += 1 }
                recorded.append(bytes + i * maxPacket, count: count)
                packetSizes[count, default: 0] += 1
                sizes.append(count / 6)
            }
            clock.append((now, recorded.count / 6))
            completedIn += 1
            let next = block + depth
            if next < blockCount {
                queueInput(next)
                queueOutput(next, sizes: follow ? sizes : [Int](repeating: framesPerPacket, count: blockMs))
            }
            if completedIn == blockCount { done.signal() }
        }
    }

    private func queueOutput(_ block: Int, sizes: [Int]) {
        let buffer = Buffer(packets: blockMs)
        for (i, frames) in sizes.enumerated() {
            let samples = (0..<frames * 2).map { Self.pattern(playedFrames * 2 + $0) }
            let bytes = PCM24.pack(samples)
            buffer.data.replaceBytes(in: NSRange(location: i * maxPacket, length: bytes.count), withBytes: bytes)
            buffer.list[i].requestCount = UInt32(bytes.count)
            buffer.list[i].offset = UInt32(i * maxPacket)
            playedFrames += frames
        }
        submit(buffer, on: outPipe, block: block) { [self] in
            for i in 0..<blockMs where buffer.list[i].status != kIOReturnSuccess { outErrors += 1 }
        }
    }

    private func submit(_ buffer: Buffer, on pipe: IOUSBHostPipe, block: Int, completion: @escaping () -> Void) {
        do {
            try pipe.enqueueIORequest(with: buffer.data, transactionList: buffer.list, transactionListCount: blockMs,
                                      firstFrameNumber: startFrame + UInt64(block * blockMs), options: []) { _, _ in
                withExtendedLifetime(buffer) { completion() }
            }
        } catch {
            queueErrors.append("block \(block): \(error)")
            if pipe === inPipe { done.signal() }
        }
    }

    /// Noise within ±4096, about -66 dBFS peak, computable from the sample number alone.
    static func pattern(_ n: Int) -> Int32 {
        var x = UInt32(truncatingIfNeeded: n) &* 2_654_435_761
        x ^= x >> 15
        x = x &* 2_246_822_519
        x ^= x >> 13
        return Int32(x & 0x1FFF) - 4096
    }
}
