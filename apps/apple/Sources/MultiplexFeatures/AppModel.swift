#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesignTokens
import MultiplexMedia
import Observation
import os
import Security

/// Primary navigation tabs on iPhone/iPad (3 primary tabs + 1 detached Search tab).
public enum AppTab: Hashable, Sendable {
    case home
    case library
    case rooms
    case search
}

/// App-wide state shared by the iPhone/iPad and Apple TV shells. All Plex traffic is
/// client-direct: plex.tv, the verified PMS endpoint, together.plex.tv and SyncPlay.
@MainActor
@Observable
public final class AppModel {
    public enum Phase: Equatable {
        case restoring
        case signedOut
        case linking(code: String, link: URL)
        case connecting
        case ready
        case failed(PlexError)
    }

    public private(set) var phase: Phase = .restoring
    public private(set) var session: PlexSession?
    public private(set) var servers: [VerifiedServer] = []
    public private(set) var server: VerifiedServer?
    public private(set) var continueWatching: [MediaItem] = []
    public private(set) var libraries: [Library] = []
    /// The account's Plex-synced sidebar pins (`clients.plex.tv`), shared with every Plex client.
    /// `nil` until loaded, or when they could not be read.
    public private(set) var sidebarPins: SidebarPins?
    /// The library whose pin is being saved; pin changes run one at a time so a failure rolls
    /// back exactly.
    public private(set) var pinChangeInFlight: PinnedSource.Identity?
    public private(set) var dvr: DVR?
    public private(set) var channels: [LiveChannel] = []
    public private(set) var guide: [EpgAiring] = []
    public private(set) var homeUsers: [HomeUser] = []
    public private(set) var friends: [PlexFriend] = []
    public private(set) var pendingDeepLink: MultiplexDeepLink?
    public var requestedTab: AppTab?
    /// Non-fatal problem worth showing once (the app keeps working). Always sanitized.
    public private(set) var notice: String?

    public let tier: MultiplexTier
    public let context: PlexContext
    public let player: PlayerModel
    public let room: RoomModel
    public let downloads: DownloadsManager
    @ObservationIgnored private let store: TokenStore
    @ObservationIgnored private var linkTask: Task<Void, Never>?
    @ObservationIgnored private let startupError: PlexError?
    #if DEBUG
    @ObservationIgnored private let debugToken: String?
    #endif

    private static let selectedServerDefaultsKey = "gg.multiplex.selectedServerMachineID"
    private static let log = Logger(subsystem: "gg.multiplex", category: "AppModel")

    private var activeProfileDefaultsKey: String {
        "gg.multiplex.activeProfileUUID:\(context.endpoints.credentialScope)"
    }

    /// True when the active (or last signed-in) Plex Home profile has local downloaded items
    /// playable without network connectivity.
    public var hasOfflineDownloads: Bool {
        !downloads.completedEntries.isEmpty
    }

    /// `MULTIPLEX_EMULATOR_ORIGIN` (for example `http://127.0.0.1:8787`) points every client
    /// call at `bun run emulate`; otherwise the app talks to live Plex.
    public init(tier: MultiplexTier, platform: String, device: String, environment: [String: String] = ProcessInfo.processInfo.environment) {
        self.tier = tier
        var endpoints = Endpoints.live
        var startupError: PlexError?
        if let origin = environment["MULTIPLEX_EMULATOR_ORIGIN"] {
            do throws(PlexError) {
                guard let url = URL(string: origin) else {
                    throw .invalidURL(operation: "Read MULTIPLEX_EMULATOR_ORIGIN", value: origin)
                }
                endpoints = try Endpoints.emulator(origin: url)
            } catch {
                startupError = error
            }
        }
        self.startupError = startupError
        #if DEBUG
        let envDebugToken = environment["MPX_DEBUG_TOKEN"]?.trimmingCharacters(in: .whitespacesAndNewlines)
        let defaultsDebugToken = UserDefaults.standard.string(forKey: "mpx_debug_token")?.trimmingCharacters(in: .whitespacesAndNewlines)
        if defaultsDebugToken != nil {
            UserDefaults.standard.removeObject(forKey: "mpx_debug_token")
        }
        let rawDebugToken = (envDebugToken?.isEmpty == false) ? envDebugToken : defaultsDebugToken
        debugToken = (rawDebugToken?.isEmpty == false) ? rawDebugToken : nil
        #endif
        let identity = ClientIdentity(clientIdentifier: InstallIdentity.clientIdentifier(), platform: platform, device: device)
        context = PlexContext(endpoints: endpoints, identity: identity)
        store = TokenStore(scope: endpoints.credentialScope)
        downloads = DownloadsManager()
        #if DEBUG
        let hasStoredCredential = store.load() != nil || debugToken != nil
        #else
        let hasStoredCredential = store.load() != nil
        #endif
        if hasStoredCredential {
            let savedProfile = UserDefaults.standard.string(forKey: "gg.multiplex.activeProfileUUID:\(endpoints.credentialScope)")
            let savedServer = UserDefaults.standard.string(forKey: Self.selectedServerDefaultsKey)
            downloads.setScope(profileUUID: savedProfile, serverMachineIdentifier: savedServer)
        }
        player = PlayerModel(context: context, identity: identity, tier: tier)
        room = RoomModel(context: context)
        room.player = player
        player.downloads = downloads
        player.onProgressCommitted = { [weak self] in
            guard let self else { return }
            Task { await self.refreshContinueWatching() }
        }
        player.onNotice = { [weak self] message in
            self?.presentNotice(message)
        }
        player.onSeek = { [weak self] positionMs in
            self?.seek(to: positionMs)
        }
        room.onRoomServer = { [weak self] server in
            await self?.switchServer(server)
        }
    }

    // MARK: Deep Links & Universal Links

    /// Handles `multiplex://room/<id>` and `multiplex.gg` Universal Links (`/r/`, `/room/`, `/watch/`).
    /// Persists across sign-in and auto-joins once `phase == .ready`.
    public func handleDeepLink(_ url: URL) {
        guard let link = MultiplexDeepLink(url: url) else { return }
        pendingDeepLink = link
        if phase == .ready {
            Task { await self.consumePendingDeepLink() }
        }
    }

    private func consumePendingDeepLink() async {
        guard phase == .ready, let link = pendingDeepLink else { return }
        pendingDeepLink = nil
        switch link {
        case let .room(id):
            requestedTab = .rooms
            await room.join(id)
        }
    }

    // MARK: Sign-in & Plex Home

    public func start() async {
        if let startupError {
            phase = .failed(startupError)
            return
        }
        #if DEBUG
        if let debugToken {
            await finishSignIn(token: debugToken, persist: false)
            return
        }
        #endif
        guard let token = store.load() else {
            phase = .signedOut
            return
        }
        await finishSignIn(token: token, persist: true)
    }

    public func beginSignIn() {
        linkTask?.cancel()
        linkTask = Task {
            do throws(PlexError) {
                let pin = try await PlexAuth.createPin(context)
                phase = .linking(code: pin.code, link: context.endpoints.link)
                let token = try await PlexAuth.waitForToken(context, pin: pin)
                await finishSignIn(token: token, persist: true)
            } catch {
                if case .cancelled = error { return }
                phase = .failed(error)
            }
        }
    }

    public func cancelSignIn() {
        linkTask?.cancel()
        phase = .signedOut
    }

    public func signOut() {
        store.clear()
        UserDefaults.standard.removeObject(forKey: activeProfileDefaultsKey)
        downloads.cancelAllActiveDownloads()
        downloads.setScope(profileUUID: nil, serverMachineIdentifier: nil)
        player.stop()
        player.server = nil
        room.reset()
        room.session = nil
        room.server = nil
        room.servers = []
        session = nil
        servers = []
        server = nil
        continueWatching = []
        libraries = []
        sidebarPins = nil
        dvr = nil
        channels = []
        guide = []
        homeUsers = []
        friends = []
        phase = .signedOut
    }

    /// Switches the active Plex Home profile, surfacing any failure as a notice.
    @discardableResult
    public func switchHomeUser(_ user: HomeUser, pin: String?) async -> Bool {
        switch await switchHomeProfile(user, pin: pin) {
        case .success:
            return true
        case let .failure(error):
            // A failed sign-in after switching already shows the failure screen.
            if case .failed = phase { return false }
            presentNotice(error.userFacingMessage)
            return false
        }
    }

    /// Switches the active Plex Home profile (`POST /api/v2/home/users/{uuid}/switch`). Protected
    /// profiles need their 4-digit PIN; a wrong PIN fails with `homePinRejected` and keeps the
    /// current profile.
    public func switchHomeProfile(_ user: HomeUser, pin: String?) async -> Result<Void, PlexError> {
        guard let session else { return .failure(.cancelled(operation: "Switch Plex Home user")) }
        do throws(PlexError) {
            let switched = try await PlexHomeClient.switchUser(
                context,
                token: session.token,
                userUUID: user.uuid,
                pin: pin,
                profileName: user.displayName
            )
            player.stop()
            room.reset()
            await finishSignIn(token: switched.token, persist: true)
            if case let .failed(error) = phase { return .failure(error) }
            return .success(())
        } catch {
            return .failure(error)
        }
    }

    private func finishSignIn(token: String, persist: Bool) async {
        phase = .connecting
        do throws(PlexError) {
            let session = try await PlexAuth.signIn(context, token: token)
            if persist {
                let saved = store.save(token)
                if saved != errSecSuccess {
                    presentNotice("Signed in, but your Plex sign-in could not be saved to the Keychain (status \(saved)). You will need to link again next launch.")
                }
            }
            let discovered = try await Discovery.allServers(context, token: token)
            let preferredID = UserDefaults.standard.string(forKey: Self.selectedServerDefaultsKey)
            guard let selected = discovered.first(where: { $0.machineIdentifier == preferredID }) ?? discovered.first else {
                throw .noServerFound
            }
            if self.session?.token != session.token { sidebarPins = nil }
            self.session = session
            self.servers = discovered
            self.server = selected
            if persist {
                UserDefaults.standard.set(session.user.uuid, forKey: activeProfileDefaultsKey)
            }
            downloads.setScope(profileUUID: session.user.uuid, serverMachineIdentifier: selected.machineIdentifier)
            player.server = selected
            room.session = session
            room.server = selected
            room.servers = discovered
            await flushPendingOfflineProgress(profileUUID: session.user.uuid, servers: discovered)
            try await reload()
            phase = .ready
            await refreshAccountExtras()
            await consumePendingDeepLink()
        } catch {
            if persist, case .httpStatus(_, _, 401) = error {
                store.clear()
                UserDefaults.standard.removeObject(forKey: activeProfileDefaultsKey)
                downloads.setScope(profileUUID: nil, serverMachineIdentifier: nil)
            }
            phase = .failed(error)
        }
    }

    /// Flushes any locally recorded offline resume positions and scrobbles to their matching PMS.
    private func flushPendingOfflineProgress(profileUUID: String, servers: [VerifiedServer]) async {
        let failures = await downloads.flushPendingOfflineProgress(
            profileUUID: profileUUID,
            servers: servers,
            context: context
        )
        for failure in failures {
            Self.log.error("Deferred offline progress flush failed for \(failure.key.ratingKey, privacy: .public): \(failure.error.description, privacy: .public)")
        }
    }

    public func refreshAccountExtras() async {
        guard let session else { return }
        do throws(PlexError) {
            homeUsers = try await PlexHomeClient.users(context, token: session.token)
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            homeUsers = []
        } catch {
            Self.log.error("Plex Home users unavailable: \(error.description, privacy: .public)")
        }

        do throws(PlexError) {
            friends = try await FriendsClient.list(context, token: session.token)
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            friends = []
        } catch {
            Self.log.error("Plex friends unavailable: \(error.description, privacy: .public)")
        }
    }

    public func switchServer(_ next: VerifiedServer) async {
        guard next.machineIdentifier != server?.machineIdentifier else { return }
        player.stop()
        room.leave()
        server = next
        downloads.setScope(profileUUID: session?.user.uuid ?? downloads.activeProfileUUID, serverMachineIdentifier: next.machineIdentifier)
        player.server = next
        room.server = next
        continueWatching = []
        libraries = []
        dvr = nil
        channels = []
        guide = []
        UserDefaults.standard.set(next.machineIdentifier, forKey: Self.selectedServerDefaultsKey)
        await refresh()
    }

    // MARK: Library

    public func reload() async throws(PlexError) {
        guard let server else { return }
        let token = session?.token
        async let pins = Self.loadSidebarPins(context, token: token)
        libraries = try await LibraryClient.all(context, server)
        applyLoadedSidebarPins(await pins, token: token)
        await refreshContinueWatching()
        // Live TV is optional: servers without a DVR (or without Plex Pass) answer 403/404.
        dvr = nil
        channels = []
        guide = []
        do throws(PlexError) {
            guard let dvr = try await LibraryClient.dvrs(context, server).first else { return }
            self.dvr = dvr
            channels = try await LibraryClient.channels(context, server, dvr: dvr)
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            return
        } catch {
            presentNotice(error.userFacingMessage)
            return
        }
        await refreshGuide()
    }

    /// Pull-to-refresh: flushes pending offline progress and reloads libraries, continue watching and guide.
    public func refresh() async {
        if let profileUUID = session?.user.uuid, !servers.isEmpty {
            await flushPendingOfflineProgress(profileUUID: profileUUID, servers: servers)
        }
        do throws(PlexError) {
            try await reload()
        } catch {
            presentNotice(error.userFacingMessage)
        }
    }

    public func refreshContinueWatching() async {
        guard let server else { return }
        do throws(PlexError) {
            continueWatching = try await PlexLibrary.continueWatching(context, server)
        } catch let .httpStatus(_, _, status) where status == 404 {
            continueWatching = []
        } catch {
            presentNotice(error.userFacingMessage)
        }
    }

    public func refreshGuide(now: Date = Date()) async {
        guard let server, let dvr else { return }
        let slotMinutes = MultiplexTokens.Primitive.epgSlotMinutes
        let start = EpgGuide.windowStart(containing: now, slotMinutes: slotMinutes)
        let end = start.addingTimeInterval(TimeInterval(slotMinutes * 60 * Self.guideSlots))
        do throws(PlexError) {
            guide = try await LibraryClient.guide(context, server, dvr: dvr, from: start, to: end)
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            guide = []
        } catch {
            presentNotice(error.userFacingMessage)
        }
    }

    /// Visible guide width, in `epgSlotMinutes` slots.
    public static let guideSlots = 6

    public func libraries(of kind: MediaKind) -> [Library] {
        libraries.filter { $0.kind == kind }
    }

    // MARK: Pinned libraries (Plex-synced sidebar pins)

    /// Pins in exact Plex order, across every server on the account.
    public var pinnedSources: [PinnedSource] {
        sidebarPins?.pinnedSources ?? []
    }

    /// Every library on the current server, pinned ones first in Plex pin order.
    public var orderedLibraries: [Library] {
        guard let server, let sidebarPins else { return libraries }
        return sidebarPins.ordered(libraries, machineIdentifier: server.machineIdentifier)
    }

    public func pinIdentity(for library: Library) -> PinnedSource.Identity? {
        guard let server else { return nil }
        return PinnedSource.Identity.library(machineIdentifier: server.machineIdentifier, sectionKey: library.section.key)
    }

    public func isLibraryPinned(_ library: Library) -> Bool {
        guard let identity = pinIdentity(for: library) else { return false }
        return sidebarPins?.isPinned(identity) ?? false
    }

    /// Pins or unpins `library` in Plex. The change shows at once and is rolled back, with a
    /// notice, if Plex does not save it.
    public func togglePinnedLibrary(_ library: Library) async {
        guard let session, let server, pinChangeInFlight == nil else { return }
        let source = PinnedSource(section: library.section, server: server)
        let pin = !isLibraryPinned(library)
        let before = sidebarPins
        pinChangeInFlight = source.identity
        defer { pinChangeInFlight = nil }
        let current = before ?? SidebarPins()
        sidebarPins = pin ? current.pinning(source) : current.unpinning(source.identity)
        do throws(PlexError) {
            let saved = try await PlexSidebarPins.setPinned(pin, source, context, token: session.token)
            guard self.session?.token == session.token else { return }
            sidebarPins = saved
        } catch {
            guard self.session?.token == session.token else { return }
            sidebarPins = before
            let title = library.section.title
            let outcome = pin
                ? "Could not pin \"\(title)\" in Plex, so it is still unpinned."
                : "Could not unpin \"\(title)\" in Plex, so it is still pinned."
            presentNotice("\(outcome) \(error.userFacingMessage)")
        }
    }

    nonisolated private static func loadSidebarPins(_ context: PlexContext, token: String?) async -> Result<SidebarPins, PlexError>? {
        guard let token else { return nil }
        do throws(PlexError) {
            return .success(try await PlexSidebarPins.fetch(context, token: token))
        } catch {
            return .failure(error)
        }
    }

    /// Pins are optional: libraries still load when they cannot be read, just in server order.
    private func applyLoadedSidebarPins(_ result: Result<SidebarPins, PlexError>?, token: String?) {
        guard let result, session?.token == token, pinChangeInFlight == nil else { return }
        switch result {
        case let .success(pins):
            sidebarPins = pins
        case let .failure(error):
            Self.log.error("Pinned libraries unavailable: \(error.description, privacy: .public)")
        }
    }

    public func search(_ query: String) async -> [SearchHub] {
        guard let server else { return [] }
        do throws(PlexError) {
            return try await PlexLibrary.search(context, server, query: query)
        } catch {
            presentNotice(error.userFacingMessage)
            return []
        }
    }

    public func children(of item: MediaItem) async -> [MediaItem] {
        guard let server else { return [] }
        do throws(PlexError) {
            return try await LibraryClient.children(context, server, of: item.ratingKey)
        } catch {
            presentNotice(error.userFacingMessage)
            return []
        }
    }

    /// Tunes a Live TV channel on the server's DVR and plays the tuned session.
    public func tune(_ channel: LiveChannel) async {
        guard let server, let dvr else { return }
        do throws(PlexError) {
            play(try await LibraryClient.tune(context, server, dvr: dvr, channel: channel))
        } catch {
            presentNotice(error.userFacingMessage)
        }
    }

    public func metadata(for ratingKey: String) async -> MediaItem? {
        guard let server else { return nil }
        do throws(PlexError) {
            return try await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true)
        } catch {
            presentNotice(error.userFacingMessage)
            return nil
        }
    }

    public func item(forKey key: String) async -> MediaItem? {
        guard let server else { return nil }
        do throws(PlexError) {
            return try await LibraryClient.item(context, server, key: key)
        } catch {
            presentNotice(error.userFacingMessage)
            return nil
        }
    }

    @discardableResult
    public func setWatched(_ watched: Bool, for item: MediaItem) async -> Bool {
        guard let server else { return false }
        do throws(PlexError) {
            if watched {
                try await PlexLibrary.scrobble(context, server, ratingKey: item.ratingKey)
            } else {
                try await PlexLibrary.unscrobble(context, server, ratingKey: item.ratingKey)
            }
            await refreshContinueWatching()
            return true
        } catch {
            presentNotice(error.userFacingMessage)
            return false
        }
    }

    /// Server image transcode at the tile's pixel size. `nil` renders the tile placeholder.
    public func artwork(_ path: String?, width: CGFloat, aspect: MultiplexAspect) -> URL? {
        guard let server, let path, width > 0 else { return nil }
        let w = min(3840, max(1, Int(width.rounded())))
        let h = min(3840, max(1, Int((Double(w) / aspect.ratio).rounded())))
        return try? LibraryClient.imageURL(server, path: path, width: w, height: h)
    }

    /// Server image transcode using explicit physical Retina pixel dimensions (e.g. hero backdrops).
    public func artwork(_ path: String?, pixelWidth: Int, pixelHeight: Int) -> URL? {
        guard let server, let path, pixelWidth > 0, pixelHeight > 0 else { return nil }
        let w = min(3840, pixelWidth)
        let h = min(3840, pixelHeight)
        return try? LibraryClient.imageURL(server, path: path, width: w, height: h)
    }

    public func presentNotice(_ message: String) {
        let sanitized = PlexError.sanitizeUserMessage(message)
        if !sanitized.isEmpty {
            notice = sanitized
        }
    }

    public func dismissNotice() {
        notice = nil
        room.clearError()
        player.clearError()
    }

    // MARK: Playback (routes through Watch Together when a room is active)

    /// Plays `item`. A title other than the active room's leaves the room first, so solo
    /// playback never routes play, pause or seek to an old room.
    public func play(_ item: MediaItem, queue: [MediaItem] = [], episodeQueue: [MediaItem] = []) {
        if room.isActive, room.room?.source?.key != item.key {
            room.leave()
        }
        player.play(item, queue: queue, episodeQueue: episodeQueue)
    }

    /// Closes the player. Closing ends Watch Together too: the room is left (and deleted when
    /// hosting), so nothing played afterwards is sent to it.
    public func closePlayer() {
        player.stop()
        if room.room != nil {
            room.leave()
        }
    }

    /// Plays a downloaded item directly using its exact `(profileUUID, serverMachineIdentifier, ratingKey)` key,
    /// working both online and during airplane-mode cold start.
    public func playDownloaded(_ entry: DownloadEntry) {
        if room.isActive { room.leave() }
        player.playDownloaded(entry)
    }

    public func togglePlay() {
        let paused = player.controller.state.status == .playing
        if room.isActive {
            room.requestPause(paused, at: player.controller.state.positionMs)
        } else if paused {
            player.controller.pause()
            player.reportTimelineNow(state: .paused)
        } else {
            player.controller.play()
            player.reportTimelineNow(state: .playing)
        }
    }

    public func seek(to positionMs: UInt64) {
        if room.isActive {
            room.requestSeek(to: positionMs)
        } else {
            player.controller.seek(toMs: positionMs)
            let state: TimelineState = player.controller.state.status == .playing ? .playing : .paused
            player.reportTimelineNow(state: state)
        }
    }

    /// Skips the active intro or credits marker, routing through Watch Together when a room is active.
    public func skipActiveMarker() {
        guard let marker = player.activeMarker else { return }
        if marker.kind == .credits, marker.isFinal, player.upNextEpisode != nil, !room.isActive {
            player.playUpNext()
            return
        }
        seek(to: marker.endTimeOffset)
    }
}
#endif
