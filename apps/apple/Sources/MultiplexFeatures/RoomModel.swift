#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import Observation
#if os(iOS)
import UIKit
#endif

/// Watch Together: `together.plex.tv` room plus a SyncPlay 1.6.4 session. Arbitrated
/// playback outcomes drive the local engine; transport actions go through the arbiter.
@MainActor
@Observable
public final class RoomModel {
    public private(set) var room: Room?
    public private(set) var rooms: [Room] = []
    public private(set) var seats: [MultiplexRoom.Seat] = []
    public private(set) var messages: [MultiplexRoom.Message] = []
    public private(set) var bursts: [MultiplexRoom.Burst] = []
    public private(set) var sync: MultiplexSyncState = .solo
    public private(set) var error: PlexError?
    public private(set) var isConnecting = false
    public private(set) var copyFeedback = CopyFeedbackState()

    @ObservationIgnored var session: PlexSession?
    @ObservationIgnored var server: VerifiedServer?
    @ObservationIgnored weak var player: PlayerModel?
    @ObservationIgnored private let context: PlexContext
    @ObservationIgnored private var syncPlay: SyncPlaySession?
    @ObservationIgnored private var events: Task<Void, Never>?
    /// True once the room's item is loaded and ready; until then outcomes are only recorded,
    /// and the latest authoritative state is applied once when the player becomes ready.
    @ObservationIgnored private var playerReady = false
    @ObservationIgnored private var readiness: Task<Void, Never>?
    @ObservationIgnored private var nudgeReset: Task<Void, Never>?
    @ObservationIgnored private var copyReset: Task<Void, Never>?

    init(context: PlexContext) {
        self.context = context
    }

    func clearError() { error = nil }

    public var isActive: Bool { room != nil && syncPlay != nil }

    /// Canonical Universal Link or room code for sharing the active Watch Together room.
    public var inviteLinkText: String? {
        guard let id = room?.id else { return nil }
        return MultiplexDeepLink.inviteText(forRoomID: id)
    }

    /// Copies the active room's invite link to the system pasteboard (iOS) and shows inline
    /// `"Copied"` confirmation plus the `"Invite link copied"` toast pill for ~2s.
    @discardableResult
    public func copyInviteLink() -> Bool {
        guard let invite = inviteLinkText else { return false }
        #if os(iOS)
        UIPasteboard.general.string = invite
        #endif
        let token = copyFeedback.markCopied(text: invite)
        copyReset?.cancel()
        copyReset = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(CopyFeedbackState.defaultDurationMs))
            guard !Task.isCancelled, let self else { return }
            self.copyFeedback.expire(generation: token)
        }
        return true
    }

    public func refreshRooms() async {
        guard let session else { return }
        do throws(PlexError) {
            rooms = try await Together.list(context, session: session)
        } catch {
            self.error = error
        }
    }

    /// Creates a room for `item` on the verified server, optionally inviting friends,
    /// joins SyncPlay and starts playback.
    public func start(watching item: MediaItem, invite friendIDs: [Int] = []) async {
        guard let session, let server else { return }
        await run { () async throws(PlexError) -> Room in
            try await Together.create(
                context,
                session: session,
                title: item.title,
                source: SourceURI(machineIdentifier: server.machineIdentifier, key: item.key),
                invite: friendIDs
            )
        }
    }

    public func join(_ id: String) async {
        guard let session else { return }
        await run { () async throws(PlexError) -> Room in try await Together.join(context, session: session, id: id) }
    }

    private func run(_ obtain: () async throws(PlexError) -> Room) async {
        guard let session, let server else { return }
        isConnecting = true
        defer { isConnecting = false }
        do throws(PlexError) {
            let room = try await obtain()
            if let source = room.source, source.machineIdentifier != server.machineIdentifier {
                throw .roomOnOtherServer(room: room.id, machineIdentifier: source.machineIdentifier, server: server.name)
            }
            let probe: @Sendable () async -> UInt64? = { @MainActor [weak player = self.player] in
                guard let state = player?.controller.state, state.isReadyToPlay else { return nil }
                // Positions are sampled every 250ms; project to now so heartbeats see no sampling lag.
                return state.positionMs(at: PlaybackState.clockMs())
            }
            let syncPlay = try SyncPlaySession(options: .init(
                url: Together.syncPlayURL(context, room: room),
                // Live SyncPlay never receives the Plex token; only the emulator checks membership.
                token: context.endpoints.isEmulator ? session.token : nil,
                room: room.id,
                username: session.user.username,
                maxMessages: MultiplexTokens.Primitive.chatMaxMessages,
                maxReactions: MultiplexTokens.Primitive.reactionMaxConcurrent,
                localPositionMs: probe
            ))
            playerReady = false
            listen(to: syncPlay)
            try await syncPlay.connect()
            self.room = room
            self.syncPlay = syncPlay
            player?.isRoomActive = true
            error = nil
            if let key = room.source?.key, let player, let item = await itemForRoom(key: key) {
                player.prepareForRoom(item)
                awaitReadiness(of: player, then: syncPlay)
            } else {
                playerReady = true
            }
        } catch {
            self.error = error
            leave()
        }
    }

    /// Waits (bounded) for the prepared item to load, then applies the latest room snapshot once.
    private func awaitReadiness(of player: PlayerModel, then syncPlay: SyncPlaySession) {
        readiness?.cancel()
        readiness = Task { [weak self] in
            let deadline = ContinuousClock.now + .seconds(20)
            while !Task.isCancelled, !player.controller.state.isReadyToPlay, ContinuousClock.now < deadline {
                try? await Task.sleep(for: .milliseconds(100))
            }
            guard !Task.isCancelled, let self else { return }
            let machine = await syncPlay.machine
            self.playerReady = true
            // Live rooms send counter-only State frames, so `commandID` can be 0 for a room already playing.
            guard await syncPlay.hasAuthoritativeState else { return }
            self.apply(.hardSeek(
                targetPositionMs: machine.projectedPositionMs(at: SyncPlaySession.wallClockMs()),
                paused: machine.paused
            ))
        }
    }

    private func itemForRoom(key: String) async -> MediaItem? {
        guard let server else { return nil }
        do throws(PlexError) {
            return try await LibraryClient.item(context, server, key: key)
        } catch {
            self.error = error
            return nil
        }
    }

    public func leave() {
        events?.cancel()
        events = nil
        readiness?.cancel()
        readiness = nil
        nudgeReset?.cancel()
        nudgeReset = nil
        copyReset?.cancel()
        copyReset = nil
        copyFeedback.reset()
        playerReady = false
        let leaving = (syncPlay, room, session)
        syncPlay = nil
        room = nil
        player?.isRoomActive = false
        seats = []
        messages = []
        bursts = []
        sync = .solo
        Task {
            await leaving.0?.close()
            if let room = leaving.1, let session = leaving.2 {
                do throws(PlexError) {
                    try await Together.leave(context, session: session, id: room.id)
                } catch {
                    self.error = error
                }
            }
        }
    }

    // MARK: Transport through the arbiter

    func requestPause(_ paused: Bool, at positionMs: UInt64) {
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            try await syncPlay.setPaused(paused, at: positionMs)
        }
    }

    func requestSeek(to positionMs: UInt64) {
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            try await syncPlay.seek(to: positionMs)
        }
    }

    public func sendChat(_ body: String) {
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            try await syncPlay.sendChat(body)
        }
    }

    public func react(_ reaction: String) {
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            try await syncPlay.react(reaction)
        }
    }

    public func setReady(_ ready: Bool) {
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            try await syncPlay.setReady(ready)
        }
    }

    private func perform(_ action: @escaping @Sendable (SyncPlaySession) async throws(PlexError) -> Void) {
        guard let syncPlay else { return }
        Task {
            do throws(PlexError) {
                try await action(syncPlay)
            } catch {
                self.error = error
            }
        }
    }

    // MARK: Inbound

    private func listen(to syncPlay: SyncPlaySession) {
        events?.cancel()
        let username = session?.user.username
        events = Task { [weak self] in
            for await event in syncPlay.events {
                guard let self else { return }
                self.handle(event, me: username)
            }
        }
    }

    private func handle(_ event: SyncPlaySession.Event, me: String?) {
        switch event {
        case .welcome:
            break
        case let .seats(list):
            let host = room?.users.first?.title
            seats = list.map { .init(id: $0.username, name: $0.username, isReady: $0.isReady, isHost: $0.username == host) }
        case let .playback(outcome, _):
            // Before the room's item is ready, keep the room state in the session's machine and
            // apply the latest snapshot once (see `awaitReadiness`); never act on a loading player.
            guard playerReady else { return }
            apply(outcome.action)
        case let .chat(message):
            messages.append(.init(id: message.id, author: message.author, body: message.body, isMine: message.author == me))
            messages = Array(messages.suffix(MultiplexTokens.Primitive.chatMaxMessages))
        case let .reaction(reaction):
            bursts.append(.init(id: reaction.id, reaction: reaction.emoji))
            bursts = Array(bursts.suffix(MultiplexTokens.Primitive.reactionMaxConcurrent))
        case let .protocolError(message):
            error = .syncPlay(.undecodableFrame(reason: message))
        case let .closed(reason):
            if room != nil { error = .syncPlay(.connectFailed(room: room?.id ?? "", reason: reason)) }
        }
    }

    /// Applies an arbitrated action to the local engine: rate nudge for small drift,
    /// hard seek for large drift or play/pause changes. Broadcasts are already local.
    private func apply(_ action: SyncplayAction) {
        guard let controller = player?.controller else { return }
        nudgeReset?.cancel()
        nudgeReset = nil
        switch action {
        case .none:
            if case .correcting = sync { controller.setRate(1) }
            sync = .inSync
        case let .softNudge(rate, driftMs):
            controller.setRate(rate)
            sync = .correcting(rate: rate)
            // A nudge closes its drift in bounded time; then return to 1.0x instead of sticking.
            let hold = DriftConfig.standard.nudgeHoldMs(rate: rate, driftMs: driftMs)
            nudgeReset = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(hold))
                guard !Task.isCancelled, let self else { return }
                self.player?.controller.setRate(1)
                self.sync = .inSync
            }
        case let .hardSeek(target, paused):
            controller.setRate(1)
            controller.seek(toMs: target)
            if paused { controller.pause() } else { controller.play() }
            sync = .inSync
        case let .broadcast(_, paused, positionMs):
            controller.setRate(1)
            controller.seek(toMs: positionMs)
            if paused { controller.pause() } else { controller.play() }
            sync = .inSync
        }
    }
}
#endif
