#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexMedia
import Observation
import os

/// Watch Together: `together.plex.tv` room plus a SyncPlay 1.6.4 session. Arbitrated
/// playback outcomes drive the local engine; transport actions go through the arbiter.
@MainActor
@Observable
public final class RoomModel {
    /// SyncPlay socket health for the active room.
    public enum Link: Equatable, Sendable {
        case idle
        case connected
        case reconnecting
        case disconnected(reason: String)
    }

    /// What this viewer does about the next episode of the room.
    public enum GoingOn: Equatable, Sendable {
        case staying
        /// It is on its way: its room is found or made, and its video looked up.
        case opening(MediaItem)
        /// It did not open. The viewer is still in the room, which works, and can try again.
        case failed(MediaItem)
        /// The others went on to it while this viewer sat in the lobby.
        case leftBehind(MediaItem)

        var next: MediaItem? {
            switch self {
            case .staying: nil
            case let .opening(next), let .failed(next), let .leftBehind(next): next
            }
        }

        var isOpening: Bool { if case .opening = self { true } else { false } }
    }

    /// What a room plays and the discovered server holding it, so its Home card shows artwork
    /// even when that is not the active server.
    public struct Media: Sendable, Equatable {
        public let item: MediaItem
        public let server: VerifiedServer
    }

    public private(set) var room: Room?
    public private(set) var rooms: [Room] = []
    public private(set) var sync: MultiplexSyncState = .solo
    public private(set) var link: Link = .idle
    public private(set) var error: PlexError?
    /// Why what plays did not become a room. It plays on alone, and this shows over it.
    public private(set) var notMade: Problem?
    public private(set) var isConnecting = false
    /// The room being joined, from a Home card or an incoming link.
    public private(set) var joiningRoomID: String?
    /// `Invited 2 friends` for ~2s after a successful in-room invite.
    public private(set) var inviteConfirmation: String?
    public private(set) var roster: [Seat] = []
    /// Whether the room was playing when it last said so, for the lobby's Join.
    public private(set) var isRoomPlaying = false
    /// What the active room plays, for its lobby and for reopening its player after it was closed.
    public private(set) var roomItem: MediaItem?
    public private(set) var goingOn: GoingOn = .staying
    /// Whether the viewer came here from the episode before, and the room has not started yet.
    public private(set) var isGathering = false
    /// Loaded room media by `sourceUri`.
    private var mediaBySource: [String: Media] = [:]
    /// Whether the picture stands because its server is away, or was until just now.
    private var isStill = false

    @ObservationIgnored var session: PlexSession?
    @ObservationIgnored var server: VerifiedServer?
    /// Every server discovered for this account; rooms may play from any of them.
    @ObservationIgnored var servers: [VerifiedServer] = []
    /// Makes `server` the active server before a room on it is joined.
    @ObservationIgnored var onRoomServer: (@MainActor (VerifiedServer) async -> Void)?
    /// The room was joined and its lobby can show.
    @ObservationIgnored var onJoined: (@MainActor () -> Void)?
    /// Something to say that is no failure of the room, or `nil` when it no longer holds.
    @ObservationIgnored var onNotice: (@MainActor (Problem?) -> Void)?
    /// The room was left or ended, so its lobby has nothing to show.
    @ObservationIgnored var onLeft: (@MainActor () -> Void)?
    @ObservationIgnored weak var player: PlayerModel?
    @ObservationIgnored weak var watch: ServerWatch?
    @ObservationIgnored private let context: PlexContext
    @ObservationIgnored private var syncPlay: SyncPlaySession?
    /// Lets only the newest room finish joining.
    @ObservationIgnored private let entry = RoomEntry()
    @ObservationIgnored private var events: Task<Void, Never>?
    /// True once the room's item is loaded and ready; until then outcomes are only recorded,
    /// and the latest authoritative state is applied once when the player becomes ready.
    @ObservationIgnored private var playerReady = false
    @ObservationIgnored private var readiness: Task<Void, Never>?
    /// Samples player buffer readiness and sends SyncPlay `Set.ready` on each transition.
    @ObservationIgnored private var readySignal: Task<Void, Never>?
    @ObservationIgnored private var readyReporter = ReadyReporter()
    /// Keeps the player with the room.
    @ObservationIgnored private var follower = RoomFollower()
    @ObservationIgnored private var outage = RoomOutage()
    /// Waits for a jump to land, or for a hold or a nudge to be over.
    @ObservationIgnored private var settling: Task<Void, Never>?
    /// The way to the room of the next episode, until the player closes or the room does.
    @ObservationIgnored private var going: Task<Void, Never>?
    /// Watches whether the others go on.
    @ObservationIgnored private var companions: Task<Void, Never>?
    /// Starts the room of the next episode once everybody is there.
    @ObservationIgnored private var starting: Task<Void, Never>?
    /// What follows the room's episode. The player forgets it when it closes.
    @ObservationIgnored private var nextEpisode: MediaItem?
    @ObservationIgnored private var inviteReset: Task<Void, Never>?
    @ObservationIgnored private var mediaTask: Task<Void, Never>?
    private static let log = Logger(subsystem: "gg.multiplex", category: "RoomModel")
    /// How often to look whether a jump has landed.
    private static let landingCheck = Duration.milliseconds(50)

    init(context: PlexContext) {
        self.context = context
    }

    func clearError() {
        error = nil
        notMade = nil
    }

    public var isActive: Bool { room != nil && syncPlay != nil }

    /// `sync` as the viewer sees it. The room's clock runs on without a picture that waits for data or
    /// has stopped, so neither is in sync.
    var shownSync: MultiplexSyncState {
        if isGathering, link == .connected, !isRoomPlaying { return .gathering }
        guard isRoomPlaying, let state = player?.controller.state else { return sync }
        switch sync {
        case .solo, .gathering, .reconnecting, .disconnected: return sync
        case .inSync, .correcting:
            if case .failed = state.status { return .solo }
            return isStill || state.status == .loading || state.isBuffering ? .correcting(rate: 1) : sync
        }
    }

    /// Whether the signed-in user hosts the active room.
    public var isHost: Bool {
        guard let room, let session else { return false }
        return WatchTogether.isHost(of: room, userID: session.user.id)
    }

    /// Anyone may start, and nobody is waited for: it takes only the room and something to play.
    public var canStart: Bool { link == .connected && roomItem != nil }

    /// Keeps Home's rooms current while it is on screen: friends open and close them, and Plex sends
    /// nothing to say so. Runs until cancelled.
    public func watchRooms() async {
        while !Task.isCancelled {
            if room == nil { await refreshRooms() }
            do { try await Task.sleep(for: .seconds(10)) } catch { return }
        }
    }

    /// Reloads the account's rooms for Home. Home never waits on Watch Together: a failure keeps
    /// the last known list and is only logged.
    public func refreshRooms() async {
        if let session { await refreshRooms(of: session) { [weak self] in self?.session == session } }
    }

    /// Also for somebody who is only just being signed in, whose Home opens with their rooms in it.
    /// - Parameter isWanted: Whether it is still them once the answer is here.
    func refreshRooms(of session: PlexSession, isWanted: () -> Bool) async {
        do throws(PlexError) {
            let loaded = try await Together.list(context, session: session)
            guard isWanted() else { return }
            rooms = WatchTogether.listedRooms(loaded, active: room)
            loadMedia()
        } catch {
            Self.log.error("Watch Together rooms unavailable: \(error.description, privacy: .public)")
        }
    }

    public func media(for room: Room) -> Media? {
        room.sourceUri.flatMap { mediaBySource[$0] }
    }

    /// Every server a room may play from.
    private var candidateServers: [VerifiedServer] {
        servers.isEmpty ? (server.map { [$0] } ?? []) : servers
    }

    /// Loads what each listed room plays, for its card artwork. A room whose media cannot be
    /// loaded keeps the tile placeholder; joining it reports the actual problem.
    private func loadMedia() {
        mediaTask?.cancel()
        let listed = Set(rooms.compactMap(\.sourceUri))
        mediaBySource = mediaBySource.filter { listed.contains($0.key) }
        let missing = rooms.filter { media(for: $0) == nil }
        guard !missing.isEmpty else { return }
        let candidates = candidateServers
        mediaTask = Task { [weak self, context] in
            for room in missing {
                guard let uri = room.sourceUri,
                      let found = try? WatchTogether.resolveSource(of: room, in: candidates).get()
                else { continue }
                do throws(PlexError) {
                    let item = try await LibraryClient.item(context, found.server, key: found.source.key, includeMarkers: false)
                    guard !Task.isCancelled, let self else { return }
                    self.mediaBySource[uri] = Media(item: item, server: found.server)
                } catch {
                    if Task.isCancelled { return }
                    Self.log.error("Room \(room.id, privacy: .public) artwork unavailable: \(error.description, privacy: .public)")
                }
            }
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

    /// Makes a room of what the player shows, which goes on in it from where it is. Whatever fails, it goes on
    /// alone and no room is left behind.
    func goOnTogether(inviting friendIDs: [Int]) async {
        guard let session, let server, let player, let item = player.current, player.hasMatchingPlaybackServer, !isConnecting else { return }
        let attempt = entry.begin()
        isConnecting = true
        defer { if entry.isCurrent(attempt) { isConnecting = false } }
        clearError()
        let source = SourceURI(machineIdentifier: server.machineIdentifier, key: item.key)
        do throws(PlexError) {
            let opened = try await RoomHere.open(
                in: AccountRooms(context: context, session: session), title: item.title, source: source, invite: friendIDs,
                takeSeat: { room throws(PlexError) in try self.seat(in: room, playing: item, source: source, session: session) },
                place: {
                    guard entry.isCurrent(attempt), player.isFullScreen, player.current?.ratingKey == item.ratingKey else { return nil }
                    return .init(isPaused: !player.controller.state.isUnderWay, positionMs: player.controller.reading.positionMs)
                }
            )
            guard let opened else { return }
            goOn(in: opened, playing: Media(item: item, server: server), on: player)
        } catch {
            guard entry.isCurrent(attempt) else { return }
            notMade = Problem(error, after: "The room was not made.")
        }
    }

    private func goOn(in opened: RoomHere.Opened, playing media: Media, on player: PlayerModel) {
        // A room can be open while the viewer watches something else.
        if room != nil { close() }
        endFollowing()
        follower = RoomFollower()
        room = opened.room
        syncPlay = opened.seat
        roomItem = media.item
        isRoomPlaying = player.controller.state.isUnderWay
        link = .connected
        list(opened.room, playing: media)
        player.continueInRoom()
        playerReady = true
        listen(to: opened.seat, news: .init())
        reportReadiness(of: player, to: opened.seat)
        watchCompanions(in: opened.seat)
    }

    public func join(_ id: String) async {
        if isActive, room?.id == id {
            // Rejoining would give up the seat first, for nothing.
            if let onJoined { onJoined() } else { reopenPlayer() }
            return
        }
        guard let session else { return }
        joiningRoomID = id
        defer { if joiningRoomID == id { joiningRoomID = nil } }
        await run { () async throws(PlexError) -> Room in try await Together.join(context, session: session, id: id) }
    }

    /// Invites Plex friends to the active room (`POST /rooms/{id}/invite`).
    @discardableResult
    public func invite(_ friendIDs: [Int]) async -> Bool {
        guard let room, let session, !friendIDs.isEmpty else { return false }
        do throws(PlexError) {
            try await Together.invite(context, session: session, roomId: room.id, users: friendIDs)
        } catch {
            self.error = error
            return false
        }
        await reloadRoom()
        inviteConfirmation = WatchTogetherCopy.invited(friendIDs.count)
        inviteReset?.cancel()
        inviteReset = Task { [weak self] in
            try? await Task.sleep(for: .seconds(2))
            guard !Task.isCancelled, let self else { return }
            self.inviteConfirmation = nil
        }
        return true
    }

    /// Reloads who is invited to the active room. A failure keeps the last known list.
    func reloadRoom() async {
        guard let session, let current = room else { return }
        do throws(PlexError) {
            let loaded = try await Together.get(context, session: session, id: current.id)
            guard room?.id == loaded.id else { return }
            room = loaded
            rooms = rooms.map { $0.id == loaded.id ? loaded : $0 }
        } catch {
            Self.log.error("Room \(current.id, privacy: .public) not refreshed: \(error.description, privacy: .public)")
        }
    }

    /// Resolves the room's media on any discovered server and loads it before joining SyncPlay,
    /// so a room whose title cannot be played is never activated.
    private func run(_ obtain: () async throws(PlexError) -> Room) async {
        guard let session else { return }
        if room != nil || syncPlay != nil || isConnecting { close() }
        let attempt = entry.begin()
        isConnecting = true
        defer { if entry.isCurrent(attempt) { isConnecting = false } }
        do throws(PlexError) {
            let room = try await obtain()
            let (roomServer, source) = try WatchTogether.resolveSource(of: room, in: candidateServers).get()
            let item = try await loadRoomItem(room: room, source: source, from: roomServer)
            // A replaced attempt must not switch servers under the one that replaced it.
            try entry.check(attempt)
            if roomServer.machineIdentifier != server?.machineIdentifier {
                await onRoomServer?(roomServer)
                try entry.check(attempt)
            }
            guard server?.machineIdentifier == roomServer.machineIdentifier else {
                throw .roomMediaUnavailable(room: room.title, reason: "Multiplex could not switch to \(roomServer.name)")
            }
            let syncPlay = try seat(in: room, playing: item, source: source, session: session)
            playerReady = false
            follower = RoomFollower()
            listen(to: syncPlay)
            try await entry.connect(syncPlay, for: attempt)
            self.room = room
            self.syncPlay = syncPlay
            roomItem = item
            list(room, playing: Media(item: item, server: roomServer))
            link = .connected
            player?.isRoomActive = true
            error = nil
            if let player {
                // Joining waited for the room to say where it is.
                let machine = await syncPlay.machine
                try entry.check(attempt)
                open(item, in: player, at: machine, presenting: false)
                awaitReadiness(of: player, then: syncPlay)
                reportReadiness(of: player, to: syncPlay)
                watchCompanions(in: syncPlay)
            }
            onJoined?()
        } catch {
            guard entry.isCurrent(attempt) else { return }
            self.error = error
            resetLocalState()
        }
    }

    /// A seat in `room` for the player of `item`, not connected yet.
    private func seat(in room: Room, playing item: MediaItem, source: SourceURI, session: PlexSession) throws(PlexError) -> SyncPlaySession {
        // Between two episodes the player can still hold the one before.
        let probe: @Sendable () async -> UInt64? = { @MainActor [weak self, weak player = self.player] in
            guard let player, player.current?.ratingKey == item.ratingKey, self?.outage.mayBeReady == true else { return nil }
            let reading = player.controller.reading
            return reading.isLoading ? nil : reading.positionMs
        }
        return try SyncPlaySession(options: .init(
            url: Together.syncPlayURL(context, room: room),
            // Live SyncPlay never receives the Plex token; only the emulator checks membership.
            token: context.endpoints.isEmulator ? session.token : nil,
            room: room.id,
            username: SeatName.of(userID: session.user.id, identity: context.identity),
            localPositionMs: probe,
            sourceUri: source.rawValue
        ))
    }

    // MARK: The next episode

    /// Takes this viewer to the room of `next`, which this seat or another one makes. They stay where they are
    /// until it is there, so a failure leaves them in a room that works.
    func goOn(to next: MediaItem, why: GoOn) {
        guard going == nil, let session, let server, let from = room, let syncPlay else { return }
        if case .failed = goingOn { onNotice?(nil) }
        goingOn = .opening(next)
        going = Task { [weak self, context] in
            var seat: SyncPlaySession?
            do throws(PlexError) {
                let names = await syncPlay.seats.map(\.username)
                let own = await syncPlay.machine.localDeviceID
                let source = SourceURI(machineIdentifier: server.machineIdentifier, key: next.key)
                let opened = try await NextRoom(rooms: AccountRooms(context: context, session: session))
                    .open(from: .init(room: from, names: names, own: own), title: next.title, source: source, why: why)
                guard !Task.isCancelled, let opened, let self else { return }
                let item = try await self.loadRoomItem(room: opened.room, source: source, from: server)
                let taken = try self.seat(in: opened.room, playing: item, source: source, session: session)
                seat = taken
                try await taken.connect()
                let hasStarted = await taken.hasAuthoritativeState
                let machine = await taken.machine
                guard !Task.isCancelled, self.syncPlay === syncPlay else { return await taken.close() }
                // Before anybody had left for the next one.
                let awaited = Succession.others(names, own: own)
                self.arrive(in: opened, on: taken, playing: item, from: server, awaited: awaited, atMs: hasStarted ? machine.projectedPositionMs(at: SyncPlaySession.wallClockMs()) : 0)
            } catch {
                await seat?.close()
                guard !Task.isCancelled, let self, self.syncPlay === syncPlay else { return }
                self.going = nil
                self.goingOn = .failed(next)
                self.onNotice?(Problem(error, after: "The next episode did not open for the room, and you are still in this one."))
            }
        }
    }

    /// Moves to the room of the next episode, and leaves the one before it.
    private func arrive(in opened: NextRoom.Opened, on seat: SyncPlaySession, playing item: MediaItem, from server: VerifiedServer, awaited: [String], atMs: UInt64) {
        guard let player else { return }
        let before = (room: room, syncPlay: syncPlay)
        endFollowing()
        follower = RoomFollower()
        let room = opened.room
        self.room = room
        syncPlay = seat
        roomItem = item
        isRoomPlaying = false
        isGathering = true
        roster = []
        sync = .solo
        link = .connected
        error = nil
        if let left = before.room { rooms.removeAll { $0.id == left.id } }
        list(room, playing: Media(item: item, server: server))
        listen(to: seat)
        player.prepareForRoom(item, atMs: atMs, presenting: true, keepsQuality: true)
        awaitReadiness(of: player, then: seat, isReopening: true)
        reportReadiness(of: player, to: seat)
        watchCompanions(in: seat)
        starting = Task { [weak self] in
            let isTurn = await NextRoom.awaitStart(of: room, awaited: awaited) {
                NextRoom.Sight(own: await seat.machine.localDeviceID, seats: await seat.seats, hasStarted: await seat.hasAuthoritativeState)
            }
            guard isTurn, !Task.isCancelled, let self, self.syncPlay === seat else { return }
            self.requestPause(false, at: 0)
        }
        if !opened.leftOut.isEmpty {
            let names = opened.leftOut.formatted(.list(type: .and))
            onNotice?(Problem("\(names) could not be invited to this episode, because Plex did not let you. Somebody who is friends with them on Plex has to start it for them."))
        }
        Task {
            await before.syncPlay?.close()
            if let left = before.room { await remove(left) }
        }
    }

    /// Calls off a next episode that is still on its way: whoever closes the player is not taken along.
    private func stay() {
        going?.cancel()
        going = nil
        goingOn = .staying
    }

    /// With Auto Play on, goes along when somebody goes on while Up Next is up here too, and when the room has
    /// played out while this player still loads. In the lobby it only tells that the others have gone.
    private func watchCompanions(in syncPlay: SyncPlaySession) {
        companions?.cancel()
        companions = Task { [weak self] in
            /// Whoever goes on leaves the room, so another number in it is a reason to look.
            var seatsSeen: Int?
            while !Task.isCancelled {
                try? await Task.sleep(for: .milliseconds(NextRoomTimes().lookMs))
                guard !Task.isCancelled, let self, self.syncPlay === syncPlay, let player = self.player else { return }
                let isRoomItem = self.roomItem != nil && player.current?.ratingKey == self.roomItem?.ratingKey
                if isRoomItem, let following = player.followingEpisode { self.nextEpisode = following }
                guard let next = self.nextEpisode, self.going == nil else { continue }
                guard isRoomItem, player.isFullScreen else {
                    if seatsSeen == self.roster.count { continue }
                    seatsSeen = self.roster.count
                    let haveGone = await self.haveGoneOn(to: next)
                    if self.going == nil, !Task.isCancelled { self.goingOn = haveGone ? .leftBehind(next) : .staying }
                    continue
                }
                seatsSeen = nil
                if case .leftBehind = self.goingOn { self.goingOn = .staying }
                guard player.autoPlaysNextEpisode, !player.upNextDismissed else { continue }
                if self.goingOn == .staying, await self.isOver(syncPlay) { self.goOn(to: next, why: .due) }
                let others = Succession.others(self.roster.map(\.username), own: await syncPlay.machine.localDeviceID)
                guard player.shouldShowUpNext, !others.isEmpty, await self.haveGoneOn(to: next), !Task.isCancelled else { continue }
                self.goOn(to: next, why: .due)
            }
        }
    }

    /// How long after its end a room takes along a player that never got there.
    private static let stuckMs: UInt64 = 3_000

    /// Whether the room has played out, which a player that is still loading has not.
    private func isOver(_ syncPlay: SyncPlaySession) async -> Bool {
        guard let durationMs = player?.durationMs, await syncPlay.hasAuthoritativeState else { return false }
        let machine = await syncPlay.machine
        return !machine.paused && machine.projectedPositionMs(at: SyncPlaySession.wallClockMs()) > durationMs + Self.stuckMs
    }

    /// Whether others have made the room for `next`. A look that fails finds none.
    private func haveGoneOn(to next: MediaItem) async -> Bool {
        guard let session, let server, let room else { return false }
        let source = SourceURI(machineIdentifier: server.machineIdentifier, key: next.key)
        return (try? await NextRoom(rooms: AccountRooms(context: context, session: session)).look(from: room, for: source)) != nil
    }

    /// Shows the joined room on Home at once, without waiting for the next room list from Plex.
    private func list(_ room: Room, playing media: Media) {
        rooms = WatchTogether.listedRooms(rooms, active: room)
        if let uri = room.sourceUri { mediaBySource[uri] = media }
    }

    /// The player is closing while the room stays open: room state is only recorded until
    /// `reopenPlayer`, and the empty player reports this seat as not ready.
    func detachPlayer() {
        guard isActive else { return }
        stay()
        playerReady = false
        readiness?.cancel()
        readiness = nil
        carryOut(follower.end())
        if case .correcting = sync { sync = .inSync }
    }

    /// Returns to the active room's video. A closed player loads it again and, once ready, moves
    /// to where the room is now.
    public func reopenPlayer() {
        guard let player, let syncPlay, let roomItem else { return }
        if player.current?.ratingKey == roomItem.ratingKey {
            player.isFullScreen = true
            return
        }
        readiness?.cancel()
        readiness = Task { [weak self] in
            let machine = await syncPlay.machine
            guard !Task.isCancelled, let self, self.syncPlay === syncPlay else { return }
            self.open(roomItem, in: player, at: machine, presenting: true)
            self.awaitReadiness(of: player, then: syncPlay)
        }
    }

    /// Loads the room's video from where the room is, so that the server prepares no other part of it.
    private func open(_ item: MediaItem, in player: PlayerModel, at machine: SyncplayMachine, presenting: Bool) {
        let start = follower.reopening(machine, durationMs: item.duration.map { UInt64(max(0, $0).whole) }, nowMs: SyncPlaySession.wallClockMs())
        player.prepareForRoom(item, atMs: start.positionMs, presenting: presenting)
    }

    /// Opens the room's video again after its stream was lost: where the room is now, or where it goes back
    /// to when nobody saw the rest. Returns whether there is a room to go by.
    func reopenStream() -> Bool {
        guard let player, let syncPlay, link == .connected, let roomItem, player.current?.ratingKey == roomItem.ratingKey else { return false }
        detachPlayer()
        readiness = Task { [weak self] in
            let machine = await syncPlay.machine
            let backMs = await syncPlay.goesBackTo()
            guard !Task.isCancelled, let self, self.syncPlay === syncPlay else { return }
            let place = if self.outage.isStill, let backMs {
                LivePlaybackSnapshot(positionMs: backMs, autoplay: false)
            } else {
                self.follower.reopening(machine, durationMs: player.durationMs, nowMs: SyncPlaySession.wallClockMs())
            }
            await player.reopen(at: place)
            guard !Task.isCancelled, self.syncPlay === syncPlay else { return }
            self.awaitReadiness(of: player, then: syncPlay, isReopening: true)
        }
        return true
    }

    private func loadRoomItem(room: Room, source: SourceURI, from roomServer: VerifiedServer) async throws(PlexError) -> MediaItem {
        let item: MediaItem
        do throws(PlexError) {
            item = try await LibraryClient.item(context, roomServer, key: source.key)
        } catch {
            Self.log.error("Room \(room.id, privacy: .public) media \(source.key, privacy: .public) failed to load: \(error.description, privacy: .public)")
            throw .roomMediaUnavailable(room: room.title, reason: "\(roomServer.name) could not load what it plays")
        }
        guard item.playable == .video || item.playable == .audio else {
            throw .roomMediaUnavailable(room: room.title, reason: "\"\(item.title)\" has no playable media on \(roomServer.name)")
        }
        return item
    }

    /// Waits for the prepared item to load, then applies the latest room snapshot once. A load
    /// failure closes the room instead of syncing a player that has nothing to play.
    /// - Parameter isReopening: The viewer is in the room already and can retry, so a failure keeps waiting.
    private func awaitReadiness(of player: PlayerModel, then syncPlay: SyncPlaySession, isReopening: Bool = false) {
        readiness?.cancel()
        let beganAtMs = SyncPlaySession.wallClockMs()
        readiness = Task { [weak self] in
            while !Task.isCancelled {
                let state = player.controller.state
                if case .failed = state.status {
                    if !isReopening { break }
                } else if state.isReadyToPlay {
                    break
                }
                try? await Task.sleep(for: .milliseconds(100))
            }
            guard !Task.isCancelled, let self, self.syncPlay === syncPlay else { return }
            if case .failed = player.controller.state.status {
                let title = self.room?.title ?? "this room"
                self.error = .roomMediaUnavailable(room: title, reason: "its video did not open on this device")
                self.close()
                return
            }
            let machine = await syncPlay.machine
            self.playerReady = true
            self.follower.costs.opened(in: max(SyncPlaySession.wallClockMs(), beganAtMs) - beganAtMs)
            // Live rooms send counter-only State frames, so `commandID` can be 0 for a room already playing.
            // After an outage `lookForOutage` decides where this seat goes.
            guard await syncPlay.hasAuthoritativeState, !self.outage.isStill else { return }
            self.rejoin(machine)
        }
    }

    /// Sends `Set.ready` automatically from the player's buffer state while the room link is up:
    /// ready once the item is loaded and not stalled for data, not ready while buffering. Sent
    /// once per transition, and again after a join, drop or reconnect.
    private func reportReadiness(of player: PlayerModel, to syncPlay: SyncPlaySession) {
        readySignal?.cancel()
        readyReporter.reset()
        readySignal = Task { [weak self, weak player] in
            while !Task.isCancelled {
                guard let self, let player, self.syncPlay === syncPlay else { return }
                await self.lookForOutage(of: player, in: syncPlay)
                guard self.syncPlay === syncPlay else { return }
                let playerReady = player.controller.state.isPlayerReady && self.outage.mayBeReady
                if let isReady = self.readyReporter.next(playerReady: playerReady, connected: self.link == .connected) {
                    do throws(PlexError) {
                        try await syncPlay.setReady(isReady)
                    } catch {
                        guard self.syncPlay === syncPlay else { return }
                        self.readyReporter.reset()
                        self.error = error
                    }
                }
                try? await Task.sleep(for: .milliseconds(250))
            }
        }
    }

    /// Keeps this seat out of the room while its picture stands because the server is away, and brings it
    /// back once the picture is there again: the room goes to where it had one when nobody has had one since,
    /// and otherwise this seat joins it where it is.
    private func lookForOutage(of player: PlayerModel, in syncPlay: SyncPlaySession) async {
        guard let roomItem, player.current?.ratingKey == roomItem.ratingKey else {
            endOutage()
            return
        }
        let controller = player.controller
        let step = outage.look(
            hasPicture: playerReady && controller.state.isPlayerReady && !controller.reading.isLoading,
            isServerAway: controller.state.isAwaitingServer || watch?.away != nil, nowMs: SyncPlaySession.wallClockMs()
        )
        switch step {
        case .nothing: break
        case .asks: watch?.doubt()
        case .stands:
            isStill = true
            carryOut(follower.end())
        case .runs:
            // Or the first jump in the room would count as another outage.
            watch?.heardFromServer()
            await comeBack(to: syncPlay)
            if self.syncPlay === syncPlay { endOutage() }
        }
    }

    private func comeBack(to syncPlay: SyncPlaySession) async {
        // A room that is not connected is joined by `reconnect`.
        guard link == .connected, await syncPlay.hasAuthoritativeState else { return }
        if let backMs = await syncPlay.goesBackTo() {
            do throws(PlexError) {
                // The player follows it like any other jump of its viewer.
                return try await syncPlay.seek(to: backMs)
            } catch {
                self.error = error
            }
        }
        let machine = await syncPlay.machine
        guard self.syncPlay === syncPlay else { return }
        rejoin(machine)
    }

    private func endOutage() {
        outage.end()
        if isStill { isStill = false }
    }

    /// Re-opens SyncPlay after a drop, then snaps to the room's confirmed timeline.
    public func reconnect() async {
        guard let syncPlay, room != nil else { return }
        link = .reconnecting
        sync = .reconnecting
        do throws(PlexError) {
            try await syncPlay.reconnect()
        } catch {
            guard self.syncPlay === syncPlay else { return }
            link = .disconnected(reason: error.userFacingMessage)
            sync = .disconnected
            self.error = error
            return
        }
        guard self.syncPlay === syncPlay else { return }
        readyReporter.reset()
        link = .connected
        sync = .inSync
        error = nil
        guard playerReady, !outage.isStill, await syncPlay.hasAuthoritativeState else { return }
        let machine = await syncPlay.machine
        rejoin(machine)
    }

    /// Leave Room: gives up the seat and takes this account out of the room for good, host or guest. The
    /// others keep it.
    public func leave() {
        let left = room
        close()
        if let left { Task { await remove(left) } }
    }

    /// Gives up the seat, or stops joining a room. The room stays on Home, to come back to.
    public func close() {
        let closing = syncPlay
        entry.cancel()
        isConnecting = false
        resetLocalState()
        Task { await closing?.close() }
    }

    /// Takes this account out of `target`, which may be a card on Home. The list reloads only once Plex has
    /// settled it, so the room never reappears.
    func remove(_ target: Room) async {
        if room?.id == target.id { return leave() }
        guard let session else { return }
        let listed = rooms
        rooms.removeAll { $0.id == target.id }
        do throws(PlexError) {
            try await Together.leave(context, session: session, id: target.id)
        } catch {
            guard self.session == session else { return }
            rooms = listed
            self.error = error
        }
        await refreshRooms()
    }

    /// Closes any room and forgets the account's room list (sign-out, profile switch).
    func reset() {
        close()
        session = nil
        mediaTask?.cancel()
        mediaBySource = [:]
        rooms = []
        error = nil
    }

    private func resetLocalState() {
        endFollowing()
        if syncPlay != nil { player?.controller.setRate(1) }
        // Prepared behind the lobby and never opened: nothing is left to play it for.
        if syncPlay != nil, let player, !player.isFullScreen, case .video = player.presentation { player.stop() }
        syncPlay = nil
        room = nil
        roomItem = nil
        isRoomPlaying = false
        isGathering = false
        player?.isRoomActive = false
        onLeft?()
        roster = []
        sync = .solo
        link = .idle
    }

    /// Stops everything that keeps the player with the room it is in.
    private func endFollowing() {
        stay()
        events?.cancel()
        events = nil
        readiness?.cancel()
        readiness = nil
        readySignal?.cancel()
        readySignal = nil
        companions?.cancel()
        companions = nil
        starting?.cancel()
        starting = nil
        nextEpisode = nil
        readyReporter.reset()
        carryOut(follower.end())
        endOutage()
        inviteReset?.cancel()
        inviteReset = nil
        inviteConfirmation = nil
        playerReady = false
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

    /// Start, for anyone in the room: plays its video for everyone.
    public func startForEveryone() {
        guard canStart else { return }
        let reading = playerReady ? player?.controller.reading : nil
        perform { (syncPlay: SyncPlaySession) async throws(PlexError) in
            let position = await WatchTogether.startPositionMs(player: reading, room: syncPlay.machine, nowMs: SyncPlaySession.wallClockMs())
            try await syncPlay.setPaused(false, at: position)
        }
    }

    private func perform(_ action: @escaping @Sendable (SyncPlaySession) async throws(PlexError) -> Void) {
        guard let syncPlay, let room else { return }
        guard link == .connected else {
            error = .syncPlay(.notConnected(room: room.title))
            return
        }
        Task {
            do throws(PlexError) {
                try await action(syncPlay)
            } catch {
                self.error = error
            }
        }
    }

    // MARK: Inbound

    /// - Parameter news: For a new room that this seat has told where it is.
    private func listen(to syncPlay: SyncPlaySession, news: RoomHere.News? = nil) {
        events?.cancel()
        events = Task { [weak self] in
            var news = news
            for await event in syncPlay.events {
                guard let self else { return }
                if news?.isCurrent(event) != false { self.handle(event, from: syncPlay) }
            }
        }
    }

    private func handle(_ event: SyncPlaySession.Event, from source: SyncPlaySession) {
        switch event {
        case .welcome:
            break
        case let .seats(list):
            roster = list
        case let .playback(outcome, _):
            // Before the room's item is ready, keep the room state in the session's machine and
            // apply the latest snapshot once (see `awaitReadiness`); never act on a loading player.
            let wasPlaying = isRoomPlaying
            noteRoomPlaying(outcome.action)
            guard playerReady else {
                // Started from the lobby while the video still loads: the player shows that.
                if isRoomPlaying, !wasPlaying, let roomItem, player?.current?.ratingKey == roomItem.ratingKey { openPlayerOnStart() }
                return
            }
            // Without a picture there is nothing to correct.
            if !outage.isStill { apply(outcome) }
        case let .protocolError(message):
            error = .syncPlay(.undecodableFrame(reason: message))
        case let .closed(reason):
            // A dropped socket must never keep claiming "In sync": show it and offer Reconnect.
            guard room != nil, syncPlay === source, link != .reconnecting else { return }
            carryOut(follower.end())
            player?.controller.setRate(1)
            link = .disconnected(reason: reason)
            sync = .disconnected
        }
    }

    private func noteRoomPlaying(_ action: SyncplayAction) {
        switch action {
        case let .hardSeek(_, paused), let .broadcast(_, paused, _): isRoomPlaying = !paused
        case .softNudge: isRoomPlaying = true
        case .none: break
        }
        if isRoomPlaying { isGathering = false }
    }

    /// Playback is starting: opens the prepared player over the lobby.
    private func openPlayerOnStart() {
        guard let player, !player.isFullScreen else { return }
        player.isFullScreen = true
    }

    /// Joins the room's timeline where it is now.
    private func rejoin(_ machine: SyncplayMachine) {
        guard let controller = player?.controller else { return }
        isRoomPlaying = !machine.paused
        if isRoomPlaying {
            isGathering = false
            openPlayerOnStart()
        }
        carryOut(follower.rejoin(machine, player: controller.reading, nowMs: SyncPlaySession.wallClockMs()))
        sync = .inSync
    }

    /// Has the player do what the room says. The player's own viewer asked for a broadcast.
    private func apply(_ outcome: SyncplayOutcome) {
        guard let controller = player?.controller else { return }
        noteRoomPlaying(outcome.action)
        if isRoomPlaying { openPlayerOnStart() }
        carryOut(follower.follow(outcome, player: controller.reading, nowMs: SyncPlaySession.wallClockMs()))
        // By what the player says: the viewer may have chosen a speed before the room, and a stall or a new
        // item can have put it back to 1.0x.
        if outcome.accepted, abs(controller.state.rate - follower.rate) > 0.0005 { controller.setRate(follower.rate) }
        sync = follower.rate == 1 ? .inSync : .correcting(rate: follower.rate)
    }

    private func carryOut(_ moves: [PlayerMove]) {
        settling?.cancel()
        settling = nil
        guard let controller = player?.controller else { return }
        for move in moves {
            switch move {
            case let .seek(positionMs): controller.seek(toMs: positionMs)
            case .play: controller.play()
            case .pause: controller.pause()
            case let .rate(rate): controller.setRate(rate)
            case let .hold(held): controller.hold(held)
            }
        }
        let wait = follower.wait
        guard wait != .nothing else { return }
        settling = Task { [weak self] in
            while true {
                switch wait {
                case .nothing: return
                case .landing: try? await Task.sleep(for: Self.landingCheck)
                case let .until(ms): try? await Task.sleep(for: .milliseconds(ms - min(ms, SyncPlaySession.wallClockMs())))
                }
                guard !Task.isCancelled, let self, let controller = self.player?.controller else { return }
                let moves = self.follower.settle(controller.reading, nowMs: SyncPlaySession.wallClockMs())
                guard self.follower.wait == wait, moves.isEmpty else {
                    self.settled(moves)
                    return
                }
            }
        }
    }

    private func settled(_ moves: [PlayerMove]) {
        carryOut(moves)
        if case .correcting = sync, follower.rate == 1 { sync = .inSync }
    }
}

/// Restarts Home's room watch when the profile changes or the app comes back to the front.
struct RoomWatch: Hashable {
    let user: String?
    let isActive: Bool
}
#endif
