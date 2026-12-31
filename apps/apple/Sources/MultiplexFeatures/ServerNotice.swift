#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Over whatever page is open while the current server does not answer: why, when it is tried again, and
/// what else can be done. It leaves by itself.
struct ServerNotice: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        if app.hasServerNotice, let state = app.watch.away {
            VStack(alignment: .leading, spacing: theme.gap / 2) {
                VStack(alignment: .leading, spacing: theme.gap / 4) {
                    heading(state)
                    if !isFolded {
                        Text(state.notice(lacks: app.isLacking, hasNetwork: !app.connectivity.isOffline))
                            .font(theme.font(.overline))
                            .foregroundStyle(theme.palette.textPrimary.color)
                            .fixedSize(horizontal: false, vertical: true)
                    }
                    NextTry(state: state)
                        .font(theme.font(.overline))
                }
                if !isFolded {
                    FlowLayout(spacing: theme.gap / 3) { buttons }
                        .font(theme.font(.overline))
                        .lineLimit(1)
                }
            }
            .multilineTextAlignment(.leading)
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, theme.gap)
            .padding(.vertical, theme.gap * 0.7)
            .multiplexGlass(in: RoundedRectangle(cornerRadius: theme.sheetRadius), interactive: true)
            .onAppear { AccessibilityNotification.Announcement(state.title).post() }
            #if os(iOS)
            .padding(.horizontal, theme.edgeInset)
            .padding(.top, theme.gap / 3)
            .padding(.bottom, theme.gap / 4)
            #else
            .focused($hasFocus)
            // It lies over the pages, so Back would leave the app instead of going back to them.
            .onExitCommand { hasFocus = false }
            #endif
            .transition(.opacity)
        }
    }

    #if os(iOS)
    /// Somebody who browses on meanwhile gets the room back, on every page.
    /// Very large text would fill the screen with it.
    private var isFolded: Bool { app.isServerNoticeFolded ?? theme.dynamicTypeSize.isAccessibilitySize }

    private func heading(_ state: Reaching) -> some View {
        Button { app.isServerNoticeFolded = !isFolded } label: {
            HStack(spacing: theme.gap / 2) {
                title(state)
                Spacer(minLength: 0)
                Image(systemName: isFolded ? "chevron.down" : "chevron.up")
                    .font(theme.font(.overline).weight(.semibold))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityHint(isFolded ? "Shows why, and what you can do" : "Makes this smaller")
    }
    #else
    @FocusState private var hasFocus: Bool
    private let isFolded = false

    private func heading(_ state: Reaching) -> some View { title(state) }
    #endif

    private func title(_ state: Reaching) -> some View {
        HStack(alignment: .firstTextBaseline, spacing: theme.gap / 2) {
            Image(systemName: "exclamationmark.triangle.fill")
                .foregroundStyle(theme.palette.warning.color)
                .accessibilityHidden(true)
            Text(state.title)
                .foregroundStyle(theme.palette.textPrimary.color)
                .fixedSize(horizontal: false, vertical: true)
        }
        .font(theme.font(.caption).weight(.semibold))
    }

    @ViewBuilder private var buttons: some View {
        Button(ReachCopy.tryAgain) { app.viewerAsks() }
            .multiplexButton(prominent: true)
        Button(ReachCopy.chooseServer) { app.router.sheet = .servers }
            .multiplexButton()
        if app.hasOfflineDownloads {
            Button(ReachCopy.offlineDownloads) { app.showDownloads() }
                .multiplexButton()
        }
    }
}

/// The account's servers, each with whether it answers.
private struct ServerList: View {
    @State private var servers: [ServerChoice]?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(spacing: theme.gap / 2) {
            if let servers {
                ForEach(servers) { ServerChoiceButton(server: $0) }
            } else {
                ProgressView()
                    .frame(maxWidth: .infinity, minHeight: theme.gap * 3)
                    .accessibilityLabel("Looking for your servers")
            }
        }
        .task(id: app.serverReturns) { servers = await app.lookForServers() }
        .onDisappear { app.stopPicking() }
    }
}

#if os(iOS)
struct ServerSheet: View {
    let dismiss: () -> Void
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            SheetHeader(title: ReachCopy.chooseServer, detail: ReachCopy.chooseDetail, dismiss: dismiss)
            ServerList().padding(.horizontal, theme.gap * 1.2)
        }
        .padding(.bottom, theme.gap)
    }
}
#else
struct TVServerPanel: View {
    var body: some View {
        TVPanel(title: ReachCopy.chooseServer, detail: ReachCopy.chooseDetail) { ServerList() }
    }
}
#endif
#endif
