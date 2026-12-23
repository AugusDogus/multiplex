#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Apple TV's You tab: switch profile or server, or sign out.
public struct TVAccountView: View {
    @State private var pinTarget: HomeUser?
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    public init() {}

    public var body: some View {
        NavigationStack {
            List {
                if let user = app.session?.user {
                    Section {
                        HStack(spacing: theme.gap) {
                            PersonAvatar(name: user.title, url: app.profilePhoto(user.thumb), size: theme.gap * 3)
                            VStack(alignment: .leading) {
                                Text(user.title).font(theme.font(.body))
                                if let email = user.email {
                                    Text(email)
                                        .font(theme.font(.caption))
                                        .foregroundStyle(theme.palette.textSecondary.color)
                                }
                            }
                        }
                    }
                }
                if app.homeUsers.count > 1 {
                    Section("Profiles") { HomeProfileRows { pinTarget = $0 } }
                }
                Section("Servers") { ServerRows() }
                Section {
                    Button("Log out", role: .destructive) { app.signOut() }
                }
            }
            .navigationTitle("You")
        }
        .multiplexSheet(isPresented: Binding(get: { pinTarget != nil }, set: { if !$0 { pinTarget = nil } })) {
            if let user = pinTarget {
                HomePinForm(user: user) { pinTarget = nil }
                    .padding(theme.edgeInset)
                    .environment(app)
            }
        }
    }
}
#endif
