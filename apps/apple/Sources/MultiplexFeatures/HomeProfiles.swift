#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

#if os(iOS)
/// Plex Home profiles, shown only when there is more than one. A protected profile asks for its
/// PIN through `askPin`; the others switch at once, which signs in again and rebuilds the app.
struct HomeProfileRows: View {
    let askPin: (HomeUser) -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ForEach(app.homeUsers) { user in
            let isCurrent = user.uuid == app.session?.user.uuid
            MultiplexSheetRow(
                title: user.displayName,
                subtitle: detail(user),
                selected: isCurrent,
                unselectedSymbol: user.isProtected ? "lock.fill" : nil,
                inset: theme.gap * 0.7
            ) {
                guard !isCurrent else { return }
                if user.isProtected {
                    askPin(user)
                } else {
                    Task { await app.switchHomeUser(user, pin: nil) }
                }
            } leading: {
                PersonAvatar(name: user.displayName, url: app.profilePhoto(user.thumb), size: theme.gap * 1.6)
            }
            if user.id != app.homeUsers.last?.id { SettingDivider() }
        }
    }

    private func detail(_ user: HomeUser) -> String? {
        var tags: [String] = []
        if user.isAdmin { tags.append("Admin") }
        if user.isRestricted { tags.append("Managed") }
        if user.isGuest { tags.append("Guest") }
        if user.isProtected { tags.append("PIN") }
        return tags.isEmpty ? nil : tags.joined(separator: " · ")
    }
}

#endif

extension VerifiedServer {
    /// Whose it is, and how it is reached.
    var line: String { "\(owned ? "Owned" : "Shared") · \(local ? "Local" : (relay ? "Relay" : "Remote"))" }
}

#if os(iOS)
/// The server Home shows. Libraries and search already span every server.
struct ServerRows: View {
    let onSwitch: () -> Void
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        ForEach(app.servers) { server in
            let isCurrent = server.machineIdentifier == app.server?.machineIdentifier
            MultiplexSheetRow(title: server.name, subtitle: server.line, selected: isCurrent, inset: theme.gap * 0.7) {
                guard !isCurrent else { return }
                Task { await app.switchServer(server) }
                onSwitch()
            }
            if server.id != app.servers.last?.id { SettingDivider() }
        }
    }
}
#endif

/// Asks for a protected profile's PIN and switches to it.
struct HomePinForm: View {
    let user: HomeUser
    let cancel: () -> Void
    @State private var pin = ""
    @State private var pinError: String?
    @State private var isSubmitting = false
    @FocusState private var isFocused: Bool
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.7) {
            Text("Enter PIN for \(user.displayName)")
                .font(theme.font(.body).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .accessibilityAddTraits(.isHeader)
            SecureField(AppleScreenCopy.homePinPrompt, text: $pin)
                .keyboardType(.numberPad)
                .font(theme.font(.body).monospaced())
                .focused($isFocused)
                #if os(iOS)
                .padding(theme.gap * 0.6)
                .background(theme.palette.surface3.color, in: RoundedRectangle(cornerRadius: theme.tileRadius))
                #else
                // The system draws no prompt in a secure field on Apple TV, which leaves an empty pill.
                .overlay {
                    if pin.isEmpty {
                        Text(AppleScreenCopy.homePinPrompt)
                            .font(theme.font(.caption))
                            .foregroundStyle(theme.palette.textPrimary.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity))
                            .allowsHitTesting(false)
                            .accessibilityHidden(true)
                    }
                }
                #endif
                .onChange(of: pin) { _, next in
                    // Digits only, at most four: Plex Home PINs are exactly 4 digits.
                    let digits = String(next.filter { $0.isASCII && $0.isNumber }.prefix(HomePin.length))
                    if digits != next { pin = digits }
                    if !digits.isEmpty { pinError = nil }
                }
            Text(pinError ?? AppleScreenCopy.homePinHint)
                .font(theme.font(.overline))
                .foregroundStyle(pinError == nil ? theme.palette.textSecondary.color : theme.palette.warning.color)
            HStack(spacing: theme.gap / 2) {
                Button("Cancel", action: cancel)
                    .multiplexButton()
                Button(action: submit) {
                    HStack(spacing: theme.gap / 2) {
                        if isSubmitting { ProgressView().tint(theme.palette.onAccent.color) }
                        Text("Switch")
                    }
                }
                .multiplexButton(prominent: true)
                .accessibilityLabel(isSubmitting ? "Switching profile" : "Switch Profile")
                .disabled(HomePin.normalized(pin) == nil || isSubmitting)
            }
            .font(theme.font(.caption))
        }
        .onAppear { isFocused = true }
    }

    private func submit() {
        guard let valid = HomePin.normalized(pin) else {
            pinError = PlexError.homePinMalformed.userFacingMessage
            return
        }
        isSubmitting = true
        Task {
            let outcome = await app.switchHomeProfile(user, pin: valid)
            isSubmitting = false
            guard case let .failure(error) = outcome else { return cancel() }
            pinError = error.userFacingMessage
            if case .homePinRejected = error { pin = "" }
        }
    }
}
#endif
