/// The three choices in the panel.
public enum Mode: String {
    case off, automatic, on

    /// `on` is the switch of earlier versions, used until a mode has been chosen.
    public static func stored(mode: String?, on: Bool) -> Mode {
        mode.flatMap(Mode.init) ?? (on ? .on : .off)
    }
}

/// Whether the SC-D70 is being used, as far as Automatic can tell. MIDI starts it, and MIDI or sound keep it
/// going. Times are in seconds.
struct Use {
    /// -80 dBFS. The unit sends exact silence, or noise near -95 dBFS.
    static let soundLevel: Float = 0.0001

    let limit: Double
    private var last: Double?

    init(limit: Double = 300) { self.limit = limit }

    mutating func signal(at now: Double) { last = now }

    /// The loudest sample that came from the unit since the last call.
    mutating func input(peak: Float, at now: Double) {
        if peak > Self.soundLevel, isCurrent(at: now) { last = now }
    }

    mutating func forget() { last = nil }

    func isCurrent(at now: Double) -> Bool { last.map { now - $0 <= limit } ?? false }
}

/// The chosen mode, and for Automatic whether the SC-D70 is in use.
struct Control {
    private(set) var mode = Mode.off
    private var use: Use
    private var lastSound: Double?

    init(limit: Double) { use = Use(limit: limit) }

    /// Going from On to Automatic lets what is playing run on until it has been idle.
    mutating func choose(_ new: Mode, playing: Bool, at now: Double) {
        guard new != mode else { return }
        mode = new
        use.forget()
        if mode == .automatic, playing { use.signal(at: now) }
    }

    /// MIDI arrived. False if that does not matter now: a signal may still be on its way after Off.
    mutating func signal(at now: Double) -> Bool {
        guard mode == .automatic else { return false }
        use.signal(at: now)
        return true
    }

    mutating func input(peak: Float, at now: Double) {
        use.input(peak: peak, at: now)
        if peak > Use.soundLevel { lastSound = now }
    }

    /// Whether the app may reopen itself, which takes the sound away for a moment.
    func mayReopen(playing: Bool, at now: Double) -> Bool {
        if mode == .on { return !playing || lastSound.map { now - $0 > 10 } ?? true }
        return !playing && !inUse(at: now)
    }

    func inUse(at now: Double) -> Bool { use.isCurrent(at: now) }
}

/// The app reopens itself to get MIDI back. A MIDI server that keeps failing must not keep it reopening.
public enum Reopening {
    /// Times are in seconds, from the Mac's clock.
    public static func isAllowed(last: Double?, now: Double) -> Bool {
        last.map { now < $0 || now - $0 > 60 } ?? true
    }
}
