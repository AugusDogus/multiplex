#if os(iOS)
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import SwiftUI
import UIKit

/// The Watch Together lobby, before playback: what the room plays, its status, and everyone
/// invited. Playback opens the player over it, and closing the player returns here.
struct LobbyView: View {
    @State private var copiedLink = false
    @Environment(AppModel.self) private var app
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.horizontalSizeClass) private var sizeClass

    /// How often the invite list is re-read, since the host can invite more friends.
    private static let refreshInterval = Duration.seconds(10)

    var body: some View {
        let participants = app.roomParticipants
        ScrollView {
            VStack(spacing: theme.gap * 1.2) {
                hero(participants)
                roster(participants)
            }
            .padding(theme.edgeInset)
            .frame(maxWidth: theme.posterWidth * 5)
            .frame(maxWidth: .infinity)
        }
        .navigationTitle(WatchTogetherCopy.title)
        .navigationBarTitleDisplayMode(.inline)
        .task {
            while !Task.isCancelled {
                await app.room.reloadRoom()
                try? await Task.sleep(for: Self.refreshInterval)
            }
        }
    }

    private func hero(_ participants: [LobbyParticipant]) -> some View {
        let item = app.room.roomItem
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius)
        return VStack(alignment: .leading, spacing: theme.gap * 0.8) {
            poster(item)
            Label(WatchTogetherCopy.title, systemImage: "person.2")
                .font(theme.font(.overline).weight(.medium))
                .foregroundStyle(theme.palette.textSecondary.color)
            VStack(alignment: .leading, spacing: 0) {
                Text(item?.detailTitle ?? app.room.room?.title ?? WatchTogetherCopy.title)
                    .font(theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                if let subtitle = item?.detailSubtitle {
                    Text(subtitle)
                        .font(theme.font(.caption))
                        .foregroundStyle(theme.palette.textSecondary.color)
                }
            }
            if let item {
                FlowLayout(spacing: theme.gap / 2) {
                    BadgeLabel(text: item.typeLabel)
                    ForEach(item.detailFacts, id: \.self) { BadgeLabel(text: $0, outlined: true) }
                }
            }
            Text(status(participants))
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textSecondary.color)
            actions
        }
        .padding(theme.gap * 1.4)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background { backdrop(item) }
        .clipShape(shape)
        .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
    }

    private func poster(_ item: MediaItem?) -> some View {
        let width = theme.gap * 6.5
        let aspect = MultiplexTile.Shape.poster.aspect
        return theme.palette.surface3.color
            .frame(width: width, height: width / CGFloat(aspect.ratio))
            .overlay {
                AsyncImage(url: app.artwork(item?.posterPath, width: width * displayScale, aspect: aspect)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    Color.clear
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: theme.tileRadius))
            .accessibilityHidden(true)
    }

    private func backdrop(_ item: MediaItem?) -> some View {
        let canvas = theme.palette.canvas.color
        return Color.clear
            .overlay {
                AsyncImage(url: app.artwork(item?.backdropPath, pixelWidth: 1280, pixelHeight: 720)) { image in
                    image.resizable().scaledToFill()
                } placeholder: {
                    theme.palette.surface1.color
                }
            }
            .overlay { LinearGradient(colors: [canvas.opacity(0.1), canvas.opacity(0.5), canvas], startPoint: .top, endPoint: .bottom) }
            .overlay { LinearGradient(colors: [canvas.opacity(0.85), canvas.opacity(0.3)], startPoint: .leading, endPoint: .trailing) }
            .clipped()
            .accessibilityHidden(true)
    }

    private func status(_ participants: [LobbyParticipant]) -> String {
        if let confirmation = app.room.inviteConfirmation { return confirmation }
        switch app.room.link {
        case .reconnecting: return WatchTogetherCopy.reconnecting
        case .disconnected: return WatchTogetherCopy.disconnectedHint
        case .idle, .connected:
            return app.goneOnHint ?? LobbyRoster.hint(
                participants: participants, needsRejoin: needsRejoin, isPlaying: app.room.isRoomPlaying
            )
        }
    }

    /// The player was closed while the room stayed open.
    private var needsRejoin: Bool { app.player.current == nil }

    private var actions: some View {
        FlowLayout(spacing: theme.gap / 2) {
            if app.room.isHost {
                Button { app.router.sheet = .roomInvite } label: { ActionLabel("Invite", "person.badge.plus") }
                    .multiplexButton()
            }
            Button { app.leaveRoom() } label: { ActionLabel("Leave", "rectangle.portrait.and.arrow.right") }
                .multiplexButton()
                .accessibilityLabel(WatchTogetherCopy.leave)
            if app.room.goingOn.next != nil {
                Button { app.followRoom() } label: { ActionLabel(WatchTogetherCopy.follow, "play.fill", isBusy: app.room.goingOn.isOpening) }
                    .multiplexButton(prominent: true)
                    .disabled(app.room.goingOn.isOpening)
            }
            startButton
            Button(action: copyLink) { ActionLabel(copiedLink ? "Copied" : WatchTogetherCopy.copyRoomLink, copiedLink ? "checkmark" : "link") }
                .multiplexButton()
        }
        .font(theme.font(.caption).weight(.medium))
    }

    @ViewBuilder private var startButton: some View {
        if case .disconnected = app.room.link {
            Button { Task { await app.room.reconnect() } } label: { ActionLabel(WatchTogetherCopy.reconnect, "arrow.clockwise") }
                .multiplexButton(prominent: true)
        } else if app.room.isRoomPlaying || needsRejoin {
            // Following the others is what most want once they have gone.
            Button { app.room.reopenPlayer() } label: { ActionLabel("Join", "play.fill") }
                .multiplexButton(prominent: app.room.goingOn.next == nil)
        } else {
            let canStart = app.room.canStart
            Button { app.room.startForEveryone() } label: { ActionLabel(WatchTogetherCopy.start, "play.fill") }
                .multiplexButton(prominent: true)
                .disabled(!canStart)
                .opacity(canStart ? 1 : MultiplexTokens.Primitive.sheetScrimOpacity)
                .accessibilityHint(canStart ? "Starts playback for everyone" : "Unlocks once this device is connected to the room")
        }
    }

    private func copyLink() {
        guard let room = app.room.room, let link = MultiplexDeepLink.room(id: room.id).webURL else { return }
        UIPasteboard.general.url = link
        copiedLink = true
        Task {
            try? await Task.sleep(for: .seconds(2))
            copiedLink = false
        }
    }

    private func roster(_ participants: [LobbyParticipant]) -> some View {
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius)
        return VStack(alignment: .leading, spacing: theme.gap * 0.8) {
            HStack {
                Text("Participants")
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .accessibilityAddTraits(.isHeader)
                Spacer()
                Text("\(app.room.room?.users.count ?? participants.count) invited")
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            LazyVGrid(columns: [GridItem(.adaptive(minimum: theme.posterWidth * 1.4), spacing: theme.gap * 0.7)], spacing: theme.gap * 0.7) {
                ForEach(participants) { row($0) }
            }
        }
        .padding(theme.gap * 1.4)
        .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
    }

    private func row(_ person: LobbyParticipant) -> some View {
        let dot = theme.gap * 0.7
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius * 0.75)
        return HStack(spacing: theme.gap * 0.7) {
            PersonAvatar(name: person.name, url: app.profilePhoto(person.thumb), size: theme.gap * 2.6)
                .overlay(alignment: .bottomTrailing) {
                    Circle()
                        .fill(person.status != .invited ? theme.palette.accent.color : theme.palette.offline.color)
                        .frame(width: dot, height: dot)
                        .overlay { Circle().strokeBorder(theme.palette.surface1.color, lineWidth: theme.hairline * 3) }
                }
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: theme.gap / 4) {
                    Text(person.name)
                        .fontWeight(.medium)
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(1)
                    if person.isLocal {
                        Text("(You)").foregroundStyle(theme.palette.textSecondary.color)
                    }
                }
                .font(theme.font(.caption))
                Text(person.standing)
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textSecondary.color)
            }
            Spacer(minLength: 0)
        }
        .padding(theme.gap * 0.7)
        .background(theme.palette.surface1.color, in: shape)
        .overlay { shape.strokeBorder(theme.hairlineColor, lineWidth: CGFloat(theme.capabilities.minStrokePx)) }
        .accessibilityElement(children: .combine)
    }
}
#endif
