#if os(iOS) || os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Toolbar server switcher menu plus Account / Server settings sheet.
public struct ServerSwitcherMenu: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @State private var settingsVisible = false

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
        .accessibilityLabel("Switch server, current \(app.server?.name ?? "none")")
        .multiplexSheet(isPresented: $settingsVisible) {
            SettingsSheet(dismiss: { settingsVisible = false })
                .environment(app)
        }
    }

    private func serverLabel(_ server: VerifiedServer) -> String {
        let locality = server.local ? "Local" : (server.relay ? "Relay" : "Remote")
        return "\(server.name) · \(locality)"
    }
}

public struct SettingsSheet: View {
    let dismiss: () -> Void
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
    }

    private func serverDetail(_ server: VerifiedServer) -> String {
        let ownership = server.owned ? "Owned" : "Shared"
        let locality = server.local ? "Local" : (server.relay ? "Relay" : "Remote")
        return "\(ownership) · \(locality)"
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
