@testable import MonitorKit
import CoreAudio
import notify
import XCTest

final class EngineTests: XCTestCase {
    /// macOS announces a device's change while it holds that device, and waits until the announcement is
    /// taken. If the engine is just then waiting for the same device, neither would ever continue.
    func testTakesAnnouncementsWhileBusy() {
        let engine = Engine()
        let release = occupy(engine)
        let taken = expectation(description: "announcement taken")
        DispatchQueue.global().async {
            var what = Hardware.address(kAudioDevicePropertyDeviceIsAlive)
            engine.notices.sync { engine.listener(1, &what) }
            taken.fulfill()
        }
        wait(for: [taken], timeout: 2)
        release.signal()
    }

    func testQuitsEvenIfTheEngineIsStuck() {
        let engine = Engine()
        let release = occupy(engine)
        let quit = expectation(description: "quit")
        DispatchQueue.global().async {
            engine.shutDown()
            quit.fulfill()
        }
        wait(for: [quit], timeout: 4)
        release.signal()
    }

    /// The app reopens itself then, which must not cut the sound.
    func testReportsLostMIDIOnlyWhenIdle() {
        let engine = Engine(outputUID: "none", idleLimit: 4)
        var gone = false
        engine.midiAccess = MIDIAccess(notification: "io.github.stratusfear.sc-d70.test", connect: { gone ? nil : 1 }, disconnect: { _ in },
                                       owner: { gone ? .failure(.init()) : .success("io.github.stratusfear.sc-d70-midi") })
        let signalled = expectation(description: "signal"), lost = expectation(description: "lost")
        lost.assertForOverFulfill = false
        var signalTime = Date.distantFuture, lostTime = Date.distantPast
        engine.onSignal = { _ in
            gone = true
            signalTime = Date()
            signalled.fulfill()
        }
        engine.onMIDILost = {
            lostTime = Date()
            lost.fulfill()
        }
        engine.set(mode: .automatic)
        Thread.sleep(forTimeInterval: 0.5)
        notify_post("io.github.stratusfear.sc-d70.test")
        wait(for: [signalled], timeout: 2)
        wait(for: [lost], timeout: 10)
        XCTAssertGreaterThan(lostTime.timeIntervalSince(signalTime), 4)
        engine.shutDown()
    }

    /// Whoever listens on the unit's own headphones needs no sound from the Mac.
    func testPassesMIDIInOnWhenOffAndEndsItBeforeQuitting() {
        let calls = Calls(), engine = Engine(outputUID: "none")
        engine.midiAccess = calls.access
        let passes = expectation(description: "passes")
        engine.onPassing = { if $0 { passes.fulfill() } }
        engine.set(passing: true)
        wait(for: [passes], timeout: 2)
        engine.shutDown()
        XCTAssertEqual(calls.made, ["pass", "end, silence"])
    }

    /// Sending anything to the unit would start Automatic.
    func testStaysSilentWhenPassingEndsWhileIdle() {
        let calls = Calls(), engine = Engine(outputUID: "none")
        engine.midiAccess = calls.access
        engine.set(mode: .automatic)
        engine.set(passing: true)
        let ended = expectation(description: "ended")
        engine.onPassing = { if !$0 { ended.fulfill() } }
        engine.queue.asyncAfter(deadline: .now() + 0.5) { engine.set(passing: false) }
        wait(for: [ended], timeout: 3)
        XCTAssertEqual(calls.made, ["pass", "end"])
        engine.shutDown()
    }

    private func occupy(_ engine: Engine) -> DispatchSemaphore {
        let busy = DispatchSemaphore(value: 0), release = DispatchSemaphore(value: 0)
        engine.queue.async {
            busy.signal()
            release.wait()
        }
        busy.wait()
        return release
    }
}
