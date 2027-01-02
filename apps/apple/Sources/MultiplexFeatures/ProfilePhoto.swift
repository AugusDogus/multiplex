#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI
import UIKit

/// Plex account photos.
enum ProfilePhoto {
    /// `url` as a round, full-color tab bar icon, or `nil` to keep the person glyph. Tab bars draw
    /// icons at their own size and tint them, so the photo is cropped and marked original up front.
    @MainActor
    static func tabIcon(_ url: URL?) async -> UIImage? {
        guard let url, case let .picture(photo) = await PictureStore.shared.picture(url, pixels: pixels) else { return nil }
        return icon(of: photo)
    }

    /// The same, when the device has the photo and the app is just starting.
    @MainActor
    static func tabIconNow(_ url: URL?) -> UIImage? { url.flatMap { PictureStore.shared.drawn($0, pixels: pixels) }.flatMap(icon) }

    private static var pixels: CGSize { CGSize(width: tabIconSize * 3, height: tabIconSize * 3) }

    @MainActor
    private static func icon(of photo: UIImage) -> UIImage? {
        guard photo.size.width > 0, photo.size.height > 0 else { return nil }
        let bounds = CGRect(x: 0, y: 0, width: tabIconSize, height: tabIconSize)
        let scale = max(bounds.width / photo.size.width, bounds.height / photo.size.height)
        let size = CGSize(width: photo.size.width * scale, height: photo.size.height * scale)
        return UIGraphicsImageRenderer(bounds: bounds).image { _ in
            UIBezierPath(ovalIn: bounds).addClip()
            photo.draw(in: CGRect(
                x: bounds.midX - size.width / 2,
                y: bounds.midY - size.height / 2,
                width: size.width,
                height: size.height
            ))
        }
        .withRenderingMode(.alwaysOriginal)
    }

    /// Points; matches the optical size of the SF Symbols beside it.
    private static let tabIconSize: CGFloat = 26
}

extension AppModel {
    /// Where an account photo loads from: Plex sends absolute https URLs, or a path on plex.tv.
    func profilePhoto(_ thumb: String?) -> URL? {
        guard let thumb, !thumb.isEmpty else { return nil }
        if thumb.hasPrefix("/"), !thumb.hasPrefix("//") {
            return URL(string: thumb, relativeTo: context.endpoints.plexTV)?.absoluteURL
        }
        guard let url = URL(string: thumb), url.scheme == "https" else { return nil }
        return url
    }
}

/// A person's round photo, or their initials.
struct PersonAvatar: View {
    let name: String
    let url: URL?
    let size: CGFloat
    /// What the initials of somebody without a picture stand on.
    var fill: Color?
    @Environment(\.displayScale) private var displayScale
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Picture(url: url, side: size * displayScale) { image in
            image.resizable().scaledToFill()
        } placeholder: {
            Text(MediaFormat.initials(name))
                .font(size > theme.size(.display) * 1.2 ? theme.font(.caption) : theme.font(.overline))
                .foregroundStyle(theme.palette.textPrimary.color)
                .minimumScaleFactor(0.5)
                .lineLimit(1)
        }
        .frame(width: size, height: size)
        .background(fill ?? theme.palette.surface3.color)
        .clipShape(Circle())
        .accessibilityHidden(true)
    }
}
#endif
