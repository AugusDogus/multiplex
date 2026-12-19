#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesignTokens
import MultiplexMedia
import Observation
import Security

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
    public private(set) var dvr: DVR?
    public private(set) var channels: [LiveChannel] = []
    public private(set) var guide: [EpgAiring] = []
    /// Non-fatal problem worth showing once (the app keeps working).
    public private(set) var notice: String?

    public let tier: MultiplexTier
    public let context: PlexContext
    public let player: PlayerModel
    public let room: RoomModel
    @ObservationIgnored private let store: TokenStore
    @ObservationIgnored private var linkTask: Task<Void, Never>?
    @ObservationIgnored private let startupError: PlexError?
    #if DEBUG
    @ObservationIgnored private let debugToken: String?
    #endif

    private static let selectedServerDefaultsKey = "gg.multiplex.selectedServerMachineID"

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
        player = PlayerModel(context: context, identity: identity, tier: tier)
        room = RoomModel(context: context)
        room.player = player
        player.onProgressCommitted = { [weak self] in
            guard let self else { return }
            Task { await self.refreshContinueWatching() }
        }
    }

    // MARK: Sign-in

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
        player.stop()
        room.leave()
        session = nil
        servers = []
        server = nil
        continueWatching = []
        libraries = []
        dvr = nil
        channels = []
        guide = []
        phase = .signedOut
    }

    private func finishSignIn(token: String, persist: Bool) async {
        phase = .connecting
        do throws(PlexError) {
            let session = try await PlexAuth.signIn(context, token: token)
            if persist {
                let saved = store.save(token)
                if saved != errSecSuccess {
                    notice = "Signed in, but your Plex sign-in could not be saved to the Keychain (status \(saved)). You will need to link again next launch."
                }
            }
            let discovered = try await Discovery.allServers(context, token: token)
            let preferredID = UserDefaults.standard.string(forKey: Self.selectedServerDefaultsKey)
            guard let selected = discovered.first(where: { $0.machineIdentifier == preferredID }) ?? discovered.first else {
                throw .noServerFound
            }
            self.session = session
            self.servers = discovered
            self.server = selected
            player.server = selected
            room.session = session
            room.server = selected
            try await reload()
            phase = .ready
        } catch {
            if persist, case .httpStatus(_, _, 401) = error { store.clear() }
            phase = .failed(error)
        }
    }

    public func switchServer(_ next: VerifiedServer) async {
        guard next.machineIdentifier != server?.machineIdentifier else { return }
        player.stop()
        room.leave()
        server = next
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
        libraries = try await LibraryClient.all(context, server)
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
            notice = error.description
            return
        }
        await refreshGuide()
    }

    /// Pull-to-refresh: reloads libraries, continue watching and guide, reporting failures as a notice.
    public func refresh() async {
        do throws(PlexError) {
            try await reload()
        } catch {
            notice = error.description
        }
    }

    public func refreshContinueWatching() async {
        guard let server else { return }
        do throws(PlexError) {
            continueWatching = try await PlexLibrary.continueWatching(context, server)
        } catch let .httpStatus(_, _, status) where status == 404 {
            continueWatching = []
        } catch {
            notice = error.description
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
            notice = error.description
        }
    }

    /// Visible guide width, in `epgSlotMinutes` slots.
    public static let guideSlots = 6

    public func libraries(of kind: MediaKind) -> [Library] {
        libraries.filter { $0.kind == kind }
    }

    public func search(_ query: String) async -> [SearchHub] {
        guard let server else { return [] }
        do throws(PlexError) {
            return try await PlexLibrary.search(context, server, query: query)
        } catch {
            notice = error.description
            return []
        }
    }

    public func children(of item: MediaItem) async -> [MediaItem] {
        guard let server else { return [] }
        do throws(PlexError) {
            return try await LibraryClient.children(context, server, of: item.ratingKey)
        } catch {
            notice = error.description
            return []
        }
    }

    public func metadata(for ratingKey: String) async -> MediaItem? {
        guard let server else { return nil }
        do throws(PlexError) {
            return try await PlexLibrary.metadata(context, server, ratingKey: ratingKey, includeMarkers: true)
        } catch {
            notice = error.description
            return nil
        }
    }

    public func item(forKey key: String) async -> MediaItem? {
        guard let server else { return nil }
        do throws(PlexError) {
            return try await LibraryClient.item(context, server, key: key)
        } catch {
            notice = error.description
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
            notice = error.description
            return false
        }
    }

    /// Server image transcode at the tile's pixel size. `nil` renders the tile placeholder.
    public func artwork(_ path: String?, width: CGFloat, aspect: MultiplexAspect) -> URL? {
        guard let server, let path else { return nil }
        let w = Int(width.rounded())
        return try? LibraryClient.imageURL(server, path: path, width: w, height: Int((Double(w) / aspect.ratio).rounded()))
    }

    public func dismissNotice() {
        notice = nil
        room.clearError()
        player.clearError()
    }

    // MARK: Playback (routes through Watch Together when a room is active)

    public func play(_ item: MediaItem, queue: [MediaItem] = [], episodeQueue: [MediaItem] = []) {
        player.play(item, queue: queue, episodeQueue: episodeQueue)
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
}
#endif
