#if os(iOS) || os(tvOS)
import SwiftUI

// Drawn by apps/android/icons/make.ts. Do not edit.

/// The Multiplex mark, fitted and centered in `rect`.
public struct MultiplexMark: Shape {
    /// The side of the square the mark is drawn in; the stroke is measured in the same units.
    static let side: CGFloat = 24
    /// `nil` for a mark that is filled rather than stroked.
    static let strokeWidth: CGFloat? = 2

    public init() {}

    public func path(in rect: CGRect) -> Path {
        let unit = min(rect.width, rect.height) / Self.side
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint {
            CGPoint(x: rect.midX + (x - 12) * unit, y: rect.midY + (y - 12) * unit)
        }
        var path = Path()
        path.move(to: p(15, 6))
        path.addLine(to: p(15, 18))
        path.addCurve(to: p(18, 21), control1: p(15, 19.657), control2: p(16.343, 21))
        path.addCurve(to: p(21, 18), control1: p(19.657, 21), control2: p(21, 19.657))
        path.addCurve(to: p(18, 15), control1: p(21, 16.343), control2: p(19.657, 15))
        path.addLine(to: p(6, 15))
        path.addCurve(to: p(3, 18), control1: p(4.343, 15), control2: p(3, 16.343))
        path.addCurve(to: p(6, 21), control1: p(3, 19.657), control2: p(4.343, 21))
        path.addCurve(to: p(9, 18), control1: p(7.657, 21), control2: p(9, 19.657))
        path.addLine(to: p(9, 6))
        path.addCurve(to: p(6, 3), control1: p(9, 4.343), control2: p(7.657, 3))
        path.addCurve(to: p(3, 6), control1: p(4.343, 3), control2: p(3, 4.343))
        path.addCurve(to: p(6, 9), control1: p(3, 7.657), control2: p(4.343, 9))
        path.addLine(to: p(18, 9))
        path.addCurve(to: p(21, 6), control1: p(19.657, 9), control2: p(21, 7.657))
        path.addCurve(to: p(18, 3), control1: p(21, 4.343), control2: p(19.657, 3))
        path.addCurve(to: p(15, 6), control1: p(16.343, 3), control2: p(15, 4.343))
        return path
    }
}
#endif
