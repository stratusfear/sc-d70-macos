import Foundation

/// The slider. The bottom is silence, then every hundredth is 0.6 dB, up to +12 dB.
public struct Volume: Equatable {
    /// Where the sound passes at the level the unit sent it.
    public static let unmodified = 0.8
    private static let snap = 0.025
    private static let decibelsPerUnit = 60.0

    /// 0 to 1.
    public let position: Double

    /// Snaps to `unmodified` when close to it.
    public init(position: Double = unmodified) {
        let p = position.isNaN ? Self.unmodified : min(1, max(0, position))
        self.position = abs(p - Self.unmodified) < Self.snap ? Self.unmodified : p
    }

    private var decibels: Double { (position - Self.unmodified) * Self.decibelsPerUnit }

    public var gain: Float {
        if position == 0 { return 0 }
        return position == Self.unmodified ? 1 : Float(pow(10, decibels / 20))
    }

    public var label: String {
        if position == 0 { return "Silent" }
        if position == Self.unmodified { return "0 dB" }
        return String(format: "%@%.0f dB", decibels < 0 ? "\u{2212}" : "+", abs(decibels))
    }
}
