#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// Who is watching: the account, its Plex Home profiles, the servers it can use, and signing out.
struct TVAccountView: View {
    @State private var pinTarget: HomeUser?
    @State private var confirmingSignOut = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    var body: some View {
        TVPage(resting: account) { spotlight in
            VStack(alignment: .leading, spacing: theme.gap * 1.5) {
                if let spotlight {
                    HStack(spacing: theme.gap) {
                        PersonAvatar(name: spotlight.title, url: app.profilePhoto(app.session?.user.thumb), size: TVFrame.inset)
                        TVTitleBlock(spotlight: spotlight)
                    }
                }
                if app.homeUsers.count > 1 { row("Profiles") { ForEach(app.homeUsers) { profile($0) } } }
                if app.servers.count > 1 { row("Servers") { ForEach(app.servers) { server($0) } } }
                HStack(spacing: TVFrame.gap) {
                    Button(AppleScreenCopy.playback, systemImage: "play.circle") { app.router.sheet = .playback }
                    Button(AppleScreenCopy.about, systemImage: "info.circle") { app.router.sheet = .about }
                    Button("Sign Out", systemImage: "rectangle.portrait.and.arrow.right") { confirmingSignOut = true }
                }
                .buttonStyle(TVActionStyle(isMain: true))
                .focusSection()
            }
            .padding(.leading, TVFrame.inset)
            .padding(.top, TVFrame.inset + theme.gap)
        }
        .alert("Sign out of Multiplex?", isPresented: $confirmingSignOut) {
            Button("Sign Out", role: .destructive) { app.signOut() }
            Button("Cancel", role: .cancel) {}
        } message: {
            Text("Your Plex account and libraries stay as they are. Signing in again takes a code from plex.tv/link.")
        }
        .tvPanel(item: $pinTarget) { user in
            TVPanel(title: user.displayName) {
                HomePinForm(user: user) { pinTarget = nil }.padding(theme.gap * 0.75)
            }
        }
    }

    private var account: TVSpotlight {
        let user = app.session?.user
        return TVSpotlight(title: user?.title ?? "Profile", facts: [user?.email, app.server?.name].compactMap { $0 })
    }

    private func row(_ title: String, @ViewBuilder tiles: () -> some View) -> some View {
        VStack(alignment: .leading, spacing: theme.gap * 0.75) {
            Text(title)
                .font(theme.font(.body).weight(.bold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .accessibilityAddTraits(.isHeader)
            HStack(alignment: .top, spacing: TVFrame.gap) { tiles() }
        }
        .focusSection()
    }

    private func profile(_ user: HomeUser) -> some View {
        let isCurrent = user.uuid == app.session?.user.uuid
        return Button {
            guard !isCurrent else { return }
            if user.isProtected { pinTarget = user } else { Task { await app.switchHomeUser(user, pin: nil) } }
        } label: {
            VStack(spacing: theme.gap / 2) {
                PersonAvatar(name: user.displayName, url: app.profilePhoto(user.thumb), size: TVFrame.avatar * 0.6)
                    .hoverEffect(.highlight)
                caption(user.displayName, isCurrent ? "Watching now" : user.isProtected ? "PIN protected" : " ")
                    .modifier(ClearsFocusedArt())
            }
            .frame(width: TVFrame.avatar * 0.75)
        }
        .buttonStyle(.borderless)
        .buttonBorderShape(.circle)
        .accessibilityAddTraits(isCurrent ? .isSelected : [])
    }

    private func server(_ server: VerifiedServer) -> some View {
        let isCurrent = server.machineIdentifier == app.server?.machineIdentifier
        return Button {
            guard !isCurrent else { return }
            Task { await app.switchServer(server) }
        } label: {
            HStack(spacing: theme.gap / 2) {
                Image(systemName: isCurrent ? "checkmark.circle.fill" : "server.rack")
                VStack(alignment: .leading, spacing: 0) {
                    Text(server.name).font(theme.font(.caption).weight(.semibold))
                    Text(server.owned ? "Yours" : "Shared with you").font(theme.font(.overline)).opacity(0.7)
                }
                .lineLimit(1)
            }
        }
        .buttonStyle(TVRowStyle())
        .frame(width: TVFrame.poster * 1.5)
        .background(theme.palette.surface2.color, in: RoundedRectangle(cornerRadius: theme.sheetRadius))
        .accessibilityAddTraits(isCurrent ? .isSelected : [])
    }

    private func caption(_ title: String, _ detail: String) -> some View {
        VStack(spacing: 0) {
            Text(title).font(theme.font(.overline).weight(.semibold)).foregroundStyle(theme.palette.textPrimary.color)
            Text(detail).font(theme.font(.overline)).foregroundStyle(theme.palette.textSecondary.color)
        }
        .lineLimit(1)
    }
}
#endif
