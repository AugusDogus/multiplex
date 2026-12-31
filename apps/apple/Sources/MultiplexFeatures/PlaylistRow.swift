#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// A film or an episode in a playlist: its number, a small picture, what it is, and how far it was watched.
struct PlaylistRow: View {
    let item: MediaItem
    let number: Int
    /// Whether an episode is in the list, whose picture is wider than a poster. Titles begin at one line.
    let hasStills: Bool
    /// Takes it out of the playlist; `nil` where that cannot be changed.
    let remove: (() -> Void)?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        HStack(spacing: 0) {
            Button { app.open(item) } label: { words.contentShape(Rectangle()) }
                .multiplexPressStyle()
                .accessibilityHint("Opens its page")
            Menu {
                MediaItemMenu(app: app, item: item)
                if let remove {
                    Divider()
                    Button("Remove from Playlist", systemImage: "text.badge.minus", role: .destructive, action: remove)
                }
            } label: {
                Image(systemName: "ellipsis")
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .frame(width: 44, height: 44)
                    .contentShape(Rectangle())
            }
            .accessibilityLabel("More actions for \(item.title)")
        }
        .padding(.leading, theme.edgeInset)
        .padding(.trailing, theme.edgeInset / 2)
        .padding(.vertical, theme.gap / 3)
    }

    private var words: some View {
        let shown = app.placed(item)
        let isCompact = CardLayout.isCompact(sizeClass)
        return HStack(spacing: theme.gap * 0.7) {
            Text("\(number)")
                .font(theme.font(.overline).monospacedDigit())
                .foregroundStyle(theme.palette.textTertiary.color)
                .lineLimit(1)
                .minimumScaleFactor(0.6)
                .frame(width: theme.gap * 1.3, alignment: .trailing)
                // The system names the handle after the first words of the row.
                .accessibilityHidden(true)
            PlaylistPicture(item: shown, poster: theme.gap * 2.6, still: theme.gap * 5, hasStills: hasStills)
            VStack(alignment: .leading, spacing: theme.gap / 6) {
                Text(shown.detailTitle)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
                HStack(spacing: theme.gap / 4) {
                    Text(shown.playlistLine(withLength: isCompact))
                        .lineLimit(isCompact ? 2 : 1)
                    if shown.isWatched {
                        Image(systemName: "checkmark.circle.fill").accessibilityLabel("Watched").accessibilityRemoveTraits(.isSelected)
                    }
                }
                .font(theme.fineFont)
                .foregroundStyle(theme.palette.textSecondary.color)
            }
            .multilineTextAlignment(.leading)
            Spacer(minLength: theme.gap / 2)
            if !isCompact, let length = shown.runtimeLabel {
                Text(length)
                    .font(theme.fineFont.monospacedDigit())
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityValue("Number \(number)")
    }
}
#endif

#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The small picture of a film or an episode in a playlist: a poster, or a still of an episode.
struct PlaylistPicture: View {
    let item: MediaItem
    /// How wide each of them is.
    let poster: CGFloat
    let still: CGFloat
    /// Whether a still is in the list, which is wider than a poster. Titles begin at one line.
    let hasStills: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale

    static func isStill(_ item: MediaItem) -> Bool { ["episode", "clip"].contains(item.type) }

    var body: some View {
        let shape: MultiplexTile.Shape = Self.isStill(item) ? .still : .poster
        let width = shape == .still ? still : poster
        MultiplexTileArt(artwork: app.artwork(ItemTile.artworkPath(for: item, shape: shape), width: width * displayScale, aspect: shape.aspect), shape: shape)
            .overlay(alignment: .bottom) {
                if let progress = item.progressFraction { bar(progress, width: width - theme.gap / 2) }
            }
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
            .frame(width: width)
            .frame(width: hasStills ? still : poster)
            .accessibilityHidden(true)
    }

    /// The fade behind a tile's bar would cover all of a picture this small. The rim keeps it off a white row.
    private func bar(_ progress: Double, width: CGFloat) -> some View {
        let fill = MultiplexTokens.dark.textPrimary.color
        return Capsule()
            .fill(fill.opacity(MultiplexTokens.Focus.glowColor.alpha))
            .overlay(alignment: .leading) { Capsule().fill(fill).frame(width: width * progress) }
            .frame(width: width, height: CGFloat(MultiplexTokens.Primitive.transportScrubberHeightPx))
            .padding(theme.gap / 4)
            .background(MultiplexTokens.dark.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity))
    }
}
#endif
