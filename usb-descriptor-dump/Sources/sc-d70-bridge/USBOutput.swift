import DescriptorParser
import Foundation
import IOUSBHost

/// Sends MIDI to the USB OUT pipe in order, off the CoreMIDI thread.
/// MIDI that arrives while the SC-D70 is disconnected is dropped.
final class USBOutput {
    private let queue = DispatchQueue(label: "sc-d70-bridge.output", qos: .userInteractive)
    private let lock = NSLock()

    // Protected by the lock.
    private var pipe: IOUSBHostPipe?
    private var onFailure: () -> Void = {}
    private var encoders: [USBMIDIEncoder] = []
    private var pending: [UInt8] = []
    private var draining = false

    func connect(_ pipe: IOUSBHostPipe, onFailure: @escaping () -> Void) {
        lock.withLock {
            self.pipe = pipe
            self.onFailure = onFailure
            encoders = (0..<3).map { USBMIDIEncoder(cable: $0) }
            pending = []
        }
    }

    /// Returns once nothing is using the pipe, so the interface can be destroyed.
    func disconnect() {
        let old = lock.withLock {
            defer { pipe = nil; pending = [] }
            return pipe
        }
        try? old?.__abort(with: .synchronous)
        queue.sync {}
    }

    func send(_ midi: [UInt8], cable: Int) {
        lock.withLock {
            guard pipe != nil else { return }
            pending += encoders[cable].encode(midi)
            guard !pending.isEmpty, !draining else { return }
            draining = true
            queue.async { self.drain() }
        }
    }

    private func drain() {
        while let (pipe, chunk) = next() {
            do {
                // No timeout: the device holds off the host while its buffer is full.
                try pipe.__sendIORequest(with: NSMutableData(bytes: chunk, length: chunk.count),
                                         bytesTransferred: nil, completionTimeout: 0)
            } catch {
                let failed = lock.withLock {
                    defer { self.pipe = nil; pending = [] }
                    return self.pipe == nil ? {} : onFailure
                }
                failed()
            }
        }
    }

    private func next() -> (IOUSBHostPipe, [UInt8])? {
        lock.withLock {
            guard let pipe, !pending.isEmpty else {
                draining = false
                return nil
            }
            // One full-speed bulk packet: eight MIDI events.
            let chunk = Array(pending.prefix(32))
            pending.removeFirst(chunk.count)
            return (pipe, chunk)
        }
    }
}
