#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Toolbar server & Plex Home profile switcher menu plus Account / Server / Downloads settings sheet.
public struct ServerSwitcherMenu: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var settingsVisible = false
    @State private var pinTarget: HomeUser?

    public init() {}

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
            HStack(spacing: theme.gap / 3) {
                Image(systemName: "server.rack")
                Text(app.server?.name ?? "Server")
                    .lineLimit(1)
            }
            .font(theme.font(.caption))
            .foregroundStyle(theme.palette.textPrimary.color)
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
                            Button {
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
                            } label: {
                                HStack {
                                    VStack(alignment: .leading, spacing: theme.gap / 4) {
                                        Text(user.displayName)
                                            .font(theme.font(.body))
                                            .foregroundStyle(theme.palette.textPrimary.color)
                                        Text(profileSubtitle(user))
                                            .font(theme.font(.caption))
                                            .foregroundStyle(theme.palette.textSecondary.color)
                                    }
                                    Spacer()
                                    if isCurrent {
                                        Image(systemName: "checkmark")
                                            .foregroundStyle(theme.palette.accent.color)
                                    } else if user.isProtected {
                                        Image(systemName: "lock.fill")
                                            .foregroundStyle(theme.palette.textTertiary.color)
                                    }
                                }
                            }
                        }
                    }
                }
                Section("Servers") {
                    ForEach(app.servers) { candidate in
                        Button {
                            Task {
                                await app.switchServer(candidate)
                                dismiss()
                            }
                        } label: {
                            HStack {
                                VStack(alignment: .leading, spacing: theme.gap / 4) {
                                    Text(candidate.name)
                                        .font(theme.font(.body))
                                        .foregroundStyle(theme.palette.textPrimary.color)
                                    Text(serverDetail(candidate))
                                        .font(theme.font(.caption))
                                        .foregroundStyle(theme.palette.textSecondary.color)
                                }
                                Spacer()
                                if candidate.machineIdentifier == app.server?.machineIdentifier {
                                    Image(systemName: "checkmark")
                                        .foregroundStyle(theme.palette.accent.color)
                                }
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
                Section("Enter PIN for \(user.displayName)") {
                    SecureField("4-digit PIN", text: $pin)
                        #if os(iOS)
                        .keyboardType(.numberPad)
                        #endif
                        .font(theme.font(.title).monospaced())
                }
                Section {
                    Button(isSubmitting ? "Switching..." : "Switch Profile") {
                        isSubmitting = true
                        Task {
                            let ok = await app.switchHomeUser(user, pin: pin)
                            isSubmitting = false
                            if ok {
                                dismiss()
                                onSwitched?()
                            }
                        }
                    }
                    .disabled(pin.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || isSubmitting)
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

enum DurationFormat {
    static func short(_ durationMs: Double?) -> String? {
        guard let durationMs, durationMs > 0 else { return nil }
        let totalMinutes = Int((durationMs / 60_000).rounded())
        if totalMinutes < 1 {
            let seconds = max(1, Int((durationMs / 1000).rounded()))
            return "\(seconds)s"
        }
        let hours = totalMinutes / 60
        let minutes = totalMinutes % 60
        if hours > 0 {
            return minutes > 0 ? "\(hours)h \(minutes)m" : "\(hours)h"
        }
        return "\(minutes)m"
    }
}
#endif
