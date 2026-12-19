#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Artwork tile shared by every media kind. Aspect, radius and lift come from tokens.
public struct MultiplexTile: View {
    public enum Shape: Sendable, Equatable {
        case poster
        case still
        case channel
        case album
        case photo

        public var aspect: MultiplexAspect {
            switch self {
            case .poster: MultiplexTokens.Primitive.tilePoster
            case .still: MultiplexTokens.Primitive.tileStill
            case .channel: MultiplexTokens.Primitive.tileChannel
            case .album: MultiplexTokens.Primitive.tileAlbum
            case .photo: MultiplexTokens.Primitive.tilePhoto
            }
        }
    }

    public enum Badge: Sendable, Equatable {
        case live
        case syncing
    }

    let title: String
    let subtitle: String?
    let artwork: URL?
    let shape: Shape
    let progress: Double?
    let badge: Badge?
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    public init(
        title: String,
        subtitle: String? = nil,
        artwork: URL?,
        shape: Shape,
        progress: Double? = nil,
        badge: Badge? = nil,
        action: @escaping () -> Void
    ) {
        self.title = title
        self.subtitle = subtitle
        self.artwork = artwork
        self.shape = shape
        self.progress = progress
        self.badge = badge
        self.action = action
    }

    /// Wide shapes (stills, channels) span two poster columns plus the gap on wide/TV displays,
    /// and a tighter proportion on compact portrait iPhones so a complete card and peek fit above
    /// the floating Liquid Glass tab bar.
    public static func width(for shape: Shape, theme: MultiplexTheme, isCompact: Bool = false) -> CGFloat {
        guard shape.aspect.ratio > 1 else { return theme.posterWidth }
        if isCompact {
            return theme.posterWidth * 1.55
        }
        return theme.posterWidth * 2 + theme.gap
    }

    public var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        Button(action: action) {
            VStack(alignment: .leading, spacing: theme.gap / 3) {
                art
                Text(title)
                    .font(theme.font(.caption))
                    .lineLimit(1)
                if let subtitle {
                    Text(subtitle)
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(1)
                }
            }
            .frame(width: Self.width(for: shape, theme: theme, isCompact: isCompact), alignment: .leading)
        }
        .multiplexTileStyle()
        .accessibilityLabel(subtitle.map { "\(title), \($0)" } ?? title)
    }

    private var art: some View {
        RoundedRectangle(cornerRadius: theme.tileRadius)
            .fill(theme.palette.surface3.color)
            .aspectRatio(CGFloat(shape.aspect.ratio), contentMode: .fit)
            .overlay {
                AsyncImage(url: artwork) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Text(title.prefix(1))
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .overlay(alignment: .bottom) {
                if let progress, progress > 0 {
                    GeometryReader { proxy in
                        Capsule()
                            .fill(theme.palette.accent.color)
                            .frame(width: proxy.size.width * CGFloat(min(progress, 1)))
                    }
                    .frame(height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx))
                }
            }
            .overlay(alignment: .topLeading) {
                if let badge {
                    Text(badge == .live ? "LIVE" : "SYNC")
                        .font(theme.font(.overline))
                        .foregroundStyle(theme.palette.onState.color)
                        .padding(.horizontal, theme.gap / 3)
                        .background(badge == .live ? theme.palette.live.color : theme.palette.syncActive.color, in: Capsule())
                        .padding(theme.gap / 3)
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
    }
}
#endif
