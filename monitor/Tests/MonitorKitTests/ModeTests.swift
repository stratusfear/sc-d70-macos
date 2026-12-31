@testable import MonitorKit
import XCTest

final class ModeTests: XCTestCase {
    func testCarriesTheOldSwitchOver() {
        XCTAssertEqual(Mode.stored(mode: nil, on: true), .on)
        XCTAssertEqual(Mode.stored(mode: nil, on: false), .off)
        XCTAssertEqual(Mode.stored(mode: "automatic", on: false), .automatic)
        XCTAssertEqual(Mode.stored(mode: "off", on: true), .off)
        XCTAssertEqual(Mode.stored(mode: "nonsense", on: true), .on)
    }
}

final class UseTests: XCTestCase {
    func testNothingYetIsNotUse() {
        XCTAssertFalse(Use().isCurrent(at: 0))
    }

    func testLastsFiveMinutesAfterASignal() {
        var use = Use()
        use.signal(at: 1000)
        XCTAssertTrue(use.isCurrent(at: 1000))
        XCTAssertTrue(use.isCurrent(at: 1299))
        XCTAssertFalse(use.isCurrent(at: 1301))
        use.signal(at: 1400)
        XCTAssertTrue(use.isCurrent(at: 1699))
    }

    func testSoundKeepsItGoing() {
        var use = Use()
        use.signal(at: 0)
        use.input(peak: 0.001, at: 200)
        XCTAssertTrue(use.isCurrent(at: 499))
        XCTAssertFalse(use.isCurrent(at: 501))
    }

    func testNoiseDoesNot() {
        var use = Use()
        use.signal(at: 0)
        use.input(peak: 0.00005, at: 200)
        XCTAssertFalse(use.isCurrent(at: 301))
    }

    func testSoundAloneDoesNotStartIt() {
        var use = Use()
        use.input(peak: 0.5, at: 0)
        XCTAssertFalse(use.isCurrent(at: 1))
        use.signal(at: 10)
        use.input(peak: 0.5, at: 400)
        XCTAssertFalse(use.isCurrent(at: 401))
    }

    func testForget() {
        var use = Use()
        use.signal(at: 0)
        use.forget()
        XCTAssertFalse(use.isCurrent(at: 1))
    }
}

final class ControlTests: XCTestCase {
    private func automatic(limit: Double = 300) -> Control {
        var c = Control(limit: limit)
        c.choose(.automatic, playing: false, at: 0)
        return c
    }

    func testStartsOffAndWaitsInAutomatic() {
        XCTAssertEqual(Control(limit: 300).mode, .off)
        XCTAssertFalse(automatic().inUse(at: 0))
    }

    func testASignalStartsAutomatic() {
        var c = automatic(limit: 20)
        XCTAssertTrue(c.signal(at: 5))
        XCTAssertTrue(c.inUse(at: 24))
        XCTAssertFalse(c.inUse(at: 26))
    }

    func testASignalAfterOffIsIgnored() {
        var c = automatic()
        XCTAssertTrue(c.signal(at: 1))
        c.choose(.off, playing: true, at: 2)
        XCTAssertFalse(c.signal(at: 3))
        c.choose(.automatic, playing: false, at: 4)
        XCTAssertFalse(c.inUse(at: 4))
    }

    func testLeavingOnKeepsPlayingForAWhile() {
        var c = Control(limit: 300)
        c.choose(.on, playing: false, at: 0)
        c.choose(.automatic, playing: true, at: 1000)
        XCTAssertTrue(c.inUse(at: 1299))
        XCTAssertFalse(c.inUse(at: 1301))
    }

    func testLeavingOnWhileNothingPlaysWaits() {
        var c = Control(limit: 300)
        c.choose(.on, playing: false, at: 0)
        c.choose(.automatic, playing: false, at: 1000)
        XCTAssertFalse(c.inUse(at: 1000))
    }

    func testChoosingAutomaticAgainChangesNothing() {
        var c = automatic()
        XCTAssertTrue(c.signal(at: 0))
        c.choose(.automatic, playing: true, at: 200)
        XCTAssertFalse(c.inUse(at: 301))
    }

    func testSoundCountsOnlyInAutomatic() {
        var c = automatic()
        XCTAssertTrue(c.signal(at: 0))
        c.input(peak: 0.1, at: 100)
        XCTAssertTrue(c.inUse(at: 399))
    }

    func testReopensAtMostOnceAMinute() {
        XCTAssertTrue(Reopening.isAllowed(last: nil, now: 1000))
        XCTAssertFalse(Reopening.isAllowed(last: 1000, now: 1059))
        XCTAssertTrue(Reopening.isAllowed(last: 1000, now: 1061))
        XCTAssertTrue(Reopening.isAllowed(last: 5000, now: 1000))  // The Mac's clock was set back.
    }

    /// Reopening takes the sound away for a moment.
    func testReopensOnlyWithoutSound() {
        var c = Control(limit: 300)
        XCTAssertTrue(c.mayReopen(playing: false, at: 0))
        c.choose(.automatic, playing: false, at: 0)
        XCTAssertTrue(c.mayReopen(playing: false, at: 1))
        _ = c.signal(at: 2)
        XCTAssertFalse(c.mayReopen(playing: true, at: 3))
        XCTAssertFalse(c.mayReopen(playing: false, at: 3))
        c.choose(.on, playing: true, at: 10)
        c.input(peak: 0.1, at: 20)
        XCTAssertFalse(c.mayReopen(playing: true, at: 29))
        c.input(peak: 0, at: 30)
        XCTAssertTrue(c.mayReopen(playing: true, at: 31))
    }
}
