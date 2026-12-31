import CoreMIDI
import Foundation
import notify

/// What a look for the plug-in found.
/// `lost`: it cannot be told any more, because this program has lost its connection to MIDI.
enum PlugIn { case there, missing, lost }

/// The calls to macOS, which tests replace.
struct MIDIAccess {
    var notification = "io.github.stratusfear.sc-d70.midi-activity"
    /// A new client, or nil.
    var connect: () -> MIDIClientRef? = {
        var new = MIDIClientRef()
        return MIDIClientCreateWithBlock("SC-D70 Monitor" as CFString, &new, nil) == noErr ? new : nil
    }
    var disconnect: (MIDIClientRef) -> Void = { MIDIClientDispose($0) }
    /// The driver that made the port "SC-D70 Synth A", or nil if there is no such port. Fails without the MIDI server.
    var owner: () -> Result<String?, Unreachable> = {
        var object = MIDIObjectRef(), type = MIDIObjectType.other
        switch MIDIObjectFindByUniqueID(MIDIUniqueID(0x5CD7_0A01), &object, &type) {
        case noErr: break
        case kMIDIObjectNotFound: return .success(nil)
        default: return .failure(Unreachable())
        }
        var name: Unmanaged<CFString>?
        guard MIDIObjectGetStringProperty(object, kMIDIPropertyDriverOwner, &name) == noErr else { return .success(nil) }
        return .success(name?.takeRetainedValue() as String?)
    }
    /// Sends what arrives at the port "SC-D70 MIDI In" to "SC-D70 Synth B". Returns what ends it, or nil if it
    /// fails. With `true`, ending also releases held notes.
    var pass: (MIDIClientRef) -> ((Bool) -> Void)? = { client in
        Passing(client: client, from: 0x5CD7_0B03, to: 0x5CD7_0A02).map { passing in { passing.end(silence: $0) } }
    }

    struct Unreachable: Error {}
}

/// Hears from the SC-D70's MIDI plug-in that MIDI goes to or comes from the unit, and tells whether the
/// plug-in is there. macOS runs the plug-in only while some app uses MIDI, so once started this is one, until
/// the program ends. If wanted, it also passes MIDI In on to Synth B.
final class MIDIWatch {
    private static let plugIn = "io.github.stratusfear.sc-d70-midi"

    /// CoreMIDI calls can wait for the MIDI server, so they get a queue where nobody waits for them.
    private let queue = DispatchQueue(label: "io.github.stratusfear.sc-d70-monitor.midi")
    private let target: DispatchQueue
    private let onSignal: () -> Void
    private let onPlugIn: (PlugIn) -> Void
    private let onPassing: (Bool) -> Void
    private let access: MIDIAccess
    private var client: MIDIClientRef?
    private var token: Int32?
    private var wantsPassing = false
    private var end: ((Bool) -> Void)?

    /// For tests.
    var currentClient: MIDIClientRef? { queue.sync { client } }

    /// Calls both closures on `target`: `onSignal` at most about once a second, `onPlugIn` after every look,
    /// and `onPassing` after every look while passing is wanted, and when it ends.
    init(target: DispatchQueue, access: MIDIAccess = MIDIAccess(), onSignal: @escaping () -> Void,
         onPlugIn: @escaping (PlugIn) -> Void, onPassing: @escaping (Bool) -> Void = { _ in }) {
        self.target = target
        self.access = access
        self.onSignal = onSignal
        self.onPlugIn = onPlugIn
        self.onPassing = onPassing
    }

    func start() {
        queue.async { [self] in
            guard token == nil else { return }
            var new: Int32 = 0
            let status = notify_register_dispatch(access.notification, &new, target) { [weak self] _ in self?.onSignal() }
            if status == NOTIFY_STATUS_OK { token = new }
            if client == nil { connect() }
        }
    }

    /// Keeps the client. Apple's header says that an app without any may not be able to make a new one.
    func stop() {
        queue.async { [self] in
            if let token { notify_cancel(token) }
            token = nil
        }
    }

    /// Whether MIDI In goes on to Synth B. With `silence`, notes that are still held end with it.
    func set(passing: Bool, silence: Bool = false) {
        queue.async { [self] in
            wantsPassing = passing
            if !passing { endPassing(silence: silence) }
        }
        if passing { look() }
    }

    /// Calls `done` once everything asked for so far is finished.
    func finish(_ done: @escaping () -> Void) { queue.async(execute: done) }

    private func endPassing(silence: Bool) {
        guard let end else { return }
        end(silence)
        self.end = nil
        target.async { self.onPassing(false) }
    }

    /// Tries for a new connection if the MIDI server has gone. macOS 27.3 refuses one to a program that has had
    /// one, however it asks, and accepts it from a new program: that is `lost`.
    func look() {
        queue.async { [self] in
            if client == nil { connect() }
            var found = access.owner()
            if case .failure = found {
                let old = client
                connect()
                if let old, old != client { access.disconnect(old) }
                found = access.owner()
            }
            let result: PlugIn
            switch found {
            case .success(let owner): result = owner == Self.plugIn ? .there : .missing
            case .failure: result = client == nil ? .missing : .lost
            }
            target.async { self.onPlugIn(result) }
            keepPassing(result)
        }
    }

    private func keepPassing(_ plugIn: PlugIn) {
        guard wantsPassing else { return }
        switch plugIn {
        case .there: if let client, end == nil { end = access.pass(client) }
        case .missing:
            end?(false)
            end = nil
        case .lost:
            // It went with the server, and comes back when the app reopens itself.
            end = nil
            return
        }
        let works = end != nil
        target.async { self.onPassing(works) }
    }

    private func connect() {
        if let new = access.connect() { client = new }
    }
}
