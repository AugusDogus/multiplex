#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Signed in, but the server does not answer: why, and what can be done.
struct ReachView: View {
    let state: Reaching
    private enum Choice { case server, profile }
    @State private var choosing: Choice?
    @State private var offlineDownloadsVisible = false
    @State private var isSigningOut = false
    #if os(tvOS)
    private enum Stop: Hashable { case tryAgain, choice(Choice) }
    @FocusState private var focus: Stop?
    /// What was chosen last, to come back to its button.
    @State private var cameFrom: Choice?
    #endif
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Group {
            switch choosing {
            case .server: ServerChoices(servers: state.failure?.servers ?? app.foundServers) { choosing = nil }
            case .profile: ProfileChoices { choosing = nil }
            case nil:
                ReachPage {
                    words
                    buttons
                }
            }
        }
        // It would be open again over the page that comes next.
        .onAppear {
            app.router.sheet = nil
            #if os(tvOS)
            app.router.awaitFocus()
            #endif
        }
        #if os(tvOS)
        .onChange(of: choosing) { _, now in if let now { cameFrom = now } }
        #endif
        // Nothing is left to choose.
        .onChange(of: state.offersServers) { _, offers in if !offers, choosing == .server { choosing = nil } }
        // Nothing may move away under someone choosing a server or a profile, or using a download.
        .asksToSignOut($isSigningOut)
        .onChange(of: choosing != nil || offlineDownloadsVisible || isSigningOut, initial: true) { _, isBusy in app.holdReaching(isBusy) }
        .fullScreenCover(isPresented: $offlineDownloadsVisible) {
            OfflineDownloadsCover(dismiss: { offlineDownloadsVisible = false })
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private var words: some View {
        VStack(spacing: theme.gap / 2) {
            Text(state.title)
                .font(theme.font(.title))
                .accessibilityAddTraits(.isHeader)
            Text(state.reason.keepingLastWordsTogether)
                .font(theme.font(.body))
            if let other = state.failure?.other {
                Text(ReachCopy.answers(other))
                    .font(theme.font(.body))
            }
            NextTry(state: state)
                .font(theme.font(.caption))
        }
        .foregroundStyle(theme.palette.textPrimary.color)
        .multilineTextAlignment(.center)
    }

    @ViewBuilder private var buttons: some View {
        #if os(tvOS)
        Group {
            // All of them can be more than the screen is wide.
            if app.hasOfflineDownloads {
                VStack(spacing: theme.gap) {
                    row { ways }
                    row { leaving }
                }
            } else {
                row {
                    ways
                    leaving
                }
            }
        }
        // By itself it would begin on whatever is furthest left.
        .defaultFocus($focus, firstStop)
        #else
        VStack(spacing: theme.gap / 2) {
            ways
            leaving
        }
        #endif
    }

    #if os(tvOS)
    /// Where focus begins: on the button the viewer comes back from, if it is still there.
    private var firstStop: Stop {
        switch cameFrom {
        case .server where state.offersServers: .choice(.server)
        case .profile where state.offersProfiles(app.homeUsers): .choice(.profile)
        default: .tryAgain
        }
    }

    private func row(@ViewBuilder _ buttons: () -> some View) -> some View {
        // Wider than the words above it, which wrap.
        // Room for the lift of the focused one, which made the gap beside it look smaller.
        HStack(spacing: theme.gap, content: buttons)
            .fixedSize()
            .focusSection()
    }
    #endif

    @ViewBuilder private var ways: some View {
        Button { app.tryAgain() } label: { ReachLabel(ReachCopy.tryAgain) }
            .multiplexButton(prominent: true)
            #if os(tvOS)
            .focused($focus, equals: .tryAgain)
            #endif
        if let other = state.failure?.other {
            Button { app.pickServer(other) } label: {
                ReachLabel(ReachCopy.open(other), isBusy: app.serverPick == .opening(other.id))
            }
            .multiplexButton()
        }
        if state.offersServers {
            Button { choosing = .server } label: { ReachLabel(ReachCopy.chooseServer) }
                .multiplexButton()
                #if os(tvOS)
                .focused($focus, equals: .choice(.server))
                #endif
        }
        if state.offersProfiles(app.homeUsers) {
            Button { choosing = .profile } label: { ReachLabel(AppleScreenCopy.switchProfile) }
                .multiplexButton()
                #if os(tvOS)
                .focused($focus, equals: .choice(.profile))
                #endif
        }
    }

    @ViewBuilder private var leaving: some View {
        if app.hasOfflineDownloads {
            Button { offlineDownloadsVisible = true } label: { ReachLabel(ReachCopy.offlineDownloads) }
                .multiplexButton()
        }
        Button(role: .destructive) { isSigningOut = true } label: { ReachLabel(ReachCopy.signOut) }
            .multiplexButton()
    }
}

/// When the server is tried again.
struct NextTry: View {
    let state: Reaching
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            #if os(tvOS)
            // The system's is taller than the words, and would move what is under them at every try.
            if state.next == .trying { ButtonSpinner() }
            #else
            if state.next == .trying { ProgressView().controlSize(.small).accessibilityHidden(true) }
            #endif
            TimelineView(.periodic(from: .now, by: 1)) { timeline in
                Text(state.status(at: timeline.date))
                    .monospacedDigit()
            }
        }
        .foregroundStyle(theme.palette.textSecondary.color)
    }
}

/// Every server of the account, to open one instead of the one that does not answer.
private struct ServerChoices: View {
    let servers: [ServerChoice]
    let close: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ReachPage {
            VStack(spacing: theme.gap / 3) {
                Text(ReachCopy.chooseServer)
                    .font(theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Text(servers.isEmpty ? ReachCopy.noServersYet : ReachCopy.chooseDetail)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .multilineTextAlignment(.center)
            VStack(spacing: theme.gap / 2) {
                ForEach(servers) { ServerChoiceButton(server: $0) }
                Button("Back", action: close)
                    .multiplexButton()
                    .padding(.top, theme.gap / 2)
            }
        }
        #if os(tvOS)
        .onExitCommand(perform: close)
        #endif
    }
}

/// Every profile of the Plex Home, to open one instead of the one without a server.
private struct ProfileChoices: View {
    let close: () -> Void
    @Environment(\.multiplexTheme) private var theme
    #if os(iOS)
    @State private var pinTarget: HomeUser?
    #endif

    var body: some View {
        ReachPage {
            #if os(iOS)
            if let user = pinTarget { HomePinForm(user: user) { pinTarget = nil } } else { list }
            #else
            list
            #endif
        }
        #if os(tvOS)
        .onExitCommand(perform: close)
        #endif
    }

    @ViewBuilder private var list: some View {
        Text(AppleScreenCopy.switchProfile)
            .font(theme.font(.title))
            .foregroundStyle(theme.palette.textPrimary.color)
            .accessibilityAddTraits(.isHeader)
        #if os(iOS)
        SettingsCard { HomeProfileRows { pinTarget = $0 } }
        back
        #else
        VStack(spacing: theme.gap * 1.5) {
            TVHomeProfiles()
            // As wide as the profiles, so that Down leads to it from each of them.
            back
                .frame(maxWidth: .infinity)
                .focusSection()
        }
        .fixedSize()
        #endif
    }

    private var back: some View {
        Button("Back", action: close)
            .multiplexButton()
    }
}

/// Opens one of the account's servers, and says how that goes.
struct ServerChoiceButton: View {
    let server: ServerChoice
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        Button { app.pickServer(server) } label: {
            HStack(spacing: theme.gap / 2) {
                Image(systemName: "server.rack")
                    .accessibilityHidden(true)
                VStack(alignment: .leading) {
                    Text(server.name)
                        .font(theme.font(.body))
                    Text(server.line(app.serverPick))
                        .font(theme.font(.caption))
                }
                .multilineTextAlignment(.leading)
                Spacer(minLength: 0)
                if app.serverPick == .opening(server.id) { ProgressView().accessibilityHidden(true) }
            }
            .frame(maxWidth: .infinity)
            .accessibilityElement(children: .combine)
        }
        .multiplexButton()
    }
}

/// The card on a phone or tablet, which scrolls when it does not fit; the page itself on a TV.
private struct ReachPage<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        #if os(tvOS)
        VStack(spacing: theme.gap * 1.5, content: content)
            .frame(maxWidth: TVFrame.copyWidth)
            .padding(theme.edgeInset)
        #else
        // Always the same view: a keyboard that leaves less room must not start what it types into over.
        ScrollView { SignInCard(content: content).frame(maxWidth: .infinity) }
            .defaultScrollAnchor(.center, for: .alignment)
            .scrollBounceBehavior(.basedOnSize)
        #endif
    }
}

private struct ReachLabel: View {
    let title: String
    let isBusy: Bool
    @Environment(\.multiplexTheme) private var theme

    init(_ title: String, isBusy: Bool = false) {
        self.title = title
        self.isBusy = isBusy
    }

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            if isBusy { ProgressView().accessibilityHidden(true) }
            Text(title)
        }
        #if os(iOS)
        .frame(maxWidth: .infinity)
        #else
        // Focus makes the words bolder, and so wider than the button was measured for.
        .fixedSize()
        #endif
    }
}
#endif
