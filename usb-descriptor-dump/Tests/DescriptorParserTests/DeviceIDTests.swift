import XCTest
@testable import DescriptorParser

final class DeviceIDTests: XCTestCase {
    func testParsesHexPair() {
        XCTAssertEqual(DeviceID("0582:000c"), DeviceID(vendor: 0x0582, product: 0x000C))
    }

    func testRejectsAnyNonHexOrExtraField() {
        XCTAssertNil(DeviceID("0582"))
        XCTAssertNil(DeviceID("0582:000c:zz"))
        XCTAssertNil(DeviceID("0582:xyz"))
    }
}
