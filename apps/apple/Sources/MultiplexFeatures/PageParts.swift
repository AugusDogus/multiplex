#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

extension AppModel {
    /// The photo of a friend, or of the signed-in user.
    func photo(ofUser id: Int) -> URL? {
        if id == session?.user.id { return profilePhoto(session?.user.thumb) }
        return profilePhoto(friends.first { $0.id == id }?.thumb)
    }
}

/// Tells the notice about the server what the page says of it, for as long as that shows.
private struct Marked: ViewModifier {
    let mark: AppModel.Mark
    let isThere: Bool
    @State private var id = UUID()
    @State private var isShown = false
    @Environment(AppModel.self) private var app

    func body(content: Content) -> some View {
        content
            .onAppear { isShown = true }
            .onDisappear {
                isShown = false
                app.set(nil, of: id)
            }
            .onChange(of: isThere && isShown, initial: true) { _, now in app.set(now ? mark : nil, of: id) }
    }
}

extension View {
    /// Whether this stands where something of the page is not here yet.
    func gap(_ isThere: Bool = true) -> some View { modifier(Marked(mark: .gap, isThere: isThere)) }
}

/// What VoiceOver says of a skeleton.
struct SkeletonLabel: ViewModifier {
    @Environment(AppModel.self) private var app

    func body(content: Content) -> some View {
        content
            .accessibilityElement()
            .accessibilityLabel(app.skeletonLabel)
    }
}

/// Grey shapes the size of what is loading. They stand still while the server is away.
struct SkeletonBlock: View {
    var width: CGFloat? = nil
    /// `nil` fills the height it is given.
    var height: CGFloat? = nil
    @State private var isDim = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        RoundedRectangle(cornerRadius: theme.tileRadius)
            .fill(theme.palette.surface3.color)
            .frame(width: width, height: height)
            .opacity(isDim ? MultiplexTokens.Primitive.sheetScrimOpacity : 1)
            .onChange(of: app.watch.away != nil || reduceMotion, initial: true) { _, isStill in
                withAnimation(isStill ? .default : .easeInOut(duration: 0.9).repeatForever(autoreverses: true)) { isDim = !isStill }
            }
            .accessibilityHidden(true)
    }
}

/// A line of words that is still loading, as tall as one in `font`.
struct SkeletonLine: View {
    let font: Font
    /// `nil` fills the width it is given.
    var width: CGFloat? = nil
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Text(verbatim: " ")
            .font(font)
            .frame(maxWidth: width ?? .infinity)
            .hidden()
            .overlay { SkeletonBlock().padding(.vertical, theme.gap / 6) }
    }
}

/// A part of a page that could not load, with a way to try again. While the server is away the page's own
/// shapes stand there instead: the notice says why, and what is missing comes by itself.
struct LoadFailure<Shapes: View>: View {
    let problem: Problem
    let retry: () -> Void
    @ViewBuilder let shapes: () -> Shapes
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        if app.isExplained(problem) {
            shapes().gap()
        } else {
            FailureWords(problem: problem, retry: retry)
                .padding(.horizontal, theme.edgeInset)
                .frame(maxWidth: .infinity)
        }
    }
}

/// What went wrong, and a way to try again.
private struct FailureWords: View {
    let problem: Problem
    let retry: () -> Void
    @State private var showsDetails = false
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            Text(problem.message.keepingLastWordsTogether)
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textPrimary.color)
                .fixedSize(horizontal: false, vertical: true)
            HStack(spacing: FailurePlace.spacing(theme)) {
                Button(ReachCopy.tryAgain, action: retry)
                    #if os(tvOS)
                    .modifier(OffersFocus())
                    #endif
                if problem.details != nil { DetailsButton(isOpen: $showsDetails) }
            }
            .multiplexButton()
            if showsDetails, let details = problem.details { DetailsText(details) }
        }
        .multilineTextAlignment(.center)
        .frame(maxWidth: FailurePlace.width(theme))
    }
}

private enum FailurePlace {
    /// Lines longer than this are hard to read in the middle of a wide page.
    static func width(_ theme: MultiplexTheme) -> CGFloat {
        #if os(tvOS)
        TVFrame.copyWidth
        #else
        theme.posterWidth * 2.4
        #endif
    }

    /// Between buttons. The lift of a focused one on Apple TV takes some of it.
    static func spacing(_ theme: MultiplexTheme) -> CGFloat {
        #if os(tvOS)
        theme.gap
        #else
        theme.gap / 2
        #endif
    }
}

/// A page with nothing to show, which says why in the middle of its space.
struct PageFailure: View {
    /// What kept it from loading; `nil` when only the server is away.
    let problem: Problem?
    let retry: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Group {
            if let state = app.watch.away, problem.map(app.isExplained) ?? true {
                away(state).modifier(Marked(mark: .words, isThere: true))
            } else if let problem {
                FailureWords(problem: problem, retry: retry)
            }
        }
        #if os(tvOS)
        .frame(width: TVFrame.screenWidth, height: TVFrame.screenHeight)
        #else
        .padding(.horizontal, theme.edgeInset)
        .frame(maxWidth: .infinity)
        // The page's header and the bar at the bottom take the rest.
        .containerRelativeFrame(.vertical) { height, _ in height * 0.8 }
        #endif
    }

    private func away(_ state: Reaching) -> some View {
        VStack(spacing: theme.gap) {
            VStack(spacing: theme.gap / 2) {
                Text(state.title)
                    .font(theme.font(.title))
                    .accessibilityAddTraits(.isHeader)
                Text((app.connectivity.isOffline ? ReachCopy.noNetwork : state.why).keepingLastWordsTogether)
                    .font(theme.font(.body))
                    .fixedSize(horizontal: false, vertical: true)
                NextTry(state: state)
                    .font(theme.font(.caption))
            }
            .foregroundStyle(theme.palette.textPrimary.color)
            .frame(maxWidth: FailurePlace.width(theme))
            ViewThatFits(in: .horizontal) {
                HStack(spacing: FailurePlace.spacing(theme)) { buttons }
                VStack(spacing: theme.gap / 2) { buttons }
            }
        }
        .multilineTextAlignment(.center)
        .onAppear { AccessibilityNotification.Announcement(state.title).post() }
    }

    @ViewBuilder private var buttons: some View {
        Button(ReachCopy.tryAgain) { app.viewerAsks() }
            .multiplexButton(prominent: true)
            #if os(tvOS)
            .modifier(OffersFocus())
            #endif
        Button(ReachCopy.chooseServer) { app.router.sheet = .servers }
            .multiplexButton()
        if app.hasOfflineDownloads {
            Button(ReachCopy.offlineDownloads) { app.showDownloads() }
                .multiplexButton()
        }
    }
}

/// Shows or hides the technical side of a problem.
struct DetailsButton: View {
    @Binding var isOpen: Bool

    var body: some View {
        Button(isOpen ? "Hide Details" : "Details") { isOpen.toggle() }
    }
}

/// What a viewer can pass on when they ask for help.
struct DetailsText: View {
    let details: String
    @Environment(\.multiplexTheme) private var theme

    init(_ details: String) { self.details = details }

    var body: some View {
        let text = Text(details)
            .font(theme.fineFont)
            .foregroundStyle(theme.palette.textSecondary.color)
        #if os(iOS)
        text.textSelection(.enabled)
        #else
        text
        #endif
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
    let isBusy: Bool
    @Environment(\.multiplexTheme) private var theme

    init(_ title: String, _ symbol: String, isBusy: Bool = false) {
        self.title = title
        self.symbol = symbol
        self.isBusy = isBusy
    }

    var body: some View {
        HStack(spacing: theme.gap / 3) {
            // VoiceOver reads the title alone, and a checkmark would add that the button is selected.
            if isBusy { ButtonSpinner() } else { Image(systemName: symbol).accessibilityHidden(true) }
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

extension MultiplexTile.Shape {
    /// Hubs show posters throughout; only square art and photos keep their own shape.
    static func hub(for item: MediaItem) -> MultiplexTile.Shape {
        switch item.type {
        case "artist", "album", "track": .album
        case "photo", "photoalbum": .photo
        case "clip": .still
        default: .poster
        }
    }
}
#endif
