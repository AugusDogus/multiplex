#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Phone and iPad card sizes, shared by shelves and grids.
enum CardLayout {
    static func isCompact(_ sizeClass: UserInterfaceSizeClass?) -> Bool { sizeClass == .compact }

    /// Grid of cards shaped like `shape`: fixed columns on a phone, as many as fit elsewhere.
    static func grid(for shape: MultiplexTile.Shape, theme: MultiplexTheme, isCompact: Bool) -> (columns: [GridItem], width: CGFloat?) {
        guard isCompact else {
            let width = MultiplexTile.width(for: shape, theme: theme)
            return ([GridItem(.adaptive(minimum: width, maximum: width), spacing: theme.gap, alignment: .top)], width)
        }
        let width = theme.compactGridPosterWidth
        let columns = Array(
            repeating: GridItem(.fixed(width), spacing: theme.compactGap, alignment: .top),
            count: MultiplexTheme.compactPostersPerRow
        )
        return (columns, width)
    }
}

/// The round `…` on a card's artwork.
struct CardMenuLabel: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let size = theme.gap * 1.7
        Image(systemName: "ellipsis")
            .font(theme.font(.overline).weight(.bold))
            .foregroundStyle(MultiplexTokens.dark.textPrimary.color)
            .frame(width: size, height: size)
            .background(MultiplexTokens.dark.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity), in: Circle())
            .padding(theme.gap / 3)
            // Reaches past the circle to the corner, so the small target stays easy to hit.
            .contentShape(Rectangle())
    }
}

/// A library item's card: artwork, title, one line of detail, and its menu.
struct ItemCard: View {
    let item: MediaItem
    var shape: MultiplexTile.Shape = .poster
    var width: CGFloat? = nil
    /// Replaces opening the item, for Continue Watching.
    var action: (() -> Void)? = nil
    @Environment(AppModel.self) private var app

    var body: some View {
        ItemTile(item: item, shape: shape, width: width) {
            if let action { action() } else { app.open(item) }
        }
        .overlay(alignment: .topTrailing) {
            if MediaItemMenu.applies(to: item) {
                Menu { MediaItemMenu(app: app, item: item) } label: { CardMenuLabel() }
                    .accessibilityLabel("More actions for \(item.title)")
            }
        }
    }
}

/// Poster card for a collection, playlist or Watchlist title.
struct CuratedCard: View {
    let title: String
    let subtitle: String?
    let artworkPath: String?
    var width: CGFloat? = nil
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let width = width ?? MultiplexTile.width(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        MultiplexTile(
            title: title,
            subtitle: subtitle,
            artwork: app.artwork(artworkPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect),
            shape: .poster,
            width: width,
            action: action
        )
    }
}

/// A Watchlist title on Home. Opens the matching library item when the current server has one;
/// otherwise it reads as not in your libraries.
struct WatchlistCard: View {
    let entry: WatchlistItem
    @Environment(AppModel.self) private var app

    var body: some View {
        let local = app.libraryItem(for: entry)
        CuratedCard(
            title: entry.title,
            subtitle: local == nil ? "Not in your libraries" : entry.year.map(String.init),
            artworkPath: local?.thumb ?? entry.thumb
        ) {
            if let local { app.open(local) }
        }
        .overlay(alignment: .topTrailing) {
            Menu {
                if let local {
                    MediaItemMenu(app: app, item: local)
                } else {
                    Button("Remove from Watchlist", systemImage: "bookmark.slash") {
                        Task { await app.removeFromWatchlist(entry) }
                    }
                }
            } label: {
                CardMenuLabel()
            }
            .accessibilityLabel("More actions for \(entry.title)")
        }
    }
}

/// An open Watch Together room: what it plays, who is in it, and a spinner while joining.
struct RoomCard: View {
    let room: Room
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    private static let maxAvatars = 4

    var body: some View {
        let width = MultiplexTile.width(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        let media = app.room.media(for: room)
        let title = media?.item.detailTitle ?? (room.title.isEmpty ? WatchTogetherCopy.title : room.title)
        MultiplexTile(
            title: title,
            subtitle: WatchTogetherCopy.participantsSummary(for: room.users),
            artwork: app.artwork(media?.item.posterPath, width: width * displayScale, aspect: MultiplexTile.Shape.poster.aspect, from: media?.server),
            shape: .poster,
            badge: .together,
            activity: app.room.joiningRoomID == room.id ? WatchTogetherCopy.joining : nil,
            width: width,
            action: join
        )
        .accessibilityHint("Opens this Watch Together room")
        .overlay(alignment: .topLeading) {
            // Laid over the artwork's foot; the caption below it stays clear.
            Color.clear
                .frame(width: width, height: width / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
                .overlay(alignment: .bottomLeading) { avatars.padding(theme.gap / 2) }
                .allowsHitTesting(false)
        }
        .overlay(alignment: .topTrailing) {
            Menu {
                Button("Join", systemImage: "play.fill", action: join)
                if app.room.isHosted(room) {
                    Button("Remove", systemImage: "trash", role: .destructive) {
                        Task { await app.room.remove(room) }
                    }
                }
            } label: {
                CardMenuLabel()
            }
            .accessibilityLabel("Watch Together options for \(title)")
        }
    }

    private var avatars: some View {
        let size = theme.gap * 1.8
        return HStack(spacing: -size * 0.3) {
            ForEach(room.users.prefix(Self.maxAvatars)) { user in
                PersonAvatar(name: user.title, url: app.photo(ofUser: user.id), size: size)
                    .overlay { Circle().strokeBorder(MultiplexTokens.dark.canvas.color, lineWidth: theme.hairline * 3) }
            }
        }
    }

    private func join() {
        guard !app.room.isConnecting else { return }
        Task { await app.room.join(room.id) }
    }
}

extension AppModel {
    /// The photo of a friend, or of the signed-in user.
    func photo(ofUser id: Int) -> URL? {
        if id == session?.user.id { return profilePhoto(session?.user.thumb) }
        return profilePhoto(friends.first { $0.id == id }?.thumb)
    }
}

/// Grey shapes the size of what is loading.
struct SkeletonBlock: View {
    var width: CGFloat? = nil
    let height: CGFloat
    @State private var isDim = false
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        RoundedRectangle(cornerRadius: theme.tileRadius)
            .fill(theme.palette.surface3.color)
            .frame(width: width, height: height)
            .opacity(isDim ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
            .onAppear {
                guard !reduceMotion else { return }
                withAnimation(.easeInOut(duration: 0.9).repeatForever(autoreverses: true)) { isDim = true }
            }
            .accessibilityHidden(true)
    }
}

/// A shelf that is still loading.
struct SkeletonShelf: View {
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        let width = MultiplexTile.width(for: .poster, theme: theme, isCompact: isCompact)
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            SkeletonBlock(width: width * 1.2, height: theme.size(.body))
            HStack(spacing: isCompact ? theme.compactGap : theme.gap) {
                ForEach(0..<(isCompact ? 3 : 8), id: \.self) { _ in
                    SkeletonBlock(width: width, height: width / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
                }
            }
        }
        .padding(.horizontal, theme.edgeInset)
        .frame(maxWidth: .infinity, alignment: .leading)
        .clipped()
        .accessibilityElement()
        .accessibilityLabel("Loading")
    }
}

/// A grid that is still loading.
struct SkeletonGrid: View {
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        LazyVGrid(columns: grid.columns, spacing: theme.gap) {
            ForEach(0..<6, id: \.self) { _ in
                SkeletonBlock(height: (grid.width ?? theme.posterWidth) / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
            }
        }
        .padding(.horizontal, theme.edgeInset)
        .accessibilityElement()
        .accessibilityLabel("Loading")
    }
}

/// A page section that could not load, with a way to try again.
struct LoadFailure: View {
    let message: String
    let retry: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text(message)
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
            Button("Try Again", systemImage: "arrow.clockwise", action: retry)
                .font(theme.font(.overline))
                .multiplexButton()
        }
        .padding(.horizontal, theme.edgeInset)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

/// Lays badges out in rows, wrapping like text.
struct FlowLayout: Layout {
    let spacing: CGFloat

    func sizeThatFits(proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) -> CGSize {
        arrange(subviews, width: proposal.width ?? .infinity).size
    }

    func placeSubviews(in bounds: CGRect, proposal: ProposedViewSize, subviews: Subviews, cache: inout ()) {
        let frames = arrange(subviews, width: bounds.width).frames
        for (subview, frame) in zip(subviews, frames) {
            subview.place(
                at: CGPoint(x: bounds.minX + frame.minX, y: bounds.minY + frame.minY),
                // Asking for the exact measured width can still truncate after rounding.
                proposal: frame.width < bounds.width ? .unspecified : ProposedViewSize(frame.size)
            )
        }
    }

    private func arrange(_ subviews: Subviews, width: CGFloat) -> (frames: [CGRect], size: CGSize) {
        var frames: [CGRect] = []
        var x: CGFloat = 0, y: CGFloat = 0, rowHeight: CGFloat = 0, widest: CGFloat = 0
        for subview in subviews {
            // Its natural size, so labels never truncate; narrowed only when wider than the row.
            var size = subview.sizeThatFits(.unspecified)
            if size.width > width { size = subview.sizeThatFits(ProposedViewSize(width: width, height: nil)) }
            // Half a point of slack: a row measured to fit must not wrap once bounds are rounded.
            if x > 0, x + size.width > width + 0.5 {
                x = 0
                y += rowHeight + spacing
                rowHeight = 0
            }
            frames.append(CGRect(origin: CGPoint(x: x, y: y), size: size))
            x += size.width + spacing
            rowHeight = max(rowHeight, size.height)
            widest = max(widest, x - spacing)
        }
        return (frames, CGSize(width: widest, height: y + rowHeight))
    }
}

/// A button's icon and title at their full width. A system label can measure narrower than it draws,
/// which cuts its title short in a row of buttons.
struct ActionLabel: View {
    let title: String
    let symbol: String
    @Environment(\.multiplexTheme) private var theme

    init(_ title: String, _ symbol: String) {
        self.title = title
        self.symbol = symbol
    }

    var body: some View {
        HStack(spacing: theme.gap / 3) {
            Image(systemName: symbol)
            Text(title)
        }
        .fixedSize()
    }
}

/// Small quiet label: genres, item type, library.
struct BadgeLabel: View {
    let text: String
    var outlined = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: theme.tileRadius * 0.6)
        Text(text)
            .font(theme.fineFont)
            .foregroundStyle(theme.palette.textPrimary.color)
            .lineLimit(1)
            .padding(.horizontal, theme.gap * 0.35)
            .padding(.vertical, theme.gap * 0.12)
            .background(outlined ? Color.clear : theme.palette.surface3.color, in: shape)
            .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
    }
}
#endif
