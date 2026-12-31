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
        let count = compactColumns(for: shape)
        let width = theme.compactGridWidth(columns: count)
        let columns = Array(
            repeating: GridItem(.fixed(width), spacing: theme.compactGap, alignment: .top),
            count: count
        )
        return (columns, width)
    }

    /// Three across on a phone; stills and channel logos are wide, so two keep them legible.
    private static func compactColumns(for shape: MultiplexTile.Shape) -> Int {
        switch shape {
        case .poster, .album, .photo: 3
        case .still, .channel: 2
        }
    }
}

/// The round `…` on a card's artwork, or another button of its size.
struct CardMenuLabel: View {
    var symbol = "ellipsis"
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let size = theme.gap * 1.7
        Image(systemName: symbol)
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
            subtitle: (local == nil ? app.watchlistNote(on: entry).short : nil) ?? entry.year.map(String.init),
            artworkPath: local?.thumb ?? entry.thumb
        ) {
            if let local { app.open(local) } else if app.watch.away != nil { app.presentNotice(app.watchlistNote(on: entry).full) }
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
                Button("Remove", systemImage: "trash", role: .destructive) {
                    Task { await app.room.remove(room) }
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
        // Its row is wider than a phone, and would push the whole page aside.
        .frame(minWidth: 0, maxWidth: .infinity, alignment: .leading)
        .clipped()
        .modifier(SkeletonLabel())
        .gap()
    }
}

/// A grid that is still loading.
struct SkeletonGrid: View {
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let grid = CardLayout.grid(for: .poster, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
            ForEach(0..<6, id: \.self) { _ in
                SkeletonBlock(height: (grid.width ?? theme.posterWidth) / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
            }
        }
        .padding(.horizontal, theme.edgeInset)
        .modifier(SkeletonLabel())
        .gap()
    }
}

/// Rows of a list that are still loading.
struct SkeletonRows: View {
    var height: CGFloat?
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap / 2) {
            ForEach(0..<6, id: \.self) { _ in SkeletonBlock(height: height ?? theme.gap * 2.4) }
        }
        .padding(.horizontal, theme.edgeInset)
        .modifier(SkeletonLabel())
        .gap()
    }
}
#endif
