#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together room: SyncPlay status, participant roster with each seat's automatic buffer
/// readiness, host Start, invites, reconnect and leave, on one floating glass panel with solid
/// controls inside it. Value types only, so the primitive stays independent of the protocol core.
public struct MultiplexRoom: View {
    public struct Seat: Identifiable, Sendable, Equatable {
        public let id: String
        public let name: String
        public let isReady: Bool?
        public let isHost: Bool
        /// Their account's photo; their initial stands in without one.
        public let photo: URL?

        public init(id: String, name: String, isReady: Bool?, isHost: Bool, photo: URL? = nil) {
            self.id = id
            self.name = name
            self.photo = photo
            self.isReady = isReady
            self.isHost = isHost
        }
    }

    /// Who may start playback, matching Web and Desktop: the host's Start unlocks once everyone
    /// present is ready; guests wait for the host.
    public enum StartControl {
        case hidden
        case waitingForHost
        case host(enabled: Bool, start: () -> Void)
    }

    let title: String?
    let sync: MultiplexSyncState
    let seats: [Seat]
    let notice: String?
    let isActive: Bool
    let startControl: StartControl
    let onInvite: (() -> Void)?
    let onReconnect: (() -> Void)?
    let onLeave: (() -> Void)?
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    public init(
        title: String? = nil,
        sync: MultiplexSyncState = .solo,
        seats: [Seat],
        notice: String? = nil,
        isActive: Bool = true,
        startControl: StartControl = .hidden,
        onInvite: (() -> Void)? = nil,
        onReconnect: (() -> Void)? = nil,
        onLeave: (() -> Void)? = nil
    ) {
        self.title = title
        self.sync = sync
        self.seats = seats
        self.notice = notice
        self.isActive = isActive
        self.startControl = startControl
        self.onInvite = onInvite
        self.onReconnect = onReconnect
        self.onLeave = onLeave
    }

    private var isDisconnected: Bool {
        switch sync {
        case .disconnected, .reconnecting: true
        case .solo, .inSync, .correcting: false
        }
    }

    public var body: some View {
        // The notice floats above the panel, not on it: glass never sits on glass.
        VStack(spacing: theme.gap / 2) {
            if let notice, !notice.isEmpty {
                noticePill(notice)
            }
            VStack(alignment: .leading, spacing: theme.gap) {
                headerSection
                if isDisconnected {
                    reconnectRow
                }
                rosterSection
                actionsRow
            }
            .padding(theme.gap)
            .multiplexRoomPanel()
        }
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade(ms: MultiplexTokens.Motion.sheetMs) : MultiplexMotion.transition,
            value: notice
        )
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: seats
        )
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: sync
        )
    }

    private var headerSection: some View {
        VStack(alignment: .leading, spacing: theme.gap / 3) {
            if let title, !title.isEmpty {
                Text(title)
                    .font(theme.font(.title))
                    .foregroundStyle(theme.palette.textPrimary.color)
                    .lineLimit(2)
            }
            // Status and invite share a line where both fit whole; otherwise they stack.
            ViewThatFits(in: .horizontal) {
                HStack(spacing: theme.gap / 2) {
                    syncStatusBadge
                    Spacer(minLength: 0)
                    inviteButton
                }
                VStack(alignment: .leading, spacing: theme.gap / 2) {
                    syncStatusBadge
                    inviteButton
                }
            }
            .lineLimit(1)
        }
    }

    @ViewBuilder private var inviteButton: some View {
        if let onInvite, !isDisconnected {
            Button(action: onInvite) {
                Label("Invite Friends", systemImage: "person.badge.plus")
                    .font(theme.font(.caption).weight(.semibold))
            }
            .multiplexButton()
        }
    }

    @ViewBuilder private var syncStatusBadge: some View {
        switch sync {
        case .inSync:
            Label("In sync", systemImage: "checkmark.circle.fill")
                .accessibilityRemoveTraits(.isSelected)
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.syncActive.color)
        case let .correcting(rate):
            Label(rate >= 1 ? "Catching up" : "Easing back", systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.warning.color)
        case .reconnecting:
            Label("Reconnecting", systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.warning.color)
        case .disconnected:
            Label("Disconnected", systemImage: "wifi.exclamationmark")
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.offline.color)
        case .solo:
            if isActive {
                Label("SyncPlay connected", systemImage: "person.2.fill")
                    .font(theme.font(.caption).weight(.medium))
                    .foregroundStyle(theme.palette.textSecondary.color)
            } else {
                Label("Not connected", systemImage: "person.2.slash")
                    .font(theme.font(.caption).weight(.medium))
                    .foregroundStyle(theme.palette.offline.color)
            }
        }
    }

    private var reconnectRow: some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text("Lost the connection to the room. Playback stays where it is; reconnect to sync again, or leave the room.")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textSecondary.color)
            if let onReconnect {
                Button(action: onReconnect) {
                    Label("Reconnect", systemImage: "arrow.clockwise")
                        .font(theme.font(.caption).weight(.semibold))
                }
                .multiplexButton(prominent: true)
                .disabled(sync == .reconnecting)
            }
        }
    }

    @ViewBuilder private var startAction: some View {
        switch startControl {
        case .hidden:
            EmptyView()
        case .waitingForHost:
            Text("Waiting for the host to start")
                .font(theme.font(.caption))
                .foregroundStyle(theme.palette.textTertiary.color)
        case let .host(enabled, start):
            Button(action: start) {
                Label("Start", systemImage: "play.fill")
                    .font(theme.font(.caption).weight(.semibold))
                    .lineLimit(1)
                    .fixedSize(horizontal: true, vertical: false)
            }
            .multiplexButton(prominent: enabled)
            .disabled(!enabled)
            .accessibilityHint(enabled ? "Starts playback for everyone" : "Unlocks once everyone is ready")
        }
    }

    private func noticePill(_ message: String) -> some View {
        HStack(spacing: theme.gap / 3) {
            Image(systemName: "checkmark.circle.fill")
                .foregroundStyle(theme.palette.syncActive.color)
                .accessibilityHidden(true)
            Text(message)
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.textPrimary.color)
                .lineLimit(1)
        }
        .padding(.horizontal, theme.gap * 0.85)
        .padding(.vertical, theme.gap * 0.45)
        .multiplexGlass(in: Capsule())
        .shadow(
            color: theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity),
            radius: CGFloat(MultiplexTokens.Focus.glowRadiusPx)
        )
        .transition(
            reduceMotion
                ? .opacity
                : .move(edge: .top)
                    .combined(with: .scale(scale: MultiplexMotion.subtleEntryScale))
                    .combined(with: .opacity)
        )
        .allowsHitTesting(false)
        .accessibilityLabel(message)
    }

    private var rosterSection: some View {
        let visibleSeats = Array(seats.prefix(MultiplexTokens.Primitive.roomSeatsMax))
        return VStack(alignment: .leading, spacing: theme.gap / 2) {
            Text(visibleSeats.isEmpty ? "Participants" : "Participants (\(visibleSeats.count))")
                .font(theme.font(.overline))
                .foregroundStyle(theme.palette.textTertiary.color)

            if visibleSeats.isEmpty {
                Text("Waiting for viewers to join this room.")
                    .font(theme.font(.caption))
                    .foregroundStyle(theme.palette.textSecondary.color)
            } else {
                // Hugs a short roster; one taller than the panel scrolls instead of overflowing.
                ViewThatFits(in: .vertical) {
                    seatList(visibleSeats)
                    ScrollView { seatList(visibleSeats) }
                }
            }
        }
    }

    private func seatList(_ visibleSeats: [Seat]) -> some View {
        VStack(alignment: .leading, spacing: theme.gap / 2) {
            ForEach(visibleSeats) { seat in
                seatRow(seat)
            }
        }
    }

    private func seatRow(_ seat: Seat) -> some View {
        let avatar = theme.vh(MultiplexTokens.Primitive.roomAvatarVh)
        return HStack(spacing: theme.gap * 0.6) {
            AsyncImage(url: seat.photo) { image in
                image.resizable().scaledToFill()
            } placeholder: {
                Text(seat.name.prefix(1).uppercased())
                    .font(theme.font(.body).weight(.semibold))
                    .foregroundStyle(theme.palette.textPrimary.color)
            }
                .frame(width: avatar, height: avatar)
                .background(theme.palette.surface3.color)
                .clipShape(Circle())
                .overlay {
                    Circle().strokeBorder(ringColor(seat), lineWidth: CGFloat(MultiplexTokens.Focus.outlineWidthPx))
                }
            VStack(alignment: .leading, spacing: theme.gap / 6) {
                HStack(spacing: theme.gap / 3) {
                    Text(seat.name)
                        .font(theme.font(.body))
                        .foregroundStyle(theme.palette.textPrimary.color)
                        .lineLimit(1)
                    if seat.isHost {
                        Text("Host")
                            .font(theme.font(.overline).weight(.semibold))
                            .foregroundStyle(theme.palette.host.color)
                    }
                }
                Text(readinessLabel(for: seat))
                    .font(theme.font(.caption))
                    .foregroundStyle(readinessColor(for: seat))
            }
            Spacer(minLength: 0)
        }
        .accessibilityElement(children: .combine)
        .accessibilityLabel("\(seat.name)\(seat.isHost ? ", host" : ""), \(readinessLabel(for: seat))")
        #if os(tvOS)
        .focusable()
        #endif
    }

    private var actionsRow: some View {
        HStack(spacing: theme.gap / 2) {
            if !isDisconnected { startAction }
            Spacer(minLength: 0)
            if let onLeave {
                Button("Leave Room", role: .destructive, action: onLeave)
                    .font(theme.font(.caption).weight(.semibold))
                    .lineLimit(1)
                    .fixedSize()
                    .multiplexButton()
            }
        }
        #if os(tvOS)
        .focusSection()
        #endif
    }

    private func ringColor(_ seat: Seat) -> Color {
        if seat.isHost { return theme.palette.host.color }
        return readinessColor(for: seat)
    }

    private func readinessColor(for seat: Seat) -> Color {
        switch seat.isReady {
        case true?: return theme.palette.syncActive.color
        case false?: return theme.palette.warning.color
        case nil: return theme.palette.offline.color
        }
    }

    /// Read-only status from the seat's automatic SyncPlay `Set.ready` (player buffer readiness).
    private func readinessLabel(for seat: Seat) -> String {
        switch seat.isReady {
        case true?: return "Ready"
        case false?: return "Buffering"
        case nil: return "Joining"
        }
    }
}

extension View {
    /// The floating glass panel a room sits on. A canvas scrim between the glass and the text keeps
    /// the roster legible over bright video.
    public func multiplexRoomPanel() -> some View {
        modifier(RoomPanelSurface())
    }
}

private struct RoomPanelSurface: ViewModifier {
    @Environment(\.multiplexTheme) private var theme

    func body(content: Content) -> some View {
        let shape = RoundedRectangle(cornerRadius: theme.sheetRadius)
        content
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(theme.palette.canvas.color.opacity(MultiplexTokens.Primitive.sheetScrimOpacity), in: shape)
            .multiplexGlass(in: shape)
    }
}
#endif
