/// What a channel's logo needs behind it. Many are drawn in one color on a clear ground, and vanish on their like.
public enum LogoGround: Sendable, Equatable {
    case light, dark

    /// Darker than this, a drawing is lost on a dark ground.
    private static let darkest = 0.25
    /// Lighter than this, on a light one.
    private static let lightest = 0.75
    /// The share of the picture that has to be clear for the ground to matter.
    private static let leastClear = 0.05

    /// - Parameter rgba: Pixels with their color multiplied by their opacity, as they are drawn.
    /// - Returns: `nil` when the logo reads on either.
    public init?(rgba: [UInt8]) {
        var light = 0.0, opaque = 0.0
        let count = rgba.count / 4
        for start in stride(from: 0, to: count * 4, by: 4) {
            light += (0.2126 * Double(rgba[start]) + 0.7152 * Double(rgba[start + 1]) + 0.0722 * Double(rgba[start + 2])) / 255
            opaque += Double(rgba[start + 3]) / 255
        }
        guard opaque > 0, opaque < Double(count) * (1 - Self.leastClear) else { return nil }
        switch light / opaque {
        case ..<Self.darkest: self = .light
        case Self.lightest...: self = .dark
        default: return nil
        }
    }
}
