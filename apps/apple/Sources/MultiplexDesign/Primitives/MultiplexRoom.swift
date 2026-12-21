#if os(iOS) || os(tvOS)
import MultiplexDesignTokens
import SwiftUI

/// Watch Together room: SyncPlay status, invite code, participant roster, ready toggle and leave.
/// Value types only, so the primitive stays independent of the protocol core.
public struct MultiplexRoom: View {
    public struct Seat: Identifiable, Sendable, Equatable {
        public let id: String
        public let name: String
        public let isReady: Bool?
        public let isHost: Bool

        public init(id: String, name: String, isReady: Bool?, isHost: Bool) {
            self.id = id
            self.name = name
            self.isReady = isReady
            self.isHost = isHost
        }
    }

    let title: String?
    let sync: MultiplexSyncState
    let seats: [Seat]
    let inviteCode: String?
    let isInviteCopied: Bool
    let inviteToastMessage: String?
    let isLocalReady: Bool
    let isActive: Bool
    let onCopyInvite: (() -> Void)?
    let onToggleReady: (() -> Void)?
    let onLeave: (() -> Void)?
    @Environment(\.multiplexTheme) private var theme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    public init(
        title: String? = nil,
        sync: MultiplexSyncState = .solo,
        seats: [Seat],
        inviteCode: String? = nil,
        isInviteCopied: Bool = false,
        inviteToastMessage: String? = nil,
        isLocalReady: Bool = false,
        isActive: Bool = true,
        onCopyInvite: (() -> Void)? = nil,
        onToggleReady: (() -> Void)? = nil,
        onLeave: (() -> Void)? = nil
    ) {
        self.title = title
        self.sync = sync
        self.seats = seats
        self.inviteCode = inviteCode
        self.isInviteCopied = isInviteCopied
        self.inviteToastMessage = inviteToastMessage
        self.isLocalReady = isLocalReady
        self.isActive = isActive
        self.onCopyInvite = onCopyInvite
        self.onToggleReady = onToggleReady
        self.onLeave = onLeave
    }

    public var body: some View {
        VStack(alignment: .leading, spacing: theme.gap) {
            headerSection
            if let inviteCode, !inviteCode.isEmpty, let onCopyInvite {
                inviteRow(code: inviteCode, onCopy: onCopyInvite)
            }
            rosterSection
            if onToggleReady != nil || onLeave != nil {
                actionsRow
            }
        }
        .padding(theme.gap)
        .overlay(alignment: .top) {
            if let toast = inviteToastMessage, !toast.isEmpty {
                copyToastPill(toast)
            }
        }
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade(ms: MultiplexTokens.Motion.sheetMs) : MultiplexMotion.transition,
            value: inviteToastMessage
        )
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: isInviteCopied
        )
        .animation(
            reduceMotion ? MultiplexMotion.reducedMotionFade() : MultiplexMotion.press,
            value: isLocalReady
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
            syncStatusBadge
        }
    }

    @ViewBuilder private var syncStatusBadge: some View {
        switch sync {
        case .inSync:
            Label("In sync", systemImage: "checkmark.circle.fill")
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.syncActive.color)
        case let .correcting(rate):
            Label(rate >= 1 ? "Catching up" : "Easing back", systemImage: "arrow.triangle.2.circlepath")
                .font(theme.font(.caption).weight(.medium))
                .foregroundStyle(theme.palette.warning.color)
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

    private func inviteRow(code: String, onCopy: @escaping () -> Void) -> some View {
        HStack(spacing: theme.gap / 2) {
            VStack(alignment: .leading, spacing: theme.gap / 4) {
                Text("Room Invite")
                    .font(theme.font(.overline))
                    .foregroundStyle(theme.palette.textTertiary.color)
                Text(code)
                    .font(theme.font(.caption).monospaced())
                    .foregroundStyle(theme.palette.textSecondary.color)
                    .lineLimit(1)
                    .truncationMode(.middle)
            }
            Spacer(minLength: 0)
            Button(action: onCopy) {
                HStack(spacing: theme.gap / 3) {
                    Image(systemName: isInviteCopied ? "checkmark" : "link")
                        .contentTransition(.symbolEffect(.replace))
                    Text(isInviteCopied ? "Copied" : "Copy Invite")
                        .lineLimit(1)
                }
                .font(theme.font(.caption).weight(.semibold))
                .foregroundStyle(isInviteCopied ? theme.palette.syncActive.color : theme.palette.textPrimary.color)
                .padding(.horizontal, theme.gap * 0.85)
                .padding(.vertical, theme.gap * 0.45)
                .multiplexGlass(in: Capsule(), interactive: true)
            }
            .multiplexPressStyle()
            .accessibilityLabel(isInviteCopied ? "Invite link copied" : "Copy invite link")
        }
        .padding(.vertical, theme.gap / 3)
        .overlay(alignment: .top) {
            Rectangle().fill(theme.hairlineColor).frame(height: theme.hairline)
        }
        .overlay(alignment: .bottom) {
            Rectangle().fill(theme.hairlineColor).frame(height: theme.hairline)
        }
    }

    private func copyToastPill(_ message: String) -> some View {
        HStack(spacing: theme.gap / 3) {
            Image(systemName: "checkmark.circle.fill")
                .foregroundStyle(theme.palette.syncActive.color)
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
        .padding(.top, theme.gap / 2)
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
                VStack(alignment: .leading, spacing: theme.gap / 2) {
                    ForEach(visibleSeats) { seat in
                        seatRow(seat)
                    }
                }
            }
        }
    }

    private func seatRow(_ seat: Seat) -> some View {
        let avatar = theme.vh(MultiplexTokens.Primitive.roomAvatarVh)
        return HStack(spacing: theme.gap * 0.6) {
            Text(seat.name.prefix(1).uppercased())
                .font(theme.font(.body).weight(.semibold))
                .foregroundStyle(theme.palette.textPrimary.color)
                .frame(width: avatar, height: avatar)
                .background(theme.palette.surface3.color, in: Circle())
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
            if let onToggleReady {
                Button(action: onToggleReady) {
                    Label(
                        isLocalReady ? "Ready" : "Mark Ready",
                        systemImage: isLocalReady ? "checkmark.circle.fill" : "circle"
                    )
                    .font(theme.font(.caption).weight(.semibold))
                }
                .multiplexGlassButton(prominent: isLocalReady)
                .accessibilityLabel(isLocalReady ? "Ready, tap to mark not ready" : "Mark ready")
            }
            Spacer(minLength: 0)
            if let onLeave {
                Button("Leave Room", role: .destructive, action: onLeave)
                    .font(theme.font(.caption).weight(.semibold))
                    .multiplexGlassButton()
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

    private func readinessLabel(for seat: Seat) -> String {
        switch seat.isReady {
        case true?: return "Ready"
        case false?: return "Not ready"
        case nil: return "Joining"
        }
    }
}
#endif
