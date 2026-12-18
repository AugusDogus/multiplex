#if os(iOS) || os(tvOS)
import SwiftUI

/// The Multiplex looped-square `⌘` mark, the exact SVG path
/// `M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3`
/// in a 24x24 coordinate space, fitted and centred in `rect`. Each `a3 3 0 1 0` segment is a
/// 270° arc drawn with decreasing angle (`clockwise: true` in SwiftUI's y-down space).
public struct MultiplexLogoShape: Shape {
    public init() {}

    public func path(in rect: CGRect) -> Path {
        let unit = min(rect.width, rect.height) / 24
        let origin = CGPoint(x: rect.midX - 12 * unit, y: rect.midY - 12 * unit)
        func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint {
            CGPoint(x: origin.x + x * unit, y: origin.y + y * unit)
        }
        func loop(_ path: inout Path, center: CGPoint, from start: Double, to end: Double) {
            path.addArc(
                center: center,
                radius: 3 * unit,
                startAngle: .degrees(start),
                endAngle: .degrees(end),
                clockwise: true
            )
        }

        var path = Path()
        path.move(to: p(15, 6))
        path.addLine(to: p(15, 18))
        loop(&path, center: p(18, 18), from: 180, to: -90)
        path.addLine(to: p(6, 15))
        loop(&path, center: p(6, 18), from: -90, to: -360)
        path.addLine(to: p(9, 6))
        loop(&path, center: p(6, 6), from: 0, to: -270)
        path.addLine(to: p(18, 9))
        loop(&path, center: p(18, 6), from: 90, to: -180)
        return path
    }
}

/// The Multiplex `⌘` logo stroked in the current foreground style (monochrome), `size` points
/// square, with the source SVG's 2/24 round-capped stroke.
public struct MultiplexLogo: View {
    let size: CGFloat

    public init(size: CGFloat) {
        self.size = size
    }

    public var body: some View {
        MultiplexLogoShape()
            .stroke(style: StrokeStyle(lineWidth: size / 12, lineCap: .round, lineJoin: .round))
            .frame(width: size, height: size)
            .accessibilityElement()
            .accessibilityLabel("Multiplex")
            .accessibilityAddTraits(.isImage)
    }
}
#endif
