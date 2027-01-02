#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Sign-in, a server that does not answer and error states. `ready` is the platform's shell, which also stands
/// there, with skeletons, while the server is asked.
public struct MultiplexRootView<Ready: View>: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase
    let ready: () -> Ready

    public init(@ViewBuilder ready: @escaping () -> Ready) {
        self.ready = ready
    }

    public var body: some View {
        Group {
            switch app.phase {
            // One case for all of them, or the shell would start over when the server answers.
            case .restoring where app.isWaiting, .reaching where app.isWaiting, .ready:
                ready()
                    #if os(tvOS)
                    .overlay(alignment: .bottom) {
                        VStack(spacing: 0) {
                            NoticeBanner()
                            ConfirmationBanner()
                        }
                    }
                    #endif
            case .restoring:
                Color.clear
            case .signedOut, .signingIn:
                SignInView(isBusy: app.phase != .signedOut)
                    // At the bottom of the screen, clear of the card.
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .overlay(alignment: .bottom) { NoticeBanner() }
            case let .reaching(state):
                ReachView(state: state)
                    .frame(maxWidth: .infinity, maxHeight: .infinity)
                    .overlay(alignment: .bottom) { NoticeBanner() }
            case let .linking(code, link):
                LinkCodeView(code: code, link: link)
            case let .failed(error):
                FailureView(problem: Problem(error))
            }
        }
        .environment(\.pictureRound, app.serverReturns)
        .task { await app.start() }
        .onChange(of: scenePhase, initial: true) { _, phase in
            app.downloads.follow(phase)
            if phase == .active {
                app.viewerAsks()
                app.tryAgain()
            }
        }
    }
}

/// The card that is there until somebody is signed in. Only its button changes while Plex's page is being asked for or
/// open; a press then opens that page again.
struct SignInView: View {
    var isBusy = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase

    var body: some View {
        SignInCard {
            VStack(spacing: theme.gap / 3) {
                Text(AppleScreenCopy.welcome)
                    .font(theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Text(AppleScreenCopy.welcomeDetail)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .multilineTextAlignment(.center)
            Button(action: press) {
                Text(AppleScreenCopy.signInButton)
                    #if os(iOS)
                    .frame(maxWidth: .infinity)
                    #else
                    // A focused label can measure narrower than it draws, which cuts it short.
                    .fixedSize()
                    #endif
                    // The hidden label keeps the button's size while the spinner stands in for it.
                    .opacity(isBusy ? 0 : 1)
                    .overlay { if isBusy { ProgressView().tint(theme.palette.onAccent.color).accessibilityLabel(waiting) } }
            }
            .multiplexButton(prominent: true)
            #if os(iOS)
            VStack(spacing: theme.gap / 4) {
                Text("By signing in, you agree to [Plex's Terms of Service](\(PlexAccountPage.terms.absoluteString)) and [Plex's Privacy Policy](\(PlexAccountPage.privacy.absoluteString)).")
                Text(AppleScreenCopy.notAffiliated)
            }
            .font(theme.fineFont)
            .foregroundStyle(theme.palette.textSecondary.color)
            .tint(theme.palette.textPrimary.color)
            .multilineTextAlignment(.center)
            #endif
        }
        .onChange(of: scenePhase) { _, phase in
            if phase == .active { app.signInReturned() }
        }
    }

    private var waiting: String {
        if case .signingIn(page: _?) = app.phase { AppleScreenCopy.signInWaiting } else { AppleScreenCopy.signInRequesting }
    }

    private func press() {
        switch app.phase {
        #if os(iOS)
        case let .signingIn(page?): app.openSignInPage(page)
        #endif
        case .signingIn: break
        default: app.beginSignIn()
        }
    }
}

extension View {
    /// Asks before signing out, and says what that takes along.
    func asksToSignOut(_ isAsking: Binding<Bool>) -> some View { modifier(SignOutQuestion(isAsking: isAsking)) }
}

private struct SignOutQuestion: ViewModifier {
    @Binding var isAsking: Bool
    @Environment(AppModel.self) private var app

    func body(content: Content) -> some View {
        content.alert(AppleScreenCopy.signOutQuestion, isPresented: $isAsking) {
            Button(AppleScreenCopy.signOut, role: .destructive) {
                app.router.sheet = nil
                app.signOut()
            }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text(AppleScreenCopy.signOutDetail(user: app.signedIn?.user.title))
        }
    }
}

/// The card the signed-out screens and the wait for a server sit on, under the logo.
struct SignInCard<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius)
        VStack(spacing: theme.gap * 1.2) {
            MultiplexLogo(size: theme.size(.title))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(theme.gap * 0.7)
                .background(theme.palette.surface3.color, in: RoundedRectangle(cornerRadius: theme.sheetRadius * 0.75))
            content()
        }
        .padding(theme.gap * 1.6)
        .frame(maxWidth: theme.posterWidth * 2.4)
        .background(theme.palette.surface1.color, in: shape)
        .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
        .padding(theme.edgeInset)
    }
}

struct LinkCodeView: View {
    let code: String
    let link: URL
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.openURL) private var openURL

    var body: some View {
        let address = AppleScreenCopy.linkAddress(link)
        SignInCard {
            Text(AppleScreenCopy.linkPrompt(address: address))
                .font(theme.font(.body))
                .foregroundStyle(theme.palette.textSecondary.color)
                .multilineTextAlignment(.center)
            codeLabel
            #if os(iOS)
            Button(AppleScreenCopy.linkButton(address: address)) {
                UIPasteboard.general.string = code
                openURL(link)
            }
            .multiplexButton(prominent: true)
            #endif
            ProgressView()
                .accessibilityLabel(AppleScreenCopy.linkWaiting)
            Button("Cancel", role: .cancel) { app.cancelSignIn() }
                .multiplexButton()
        }
    }

    @ViewBuilder
    private var codeLabel: some View {
        let label = Text(code)
            .font(theme.font(.display).monospaced())
            .foregroundStyle(theme.palette.accent.color)
            .accessibilityLabel("Code \(code.map(String.init).joined(separator: " "))")
        #if os(tvOS)
        label
        #else
        label.textSelection(.enabled)
        #endif
    }
}

struct FailureView: View {
    let problem: Problem
    @State private var showsDetails = false
    @State private var isSigningOut = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            Image(systemName: "exclamationmark.triangle.fill")
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.warning.color)
            Text(problem.message)
                .font(theme.font(.body))
                .multilineTextAlignment(.center)
            HStack(spacing: theme.gap) {
                Button("Try Again") { Task { await app.start() } }
                if problem.details != nil { DetailsButton(isOpen: $showsDetails) }
                Button(AppleScreenCopy.signOut, role: .destructive) { isSigningOut = true }
            }
            .multiplexButton()
            if showsDetails, let details = problem.details { DetailsText(details) }
        }
        .asksToSignOut($isSigningOut)
        .padding(theme.edgeInset)
    }
}

/// Cold-start airplane-mode shell hosting offline `DownloadsView` and `PlayerScreen`
/// without requiring `plex.tv` or PMS connectivity.
struct OfflineDownloadsCover: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        @Bindable var player = app.player
        pages
        .fullScreenCover(isPresented: $player.isFullScreen, onDismiss: dismissedPlayer) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    #if os(tvOS)
    /// The system draws a toolbar's buttons as smears here.
    private var pages: some View {
        TVDownloadsView(title: "Offline Downloads", entries: app.downloads.completedEntries) {
            Button(ReachCopy.tryAgain, action: tryAgain)
            Button("Close", action: dismiss)
        }
        .onExitCommand(perform: dismiss)
    }
    #else
    private var pages: some View {
        NavigationStack {
            DownloadsView(isOffline: true)
                .safeAreaInset(edge: .bottom) {
                    if app.player.hasMiniPlayer {
                        MiniPlayer()
                            .multiplexGlass(in: Capsule(), interactive: true)
                            .padding(.horizontal, theme.edgeInset)
                    }
                }
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Close", action: dismiss)
                    }
                    ToolbarItem(placement: .confirmationAction) {
                        Button(ReachCopy.tryAgain, action: tryAgain)
                    }
                }
        }
    }
    #endif

    private func tryAgain() {
        app.tryAgain()
        dismiss()
    }

    private func dismissedPlayer() {
        if case .video = app.player.presentation, !app.player.isMinimized { app.closePlayer() }
    }
}

/// Says briefly that something the viewer asked for is done.
struct ConfirmationBanner: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private static let readingTime = Duration.seconds(3)

    var body: some View {
        if let message = app.confirmation {
            Label {
                Text(message)
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
            } icon: {
                Image(systemName: "checkmark.circle.fill")
                    .foregroundStyle(theme.palette.syncActive.color)
                    .accessibilityHidden(true)
            }
            .font(theme.font(.overline))
            .padding(.horizontal, theme.gap * 0.8)
            .padding(.vertical, theme.gap * 0.45)
            .multiplexGlass(in: Capsule())
            .padding(.horizontal, theme.edgeInset)
            .padding(.vertical, theme.gap / 3)
            .transition(.opacity)
            .task(id: message) {
                AccessibilityNotification.Announcement(message).post()
                try? await Task.sleep(for: Self.readingTime)
                if !Task.isCancelled { app.confirmation = nil }
            }
        }
    }
}

struct NoticeBanner: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    #if os(tvOS)
    private static let readingTime = Duration.seconds(8)
    #else
    @State private var showsDetails = false
    #endif

    private var problem: Problem? {
        app.notice ?? app.room.notMade ?? app.room.error.map { Problem($0) } ?? app.player.error.map { Problem($0) }
    }

    var body: some View {
        if let problem {
            HStack(spacing: theme.gap / 2) {
                Image(systemName: "info.circle.fill")
                    .foregroundStyle(theme.palette.warning.color)
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    Text(problem.message)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    #if os(iOS)
                    if let details = problem.details {
                        if showsDetails { DetailsText(details) }
                        DetailsButton(isOpen: $showsDetails)
                            .font(theme.font(.caption).weight(.semibold))
                            .foregroundStyle(theme.palette.textPrimary.color)
                            .buttonStyle(.plain)
                    }
                    #endif
                }
                .multilineTextAlignment(.leading)
                #if os(iOS)
                Spacer(minLength: 0)
                Button {
                    app.dismissNotice()
                } label: {
                    Image(systemName: "xmark")
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .padding(theme.gap / 3)
                        .contentShape(Circle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel("Dismiss notice")
                #endif
            }
            .padding(.horizontal, theme.gap)
            .padding(.vertical, theme.gap / 2)
            .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
            .padding(.horizontal, theme.edgeInset)
            .padding(.top, theme.gap / 3)
            .padding(.bottom, theme.gap / 4)
            #if os(iOS)
            .transition(.move(edge: .top).combined(with: .opacity))
            .onChange(of: problem) { showsDetails = false }
            #else
            // Nothing on it to press: a remote would have to find its way there and back.
            .transition(.opacity)
            .task(id: problem.message) {
                try? await Task.sleep(for: Self.readingTime)
                if !Task.isCancelled { app.dismissNotice() }
            }
            #endif
        }
    }
}

/// Tile for any Plex item, sized and requested at the tile's pixel width. Episodes shown as
/// posters (compact Continue Watching) present the show poster, show title and `S1 · E1`.
struct ItemTile: View {
    let item: MediaItem
    let shape: MultiplexTile.Shape
    /// Explicit tile width for library grids; `nil` uses the shelf width for `shape`.
    var width: CGFloat? = nil
    let action: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    #if os(iOS)
    @Environment(\.horizontalSizeClass) private var horizontalSizeClass
    #endif

    var body: some View {
        let isCompact: Bool = {
            #if os(iOS)
            return horizontalSizeClass == .compact
            #else
            return false
            #endif
        }()
        let tileWidth = width ?? MultiplexTile.width(for: shape, theme: theme, isCompact: isCompact)
        MultiplexTile(
            title: presentsAsShowPoster ? (item.grandparentTitle ?? item.title) : item.title,
            subtitle: subtitle,
            artwork: app.artwork(Self.artworkPath(for: item, shape: shape), width: tileWidth * displayScale, aspect: shape.aspect),
            shape: shape,
            progress: app.placed(item).progressFraction,
            badge: item.playable == .live ? .live : nil,
            width: width,
            action: action
        )
    }

    /// The artwork that suits `shape`: posters use the show's for episodes, stills the backdrop.
    static func artworkPath(for item: MediaItem, shape: MultiplexTile.Shape) -> String? {
        switch shape {
        case .poster, .album:
            shape == .poster && item.type == "episode"
                ? (item.grandparentThumb ?? item.thumb)
                : (item.thumb ?? item.grandparentThumb)
        case .still:
            item.type == "episode"
                ? (item.thumb ?? item.art ?? item.grandparentArt ?? item.grandparentThumb)
                : (item.art ?? item.thumb ?? item.grandparentArt ?? item.grandparentThumb)
        case .channel, .photo:
            item.art ?? item.thumb ?? item.grandparentArt ?? item.grandparentThumb
        }
    }

    private var presentsAsShowPoster: Bool {
        shape == .poster && item.type == "episode"
    }

    private var subtitle: String? {
        switch item.type {
        case "episode":
            if presentsAsShowPoster {
                return [item.title, item.episodeCode].compactMap { $0 }.joined(separator: " · ")
            }
            return item.heroMetadataLine ?? item.grandparentTitle
        case "album", "track": return item.parentTitle ?? item.grandparentTitle
        case "photo", "channel": return nil
        default: return item.year.map(String.init) ?? item.typeLabel
        }
    }

    static func shape(for kind: MediaKind) -> MultiplexTile.Shape {
        switch kind {
        case .movies, .tv: .poster
        case .liveTV: .channel
        case .music: .album
        case .photos: .photo
        }
    }
}

extension MediaKind {
    public var systemImage: String {
        switch self {
        case .movies: "film"
        case .tv: "tv"
        case .liveTV: "dot.radiowaves.left.and.right"
        case .music: "music.note"
        case .photos: "photo.on.rectangle"
        }
    }
}

#endif
