#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Toolbar or floating-pill server & Plex Home profile switcher menu plus Account / Server /
/// Downloads settings sheet.
public struct ServerSwitcherMenu: View {
    let floatingPill: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var settingsVisible = false
    @State private var pinTarget: HomeUser?

    public init(floatingPill: Bool = false) {
        self.floatingPill = floatingPill
    }

    public var body: some View {
        Menu {
            if !app.servers.isEmpty {
                Section("Plex Servers") {
                    ForEach(app.servers) { candidate in
                        Button {
                            Task { await app.switchServer(candidate) }
                        } label: {
                            Label(
                                serverLabel(candidate),
                                systemImage: candidate.machineIdentifier == app.server?.machineIdentifier
                                    ? "checkmark"
                                    : (candidate.owned ? "server.rack" : "person.2")
                            )
                        }
                    }
                }
            }
            if app.homeUsers.count > 1 {
                Section("Plex Home Profile") {
                    ForEach(app.homeUsers) { user in
                        let isCurrent = user.uuid == app.session?.user.uuid
                        Button {
                            selectHomeUser(user)
                        } label: {
                            Label(
                                user.displayName,
                                systemImage: isCurrent ? "checkmark" : (user.isProtected ? "lock.fill" : "person.crop.circle")
                            )
                        }
                    }
                }
            }
            Divider()
            Button("Refresh Library", systemImage: "arrow.clockwise") {
                Task { await app.refresh() }
            }
            Button("Settings", systemImage: "gearshape") {
                settingsVisible = true
            }
        } label: {
            if floatingPill {
                HStack(spacing: theme.gap / 4) {
                    Text(app.server?.name ?? "Server")
                        .lineLimit(1)
                    Image(systemName: "chevron.down")
                        .font(theme.font(.overline).weight(.semibold))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
                .font(theme.font(.overline).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap * 0.6)
                .frame(minHeight: theme.headerControlHeight)
                .multiplexGlass(in: Capsule(), interactive: true)
            } else {
                HStack(spacing: theme.gap / 3) {
                    Image(systemName: "server.rack")
                    Text(app.server?.name ?? "Server")
                        .lineLimit(1)
                }
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textPrimary.color)
            }
        }
        .accessibilityLabel("Switch server or profile, current \(app.server?.name ?? "none")")
        .multiplexSheet(isPresented: $settingsVisible) {
            SettingsSheet(dismiss: { settingsVisible = false })
                .environment(app)
        }
        .multiplexSheet(isPresented: Binding(get: { pinTarget != nil }, set: { if !$0 { pinTarget = nil } })) {
            if let user = pinTarget {
                HomePinSheet(user: user, dismiss: { pinTarget = nil })
                    .environment(app)
            }
        }
    }

    private func selectHomeUser(_ user: HomeUser) {
        guard user.uuid != app.session?.user.uuid else { return }
        if user.isProtected {
            pinTarget = user
        } else {
            Task { _ = await app.switchHomeUser(user, pin: nil) }
        }
    }

    private func serverLabel(_ server: VerifiedServer) -> String {
        let locality = server.local ? "Local" : (server.relay ? "Relay" : "Remote")
        return "\(server.name) · \(locality)"
    }
}

public struct SettingsSheet: View {
    let dismiss: () -> Void
    @State private var pinTarget: HomeUser?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init(dismiss: @escaping () -> Void) {
        self.dismiss = dismiss
    }

    public var body: some View {
        NavigationStack {
            List {
                if let user = app.session?.user {
                    Section("Account") {
                        VStack(alignment: .leading, spacing: theme.gap / 4) {
                            Text(user.title).font(theme.font(.body))
                            Text("@\(user.username)")
                                .font(theme.font(.caption))
                                .foregroundStyle(theme.palette.textSecondary.color)
                        }
                    }
                }
                if !app.homeUsers.isEmpty {
                    Section("Plex Home Profiles") {
                        ForEach(app.homeUsers) { user in
                            let isCurrent = user.uuid == app.session?.user.uuid
                            MultiplexSheetRow(
                                title: user.displayName,
                                subtitle: profileSubtitle(user),
                                selected: isCurrent,
                                unselectedSymbol: user.isProtected ? "lock.fill" : nil
                            ) {
                                guard !isCurrent else { return }
                                if user.isProtected {
                                    pinTarget = user
                                } else {
                                    Task {
                                        if await app.switchHomeUser(user, pin: nil) {
                                            dismiss()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
                Section("Servers") {
                    ForEach(app.servers) { candidate in
                        MultiplexSheetRow(
                            title: candidate.name,
                            subtitle: serverDetail(candidate),
                            selected: candidate.machineIdentifier == app.server?.machineIdentifier
                        ) {
                            Task {
                                await app.switchServer(candidate)
                                dismiss()
                            }
                        }
                    }
                }
                Section("Offline") {
                    NavigationLink {
                        DownloadsView(embedded: true)
                    } label: {
                        HStack {
                            Label("Downloads", systemImage: "arrow.down.circle")
                            Spacer()
                            if !app.downloads.entries.isEmpty {
                                Text("\(app.downloads.entries.count)")
                                    .font(theme.font(.caption).monospacedDigit())
                                    .foregroundStyle(theme.palette.textSecondary.color)
                            }
                        }
                    }
                }
                Section {
                    Button("Sign Out", role: .destructive) {
                        dismiss()
                        app.signOut()
                    }
                }
            }
            .navigationTitle("Settings")
            .toolbar {
                ToolbarItem(placement: .confirmationAction) {
                    Button("Done", action: dismiss)
                }
            }
        }
        .multiplexSheet(isPresented: Binding(get: { pinTarget != nil }, set: { if !$0 { pinTarget = nil } })) {
            if let user = pinTarget {
                HomePinSheet(user: user, dismiss: { pinTarget = nil }, onSwitched: dismiss)
                    .environment(app)
            }
        }
    }

    private func profileSubtitle(_ user: HomeUser) -> String {
        var tags: [String] = []
        if user.isAdmin { tags.append("Admin") }
        if user.isRestricted { tags.append("Managed") }
        if user.isGuest { tags.append("Guest") }
        if user.isProtected { tags.append("PIN Protected") }
        return tags.isEmpty ? "Plex Home" : tags.joined(separator: " · ")
    }

    private func serverDetail(_ server: VerifiedServer) -> String {
        let ownership = server.owned ? "Owned" : "Shared"
        let locality = server.local ? "Local" : (server.relay ? "Relay" : "Remote")
        return "\(ownership) · \(locality)"
    }
}

private struct HomePinSheet: View {
    let user: HomeUser
    let dismiss: () -> Void
    let onSwitched: (() -> Void)?
    @State private var pin = ""
    @State private var pinError: String?
    @State private var isSubmitting = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    init(user: HomeUser, dismiss: @escaping () -> Void, onSwitched: (() -> Void)? = nil) {
        self.user = user
        self.dismiss = dismiss
        self.onSwitched = onSwitched
    }

    var body: some View {
        NavigationStack {
            Form {
                Section {
                    SecureField(AppleScreenCopy.homePinPrompt, text: $pin)
                        #if os(iOS)
                        .keyboardType(.numberPad)
                        #endif
                        .font(theme.font(.title).monospaced())
                        .onChange(of: pin) { _, next in
                            // Digits only, at most four: Plex Home PINs are exactly 4 digits.
                            let digits = String(next.filter { $0.isASCII && $0.isNumber }.prefix(HomePin.length))
                            if digits != next { pin = digits }
                            pinError = nil
                        }
                } header: {
                    Text("Enter PIN for \(user.displayName)")
                } footer: {
                    if let pinError {
                        Text(pinError)
                            .foregroundStyle(theme.palette.warning.color)
                    } else {
                        Text(AppleScreenCopy.homePinHint)
                    }
                }
                Section {
                    Button {
                        guard let valid = HomePin.normalized(pin) else {
                            pinError = PlexError.homePinMalformed.userFacingMessage
                            return
                        }
                        isSubmitting = true
                        Task {
                            let outcome = await app.switchHomeProfile(user, pin: valid)
                            isSubmitting = false
                            switch outcome {
                            case .success:
                                dismiss()
                                onSwitched?()
                            case let .failure(error):
                                pinError = error.userFacingMessage
                                if case .homePinRejected = error { pin = "" }
                            }
                        }
                    } label: {
                        HStack {
                            Text("Switch Profile")
                            Spacer(minLength: 0)
                            if isSubmitting { ProgressView() }
                        }
                    }
                    .accessibilityLabel(isSubmitting ? "Switching profile" : "Switch Profile")
                    .disabled(HomePin.normalized(pin) == nil || isSubmitting)
                }
            }
            .navigationTitle("Plex Home PIN")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("Cancel", action: dismiss)
                }
            }
        }
    }
}

#if os(iOS)
/// Whisper-quiet floating header overlay for full-bleed hero screens: Multiplex mark and a compact
/// Liquid Glass server pill over a soft top-down canvas scrim behind the Dynamic Island, smoothly
/// cross-fading into a subtle Liquid Glass bar with the section title once scrolled past the hero.
struct FloatingHeroHeader: View {
    let title: String
    let elevated: Bool
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    var body: some View {
        HStack(spacing: theme.gap / 2) {
            HStack(spacing: theme.gap / 2) {
                // Glass disc matching the server pill keeps the mark legible over bright artwork;
                // it fades out once the header itself becomes a glass bar.
                MultiplexLogo(size: theme.size(.body))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .frame(width: theme.headerControlHeight, height: theme.headerControlHeight)
                    .background {
                        Circle()
                            .fill(.clear)
                            .multiplexGlass(in: Circle())
                            .opacity(elevated ? 0 : 1)
                    }
                Text(title)
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(1)
                    .opacity(elevated ? 1 : 0)
            }
            .shadow(
                color: elevated
                    ? .clear
                    : theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity),
                radius: CGFloat(MultiplexTokens.Focus.glowRadiusPx) * 0.5,
                y: CGFloat(theme.capabilities.minStrokePx)
            )
            Spacer(minLength: 0)
            ServerSwitcherMenu(floatingPill: true)
        }
        .padding(.horizontal, theme.edgeInset)
        .padding(.vertical, theme.gap * 0.45)
        .background {
            ZStack {
                // Soft top-down scrim so the status bar, mark and pill stay legible over bright
                // artwork or shelves scrolling beneath, without a hard header band.
                LinearGradient(
                    colors: [
                        theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity / 2),
                        theme.palette.canvas.color.opacity(0),
                    ],
                    startPoint: .top,
                    endPoint: .bottom
                )
                .padding(.bottom, -theme.gap)
                .opacity(elevated ? 0 : 1)

                Rectangle()
                    .fill(.clear)
                    .multiplexGlass(in: Rectangle())
                    .overlay(alignment: .bottom) {
                        Rectangle()
                            .fill(theme.hairlineColor)
                            .frame(height: CGFloat(theme.capabilities.minStrokePx))
                    }
                    .opacity(elevated ? 1 : 0)
            }
            .ignoresSafeArea(edges: .top)
            .allowsHitTesting(false)
        }
        .animation(
            reduceMotion
                ? MultiplexMotion.reducedMotionFade(ms: MultiplexTokens.Motion.sheetMs)
                : MultiplexMotion.transition,
            value: elevated
        )
    }
}
#endif
#endif
