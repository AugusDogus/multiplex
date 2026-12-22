#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Sign-in, discovery and error states; `ready` content comes from the platform shell.
public struct MultiplexRootView<Ready: View>: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    let ready: () -> Ready

    public init(@ViewBuilder ready: @escaping () -> Ready) {
        self.ready = ready
    }

    public var body: some View {
        Group {
            switch app.phase {
            case .restoring, .connecting:
                ProgressView(app.phase == .connecting ? "Finding your Plex server" : "Starting")
                    .font(theme.font(.body))
            case .signedOut:
                SignInView()
            case let .linking(code, link):
                LinkCodeView(code: code, link: link)
            case let .failed(error):
                FailureView(message: error.userFacingMessage)
            case .ready:
                ready()
                    .safeAreaInset(edge: .top, spacing: 0) {
                        NoticeBanner()
                    }
            }
        }
        .task { await app.start() }
    }
}

struct SignInView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            BrandMark()
            Button(AppleScreenCopy.signInButton) { app.beginSignIn() }
                .multiplexGlassButton(prominent: true)
        }
        .padding(theme.edgeInset)
    }
}

/// Logo and name shared by the signed-out screens.
private struct BrandMark: View {
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            MultiplexLogo(size: theme.size(.display) * 1.5)
                .foregroundStyle(theme.palette.textPrimary.color)
            Text("Multiplex").font(theme.font(.display))
        }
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
        VStack(spacing: theme.gap) {
            BrandMark()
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
            .multiplexGlassButton(prominent: true)
            #endif
            ProgressView()
                .accessibilityLabel(AppleScreenCopy.linkWaiting)
            Button("Cancel", role: .cancel) { app.cancelSignIn() }
                .multiplexGlassButton()
        }
        .padding(theme.edgeInset)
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
    let message: String
    @State private var offlineDownloadsVisible = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap) {
            Image(systemName: "exclamationmark.triangle.fill")
                .font(theme.font(.display))
                .foregroundStyle(theme.palette.warning.color)
            Text(message)
                .font(theme.font(.body))
                .multilineTextAlignment(.center)
            if app.hasOfflineDownloads {
                Button("Offline Downloads", systemImage: "arrow.down.circle.fill") {
                    offlineDownloadsVisible = true
                }
                .multiplexGlassButton(prominent: true)
            }
            HStack(spacing: theme.gap) {
                Button("Try again") { Task { await app.start() } }
                Button("Sign out", role: .destructive) { app.signOut() }
            }
            .multiplexGlassButton()
        }
        .padding(theme.edgeInset)
        .fullScreenCover(isPresented: $offlineDownloadsVisible) {
            OfflineDownloadsCover(dismiss: { offlineDownloadsVisible = false })
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }
}

/// Cold-start airplane-mode shell hosting offline `DownloadsView` and `PlayerScreen`
/// without requiring `plex.tv` or PMS connectivity.
private struct OfflineDownloadsCover: View {
    let dismiss: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        @Bindable var player = app.player
        NavigationStack {
            DownloadsView(embedded: true, offlineMode: true)
                .toolbar {
                    ToolbarItem(placement: .cancellationAction) {
                        Button("Close", action: dismiss)
                    }
                    ToolbarItem(placement: .confirmationAction) {
                        Button("Retry") {
                            dismiss()
                            Task { await app.start() }
                        }
                    }
                }
        }
        .safeAreaInset(edge: .bottom) {
            if case .music = app.player.presentation {
                MiniPlayer()
                    .multiplexGlass(in: Capsule(), interactive: true)
                    .padding(.horizontal, theme.edgeInset)
            }
        }
        .fullScreenCover(isPresented: $player.isFullScreen, onDismiss: dismissedPlayer) {
            PlayerScreen()
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private func dismissedPlayer() {
        if case .video = app.player.presentation { app.closePlayer() }
    }
}

struct NoticeBanner: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    private var message: String? {
        if let raw = app.notice {
            return PlexError.sanitizeUserMessage(raw)
        }
        if let roomError = app.room.error {
            return roomError.userFacingMessage
        }
        if let playerError = app.player.error {
            return playerError.userFacingMessage
        }
        return nil
    }

    var body: some View {
        if let notice = message, !notice.isEmpty {
            HStack(spacing: theme.gap / 2) {
                Image(systemName: "info.circle.fill")
                    .foregroundStyle(theme.palette.warning.color)
                Text(notice)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(3)
                    .multilineTextAlignment(.leading)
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
            }
            .padding(.horizontal, theme.gap)
            .padding(.vertical, theme.gap / 2)
            .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
            .padding(.horizontal, theme.edgeInset)
            .padding(.top, theme.gap / 3)
            .padding(.bottom, theme.gap / 4)
            .transition(.move(edge: .top).combined(with: .opacity))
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
            progress: progress,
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
                return item.episodeCode ?? item.title
            }
            return item.heroMetadataLine ?? item.grandparentTitle
        case "album", "track": return item.parentTitle ?? item.grandparentTitle
        default: return item.year.map(String.init)
        }
    }

    private var progress: Double? {
        guard let offset = item.viewOffset, let duration = item.duration, duration > 0 else { return nil }
        return offset / duration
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
