import XCTest
@testable import DescriptorParser

final class PCM24Tests: XCTestCase {
    func testPacksLittleEndianIntoThreeBytes() {
        XCTAssertEqual(PCM24.pack([0x123456, -1, -0x800000]),
                       [0x56, 0x34, 0x12, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x80])
    }

    func testToneIsStereoAndNeverExceedsItsPeak() {
        let tone = PCM24.stereoTone(frequency: 440, peak: 1000, frames: 4800, fadeFrames: 480)
        XCTAssertEqual(tone.count, 9600)
        XCTAssertTrue(stride(from: 0, to: tone.count, by: 2).allSatisfy { tone[$0] == tone[$0 + 1] })
        XCTAssertLessThanOrEqual(tone.map(abs).max()!, 1000)
        XCTAssertGreaterThan(tone.map(abs).max()!, 950)
    }

    func testToneFadesInAndOut() {
        let tone = PCM24.stereoTone(frequency: 440, peak: 1000, frames: 4800, fadeFrames: 480)
        XCTAssertLessThan(tone.prefix(96).map(abs).max()!, 110)
        XCTAssertLessThan(tone.suffix(96).map(abs).max()!, 110)
    }

    func testToneHasTheRequestedPitchAt48kHz() {
        let tone = PCM24.stereoTone(frequency: 440, peak: 100_000, frames: 48_000, fadeFrames: 480)
        let left = stride(from: 0, to: tone.count, by: 2).map { tone[$0] }
        let rising = zip(left, left.dropFirst()).filter { $0 < 0 && $1 >= 0 }.count
        XCTAssertEqual(rising, 440, accuracy: 1)
    }
}
