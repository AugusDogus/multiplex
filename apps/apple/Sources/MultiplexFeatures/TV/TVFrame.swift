#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI
import UIKit

/// Where things sit on the shared 10-foot page (`spec/design/tv.md`), in points of tvOS's fixed
/// 1920x1080 canvas.
enum TVFrame {
    private typealias Frame = MultiplexTokens.Primitive
    private static let tier = MultiplexTokens.capabilities(for: .tier2)

    static let inset = CGFloat(Frame.frameContentInsetPx)
    static let shelfTop = CGFloat(Frame.frameShelfTopPx)
    static let tabHeight = CGFloat(Frame.frameTabHeightPx)
    /// On the line of the system's sidebar button.
    static let tabTop = safe
    static let copyWidth = CGFloat(Frame.frameCopyMaxWidthPx)
    static let still = CGFloat(Frame.frameStillWidthPx)
    static let avatar = CGFloat(Frame.frameAvatarPx)
    static let action = CGFloat(Frame.frameActionButtonPx)
    static let panel = CGFloat(Frame.framePanelWidthPx)
    static let menuItem = CGFloat(Frame.frameMenuItemHeightPx)
    static let gridColumns = Frame.frameGridColumns
    static let screenWidth = CGFloat(tier.logicalWidth)
    static let screenHeight = CGFloat(tier.logicalHeight)
    static let gap = CGFloat(tier.posterGapPx)
    static let poster = CGFloat(tier.posterWidth)
    /// Title-safe edge, for chrome that sits outside the content column.
    static let safe = screenHeight * CGFloat(tier.safeAreaPct) / 100

    /// Width of a cell in a grid between the page's insets.
    static func columnWidth(columns: Int = gridColumns) -> CGFloat {
        (screenWidth - inset * 2 - gap * CGFloat(columns - 1)) / CGFloat(columns)
    }

    static func tileWidth(for shape: MultiplexTile.Shape) -> CGFloat {
        shape.aspect.ratio > 1.2 ? still : poster
    }
}

extension EnvironmentValues {
    /// How far down the notice about the server reaches on the right; 0 without one.
    @Entry var serverNoticeBottom: CGFloat = 0
    /// How much of the bottom the small music player takes; 0 without music.
    @Entry var musicBarRoom: CGFloat = 0
}

/// What a page's title block and backdrop describe: the focused item, or the page's own.
struct TVSpotlight: Equatable {
    var title: String
    var subtitle: String?
    var facts: [String] = []
    var credit: String?
    var summary: String?
    var titleArt: URL?
    var backdrop: URL?
}

extension AppModel {
    /// The picture at `path` as it stands behind a page.
    func backdrop(_ path: String?, from source: VerifiedServer? = nil) -> URL? {
        artwork(path, pixelWidth: Int(TVFrame.screenWidth), pixelHeight: Int(TVFrame.screenHeight), isBackground: true, from: source)
    }

    /// `item` as a title block and backdrop.
    func spotlight(for item: MediaItem, on source: VerifiedServer? = nil) -> TVSpotlight {
        let item = source == nil || source == server ? placed(item) : item
        let runtime = item.type == "episode" || item.type == "movie" ? item.timeLeft : nil
        let facts = item.detailFacts.map { $0 == item.runtimeLabel ? (runtime ?? $0) : $0 }
        return TVSpotlight(
            title: item.detailTitle,
            subtitle: item.detailSubtitle ?? (["album", "track"].contains(item.type) ? item.parentTitle : nil),
            facts: facts + [item.ratingPercent].compactMap { $0 },
            credit: item.directedBy,
            summary: item.summary,
            titleArt: artwork(item.titleArtPath, pixelWidth: Int(TVFrame.copyWidth), pixelHeight: Int(TVTitleBlock.artHeight), from: source),
            backdrop: backdrop(item.backdropPath, from: source)
        )
    }
}

@MainActor
enum TVFocus {
    /// Whether the system has focus on anything.
    static var isSomewhere: Bool { system.map { $0.focusedItem != nil } ?? true }

    static var item: (any UIFocusItem)? { system?.focusedItem }

    private static var system: UIFocusSystem? {
        UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first?.focusSystem
    }

    /// Waits until the system has placed focus by itself and left it there for a moment. At the start it opens the
    /// sidebar, and focus that is taken while that still slides in leaves it where nothing opens it any more.
    static func settle() async {
        var steady = 0
        for _ in 0..<60 where steady < 12 {
            try? await Task.sleep(for: .milliseconds(50))
            steady = isSomewhere ? steady + 1 : 0
        }
    }

    /// Puts focus on the keyboard of the search page on screen, which SwiftUI has no way to ask for here.
    static func goToSearchField() {
        let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first
        guard let root = scene?.keyWindow?.rootViewController, let search = search(in: root) else { return }
        // Left to itself, its focus goes to what it found.
        let results = search.preferredFocusEnvironments.compactMap { ($0 as? UIViewController)?.view ?? $0 as? UIView }
        func keys(in view: UIView) -> UIView? {
            if results.contains(view) { return nil }
            return view.canBecomeFocused ? view : view.subviews.lazy.compactMap(keys).first
        }
        guard let keys = keys(in: search.view) else { return }
        // Nobody gives up focus here for being asked. It goes once there is nowhere else for it.
        results.forEach { $0.isUserInteractionEnabled = false }
        search.setNeedsFocusUpdate()
        scene?.focusSystem?.requestFocusUpdate(to: keys)
        scene?.focusSystem?.updateFocusIfNeeded()
        results.forEach { $0.isUserInteractionEnabled = true }
    }

    private static func search(in controller: UIViewController) -> UISearchController? {
        if let found = controller as? UISearchController { return found }
        return (controller.children + [controller.presentedViewController].compactMap { $0 }).lazy.compactMap(search).first
    }
}

/// The page's title block and backdrop follow whatever last reported focus. It also hands out focus
/// when what had it is gone, which tvOS otherwise leaves nowhere.
@MainActor
@Observable
final class TVStage {
    private(set) var spotlight: TVSpotlight?
    @ObservationIgnored var lastFocused: ObjectIdentifier?
    /// What the system calls that one, and whether it is still on the page.
    @ObservationIgnored weak var lastItem: (any UIFocusItem)?
    @ObservationIgnored var isLastShown = true
    /// What has it now, of all that can be given it.
    @ObservationIgnored var holder: ObjectIdentifier?
    /// The shelf with focus, which its page scrolls into place.
    var shelf: String?
    /// The row of a list with focus.
    @ObservationIgnored var row: String?
    /// Every tile on screen answers a new request with `offer`.
    private(set) var focusRequests = 0
    @ObservationIgnored private var offers: [Offer] = []

    struct Offer {
        let origin: CGPoint
        /// It is the one that had focus last.
        let wasLast: Bool
        /// It is the choice in effect.
        let isChosen: Bool
        let take: () -> Void
    }

    /// Gives focus to the choice in effect, else back to what had it last. The system has by then put it
    /// on the first row of a list that just opened. `fromTop`, or when there is neither, it goes to
    /// whatever is nearest the page's top left.
    func requestFocus(fromTop: Bool = false) async {
        offers = []
        // A page that has just been filled can take a moment until its first tile is there.
        for _ in 0..<10 where offers.isEmpty {
            focusRequests += 1
            try? await Task.sleep(for: .milliseconds(50))
        }
        let first = offers.min { ($0.origin.y, $0.origin.x) < ($1.origin.y, $1.origin.x) }
        (fromTop ? first : offers.first(where: \.isChosen) ?? offers.first(where: \.wasLast) ?? first)?.take()
        offers = []
    }

    func offer(_ offer: Offer) { offers.append(offer) }

    func show(_ next: TVSpotlight) {
        if spotlight != next { spotlight = next }
    }
}

/// The whole screen, whatever the system keeps for itself around it.
struct TVScreen<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        // Laid over a color so it hangs from the screen's top left corner. By itself, a page of fixed
        // height is centered in whatever the system leaves, which is shorter than the screen.
        theme.palette.canvas.color
            .overlay(alignment: .topLeading) {
                ZStack(alignment: .topLeading) { content() }
                    .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight, alignment: .topLeading)
            }
            .ignoresSafeArea()
    }
}

/// Every page: the ambient backdrop with the page's content over it, edge to edge.
struct TVPage<Content: View>: View {
    /// Shown until something on the page takes the stage.
    var resting: TVSpotlight?
    /// The page is about one thing, whatever on it has focus.
    var isPinned = false
    var dimming = TVDimming.none
    @ViewBuilder let content: (TVSpotlight?) -> Content
    @State private var stage = TVStage()
    @State private var isShown = false

    var body: some View {
        let shown = isPinned ? resting : stage.spotlight ?? resting
        TVScreen {
            TVAmbient(url: shown?.backdrop, dimming: dimming)
            content(shown)
        }
        .environment(stage)
        .onAppear { isShown = true }
        .onDisappear { isShown = false }
        .task(id: isShown) { if isShown { await keepFocus() } }
    }

    /// Focus can end up nowhere, after the player closes or a refresh replaces the focused tile, and
    /// then the next Back leaves the app. tvOS does not say so reliably, so the page looks.
    private func keepFocus() async {
        var wasLost = false
        while !Task.isCancelled {
            do { try await Task.sleep(for: .milliseconds(400)) } catch { return }
            // The system goes on naming a tile that was deleted from its own menu.
            let isOnGone = !stage.isLastShown && stage.lastItem != nil && stage.lastItem === TVFocus.item
            let isLost = !TVFocus.isSomewhere || isOnGone
            if isLost, wasLost { await stage.requestFocus() }
            wasLost = isLost
        }
    }
}

/// Where the picture behind a page is dimmed, so that the quietest words read on it however bright it is.
enum TVDimming {
    case none
    /// Everywhere: names of tiles stand all over it.
    case page
    /// Under the rows of a list.
    case belowTitle
}

/// The focused item's backdrop, top right, fading into the canvas; its own color tints the rest, a
/// little stronger toward the far corner.
struct TVAmbient: View {
    let url: URL?
    var dimming = TVDimming.none
    @State private var shown: Loaded?
    @Environment(\.pictureRound) private var round
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private struct Loaded: Equatable {
        let url: URL
        let image: UIImage
        let color: AmbientColor?
    }

    /// Focus passes over items on its way somewhere; only where it rests changes the picture.
    private static let settle = Duration.milliseconds(250)
    private static let widthShare: CGFloat = 0.72

    var body: some View {
        let canvas = theme.palette.canvas.color
        ZStack(alignment: .topTrailing) {
            canvas
            if let shown {
                ZStack(alignment: .topTrailing) {
                    if let color = shown.color {
                        let tint = Color(red: color.red, green: color.green, blue: color.blue)
                        let strong = MultiplexTokens.Primitive.frameAmbientTint
                        LinearGradient(colors: [tint.opacity(strong / 3), tint.opacity(strong)], startPoint: .topLeading, endPoint: .bottomTrailing)
                    }
                    picture(shown.image)
                    dimmed
                }
                .id(shown.url)
                .transition(.opacity)
            }
        }
        .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight)
        .clipped()
        .accessibilityHidden(true)
        .allowsHitTesting(false)
        .task(id: PictureRequest(url: url, round: round)) {
            if shown != nil { try? await Task.sleep(for: Self.settle) }
            guard !Task.isCancelled else { return }
            var next: Loaded?
            if let url {
                if shown?.url == url { return }
                if let image = await TVImage.load(url) { next = Loaded(url: url, image: image, color: AmbientColor(rgba: image.sample)) }
            }
            guard !Task.isCancelled, next != shown else { return }
            withAnimation(reduceMotion ? nil : .easeInOut(duration: 0.4)) { shown = next }
        }
    }

    @ViewBuilder private var dimmed: some View {
        let palette = theme.palette
        let shade = palette.canvas.color.opacity(Contrast.dimming(ground: palette.canvas.green, wordOpacity: palette.textSecondary.alpha))
        switch dimming {
        case .none: EmptyView()
        case .page: shade
        case .belowTitle:
            VStack(spacing: 0) {
                LinearGradient(colors: [shade.opacity(0), shade], startPoint: .center, endPoint: .bottom)
                    .frame(height: TVFrame.shelfTop - TVFrame.gap)
                shade
            }
        }
    }

    private func picture(_ image: UIImage) -> some View {
        Image(uiImage: image)
            .resizable()
            .scaledToFill()
            .frame(width: TVFrame.screenWidth * Self.widthShare, height: TVFrame.screenHeight * Self.widthShare)
            .clipped()
            .mask {
                LinearGradient(colors: [.clear, .black.opacity(0.55), .black], startPoint: .leading, endPoint: UnitPoint(x: 0.75, y: 0.5))
            }
            .mask {
                LinearGradient(stops: [.init(color: .black, location: 0.35), .init(color: .clear, location: 1)], startPoint: .top, endPoint: .bottom)
            }
    }
}

enum TVImage {
    static func load(_ url: URL) async -> UIImage? {
        switch await PictureStore.shared.picture(url, pixels: url.pictureSize ?? CGSize(width: TVFrame.screenWidth, height: TVFrame.screenHeight)) {
        case let .picture(image), let .stand(image): image
        case .missing, .failed: nil
        }
    }
}

/// A picture to load, again each time the server is back.
private struct PictureRequest: Equatable {
    let url: URL?
    let round: Int
}

/// Title art or title, one facts line, and up to three lines of summary.
struct TVTitleBlock: View {
    let spotlight: TVSpotlight
    var showsCredit = false
    @Environment(\.multiplexTheme) private var theme

    /// The tallest title art gets; two lines of the display face take about as much.
    static let artHeight = TVFrame.copyWidth / 5.5

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            TVTitleArt(title: spotlight.title, url: spotlight.titleArt)
            if let subtitle = spotlight.subtitle, !subtitle.isEmpty {
                Text(subtitle)
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
            }
            if !spotlight.facts.isEmpty {
                Text(spotlight.facts.joined(separator: "   "))
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
            if let summary = spotlight.summary, !summary.isEmpty {
                Text(summary)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(3)
                    .lineSpacing(theme.gap / 8)
            }
            if showsCredit, let credit = spotlight.credit {
                Text(credit)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
            }
        }
        .frame(width: TVFrame.copyWidth, alignment: .leading)
        .accessibilityElement(children: .combine)
    }
}

/// The title as the server's artwork, or in type when there is none or it does not load.
private struct TVTitleArt: View {
    let title: String
    let url: URL?
    @State private var art: UIImage?
    @State private var failed = false
    @Environment(\.pictureRound) private var round
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Group {
            if url == nil || failed {
                Text(title)
                    .font(theme.font(.display))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
                    .minimumScaleFactor(0.7)
            } else {
                Color.clear
                    .frame(height: TVTitleBlock.artHeight)
                    .overlay(alignment: .bottomLeading) {
                        if let art { Image(uiImage: art).resizable().scaledToFit() }
                    }
            }
        }
        .accessibilityElement(children: .ignore)
        .accessibilityLabel(title)
        .accessibilityAddTraits(.isHeader)
        .onChange(of: url) {
            art = nil
            failed = false
        }
        .task(id: PictureRequest(url: url, round: round)) {
            guard let url, art == nil else { return }
            let loaded = await TVImage.load(url)
            guard !Task.isCancelled else { return }
            art = loaded
            failed = loaded == nil
        }
    }
}

/// The pill of sibling views above the title block. Resting on a tab shows it, as tvOS tabs do.
struct TVTabs<Value: Hashable>: View {
    let tabs: [(value: Value, label: String)]
    @Binding var selection: Value
    @FocusState private var focused: Value?
    @Environment(\.multiplexTheme) private var theme

    private static var settle: Duration { .milliseconds(200) }

    var body: some View {
        ScrollViewReader { scroller in
            ScrollView(.horizontal) {
                HStack(spacing: theme.gap / 4) {
                    ForEach(tabs, id: \.value) { tab in
                        Button(tab.label) { selection = tab.value }
                            .buttonStyle(TVTabStyle(isSelected: selection == tab.value))
                            .focused($focused, equals: tab.value)
                            .accessibilityAddTraits(selection == tab.value ? .isSelected : [])
                            .id(tab.value)
                    }
                }
            }
            .scrollIndicators(.hidden)
            // Centered while they fit; the system's sidebar button has the top left corner.
            .defaultScrollAnchor(.center, for: .alignment)
            .onAppear { scroller.scrollTo(selection, anchor: .center) }
        }
        .frame(width: TVFrame.screenWidth - TVFrame.poster * 3, height: TVFrame.tabHeight)
        // More tabs than fit fade out instead of ending mid-letter.
        .mask {
            LinearGradient(
                stops: [.init(color: .clear, location: 0), .init(color: .black, location: 0.04), .init(color: .black, location: 0.96), .init(color: .clear, location: 1)],
                startPoint: .leading, endPoint: .trailing
            )
        }
        .frame(width: TVFrame.screenWidth)
        .padding(.top, TVFrame.tabTop)
        .focusSection()
        .defaultFocus($focused, selection, priority: .userInitiated)
        .task(id: focused) {
            guard let focused, focused != selection else { return }
            try? await Task.sleep(for: Self.settle)
            if !Task.isCancelled { selection = focused }
        }
    }
}

private struct TVTabStyle: ButtonStyle {
    let isSelected: Bool

    func makeBody(configuration: Configuration) -> some View { Label(configuration: configuration, isSelected: isSelected) }

    private struct Label: View {
        let configuration: Configuration
        let isSelected: Bool
        @Environment(\.isFocused) private var isFocused
        @Environment(\.multiplexTheme) private var theme

        var body: some View {
            configuration.label
                .font(theme.font(.overline).weight(.semibold))
                .foregroundStyle(isFocused ? theme.palette.onAccent.color : isSelected ? theme.palette.textPrimary.color : theme.palette.textSecondary.color)
                .lineLimit(1)
                .padding(.horizontal, theme.gap * 0.75)
                .frame(height: TVFrame.tabHeight)
                .background(isFocused ? theme.palette.accent.color : theme.palette.textPrimary.color.opacity(isSelected ? 0.16 : 0), in: Capsule())
                .animation(MultiplexMotion.press, value: isFocused)
        }
    }
}

/// Menu / Back on a scrolled page returns to its top, focus and all. At the top the system opens the
/// sidebar.
private struct BackToTop: ViewModifier {
    @Binding var position: ScrollPosition
    let isLoading: Bool
    @Environment(AppModel.self) private var app
    @State private var isScrolled = false
    @Environment(TVStage.self) private var stage: TVStage?

    /// Long enough for the first row to be back on screen, where focus can land on it.
    private static let scroll = Duration.milliseconds(350)

    func body(content: Content) -> some View {
        content
            .scrollPosition($position)
            .onScrollGeometryChange(for: Bool.self) { $0.contentOffset.y > 1 } action: { _, now in isScrolled = now }
            .onChange(of: isLoading) { takeFocus() }
            .onAppear(perform: takeFocus)
            .onBack(when: isScrolled) {
                withAnimation { position.scrollTo(edge: .top) }
                Task {
                    // Focus that lands on the way would hold the page there.
                    for _ in 0..<10 {
                        try? await Task.sleep(for: Self.scroll)
                        if !isScrolled { break }
                    }
                    await stage?.requestFocus(fromTop: true)
                }
            }
    }

    /// Focus sat on a placeholder, or on a card, that is now gone: the first real item takes it.
    private func takeFocus() {
        guard !isLoading, app.router.isFocusAwaited else { return }
        Task {
            await TVFocus.settle()
            // While the app starts, the sidebar can still open over the page, and the system builds the page twice
            // and drops the first: that one never gets focus, and leaves it to the other.
            for _ in 0..<5 where app.router.isFocusAwaited {
                await stage?.requestFocus(fromTop: true)
                try? await Task.sleep(for: .milliseconds(200))
                if stage?.holder != nil { break }
            }
            _ = app.router.takeAwaitedFocus()
        }
    }
}

extension View {
    func backToTop(_ position: Binding<ScrollPosition>, isLoading: Bool) -> some View {
        modifier(BackToTop(position: position, isLoading: isLoading))
    }

    /// Runs `action` for Menu / Back while `isActive`; otherwise the system handles it.
    func onBack(when isActive: Bool, perform action: @escaping () -> Void) -> some View {
        onExitCommand(perform: isActive ? action : nil)
    }
}
#endif
