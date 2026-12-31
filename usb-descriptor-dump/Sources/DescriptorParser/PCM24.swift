import Foundation

/// 24-bit audio at 48 kHz, packed three bytes per sample, least significant byte first.
public enum PCM24 {
    public static func pack(_ samples: [Int32]) -> [UInt8] {
        samples.flatMap { [UInt8(truncatingIfNeeded: $0), UInt8(truncatingIfNeeded: $0 >> 8),
                           UInt8(truncatingIfNeeded: $0 >> 16)] }
    }

    /// A sine wave, the same in both channels, with linear fades so it starts and ends without a click.
    public static func stereoTone(frequency: Double, peak: Double, frames: Int, fadeFrames: Int) -> [Int32] {
        (0..<frames).flatMap { frame -> [Int32] in
            let fade = min(1, Double(min(frame, frames - 1 - frame)) / Double(fadeFrames))
            let sample = Int32(peak * fade * sin(2 * .pi * frequency * Double(frame) / 48_000))
            return [sample, sample]
        }
    }
}
