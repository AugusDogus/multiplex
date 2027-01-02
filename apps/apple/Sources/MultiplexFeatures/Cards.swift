#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import Observation
import SwiftUI

/// Phone and iPad card sizes, shared by shelves and grids.
enum CardLayout {
    static func isCompact(_ sizeClass: UserInterfaceSizeClass?) -> Bool { sizeClass == .compact }

    /// The narrowest card of a wide grid, as a part of its width on a shelf.
    private static let narrowest: CGFloat = 0.8

    /// Grid of cards shaped like `shape`, from one edge of the page to the other: fixed columns on a phone, as many as
    /// fit elsewhere.
    static func grid(for shape: MultiplexTile.Shape, theme: MultiplexTheme, isCompact: Bool) -> (columns: [GridItem], width: CGFloat) {
        let count: Int, width: CGFloat, gap: CGFloat
        if isCompact {
            count = compactColumns(for: shape)
            width = theme.compactGridWidth(columns: count)
            gap = theme.compactGap
        } else {
            let onShelf = MultiplexTile.width(for: shape, theme: theme)
            let room = CGFloat(theme.viewportWidth) - theme.edgeInset * 2
            gap = theme.gap
            count = max(1, Int((room + gap) / (onShelf * narrowest + gap)))
            // Nothing is measured yet in the first moment.
            width = room > 0 ? (room - gap * CGFloat(count - 1)) / CGFloat(count) : onShelf
        }
        return (Array(repeating: GridItem(.fixed(width), spacing: gap, alignment: .top), count: count), width)
    }

    /// Three across on a phone; stills and channel logos are wide, so two keep them legible.
    private static func compactColumns(for shape: MultiplexTile.Shape) -> Int {
        switch shape {
        case .poster, .album, .photo: MultiplexTheme.compactPostersPerRow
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

/// Whether the page moves under the finger or on its own.
@MainActor
@Observable
final class ScrollWatch {
    /// Only one page moves at a time.
    static let shared = ScrollWatch()
    var isMoving = false
}

extension View {
    /// For a scrolling page full of cards: see `CardMenu`.
    func cardsWaitWhileMoving() -> some View {
        onScrollPhaseChange { _, phase in
            if ScrollWatch.shared.isMoving != phase.isScrolling { ScrollWatch.shared.isMoving = phase.isScrolling }
        }
        .onDisappear { ScrollWatch.shared.isMoving = false }
    }
}

/// The `…` of a card. The system's menu button is half the work of a tile, so a card that comes in while the page moves
/// gets its own once it stands still. Nothing on a moving page can be pressed: a touch stops it.
struct CardMenu<Content: View>: View {
    let name: String
    @ViewBuilder let content: () -> Content
    @State private var isReady = false

    var body: some View {
        if isReady || !ScrollWatch.shared.isMoving {
            Menu(content: content) { CardMenuLabel() }
                .accessibilityLabel(name)
                .onAppear { isReady = true }
        } else {
            CardMenuLabel().accessibilityHidden(true)
        }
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
            let menu = MediaItemMenu(app: app, item: item)
            if !menu.isEmpty {
                CardMenu(name: "More actions for \(item.title)") { menu }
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

/// A title of the Watchlist. Opens the matching library item when the current server has one;
/// otherwise it reads as not in your libraries.
struct WatchlistCard: View {
    let entry: WatchlistItem
    let width: CGFloat
    @Environment(AppModel.self) private var app

    var body: some View {
        let local = app.libraryItem(for: entry)
        CuratedCard(
            title: entry.title,
            subtitle: (local == nil ? app.watchlistNote(on: entry).short : nil) ?? entry.year.map(String.init),
            artworkPath: local?.thumb ?? entry.thumb,
            width: width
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

/// A tile that is still loading, as tall as the real one with its `lines` of words.
private struct SkeletonTile: View {
    let shape: MultiplexTile.Shape
    let width: CGFloat
    let lines: Int
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        VStack(alignment: .leading, spacing: isCompact ? theme.gap / 6 : theme.gap / 3) {
            SkeletonBlock(height: width / CGFloat(shape.aspect.ratio))
                .padding(.bottom, isCompact ? theme.gap / 6 : 0)
            SkeletonLine(font: isCompact ? theme.font(.overline).weight(.medium) : theme.font(.caption))
            if lines > 1 { SkeletonLine(font: isCompact ? theme.fineFont : theme.font(.overline), width: width * 0.45) }
        }
        .frame(width: width)
    }
}

/// Shelves that are still loading, as many as reach past the bottom edge.
struct SkeletonShelves: View {
    var shape: MultiplexTile.Shape = .poster
    /// Where something else of the page goes on below them.
    var count: Int?
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let isCompact = CardLayout.isCompact(sizeClass)
        let width = MultiplexTile.width(for: shape, theme: theme, isCompact: isCompact)
        let gap = isCompact ? theme.compactGap : theme.gap
        let rows = count ?? Skeletons.rows(filling: theme.viewportHeight, rowHeight: width / shape.aspect.ratio + theme.gap * 1.6)
        VStack(alignment: .leading, spacing: theme.gap * 1.6) {
            ForEach(0..<rows, id: \.self) { _ in
                VStack(alignment: .leading, spacing: isCompact ? theme.gap / 3 : theme.gap / 2) {
                    SkeletonLine(font: isCompact ? theme.font(.body).weight(.bold) : theme.font(.title), width: width * 1.2)
                    HStack(spacing: gap) {
                        ForEach(0..<max(1, Int((theme.viewportWidth / (width + gap)).rounded(.up))), id: \.self) { _ in
                            SkeletonTile(shape: shape, width: width, lines: 2)
                        }
                    }
                    .padding(.vertical, isCompact ? theme.gap / 4 : CGFloat(MultiplexTokens.Focus.glowRadiusPx))
                }
            }
        }
        .padding(.leading, theme.edgeInset)
        // Its rows are wider than the page, and would push all of it aside.
        .frame(minWidth: 0, maxWidth: .infinity, alignment: .leading)
        .clipped()
        .modifier(SkeletonLabel())
        .gap()
    }
}

extension MultiplexTile.Shape {
    /// What `section` holds, before the first of it is here.
    static func of(_ section: LibrarySection) -> MultiplexTile.Shape {
        switch section.type {
        case "artist": .album
        case "photo": .photo
        default: .poster
        }
    }
}

/// A grid that is still loading, whose last row the bottom edge cuts.
struct SkeletonGrid: View {
    var shape: MultiplexTile.Shape = .poster
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.horizontalSizeClass) private var sizeClass

    var body: some View {
        let grid = CardLayout.grid(for: shape, theme: theme, isCompact: CardLayout.isCompact(sizeClass))
        let rows = Skeletons.rows(filling: theme.viewportHeight, rowHeight: grid.width / shape.aspect.ratio + theme.gap)
        LazyVGrid(columns: grid.columns, alignment: .leading, spacing: theme.gap) {
            ForEach(0..<grid.columns.count * rows, id: \.self) { _ in
                // A photo has no line under its name.
                SkeletonTile(shape: shape, width: grid.width, lines: shape == .photo ? 1 : 2)
            }
        }
        .padding(.horizontal, theme.edgeInset)
        .modifier(SkeletonLabel())
        .gap()
    }
}

/// Rows of a list that are still loading: a picture of the size of the real ones, and words beside it.
struct SkeletonRows: View {
    let picture: CGSize
    var lines = 2
    /// Between two pictures.
    let spacing: CGFloat
    /// The heading over the rows, and how far under it they begin.
    var heading: (font: Font, gap: CGFloat)?
    /// Whether every row begins with its number.
    var isNumbered = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: spacing) {
            if let heading {
                SkeletonLine(font: heading.font, width: theme.posterWidth * 0.6)
                    .padding(.bottom, heading.gap - spacing)
            }
            ForEach(0..<Skeletons.rows(filling: theme.viewportHeight, rowHeight: picture.height + spacing), id: \.self) { _ in
                HStack(spacing: theme.gap * 0.7) {
                    if isNumbered {
                        SkeletonBlock(width: theme.gap * 0.7, height: theme.size(.overline))
                            .frame(width: theme.gap * 1.3, alignment: .trailing)
                    }
                    SkeletonBlock(width: picture.width, height: picture.height)
                    VStack(alignment: .leading, spacing: theme.gap / 5) {
                        SkeletonLine(font: theme.font(.overline), width: theme.posterWidth * 1.2)
                        ForEach(1..<lines, id: \.self) { _ in SkeletonLine(font: theme.fineFont, width: theme.posterWidth * 0.7) }
                    }
                    Spacer(minLength: 0)
                }
            }
        }
        .padding(.horizontal, theme.edgeInset)
        .modifier(SkeletonLabel())
        .gap()
    }

    /// Numbers, names and lengths.
    static func songs(_ theme: MultiplexTheme, heading: Font? = nil) -> SkeletonRows {
        // A row can be pressed well above and below its words.
        let air = (44 - theme.gap) / 2
        return SkeletonRows(
            picture: CGSize(width: theme.gap * 1.3, height: theme.gap), lines: 1, spacing: air * 2 + theme.gap / 4,
            heading: heading.map { ($0, theme.gap / 2 + air) }
        )
    }
}
#endif
