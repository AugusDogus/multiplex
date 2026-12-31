#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// A channel's logo, whole and as large as it fits, in a box of the same size for every channel.
struct ChannelLogo: View {
    let channel: LiveChannel
    let width: CGFloat
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    static let aspect = MultiplexTile.Shape.channel.aspect

    var body: some View {
        Picture(url: app.artwork(channel.thumb, width: width * displayScale, aspect: Self.aspect), drawing: { logo in
            Image(uiImage: logo)
                .resizable()
                .scaledToFit()
                .padding(theme.gap / 4)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(ground(for: logo))
        }, placeholder: {
            Image(systemName: MediaKind.liveTV.systemImage)
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textTertiary.color)
                .frame(maxWidth: .infinity, maxHeight: .infinity)
                .background(theme.palette.surface3.color)
        })
        .frame(width: width, height: width / CGFloat(Self.aspect.ratio))
        .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
        .accessibilityHidden(true)
    }

    private func ground(for logo: UIImage) -> Color {
        switch LogoGround(rgba: logo.sample) {
        case .light?: MultiplexTokens.light.surface3.color
        case .dark?: MultiplexTokens.dark.surface3.color
        case nil: theme.palette.surface3.color
        }
    }
}

extension UIImage {
    /// The pixels of a copy a few pixels wide, enough to tell its colors.
    var sample: [UInt8] {
        let (width, height) = (32, 18)
        var pixels = [UInt8](repeating: 0, count: width * height * 4)
        let isDrawn = pixels.withUnsafeMutableBytes { bytes in
            guard let cgImage, let context = CGContext(
                data: bytes.baseAddress, width: width, height: height, bitsPerComponent: 8, bytesPerRow: width * 4,
                space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
            ) else { return false }
            context.interpolationQuality = .medium
            context.draw(cgImage, in: CGRect(x: 0, y: 0, width: width, height: height))
            return true
        }
        return isDrawn ? pixels : []
    }
}
#endif
