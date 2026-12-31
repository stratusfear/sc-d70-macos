@testable import MonitorKit
import XCTest

final class DecisionTests: XCTestCase {
    private let unit = Device(id: 1, uid: Device.unitUID, name: "SC-D70", rate: 48000)
    private let speakers = Device(id: 2, uid: "speakers", name: "Speakers", rate: 48000)

    private func decide(_ mode: Mode = .on, inUse: Bool = false, hasPlugIn: Bool = false, allowed: Bool = true,
                        powered: Bool = true, unit: Device?? = nil, output: Device?? = nil) -> Decision {
        Decision.make(mode: mode, inUse: inUse, hasPlugIn: hasPlugIn, allowed: allowed, unitPowered: powered,
                      unit: unit ?? self.unit, output: output ?? speakers)
    }

    func testPlaysWhenEverythingIsThere() {
        XCTAssertEqual(decide(), .play(from: unit, to: speakers))
    }

    func testSaysWhatIsMissing() {
        XCTAssertEqual(decide(.off), .wait(.off))
        XCTAssertEqual(decide(allowed: false), .wait(.noPermission))
        XCTAssertEqual(decide(unit: .some(nil)), .wait(.noDriver))
        XCTAssertEqual(decide(powered: false), .wait(.unitOff))
        XCTAssertEqual(decide(output: .some(nil)), .wait(.noOutput))
    }

    func testOffWinsOverEverything() {
        XCTAssertEqual(decide(.off, allowed: false, powered: false, unit: .some(nil), output: .some(nil)),
                       .wait(.off))
    }

    func testOffWinsOverUse() {
        XCTAssertEqual(decide(.off, inUse: true, hasPlugIn: true), .wait(.off))
    }

    func testAutomaticPlaysOnlyWhileInUse() {
        XCTAssertEqual(decide(.automatic, inUse: true, hasPlugIn: true), .play(from: unit, to: speakers))
        XCTAssertEqual(decide(.automatic, hasPlugIn: true), .wait(.midi))
    }

    func testAutomaticSaysWhatIsMissingEvenWhileWaiting() {
        for inUse in [false, true] {
            func decide(allowed: Bool = true, powered: Bool = true, unit: Device?? = nil, output: Device?? = nil) -> Decision {
                self.decide(.automatic, inUse: inUse, hasPlugIn: true, allowed: allowed, powered: powered, unit: unit,
                            output: output)
            }
            XCTAssertEqual(decide(allowed: false), .wait(.noPermission))
            XCTAssertEqual(decide(unit: .some(nil)), .wait(.noDriver))
            XCTAssertEqual(decide(powered: false), .wait(.unitOff))
            XCTAssertEqual(decide(output: .some(nil)), .wait(.noOutput))
            XCTAssertEqual(decide(output: self.unit), .wait(.wouldFeedBack("SC-D70")))
        }
    }

    func testAutomaticNeedsThePlugIn() {
        XCTAssertEqual(decide(.automatic), .wait(.noPlugIn))
        XCTAssertEqual(decide(.automatic, powered: false), .wait(.noPlugIn))
    }

    /// The MIDI server may restart in the middle of a song.
    func testLosingThePlugInDoesNotStopTheMusic() {
        XCTAssertEqual(decide(.automatic, inUse: true), .play(from: unit, to: speakers))
    }

    func testNeverPlaysIntoTheUnitItself() {
        XCTAssertEqual(decide(output: unit), .wait(.wouldFeedBack("SC-D70")))
        var combined = Device(id: 3, uid: "both", name: "Speakers and SC-D70", rate: 48000)
        combined.members = ["speakers", Device.unitUID]
        XCTAssertEqual(decide(output: combined), .wait(.wouldFeedBack("Speakers and SC-D70")))
        combined.members = ["speakers"]
        XCTAssertEqual(decide(output: combined), .play(from: unit, to: combined))
    }

    func testARateChangeIsAnotherPairing() {
        var slower = speakers
        slower.rate = 44100
        XCTAssertNotEqual(decide(), decide(output: slower))
    }

    /// Worked out by hand: 2304 + 256 in and 74 + 2 * 256 out at 48 kHz, plus 7 ms.
    func testDelayCoversBothDevices() {
        var from = unit, to = speakers
        from.inputSafety = 2304; from.bufferFrames = 256
        to.outputSafety = 74; to.bufferFrames = 256
        XCTAssertEqual(pairDelay(from: from, to: to), 0.0530 + 0.0125 + 0.007, accuracy: 0.0005)
    }
}

final class VolumeTests: XCTestCase {
    func testStartsUnmodified() {
        XCTAssertEqual(Volume().gain, 1)
        XCTAssertEqual(Volume().label, "0 dB")
    }

    func testEnds() {
        XCTAssertEqual(Volume(position: 0).gain, 0)
        XCTAssertEqual(Volume(position: 0).label, "Silent")
        XCTAssertEqual(Volume(position: 1).gain, 3.981, accuracy: 0.001)
        XCTAssertEqual(Volume(position: 1).label, "+12 dB")
        XCTAssertEqual(Volume(position: 7).position, 1)
        XCTAssertEqual(Volume(position: -7).position, 0)
        XCTAssertEqual(Volume(position: .nan).gain, 1)
    }

    func testSnapsToExactlyUnmodifiedNearby() {
        for d in [-0.024, -0.001, 0, 0.001, 0.024] {
            XCTAssertEqual(Volume(position: Volume.unmodified + d).gain, 1)
        }
        XCTAssertLessThan(Volume(position: Volume.unmodified - 0.03).gain, 0.9)
        XCTAssertGreaterThan(Volume(position: Volume.unmodified + 0.03).gain, 1.1)
    }

    func testRisesAllTheWay() {
        let gains = stride(from: 0.0, through: 1, by: 0.01).map { Volume(position: $0).gain }
        XCTAssertEqual(gains, gains.sorted())
    }

    func testLabelsUseAMinusSign() {
        XCTAssertEqual(Volume(position: 0.4).label, "\u{2212}24 dB")
    }
}
