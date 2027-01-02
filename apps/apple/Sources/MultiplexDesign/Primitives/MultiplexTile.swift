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

        /// Stands in for missing or failed artwork, matching Web's icon placeholders.
        var placeholderSymbol: String {
            switch self {
            case .poster: "film"
            case .still: "tv"
            case .channel: "dot.radiowaves.left.and.right"
            case .album: "music.note"
            case .photo: "photo"
            }
        }
    }

    public enum Badge: Sendable, Equatable {
        case live
        /// A Watch Together room.
        case together
    }

    let title: String
    let subtitle: String?
    let subtitleLines: Int
    let artwork: URL?
    let shape: Shape
    let progress: Double?
    let badge: Badge?
    let activity: String?
    let width: CGFloat?
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    /// - Parameters:
    ///   - activity: Names work in progress ("Joining"): the artwork dims under a spinner and the
    ///     name is read by VoiceOver. `nil` when idle.
    ///   - width: Explicit tile width (library grids); `nil` uses the shelf width for `shape`.
    public init(
        title: String,
        subtitle: String? = nil,
        subtitleLines: Int = 1,
        artwork: URL?,
        shape: Shape,
        progress: Double? = nil,
        badge: Badge? = nil,
        activity: String? = nil,
        width: CGFloat? = nil,
        action: @escaping () -> Void
    ) {
        self.title = title
        self.subtitle = subtitle
        self.subtitleLines = subtitleLines
        self.artwork = artwork
        self.shape = shape
        self.progress = progress
        self.badge = badge
        self.activity = activity
        self.width = width
        self.action = action
    }

    /// Shelf tile width. Wide shapes (stills, channels) span two poster columns plus the gap.
    /// Compact portrait iPhones size posters so three fit across with the edge of a fourth, as in a grid.
    public static func width(for shape: Shape, theme: MultiplexTheme, isCompact: Bool = false) -> CGFloat {
        let poster = isCompact ? theme.compactPosterWidth : theme.posterWidth
        let gap = isCompact ? theme.compactGap : theme.gap
        guard shape.aspect.ratio > 1 else { return poster }
        return poster * 2 + gap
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
            VStack(alignment: .leading, spacing: isCompact ? theme.gap / 6 : theme.gap / 3) {
                MultiplexTileArt(artwork: artwork, shape: shape, progress: progress, badge: badge, activity: activity)
                    .padding(.bottom, isCompact ? theme.gap / 6 : 0)
                // Full-width, tail-truncated captions so long titles end in one clean `…`.
                Text(title)
                    .font(isCompact ? theme.font(.overline).weight(.medium) : theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                    .truncationMode(.tail)
                    .frame(maxWidth: .infinity, alignment: .leading)
                if let subtitle {
                    Text(subtitle)
                        .font(isCompact ? theme.fineFont : theme.font(.overline))
                        .foregroundStyle(theme.palette.textSecondary.color)
                        .lineLimit(subtitleLines)
                        .multilineTextAlignment(.leading)
                        .truncationMode(.tail)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
            }
            .frame(width: width ?? Self.width(for: shape, theme: theme, isCompact: isCompact), alignment: .leading)
        }
        .multiplexTileStyle()
        .accessibilityLabel(subtitle.map { "\(title), \($0)" } ?? title)
        .accessibilityValue(activity ?? "")
    }
}

/// A tile's picture: artwork or its placeholder, with progress, a badge and work in progress on it.
public struct MultiplexTileArt: View {
    let artwork: URL?
    let shape: MultiplexTile.Shape
    let progress: Double?
    let badge: MultiplexTile.Badge?
    let activity: String?
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var sizeClass
    #endif

    public init(
        artwork: URL?,
        shape: MultiplexTile.Shape,
        progress: Double? = nil,
        badge: MultiplexTile.Badge? = nil,
        activity: String? = nil
    ) {
        self.artwork = artwork
        self.shape = shape
        self.progress = progress
        self.badge = badge
        self.activity = activity
    }

    public var body: some View {
        let radius = theme.tileRadius
        return RoundedRectangle(cornerRadius: radius)
            .fill(theme.palette.surface3.color)
            .aspectRatio(CGFloat(shape.aspect.ratio), contentMode: .fit)
            .overlay {
                Picture(url: artwork) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Image(systemName: shape.placeholderSymbol)
                        .font(theme.font(.title))
                        .foregroundStyle(theme.palette.textTertiary.color)
                }
            }
            .overlay(alignment: .bottom) {
                if let progress, progress > 0 {
                    progressOverlay(CGFloat(min(progress, 1)))
                }
            }
            .overlay { activityOverlay }
            .overlay(alignment: .topLeading) {
                if let badge { badgeLabel(badge) }
            }
            .clipShape(RoundedRectangle(cornerRadius: radius))
            .overlay {
                RoundedRectangle(cornerRadius: radius)
                    .strokeBorder(theme.hairlineColor, lineWidth: theme.hairline)
            }
    }

    private var isCompact: Bool {
        #if os(iOS)
        sizeClass == .compact
        #else
        false
        #endif
    }

    private var activityOverlay: some View {
        ZStack {
            if activity != nil {
                theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity)
                ProgressView()
                    .tint(theme.palette.textPrimary.color)
            }
        }
        .animation(MultiplexMotion.reducedMotionFade(), value: activity)
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }

    private func badgeLabel(_ badge: MultiplexTile.Badge) -> some View {
        HStack(spacing: theme.gap / 6) {
            if badge == .together {
                Image(systemName: "person.2")
            }
            // A phone's poster has no room for the word beside its menu, and its row says it.
            if badge == .live || !isCompact {
                Text(badge == .live ? "LIVE" : "Together")
                    .lineLimit(1)
            }
        }
        .font(theme.font(.overline))
        .foregroundStyle(badge == .live ? theme.palette.onState.color : MultiplexTokens.dark.textPrimary.color)
        .padding(.horizontal, theme.gap / 2)
        .padding(.vertical, theme.gap / 6)
        .background(
            badge == .live
                ? theme.palette.live.color
                : MultiplexTokens.dark.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity),
            in: Capsule()
        )
        .padding(theme.gap / 3)
    }

    /// Crisp 4pt monochrome progress pill (solid white fill on a translucent track) inset over an
    /// eased dark vignette deep enough to read on the brightest posters. Artwork does not follow
    /// the color scheme, so both use the dark palette in light mode too.
    private func progressOverlay(_ fraction: CGFloat) -> some View {
        let barHeight = CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx)
        let inset = theme.gap / 3
        let canvas = MultiplexTokens.dark.canvas.color
        let fill = MultiplexTokens.dark.textPrimary.color
        let scrim = MultiplexTokens.Primitive.heroScrimOpacity
        return ZStack(alignment: .bottom) {
            LinearGradient(
                stops: [
                    .init(color: canvas.opacity(0), location: 0),
                    .init(color: canvas.opacity(scrim * 0.6), location: 0.5),
                    .init(color: canvas.opacity(scrim), location: 1),
                ],
                startPoint: .top,
                endPoint: .bottom
            )
            .frame(height: barHeight + inset * 8)
            Capsule()
                .fill(fill.opacity(MultiplexTokens.Focus.glowColor.alpha))
                .frame(height: barHeight)
                .overlay(alignment: .leading) {
                    GeometryReader { proxy in
                        Capsule()
                            .fill(fill)
                            .frame(width: max(barHeight, proxy.size.width * fraction))
                    }
                }
                .padding(.horizontal, inset)
                .padding(.bottom, inset)
        }
        .allowsHitTesting(false)
        .accessibilityHidden(true)
    }
}
#endif
