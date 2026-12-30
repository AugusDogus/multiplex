#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Signed in, but the server has not answered yet: what it waits for, then why and what can be done.
struct ReachView: View {
    let state: Reaching
    @State private var isChoosing = false
    @State private var offlineDownloadsVisible = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.scenePhase) private var scenePhase

    var body: some View {
        Group {
            if isChoosing {
                ServerChoices(servers: state.failure?.servers ?? []) { isChoosing = false }
            } else if state.hasCard {
                ReachPage {
                    words
                    ReachButtons { buttons }
                }
            } else {
                connecting
            }
        }
        // Nothing may move away under someone choosing a server or using a download.
        .onChange(of: isChoosing || offlineDownloadsVisible, initial: true) { _, isBusy in app.holdReaching(isBusy) }
        .onChange(of: scenePhase) { _, phase in
            if phase == .active { app.tryAgain() }
        }
        .fullScreenCover(isPresented: $offlineDownloadsVisible) {
            OfflineDownloadsCover(dismiss: { offlineDownloadsVisible = false })
                .environment(app)
                .environment(\.multiplexTheme, theme)
        }
    }

    private var connecting: some View {
        VStack(spacing: theme.gap) {
            ProgressView()
                .accessibilityHidden(true)
            VStack(spacing: theme.gap / 3) {
                Text(state.connecting)
                    .font(theme.font(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                Text(state.signedIn)
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .multilineTextAlignment(.center)
        }
        .padding(theme.edgeInset)
        .accessibilityElement(children: .combine)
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

    @ViewBuilder
    private var buttons: some View {
        Button { app.tryAgain() } label: { ReachLabel(ReachCopy.tryAgain) }
            .multiplexButton(prominent: true)
        if let other = state.failure?.other {
            Button { app.pickServer(other) } label: {
                ReachLabel(ReachCopy.open(other), isBusy: app.serverPick == .opening(other.id))
            }
            .multiplexButton()
        }
        Button { isChoosing = true } label: { ReachLabel(ReachCopy.chooseServer) }
            .multiplexButton()
        if app.hasOfflineDownloads {
            Button { offlineDownloadsVisible = true } label: { ReachLabel(ReachCopy.offlineDownloads) }
                .multiplexButton()
        }
        Button(role: .destructive) { app.signOut() } label: { ReachLabel(ReachCopy.signOut) }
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
        ViewThatFits(in: .vertical) {
            SignInCard(content: content)
            ScrollView { SignInCard(content: content) }
        }
        #endif
    }
}

private struct ReachButtons<Content: View>: View {
    @ViewBuilder let content: () -> Content
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        #if os(tvOS)
        // Wider than the words above it, which wrap.
        // Room for the lift of the focused one, which made the gap beside it look smaller.
        HStack(spacing: theme.gap, content: content)
            .fixedSize()
        #else
        VStack(spacing: theme.gap / 2, content: content)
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
