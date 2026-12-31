import XCTest
@testable import DescriptorParser

// All bytes here are invented from the USB 2.0 and UAC1 layouts, not read from a device.
final class DescriptorParserTests: XCTestCase {
    private func describe(_ data: [UInt8]) -> [String] {
        describeDescriptors(splitDescriptors(data).descriptors)
    }

    func testSplitsOnLengthField() {
        let r = splitDescriptors([3, 0x99, 1, 2, 0x98])
        XCTAssertEqual(r.descriptors, [Descriptor(offset: 0, bytes: [3, 0x99, 1]),
                                       Descriptor(offset: 3, bytes: [2, 0x98])])
        XCTAssertEqual(r.trailing, [])
    }

    func testStopsAtLengthTooSmallToAdvance() {
        let r = splitDescriptors([2, 0x99, 0, 5, 6])
        XCTAssertEqual(r.descriptors.count, 1)
        XCTAssertEqual(r.trailing, [0, 5, 6])
    }

    func testStopsAtDescriptorRunningPastEnd() {
        let r = splitDescriptors([2, 0x99, 9, 4, 0])
        XCTAssertEqual(r.descriptors.count, 1)
        XCTAssertEqual(r.trailing, [9, 4, 0])
    }

    func testDescribesConfiguration() {
        XCTAssertEqual(describe([9, 2, 0x34, 0x01, 3, 7, 0, 0xC0, 25]),
                       ["CONFIGURATION value=7 interfaces=3 totalLength=308 selfPowered=true maxPower=50mA"])
    }

    func testDescribesInterface() {
        XCTAssertEqual(describe([9, 4, 1, 2, 1, 0xFF, 2, 0, 0]),
                       ["INTERFACE 1 alt=2 endpoints=1 class=FF/02/00"])
    }

    func testDescribesInterruptInEndpoint() {
        XCTAssertEqual(describe([7, 5, 0x83, 3, 64, 0, 1]),
                       ["ENDPOINT 0x83 IN interrupt maxPacket=64 interval=1"])
    }

    func testDescribesIsochronousOutEndpointWithSyncType() {
        XCTAssertEqual(describe([9, 5, 0x01, 0x05, 0x26, 0x01, 1, 0, 0]),
                       ["ENDPOINT 0x01 OUT isochronous/async maxPacket=294 interval=1"])
    }

    func testDescribesDiscreteSampleRatesOnStreamingInterface() {
        let d = describe([9, 4, 0, 1, 1, 0xFF, 2, 0, 0,
                          14, 0x24, 2, 1, 2, 2, 24, 2, 0x44, 0xAC, 0, 0x80, 0xBB, 0])
        XCTAssertEqual(d.last, "UAC1 FORMAT_TYPE type=1 channels=2 bytesPerSample=2 bits=24 rates=44100,48000")
    }

    func testDescribesContinuousSampleRateRange() {
        let d = describe([9, 4, 0, 1, 1, 0xFF, 2, 0, 0,
                          14, 0x24, 2, 1, 1, 2, 16, 0, 0x40, 0x1F, 0, 0x80, 0xBB, 0])
        XCTAssertEqual(d.last, "UAC1 FORMAT_TYPE type=1 channels=1 bytesPerSample=2 bits=16 rates=8000-48000")
    }

    func testTruncatedRateListIsReportedAsUnknownNotCrash() {
        let d = describe([9, 4, 0, 1, 1, 0xFF, 2, 0, 0,
                          9, 0x24, 2, 1, 2, 2, 16, 4, 0x44])
        XCTAssertEqual(d.last, "class-specific interface descriptor, subtype 0x02")
    }

    func testDescribesAudioEndpointControls() {
        let d = describe([9, 5, 0x01, 0x05, 0x26, 0x01, 1, 0, 0, 7, 0x25, 1, 0x01, 0, 0, 0])
        XCTAssertEqual(d.last, "UAC1 ENDPOINT rateControl=true pitchControl=false")
    }

    func testDoesNotDecodeAudioFormatOnNonStreamingInterface() {
        let d = describe([9, 4, 2, 0, 2, 0xFF, 0xFF, 0, 0, 8, 0x24, 2, 1, 2, 2, 24, 0])
        XCTAssertEqual(d.last, "class-specific interface descriptor, subtype 0x02")
    }

    func testUnknownTypeIsNamedByNumber() {
        XCTAssertEqual(describe([3, 0x99, 1]), ["unknown descriptor type 0x99"])
    }
}
