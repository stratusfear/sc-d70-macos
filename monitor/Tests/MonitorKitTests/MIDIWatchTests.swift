@testable import MonitorKit
import XCTest

/// Uses this Mac's MIDI server, but sends nothing.
final class MIDIWatchTests: XCTestCase {
    /// Apple warns that an app which gives up its last MIDI client may never get another.
    func testKeepsItsClientWhenStopped() {
        let watch = MIDIWatch(target: .main, onSignal: {}, onPlugIn: { _ in })
        XCTAssertNil(watch.currentClient)
        watch.start()
        let first = watch.currentClient
        XCTAssertNotNil(first)
        watch.stop()
        XCTAssertEqual(watch.currentClient, first)
        watch.start()
        XCTAssertEqual(watch.currentClient, first)
        watch.stop()
    }

    /// macOS gives a program no second connection once its MIDI server has gone.
    func testTellsALostConnectionFromAMissingPlugIn() {
        var owner: Result<String?, MIDIAccess.Unreachable> = .success("io.github.stratusfear.sc-d70-midi")
        var connects = true
        let access = MIDIAccess(notification: "io.github.stratusfear.sc-d70.test", connect: { connects ? 1 : nil }, disconnect: { _ in },
                                owner: { owner })
        XCTAssertEqual(look(access), [.there])
        owner = .success(nil)
        XCTAssertEqual(look(access), [.missing])
        owner = .success("io.github.stratusfear.sc-d70-midi")
        XCTAssertEqual(look(access) { connects = false; owner = .failure(.init()) }, [.there, .lost])
    }

    /// Reopening the app would not help here.
    func testNeverConnectedIsNotLost() {
        let access = MIDIAccess(notification: "io.github.stratusfear.sc-d70.test", connect: { nil }, disconnect: { _ in },
                                owner: { .failure(.init()) })
        XCTAssertEqual(look(access), [.missing])
    }

    func testPassesMIDIInOnOnlyWhileWanted() {
        let calls = Calls()
        let watch = MIDIWatch(target: .main, access: calls.access, onSignal: {}, onPlugIn: { _ in })
        watch.look()
        watch.set(passing: true)
        watch.look()
        watch.look()
        _ = watch.currentClient
        XCTAssertEqual(calls.made, ["pass"])
        watch.set(passing: false, silence: true)
        watch.look()
        _ = watch.currentClient
        XCTAssertEqual(calls.made, ["pass", "end, silence"])
    }

    /// The plug-in may be installed, removed or replaced while the app runs.
    func testPassesAgainOnceThePlugInIsBack() {
        let calls = Calls()
        calls.owner = .success(nil)
        let watch = MIDIWatch(target: .main, access: calls.access, onSignal: {}, onPlugIn: { _ in })
        watch.set(passing: true)
        watch.look()
        _ = watch.currentClient
        XCTAssertEqual(calls.made, [])
        for owner in ["io.github.stratusfear.sc-d70-midi", nil, "io.github.stratusfear.sc-d70-midi"] {
            calls.owner = .success(owner)
            watch.look()
            _ = watch.currentClient
        }
        XCTAssertEqual(calls.made, ["pass", "end", "pass"])
    }

    /// Reopening the app will bring it back, so there is nothing to report.
    func testSaysNothingAboutPassingWhenMIDIIsLost() {
        let calls = Calls(), target = DispatchQueue(label: "test")
        var reports: [Bool] = []
        let watch = MIDIWatch(target: target, access: calls.access, onSignal: {}, onPlugIn: { _ in },
                              onPassing: { reports.append($0) })
        watch.set(passing: true)
        _ = watch.currentClient
        calls.owner = .failure(.init())
        watch.look()
        _ = watch.currentClient
        XCTAssertEqual(target.sync { reports }, [true])
    }

    /// What one look finds, and with `change` a second look after it.
    private func look(_ access: MIDIAccess, change: (() -> Void)? = nil) -> [PlugIn] {
        var found: [PlugIn] = []
        let target = DispatchQueue(label: "test")
        let watch = MIDIWatch(target: target, access: access, onSignal: {}, onPlugIn: { found.append($0) })
        watch.look()
        _ = watch.currentClient  // Waits for the look.
        if let change {
            change()
            watch.look()
            _ = watch.currentClient
        }
        return target.sync { found }
    }
}

/// Stands in for macOS and notes what it was asked for.
final class Calls {
    var made: [String] = []
    var owner: Result<String?, MIDIAccess.Unreachable> = .success("io.github.stratusfear.sc-d70-midi")

    var access: MIDIAccess {
        MIDIAccess(notification: "io.github.stratusfear.sc-d70.test", connect: { 1 }, disconnect: { _ in }, owner: { self.owner },
                   pass: { _ in
                       self.made.append("pass")
                       return { silence in self.made.append(silence ? "end, silence" : "end") }
                   })
    }
}
