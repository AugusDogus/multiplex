#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The focused item's title block, and shelves that scroll one at a time into the same place.
struct TVShelfPage<Shelves: View>: View {
    var resting: TVSpotlight?
    var isLoading = false
    /// Stands in for all of the page.
    var failure: PageFailure?
    @ViewBuilder let shelves: () -> Shelves
    @State private var position = ScrollPosition(edge: .top)
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVPage(resting: resting) { spotlight in
            if let failure {
                failure
            } else if let spotlight {
                TVTitleBlock(spotlight: spotlight)
                    .padding(.leading, TVFrame.inset)
                    .padding(.top, TVFrame.inset)
            } else if isLoading {
                TVSkeletonTitle()
            }
            ScrollViewReader { scroller in
                ScrollView {
                    // Not lazy: focus cannot move up into a shelf that does not exist yet. The rows
                    // themselves are.
                    VStack(alignment: .leading, spacing: theme.gap) { shelves() }
                        .scrollTargetLayout()
                        // The last shelf also scrolls all the way up.
                        .padding(.bottom, TVFrame.poster / 2)
                }
                .scrollIndicators(.hidden)
                .scrollTargetBehavior(.viewAligned)
                .backToTop($position, isLoading: isLoading)
                .modifier(HoldsShelfInPlace(scroller: scroller))
                .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight - TVFrame.shelfTop)
            }
            .offset(y: TVFrame.shelfTop)
        }
    }
}

/// A page about one thing: its title stays where it is, and all below it scrolls, a shelf at a time into the
/// place shelves have on every page. Nothing gets under the system's sidebar button, or over the picture.
struct TVTitledPage<Actions: View, Content: View>: View {
    let spotlight: TVSpotlight
    var showsCredit = false
    /// Whether what scrolls is a list or a grid, whose words stand on the picture.
    var isList = false
    @ViewBuilder let actions: () -> Actions
    @ViewBuilder let content: () -> Content

    var body: some View {
        TVPage(resting: spotlight, isPinned: true, dimming: isList ? .belowTitle : .none) { _ in
            TVTitleBlock(spotlight: spotlight, showsCredit: showsCredit)
                .padding(.leading, TVFrame.inset)
                .padding(.top, TVFrame.inset)
            TVBelowTitle(actions: actions, content: content)
        }
    }
}

private struct TVBelowTitle<Actions: View, Content: View>: View {
    @ViewBuilder let actions: () -> Actions
    @ViewBuilder let content: () -> Content
    @FocusState private var isOnActions: Bool
    @Environment(TVStage.self) private var stage: TVStage?
    @Environment(\.musicBarRoom) private var musicBarRoom
    @Environment(\.multiplexTheme) private var theme

    private static var top: String { "top" }

    var body: some View {
        ScrollViewReader { scroller in
            ScrollView {
                VStack(alignment: .leading, spacing: theme.gap * 1.5) {
                    actions()
                        .padding(.horizontal, TVFrame.inset)
                        .focused($isOnActions)
                        // Its lift, and air under the title.
                        .padding(.top, theme.gap * 2)
                        .id(Self.top)
                    content()
                }
                // The last shelf also scrolls all the way up.
                .padding(.bottom, TVFrame.poster)
            }
            .scrollIndicators(.hidden)
            // Whatever has focus rests above the small music player.
            .contentMargins(.bottom, musicBarRoom, for: .scrollContent)
            .modifier(HoldsShelfInPlace(scroller: scroller))
            .onChange(of: isOnActions) { _, now in if now { stage?.shelf = Self.top } }
            .onChange(of: musicBarRoom) {
                if let row = stage?.row { withAnimation { scroller.scrollTo(row, anchor: .center) } }
            }
            .contentMargins(.top, edge, for: .scrollContent)
            .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight - TVFrame.shelfTop + edge)
            .mask {
                VStack(spacing: 0) {
                    LinearGradient(colors: [.clear, .black], startPoint: .top, endPoint: .bottom).frame(height: edge)
                    Color.black
                }
            }
        }
        .offset(y: TVFrame.shelfTop - edge)
    }

    /// Where what scrolls away fades, just above the place of a shelf.
    private var edge: CGFloat { theme.gap / 2 }
}

/// Keeps the shelf with focus where the first one starts, also when a shelf appears above it.
private struct HoldsShelfInPlace: ViewModifier {
    let scroller: ScrollViewProxy
    @Environment(TVStage.self) private var stage: TVStage?

    func body(content: Content) -> some View {
        content
            .onChange(of: stage?.shelf) { _, shelf in
                if let shelf { withAnimation { scroller.scrollTo(shelf, anchor: .top) } }
            }
            .onScrollGeometryChange(for: CGFloat.self) { $0.contentSize.height } action: { _, _ in
                if let shelf = stage?.shelf { scroller.scrollTo(shelf, anchor: .top) }
            }
    }
}

/// One titled row. It remembers its focused item, so coming back lands where you left.
struct TVShelf<Item: Identifiable, Tile: View>: View {
    let title: String
    let items: [Item]
    var onSeeAll: (() -> Void)?
    @ViewBuilder let tile: (Item) -> Tile
    @State private var remembered: Item.ID?
    @FocusState private var focused: Item.ID?
    @Environment(TVStage.self) private var stage: TVStage?
    @Environment(\.multiplexTheme) private var theme

    init(_ title: String, items: [Item], onSeeAll: (() -> Void)? = nil, @ViewBuilder tile: @escaping (Item) -> Tile) {
        self.title = title
        self.items = items
        self.onSeeAll = onSeeAll
        self.tile = tile
    }

    /// The remembered item, or the first once it is gone.
    private var entry: Item.ID? {
        items.contains { $0.id == remembered } ? remembered : items.first?.id
    }

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.75) {
            Text(title)
                .font(theme.font(.body).weight(.bold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(1)
                .padding(.leading, TVFrame.inset)
                .accessibilityAddTraits(.isHeader)
            ScrollView(.horizontal) {
                LazyHStack(alignment: .top, spacing: TVFrame.gap) {
                    ForEach(items) { item in
                        tile(item).focused($focused, equals: item.id)
                    }
                    if let onSeeAll { TVSeeAllTile(action: onSeeAll) }
                }
                .scrollTargetLayout()
            }
            .scrollIndicators(.hidden)
            .scrollClipDisabled()
            .scrollTargetBehavior(.viewAligned)
            .contentMargins(.horizontal, TVFrame.inset, for: .scrollContent)
            .focusSection()
            .defaultFocus($focused, entry, priority: .userInitiated)
        }
        .id(title)
        .onChange(of: focused) { _, now in
            guard let now else { return }
            remembered = now
            stage?.shelf = title
        }
    }
}

/// A tile's words, when its page has no title block to say them.
struct TVCaption: Equatable {
    let title: String
    var detail: String?
}

/// Artwork with the system's focus lift, parallax and shine. Focusing it puts it on the page's stage.
struct TVTile<Overlay: View>: View {
    let label: String
    let artwork: URL?
    let shape: MultiplexTile.Shape
    var width: CGFloat?
    var progress: Double?
    var badge: MultiplexTile.Badge?
    var activity: String?
    var caption: TVCaption?
    var spotlight: TVSpotlight?
    let action: () -> Void
    @ViewBuilder var overlay: () -> Overlay
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let width = width ?? TVFrame.tileWidth(for: shape)
        Button(action: action) {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                MultiplexTileArt(artwork: artwork, shape: shape, progress: progress, badge: badge, activity: activity)
                    .overlay(alignment: .topTrailing) { overlay() }
                    .hoverEffect(.highlight)
                if let caption {
                    VStack(alignment: .leading, spacing: 0) {
                        Text(caption.title)
                            .font(theme.font(.overline).weight(.semibold))
                            .foregroundStyle(theme.palette.textPrimary.color)
                        Text(caption.detail ?? " ")
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textSecondary.color)
                    }
                    .lineLimit(1)
                    // Grids have the picture of the page right behind the words.
                    .shadow(color: theme.palette.canvas.color, radius: theme.gap / 4)
                    .modifier(ClearsFocusedArt())
                }
            }
            .frame(width: width, alignment: .leading)
            .modifier(TakesStage(spotlight: spotlight))
        }
        .buttonStyle(.borderless)
        .modifier(OffersFocus())
        .accessibilityLabel(label)
        .accessibilityValue(activity ?? "")
    }
}

/// Slides a caption down in focus, clear of the picture above it, which grows over that space.
struct ClearsFocusedArt: ViewModifier {
    @Environment(\.isFocused) private var isFocused
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    func body(content: Content) -> some View {
        content
            .offset(y: isFocused ? theme.gap / 2 : 0)
            .animation(reduceMotion ? nil : MultiplexTokens.Motion.lift(for: .tier2), value: isFocused)
    }
}

extension TVTile where Overlay == EmptyView {
    init(
        label: String, artwork: URL?, shape: MultiplexTile.Shape, width: CGFloat? = nil, progress: Double? = nil,
        badge: MultiplexTile.Badge? = nil, activity: String? = nil, caption: TVCaption? = nil,
        spotlight: TVSpotlight? = nil, action: @escaping () -> Void
    ) {
        self.init(
            label: label, artwork: artwork, shape: shape, width: width, progress: progress, badge: badge,
            activity: activity, caption: caption, spotlight: spotlight, action: action, overlay: { EmptyView() }
        )
    }
}

/// Puts `spotlight` on the page's stage while the control around it has focus.
struct TakesStage: ViewModifier {
    let spotlight: TVSpotlight?
    @Environment(TVStage.self) private var stage: TVStage?
    @Environment(\.isFocused) private var isFocused

    func body(content: Content) -> some View {
        content.onChange(of: isFocused ? spotlight : nil, initial: true) { _, next in
            if let next { stage?.show(next) }
        }
    }
}

/// A library item: its artwork, its progress, and the actions behind a long press.
struct TVItemTile: View {
    /// `nil` while it is still loading: the tile is there, and can have focus, before its item is.
    let item: MediaItem?
    var shape: MultiplexTile.Shape = .poster
    var width: CGFloat?
    var captioned = false
    /// The page already says what this belongs to, so a season is "Season 2" rather than its show.
    var namesItself = false
    var place = MediaMenu.Place.card
    var source: VerifiedServer?
    /// Replaces opening the item.
    var action: (() -> Void)?
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        let width = width ?? TVFrame.tileWidth(for: shape)
        TVTile(
            label: item.map { [$0.detailTitle, $0.detailSubtitle].compactMap { $0 }.joined(separator: ", ") } ?? "Loading",
            artwork: app.artwork(item.flatMap { ItemTile.artworkPath(for: $0, shape: shape) }, width: width * displayScale, aspect: shape.aspect, from: source),
            shape: shape,
            width: width,
            progress: item.map(app.placed)?.progressFraction,
            badge: item?.playable == .live ? .live : nil,
            caption: captioned ? item.map(caption) ?? TVCaption(title: " ") : nil,
            spotlight: item.map { app.spotlight(for: $0, on: source) },
            action: action ?? { if let item { app.open(item, on: source) } }
        ) {
            if let item, item.isWatched, item.tracksWatchedState { TVWatchedMark() }
        }
        .contextMenu {
            if let item, source == nil || source == app.server {
                MediaItemMenu(app: app, item: item, place: place)
            }
        }
    }

    private func caption(_ item: MediaItem) -> TVCaption {
        let detail = switch item.type {
        case "episode": [item.episodeCode, item.title].compactMap { $0 }.joined(separator: " · ")
        case "season": namesItself ? item.leafCount.flatMap { MediaFormat.count($0, "episode") } ?? "" : item.title
        case "album", "track": item.parentTitle ?? item.grandparentTitle ?? ""
        case "collection": item.childCount.map(MediaFormat.itemCount) ?? ""
        default: item.year.map(String.init) ?? ""
        }
        let server = source.flatMap { app.servers.count > 1 ? $0.name : nil }
        return TVCaption(
            title: namesItself ? item.title : item.detailTitle,
            detail: [detail, server].compactMap { $0 }.filter { !$0.isEmpty }.joined(separator: " · ")
        )
    }
}

/// Marks a watched item on its artwork.
struct TVWatchedMark: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Image(systemName: "checkmark.circle.fill")
            .font(theme.font(.caption))
            .foregroundStyle(MultiplexTokens.dark.canvas.color, MultiplexTokens.dark.textPrimary.color)
            .padding(theme.gap / 3)
            .accessibilityLabel("Watched")
            .accessibilityRemoveTraits(.isSelected)
    }
}

/// Ends a shelf the server has more of.
private struct TVSeeAllTile: View {
    let action: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button(action: action) {
            RoundedRectangle(cornerRadius: theme.tileRadius)
                .fill(theme.palette.surface2.color)
                .frame(width: TVFrame.poster, height: TVFrame.poster / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
                .overlay {
                    VStack(spacing: theme.gap / 2) {
                        Image(systemName: "square.grid.2x2").font(theme.font(.title))
                        Text("See All").font(theme.font(.caption).weight(.semibold))
                    }
                    .foregroundStyle(theme.palette.textPrimary.color)
                }
                .hoverEffect(.highlight)
        }
        .buttonStyle(.borderless)
    }
}

/// One of the server's hubs as a shelf.
struct TVHubShelf: View {
    let hub: SearchHub
    @Environment(AppModel.self) private var app
    @Environment(\.displayScale) private var displayScale

    var body: some View {
        TVShelf(hub.title, items: hub.items, onSeeAll: seeAll) { TVItemTile(item: $0, shape: .hub(for: $0)) }
            .task(id: pictures) { await PictureStore.shared.fetchAhead(pictures) }
    }

    /// All of the row, also what is past the edge.
    private var pictures: [URL] {
        hub.items.compactMap { item in
            let shape = MultiplexTile.Shape.hub(for: item)
            return app.artwork(ItemTile.artworkPath(for: item, shape: shape), width: TVFrame.tileWidth(for: shape) * displayScale, aspect: shape.aspect)
        }
    }

    private var seeAll: (() -> Void)? {
        guard hub.hasFullList, let key = hub.key else { return nil }
        return { app.router.push(.hub(title: hub.title, key: key)) }
    }
}

/// Answers the page's search for something to focus.
struct OffersFocus: ViewModifier {
    /// The choice that is in effect, where a list of choices opens.
    var isChosen = false
    /// Not view state: scrolling must not redraw every tile.
    private final class Place {
        var origin: CGPoint?
        /// A grid keeps tiles it scrolled away, which still say where they were last.
        var isShown = false
    }

    @State private var place = Place()
    @FocusState private var isFocused: Bool
    @Environment(TVStage.self) private var stage: TVStage?

    func body(content: Content) -> some View {
        content
            .focused($isFocused)
            .onGeometryChange(for: CGPoint.self) { $0.frame(in: .global).origin } action: { [place] in place.origin = $0 }
            .onAppear { show(true) }
            .onDisappear { show(false) }
            .onChange(of: isFocused) { _, now in
                let id = ObjectIdentifier(place)
                if now {
                    stage?.lastFocused = id
                    stage?.lastItem = TVFocus.item
                    stage?.isLastShown = true
                    stage?.holder = id
                } else if stage?.holder == id {
                    stage?.holder = nil
                }
            }
            .onChange(of: stage?.focusRequests) {
                guard let stage, place.isShown, let origin = place.origin, origin.x >= 0, origin.y >= 0 else { return }
                stage.offer(.init(origin: origin, wasLast: stage.lastFocused == ObjectIdentifier(place), isChosen: isChosen) { isFocused = true })
            }
    }

    private func show(_ isShown: Bool) {
        place.isShown = isShown
        if stage?.lastFocused == ObjectIdentifier(place) { stage?.isLastShown = isShown }
    }
}

/// Holds focus for content that is still loading; the page hands it to the first thing that arrives.
struct HoldsFocus: ViewModifier {
    /// Takes it from wherever it is.
    var asksForIt = false
    @FocusState private var isFocused: Bool
    @State private var isShown = false
    @Environment(AppModel.self) private var app

    func body(content: Content) -> some View {
        content
            .focusable()
            .focused($isFocused)
            .focusEffectDisabled()
            .onChange(of: isFocused) { _, now in
                if now { return app.router.awaitFocus() }
                Task {
                    try? await Task.sleep(for: .milliseconds(100))
                    // Still there without it: the viewer went elsewhere, and is not to be fetched back.
                    if isShown, !isFocused { _ = app.router.takeAwaitedFocus() }
                }
            }
            .onAppear { isShown = true }
            .onDisappear { isShown = false }
            .task {
                guard asksForIt else { return }
                // What takes its place has the focus too, however soon that is.
                app.router.awaitFocus()
                await TVFocus.settle()
                if !Task.isCancelled { isFocused = true }
            }
    }
}

/// Shelves that are still loading, down to the bottom edge. The first takes focus, so focus has somewhere to be.
struct TVSkeletonShelves: View {
    /// What the first shelf holds, which has the focus later.
    var first: MultiplexTile.Shape = .poster
    /// Lines of words under a tile.
    var captions = 0
    /// Where something else of the page stands right below.
    var count: Int?
    /// Whether the shelf has a name.
    var isTitled = true
    /// Not on the search page, where the keyboard has it.
    var takesFocus = true
    /// The app has just started, and the system would open the sidebar for want of anything else.
    var isFirstOfAll = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let poster = TVFrame.poster / CGFloat(MultiplexTile.Shape.poster.aspect.ratio)
        VStack(alignment: .leading, spacing: theme.gap) {
            ForEach(0..<(count ?? Skeletons.rows(filling: TVFrame.screenHeight, rowHeight: poster)), id: \.self) { row in
                if row > 0 { shelf(.poster) } else if takesFocus { shelf(first).modifier(HoldsFocus(asksForIt: isFirstOfAll)) } else { shelf(first) }
            }
        }
        .modifier(SkeletonLabel())
        .gap()
    }

    private func shelf(_ shape: MultiplexTile.Shape) -> some View {
        let width = TVFrame.tileWidth(for: shape)
        return VStack(alignment: .leading, spacing: theme.gap * 0.75) {
            if isTitled { SkeletonLine(font: theme.font(.body).weight(.bold), width: TVFrame.poster * 1.5) }
            HStack(spacing: TVFrame.gap) {
                ForEach(0..<Int((TVFrame.screenWidth / (width + TVFrame.gap)).rounded(.up)), id: \.self) { _ in
                    TVSkeletonTile(shape: shape, width: width, captions: captions)
                }
            }
        }
        .padding(.leading, TVFrame.inset)
        .frame(width: TVFrame.screenWidth, alignment: .leading)
        .clipped()
    }
}

/// A tile that is still loading, as tall as the real one with its words.
struct TVSkeletonTile: View {
    let shape: MultiplexTile.Shape
    let width: CGFloat
    var captions = 0
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            SkeletonBlock(height: width / CGFloat(shape.aspect.ratio))
            if captions > 0 {
                VStack(alignment: .leading, spacing: 0) {
                    ForEach(0..<captions, id: \.self) { line in
                        SkeletonLine(font: theme.font(.overline), width: line == 0 ? nil : width * 0.45)
                    }
                }
            }
        }
        .frame(width: width)
    }
}

/// Rows of a list that are still loading, with room for the small picture of a film in each.
struct TVSkeletonRows: View {
    /// Whether they are films or episodes, which have a picture.
    let hasPictures: Bool
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let picture = CGSize(width: TVFrame.menuItem, height: TVFrame.menuItem / CGFloat(MultiplexTile.Shape.poster.aspect.ratio))
        let height = hasPictures ? picture.height + theme.gap / 2 : TVFrame.menuItem
        VStack(spacing: 0) {
            ForEach(0..<Skeletons.rows(filling: TVFrame.screenHeight - TVFrame.shelfTop, rowHeight: height), id: \.self) { _ in
                HStack(spacing: theme.gap / 2) {
                    SkeletonBlock(width: theme.gap * 1.25, height: theme.size(.overline))
                    if hasPictures { SkeletonBlock(width: picture.width, height: picture.height) }
                    SkeletonLine(font: theme.font(.caption), width: TVFrame.copyWidth / 2)
                    Spacer(minLength: 0)
                }
                .frame(height: height)
            }
        }
        .padding(.horizontal, TVFrame.inset)
        .modifier(SkeletonLabel())
        .gap()
    }
}

/// The title block of a page that does not know yet what it will show.
private struct TVSkeletonTitle: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            SkeletonLine(font: theme.font(.display), width: TVFrame.copyWidth * 0.6)
            SkeletonLine(font: theme.font(.caption), width: TVFrame.copyWidth * 0.4)
            SkeletonLine(font: theme.font(.caption), width: TVFrame.copyWidth)
            SkeletonLine(font: theme.font(.caption), width: TVFrame.copyWidth * 0.8)
        }
        .frame(width: TVFrame.copyWidth, alignment: .leading)
        .padding(.leading, TVFrame.inset)
        .padding(.top, TVFrame.inset)
        .accessibilityHidden(true)
    }
}
#endif
