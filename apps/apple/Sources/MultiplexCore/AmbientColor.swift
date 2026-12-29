import Foundation

/// The color artwork tints a page with.
public struct AmbientColor: Sendable, Equatable {
    public let red: Double
    public let green: Double
    public let blue: Double

    /// What a grey pixel counts for beside a colorful one.
    private static let leastWeight = 0.02

    public init(red: Double, green: Double, blue: Double) {
        self.red = red
        self.green = green
        self.blue = blue
    }

    /// The mean of `rgba` pixels, each counting for as much as it is colorful. A plain mean of any
    /// film still is grey; this is the color someone would name it by. Artwork with no color at all
    /// stays grey.
    public init?(rgba: [UInt8]) {
        var red = 0.0, green = 0.0, blue = 0.0, total = 0.0
        for start in stride(from: 0, to: rgba.count - rgba.count % 4, by: 4) {
            let (r, g, b) = (Double(rgba[start]) / 255, Double(rgba[start + 1]) / 255, Double(rgba[start + 2]) / 255)
            let weight = max(r, g, b) - min(r, g, b) + Self.leastWeight
            red += r * weight
            green += g * weight
            blue += b * weight
            total += weight
        }
        guard total > 0 else { return nil }
        self.init(red: red / total, green: green / total, blue: blue / total)
    }
}
