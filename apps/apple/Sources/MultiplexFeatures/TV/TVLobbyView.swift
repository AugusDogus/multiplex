#if os(tvOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI

/// The Watch Together lobby, before playback: what the room plays, its status, and everyone in it.
/// Playback opens the player over it, and closing the player comes back here.
struct TVLobbyView: View {
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme

    /// How often the invite list is re-read, since friends can invite friends.
    private static let refreshInterval = Duration.seconds(10)

    /// What the room played, for the moment between leaving it and this page closing.
    @State private var lastItem: MediaItem?

    var body: some View {
        let people = participants
        TVPage(resting: spotlight) { spotlight in
            if app.room.room != nil {
                VStack(alignment: .leading, spacing: theme.gap) {
                    if let spotlight { TVTitleBlock(spotlight: spotlight) }
                    Label(status(people), systemImage: "person.2.fill")
                        .font(theme.font(.caption).weight(.semibold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    actions
                }
                .padding(.leading, TVFrame.inset)
                .frame(height: TVFrame.shelfTop + TVFrame.gap * 3, alignment: .bottomLeading)
                VStack(alignment: .leading, spacing: theme.gap) {
                    Text(app.room.room.map { WatchTogetherCopy.participantsSummary(for: $0.users) } ?? "")
                        .font(theme.font(.body).weight(.bold))
                        .foregroundStyle(theme.palette.textPrimary.color)
                    HStack(alignment: .top, spacing: TVFrame.gap) {
                        ForEach(people) { person($0) }
                    }
                }
                .padding(.leading, TVFrame.inset)
                .offset(y: TVFrame.shelfTop + TVFrame.gap * 5)
            }
        }
        .onChange(of: app.room.roomItem, initial: true) { _, item in
            if let item { lastItem = item }
        }
        .task {
            while !Task.isCancelled {
                await app.room.reloadRoom()
                try? await Task.sleep(for: Self.refreshInterval)
            }
        }
    }

    private var spotlight: TVSpotlight {
        (app.room.roomItem ?? lastItem).map { app.spotlight(for: $0) } ?? TVSpotlight(title: app.room.room?.title ?? WatchTogetherCopy.title)
    }

    private var participants: [LobbyParticipant] {
        guard let room = app.room.room, let user = app.session?.user else { return [] }
        return LobbyRoster.participants(room: room, seats: app.room.roster, localUser: user, friends: app.friends)
    }

    /// The player was closed while the room stayed open.
    private var needsRejoin: Bool { app.player.current == nil }

    private func status(_ people: [LobbyParticipant]) -> String {
        if let confirmation = app.room.inviteConfirmation { return confirmation }
        return switch app.room.link {
        case .reconnecting: WatchTogetherCopy.reconnecting
        case .disconnected: WatchTogetherCopy.disconnectedHint
        case .idle, .connected:
            LobbyRoster.hint(
                participants: people, isHost: app.room.isHost,
                canStart: app.room.canStart || needsRejoin, isPlaying: app.room.isRoomPlaying
            )
        }
    }

    private var actions: some View {
        HStack(spacing: theme.gap / 2) {
            mainAction
            Button("Invite", systemImage: "person.badge.plus") { app.router.sheet = .roomInvite }
            Button(WatchTogetherCopy.leave, systemImage: "rectangle.portrait.and.arrow.right") { app.room.leave() }
        }
        .buttonStyle(TVActionStyle())
        .focusSection()
    }

    @ViewBuilder private var mainAction: some View {
        if case .disconnected = app.room.link {
            Button(WatchTogetherCopy.reconnect, systemImage: "arrow.clockwise") { Task { await app.room.reconnect() } }
                .buttonStyle(TVActionStyle(isMain: true))
        } else if app.room.isRoomPlaying || needsRejoin {
            Button("Join", systemImage: "play.fill") { app.room.reopenPlayer() }
                .buttonStyle(TVActionStyle(isMain: true))
        } else if app.room.isHost {
            let canStart = app.room.canStart
            // Stays focusable while others get ready, so focus does not jump when it unlocks.
            Button { if canStart { app.room.startForEveryone() } } label: {
                Label {
                    Text(WatchTogetherCopy.start)
                } icon: {
                    if canStart { Image(systemName: "play.fill") } else { ProgressView() }
                }
            }
            .buttonStyle(TVActionStyle(isMain: true))
            .accessibilityHint(canStart ? "Starts playback for everyone" : "Unlocks once the stream is ready for everyone here")
        }
    }

    private func person(_ person: LobbyParticipant) -> some View {
        let isHere = person.status == .inLobby
        return VStack(spacing: theme.gap / 2) {
            PersonAvatar(name: person.name, url: app.profilePhoto(person.thumb), size: TVFrame.avatar * 0.75)
                .opacity(isHere ? 1 : MultiplexTokens.Primitive.sheetScrimOpacity)
                .overlay {
                    if isHere { Circle().strokeBorder(theme.palette.syncActive.color, lineWidth: theme.hairline * 4) }
                }
            VStack(spacing: 0) {
                Text(person.isLocal ? "\(person.name) (You)" : person.name)
                    .font(theme.font(.overline).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                Text(person.status.label)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            .lineLimit(1)
        }
        .frame(width: TVFrame.avatar)
        .accessibilityElement(children: .combine)
    }
}
#endif
