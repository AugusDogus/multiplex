#if os(iOS) || os(tvOS)
import SwiftUI

/// The Multiplex logo in the current foreground style (monochrome), `size` points square.
public struct MultiplexLogo: View {
    let size: CGFloat

    public init(size: CGFloat) {
        self.size = size
    }

    public var body: some View {
        drawing
            .frame(width: size, height: size)
            .accessibilityElement()
            .accessibilityLabel("Multiplex")
            .accessibilityAddTraits(.isImage)
    }

    @ViewBuilder private var drawing: some View {
        if let width = MultiplexMark.strokeWidth {
            MultiplexMark().stroke(style: StrokeStyle(lineWidth: width * size / MultiplexMark.side, lineCap: .round, lineJoin: .round))
        } else {
            MultiplexMark().fill()
        }
    }
}
#endif
