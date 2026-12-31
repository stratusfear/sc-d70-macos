import CoreAudio

/// What the monitor needs to know about a sound device.
public struct Device: Equatable {
    static let unitUID = "io.github.stratusfear.sc-d70"

    var id: AudioObjectID
    var uid: String
    public var name: String
    public var rate: Double
    /// The devices inside a combined one.
    var members: [String] = []
    /// Left and right, counted from 1.
    var stereo: [UInt32] = [1, 2]
    var inputSafety: UInt32 = 0
    var outputSafety: UInt32 = 0
    var bufferFrames: UInt32 = 0
}

/// Why nothing plays.
public enum Waiting: Equatable {
    case off, noPermission, noDriver, noPlugIn, unitOff, noOutput, midi
    case wouldFeedBack(String)
}

enum Decision: Equatable {
    case play(from: Device, to: Device)
    case wait(Waiting)

    /// `inUse` and `hasPlugIn` matter only to Automatic.
    static func make(mode: Mode, inUse: Bool, hasPlugIn: Bool, allowed: Bool, unitPowered: Bool, unit: Device?,
                     output: Device?) -> Decision {
        let idle = mode == .automatic && !inUse
        if mode == .off { return .wait(.off) }
        if !allowed { return .wait(.noPermission) }
        guard let unit else { return .wait(.noDriver) }
        if idle && !hasPlugIn { return .wait(.noPlugIn) }
        if !unitPowered { return .wait(.unitOff) }
        guard let output else { return .wait(.noOutput) }
        if output.uid == unit.uid || output.members.contains(unit.uid) { return .wait(.wouldFeedBack(output.name)) }
        if idle { return .wait(.midi) }
        return .play(from: unit, to: output)
    }
}

/// The shortest safe time from recording a frame to playing it. A recorded frame arrives a buffer and a
/// safety offset late. An output block is asked for the same way ahead, and its last frame is another
/// buffer away. The rest is for the resampler's reach, its fade, and late threads.
func pairDelay(from: Device, to: Device) -> Double {
    Double(from.inputSafety + from.bufferFrames) / from.rate
        + Double(to.outputSafety + 2 * to.bufferFrames) / to.rate + 0.007
}
