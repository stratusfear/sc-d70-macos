import XCTest
@testable import DescriptorParser

final class USBMIDIEncoderTests: XCTestCase {
    private func encode(_ chunks: [UInt8]..., cable: UInt8 = 2) -> [UInt8] {
        var encoder = USBMIDIEncoder(cable: cable)
        return chunks.flatMap { encoder.encode($0) }
    }

    func testChannelMessagesBecomeOnePacketEach() {
        XCTAssertEqual(encode([0x90, 60, 100, 0xC1, 5]), [0x29, 0x90, 60, 100, 0x2C, 0xC1, 5, 0])
    }

    func testSystemCommonMessagesUseTheirLengthCodes() {
        XCTAssertEqual(encode([0xF3, 7, 0xF2, 1, 2, 0xF6], cable: 0),
                       [0x02, 0xF3, 7, 0, 0x03, 0xF2, 1, 2, 0x05, 0xF6, 0, 0])
    }

    func testSysExEndCodeDependsOnRemainingBytes() {
        XCTAssertEqual(encode([0xF0, 1, 0xF7]), [0x27, 0xF0, 1, 0xF7])
        XCTAssertEqual(encode([0xF0, 1, 2, 0xF7]), [0x24, 0xF0, 1, 2, 0x25, 0xF7, 0, 0])
        XCTAssertEqual(encode([0xF0, 1, 2, 3, 0xF7]), [0x24, 0xF0, 1, 2, 0x26, 3, 0xF7, 0])
    }

    func testSysExContinuesAcrossCalls() {
        XCTAssertEqual(encode([0xF0, 1], [2, 3], [0xF7]), [0x24, 0xF0, 1, 2, 0x26, 3, 0xF7, 0])
    }

    func testRealTimeByteInsideSysExIsSentWithoutBreakingIt() {
        XCTAssertEqual(encode([0xF0, 1, 0xF8, 2, 0xF7]),
                       [0x2F, 0xF8, 0, 0, 0x24, 0xF0, 1, 2, 0x25, 0xF7, 0, 0])
    }

    func testNewStatusAbandonsUnfinishedSysEx() {
        XCTAssertEqual(encode([0xF0, 1, 0x80, 60, 64, 9, 0xF7]), [0x28, 0x80, 60, 64])
    }

    func testDataWithoutStatusIsIgnored() {
        XCTAssertEqual(encode([1, 2, 3, 0xF7]), [])
    }
}
