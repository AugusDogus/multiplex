import Foundation

/// How well words read over a picture, by the rule of the Web Content Accessibility Guidelines (WCAG 2).
public enum Contrast {
    /// What small text needs.
    public static let least = 4.5

    /// How much of `ground` has to lie over a plain white picture for white words of `opacity` to keep `least`.
    /// Any other picture is darker, and reads better.
    /// - Parameter ground: The grey of the page, from 0 to 1.
    public static func dimming(ground: Double, wordOpacity opacity: Double) -> Double {
        stride(from: 0, through: 1, by: 0.01).first { ratio(ground: ground, dimming: $0, wordOpacity: opacity) >= least } ?? 1
    }

    static func ratio(ground: Double, dimming: Double, wordOpacity opacity: Double) -> Double {
        let behind = 1 - dimming + ground * dimming
        let words = opacity + behind * (1 - opacity)
        return (luminance(words) + 0.05) / (luminance(behind) + 0.05)
    }

    private static func luminance(_ grey: Double) -> Double {
        grey <= 0.04045 ? grey / 12.92 : pow((grey + 0.055) / 1.055, 2.4)
    }
}
