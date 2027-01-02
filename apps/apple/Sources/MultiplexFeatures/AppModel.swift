#if os(iOS) || os(tvOS)
import Foundation
import MultiplexCore
import MultiplexDesign
import MultiplexDesignTokens
import MultiplexMedia
import Observation
import os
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
        /// Plex's own sign-in page is open in the browser sheet, or was when the app was stopped.
        case signingIn(page: URL?)
        /// Signed in, and waiting for the server.
        case reaching(Reaching)
        case ready
        /// Signing in failed. A server that does not answer is `reaching`.
        case failed(PlexError)
    }

    public private(set) var phase: Phase = .restoring
    /// Signed in, and the server has not answered yet: the app's own frame stands there with skeletons in it. Once
    /// there is more to say than that, a card takes its place.
    var isWaiting: Bool {
        switch phase {
        case let .reaching(state): !state.hasCard
        default: false
        }
    }
    /// What a skeleton waits for, for a screen reader.
    var skeletonLabel: String {
        switch phase {
        case let .reaching(state): state.connecting
        default: watch.away == nil ? "Loading" : "Not here yet"
        }
    }
    public private(set) var session: PlexSession?
    /// Who plex.tv says is signed in, and the servers it lists for them, while none of those has opened.
    private var arriving: PlexSession?
    private(set) var foundServers: [ServerChoice] = []
    /// Who is signed in, whether or not a server is there.
    var signedIn: PlexSession? { session ?? arriving }
    public private(set) var servers: [VerifiedServer] = [] { didSet { downloads.servers = servers } }
    public private(set) var server: VerifiedServer?
    public private(set) var continueWatching: [MediaItem] = []
    /// The current server's home hubs, under Plex's own titles.
    public private(set) var homeHubs: [SearchHub] = []
    /// Every connected server's libraries, for the library switcher.
    public private(set) var serverLibraries: [ServerLibraries] = []
    public private(set) var libraries: [Library] = []
    /// The account's Plex-synced sidebar pins (`clients.plex.tv`), shared with every Plex client.
    /// `nil` until loaded, or when they could not be read.
    public private(set) var sidebarPins: SidebarPins?
    /// The library whose pin is being saved; pin changes run one at a time so a failure rolls
    /// back exactly.
    public private(set) var pinChangeInFlight: PinnedSource.Identity?
    private var lineup: LiveTVLineup?
    public var channels: [LiveChannel] { lineup?.channels ?? [] }
    /// The channel being tuned, which can take over ten seconds.
    public private(set) var tuning: LiveChannel.ID?
    public private(set) var guide: [EpgAiring] = []
    /// The channel tuned last, and the key of the session Plex opened for it.
    private var tuned: (channel: LiveChannel, key: String)?
    public private(set) var homeUsers: [HomeUser] = []
    public private(set) var friends: [PlexFriend] = []
    /// The account's Plex Discover Watchlist. Loads beside Home and never blocks it; stays
    /// empty when Discover cannot be reached.
    public private(set) var watchlist: [WatchlistItem] = []
    /// Whether anybody said what is on it.
    private(set) var isWatchlistKnown = false
    /// What kept it from loading the last time.
    private(set) var watchlistProblem: Problem?
    /// The Discover key whose Watchlist change is being saved.
    public private(set) var watchlistChangeInFlight: String?
    /// Changes whenever watched state or progress does, so pages holding their own items reload.
    public private(set) var libraryRevision = 0
    /// Playlists on the current server.
    public private(set) var playlists: [PlexPlaylist] = []
    public private(set) var pendingDeepLink: MultiplexDeepLink?
    /// A download's notice was pressed before the account was open.
    @ObservationIgnored private var opensDownloads = false
    public var requestedTab: AppTab?
    /// Non-fatal problem worth showing once (the app keeps working).
    public private(set) var notice: Problem?
    /// Something the viewer asked for that is done, shown for a moment.
    var confirmation: String?

    public let tier: MultiplexTier
    public let context: PlexContext
    public let player: PlayerModel
    public let room: RoomModel
    public let downloads: DownloadsManager
    public let router = AppRouter()
    public let connectivity = Connectivity()
    /// Whether the current server answers.
    let watch: ServerWatch
    /// Counts how often the current server came back, for pages that miss something of it.
    private(set) var serverReturns = 0
    /// Changes whenever a page should read again what it shows.
    var readings: Int { libraryRevision + serverReturns }
    /// What a page on screen tells of the server that is away.
    enum Mark {
        /// It waits for the server: with shapes of its own, or without some part.
        case gap
        /// It says itself that the server is away, so no notice has to.
        case words
    }
    private var marks: [UUID: Mark] = [:]
    /// Whether the open page misses something.
    var isLacking: Bool { marks.values.contains(.gap) }
    /// Whether the notice about the server shows.
    var hasServerNotice: Bool { watch.away != nil && !marks.values.contains(.words) }
    /// Whether the current server itself said what it has for Home, and not only what is kept of it.
    private(set) var hasHomeAnswered = false
    /// Whether anybody knows which channels there are.
    private(set) var isLineupKnown = false
    /// Whether the viewer made the notice about the server small or large; `nil` until they do.
    var isServerNoticeFolded: Bool?
    /// What went wrong while nobody knew yet whether the server is still there.
    @ObservationIgnored private var unsaid: (error: PlexError, context: String?)?
    @ObservationIgnored private let store: TokenStore
    @ObservationIgnored private let accountStore: KeptAccountStore
    /// The servers of the last start, while nobody has said yet which there are. Pictures are kept under them.
    @ObservationIgnored private var lastServers: [VerifiedServer] = []
    /// What the pages showed last time, on this device.
    @ObservationIgnored private let keeper: PageKeeper
    @ObservationIgnored private let lastTime: PlexContext
    /// The libraries opened on the current server, each as it was left.
    @ObservationIgnored private var openLibraries: [String: LibraryModel] = [:]
    @ObservationIgnored private var linkTask: Task<Void, Never>?
    #if os(iOS)
    @ObservationIgnored private let signInSheet = SignInSheet()
    /// `nil` against the emulator, which has no sign-in page: a code is entered instead.
    @ObservationIgnored private lazy var browserSignIn: BrowserSignIn? = context.endpoints.signInPage == nil ? nil : BrowserSignIn(
        context,
        saved: .defaults(.standard, key: "gg.multiplex.pendingPin:\(context.endpoints.credentialScope)"),
        onEvent: { [weak self] in self?.follow($0) }
    )
    #endif
    @ObservationIgnored private var reconnect: Reconnect<OpenedAccount<HomeLoad>>?
    /// Looks the account up behind pages that show what was here last time.
    @ObservationIgnored private var lookup: Reconnect<OpenedAccount<Void>>?
    /// The sign-in `reconnect` opens, and whether it is the saved one.
    @ObservationIgnored private var reachingAccount: (token: String, persist: Bool)?
    @ObservationIgnored private var pickTask: Task<Void, Never>?
    @ObservationIgnored private var isSendingPlaces = false
    /// The server picked from the list while the wanted one does not answer.
    private(set) var serverPick: ServerPick?
    @ObservationIgnored private var watchlistTask: Task<Void, Never>?
    /// Counts reloads and Continue Watching refreshes, so one can tell a newer one has started.
    @ObservationIgnored private var homeLoads = 0
    /// Counts the times the playlists were asked for.
    @ObservationIgnored private var playlistLoads = 0
    @ObservationIgnored private let startupError: PlexError?
    #if DEBUG
    @ObservationIgnored private let debugToken: String?
    #endif

    /// The signed-in profile an account-wide load or change (pins, Watchlist, Home users) ran
    /// for. A completion applies only while that profile is still active.
    private struct AccountScope: Equatable {
        let userUUID: String
        let token: String
    }

    /// The profile and server a server load or change (libraries, playlists, Live TV) ran for.
    /// A completion applies only while both are still active, so a slow reply from the previous
    /// profile or server never lands on the current one.
    private struct ServerScope: Equatable {
        let account: AccountScope
        let machineIdentifier: String
    }

    private var accountScope: AccountScope? {
        session.map { AccountScope(userUUID: $0.user.uuid, token: $0.token) }
    }

    private var serverScope: ServerScope? {
        guard let accountScope, let server else { return nil }
        return ServerScope(account: accountScope, machineIdentifier: server.machineIdentifier)
    }

    private static let selectedServerDefaultsKey = "gg.multiplex.selectedServerMachineID"
    private static let log = Logger(subsystem: "gg.multiplex", category: "AppModel")

    private static let lastLibraryDefaultsKey = "gg.multiplex.lastLibrary"
    private static let recentSearchesDefaultsKey = "gg.multiplex.recentSearches"

    private var activeProfileDefaultsKey: String {
        "gg.multiplex.activeProfileUUID:\(context.endpoints.credentialScope)"
    }

    /// The server and the viewer to name while Plex has not answered yet.
    private var serverNameDefaultsKey: String { "gg.multiplex.serverName:\(context.endpoints.credentialScope)" }
    private var userNameDefaultsKey: String { "gg.multiplex.userName:\(context.endpoints.credentialScope)" }
    private var remembered: Reaching {
        Reaching(
            server: UserDefaults.standard.string(forKey: serverNameDefaultsKey),
            user: UserDefaults.standard.string(forKey: userNameDefaultsKey)
        )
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
        // The system's own store writes every address to disk, with its token.
        URLCache.shared.removeAllCachedResponses()
        URLCache.shared = URLCache(memoryCapacity: 0, diskCapacity: 0)
        let caches = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask).first ?? FileManager.default.temporaryDirectory
        keeper = PageKeeper(folder: caches.appendingPathComponent("Multiplex/Pages", isDirectory: true))
        context = PlexContext(endpoints: endpoints, identity: identity, transport: ServerPulse(keeper: keeper))
        lastTime = context.lastTime(keeper)
        watch = ServerWatch(context)
        store = TokenStore(scope: endpoints.credentialScope)
        accountStore = KeptAccountStore(scope: endpoints.credentialScope)
        downloads = DownloadsManager(context: context)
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
        room.watch = watch
        player.downloads = downloads
        #if os(iOS)
        downloads.notices.onOpen = { [weak self] in self?.showDownloads() }
        #endif
        player.onProgressCommitted = { [weak self] in
            guard let self else { return }
            self.libraryRevision += 1
            Task {
                await self.sendKeptPlaces()
                await self.refreshContinueWatching()
            }
        }
        player.onServerSilent = { [weak self] in self?.watch.doubt() }
        downloads.onServerSilent = { [weak self] silent in
            if silent == self?.server?.machineIdentifier { self?.watch.doubt() }
        }
        watch.onAway = { [weak self] in
            self?.isServerNoticeFolded = nil
            self?.player.withdrawReports()
            PictureStore.shared.setAway(self?.server?.uri)
            guard let self, let unsaid = self.unsaid else { return }
            self.unsaid = nil
            self.present(unsaid.error, after: unsaid.context)
        }
        watch.onAnswer = { [weak self] in self?.serverAnswered(wasAway: $0) }
        player.onWatched = { [weak self] item in
            self?.updateCached(item.ratingKey) { $0.markingWatched(true) }
        }
        player.liveTiming = { [weak self] now in
            guard let self, let program = self.liveProgram(at: now), program.isTimed else { return nil }
            let duration = program.endsAt.timeIntervalSince(program.beginsAt)
            let time = self.player.broadcastTime(at: now).timeIntervalSince(program.beginsAt)
            return (UInt64(max(0, time) * 1000), UInt64(duration * 1000))
        }
        player.onRetune = { [weak self] in self?.retune() ?? false }
        player.onRejoin = { [weak self] in self?.room.reopenStream() ?? false }
        player.onNotice = { [weak self] problem in
            self?.presentNotice(problem)
        }
        room.onRoomServer = { [weak self] server in
            await self?.switchServer(server)
        }
        room.onNotice = { [weak self] problem in
            if let problem { self?.presentNotice(problem) } else { self?.dismissNotice() }
        }
        player.goOnInRoom = { [weak self] next, why in self?.room.goOn(to: next, why: why) }
        room.onJoined = { [weak self] in self?.router.showLobby() }
        room.onLeft = { [weak self] in self?.router.closeLobby() }
        connectivity.onReconnect = { [weak self] in
            guard let self else { return }
            guard self.phase == .ready else {
                // A network that is back also gives up on a try from before it was.
                self.reconnect?.again(restart: true)
                return
            }
            self.watch.again()
            self.player.askServerAgain()
            Task { await self.refresh() }
        }
    }

    // MARK: Deep Links & Universal Links

    /// Handles `multiplex://room/<id>` and `multiplex.gg` links. Kept across sign-in, and opened
    /// once `phase == .ready`.
    public func handleDeepLink(_ url: URL) {
        guard let link = MultiplexDeepLink(url: url) else {
            return presentNotice("Multiplex could not read that link, so nothing was opened. Ask for it to be sent again.")
        }
        pendingDeepLink = link
        // What the last link came to would read as if it were about this one.
        dismissNotice()
        if phase == .ready {
            Task { await self.consumePendingDeepLink() }
        }
    }

    private func consumePendingDeepLink() async {
        guard phase == .ready, let link = pendingDeepLink else { return }
        pendingDeepLink = nil
        switch link {
        case let .room(id):
            #if os(iOS)
            requestedTab = .home
            #endif
            await room.join(id)
        case let .item(key, server):
            await openLinked(key, on: server) { open($0, on: $1) }
        case let .watch(key, server):
            await openLinked(key, on: server) { item, server in
                if activate(server) { Task { await refresh() } }
                play(item)
            }
        case let .collection(key, title, server):
            guard let server = await linkedServer(server) else { return }
            uncoverPages()
            if activate(server) { Task { await refresh() } }
            router.push(.curated(.collection(PlexCollection(ratingKey: key, key: "/library/collections/\(PlexURL.encodePathSegment(key))/children", title: title))))
        }
    }

    /// Opens the page of downloads, for a press on a download's notice or because the server is away.
    func showDownloads() {
        opensDownloads = phase != .ready
        guard phase == .ready else { return }
        uncoverPages()
        #if os(iOS)
        router.show(.downloads)
        #else
        openLibrary(.downloads)
        #endif
    }

    /// Finds the title a link names on its own server, then hands both to `open`.
    private func openLinked(_ ratingKey: String, on machineIdentifier: String?, _ open: (MediaItem, VerifiedServer) -> Void) async {
        guard let server = await linkedServer(machineIdentifier), let scope = accountScope else { return }
        do throws(PlexError) {
            let item = try await PlexLibrary.metadata(context, server, ratingKey: ratingKey)
            guard accountScope == scope else { return }
            uncoverPages()
            open(item, server)
        } catch {
            if accountScope == scope { present(error, after: "The title from the link was not opened.") }
        }
    }

    /// Puts away what would cover the page a link opens.
    private func uncoverPages() {
        router.sheet = nil
        router.lightbox = nil
        if player.isFullScreen { minimizePlayer() }
    }

    /// The server a link names, and never another: the same key is a different title there.
    private func linkedServer(_ machineIdentifier: String?) async -> VerifiedServer? {
        guard let machineIdentifier else { return server }
        if let known = servers.first(where: { $0.machineIdentifier == machineIdentifier }) { return known }
        guard let session, let scope = accountScope else { return nil }
        do throws(PlexError) {
            // It may have been off when the app started, or be shared only since.
            let found = try await Discovery.survey(context, token: session.token)
            guard accountScope == scope else { return nil }
            if let answers = found.verified.first(where: { $0.machineIdentifier == machineIdentifier }) {
                join(answers)
                return answers
            }
            if let silent = found.unreachable.first(where: { $0.machineIdentifier == machineIdentifier }) {
                presentNotice("The title from the link is on \(silent.name), which does not answer right now. Nothing was opened. Follow the link again once that server is on.")
            } else {
                presentNotice("The title from the link is on a Plex server this account cannot use. Nothing was opened. Ask whoever sent it to share that server with you.")
            }
        } catch {
            if accountScope == scope { present(error, after: "The title from the link was not opened.") }
        }
        return nil
    }

    /// Adds a server that answers only now to the others.
    private func join(_ late: VerifiedServer) {
        guard !servers.contains(where: { $0.machineIdentifier == late.machineIdentifier }) else { return }
        servers.append(late)
        if let session { keeper.use(profile: session.user.uuid, servers: servers, token: session.token) }
        usePictures()
        room.servers = servers
        serverLibraries.append(ServerLibraries(server: late))
        reloadLibraries(on: late)
    }

    // MARK: Sign-in & Plex Home

    public func start() async {
        if let startupError {
            phase = .failed(startupError)
            return
        }
        #if DEBUG
        if let debugToken {
            connect(token: debugToken, persist: false)
            return
        }
        #endif
        #if os(iOS)
        // A sign-in the app was stopped in the middle of replaces whatever was saved before it.
        if browserSignIn?.resume() == true { return }
        #endif
        guard let token = store.load() else {
            askForSignIn()
            return
        }
        if await openLastTime(token: token) { return }
        lastServers = accountStore.load()?.servers ?? []
        usePictures()
        connect(token: token, persist: true)
    }

    // MARK: What was here last time

    /// Opens Home as it was, without waiting for plex.tv or the server, and has both read again behind it. Only
    /// what Home itself shows is waited for. Returns whether there was anything to open.
    private func openLastTime(token: String) async -> Bool {
        guard phase == .restoring, let kept = accountStore.load(), let last = kept.server,
              kept.user.uuid == UserDefaults.standard.string(forKey: activeProfileDefaultsKey)
        else { return false }
        keeper.use(profile: kept.user.uuid, servers: kept.servers, token: token)
        let home: HomeLoad
        do throws(PlexError) {
            home = try await Self.loadHome(lastTime, last, token: token, keeping: [])
        } catch {
            return false
        }
        // Without them Home would say that the server has nothing.
        guard case .success = await home.parts.hubs.value else { return false }
        guard phase == .restoring else { return true }
        session = PlexSession(user: kept.user, token: token)
        servers = kept.servers
        server = last
        sidebarPins = kept.pins
        homeUsers = kept.profiles ?? []
        downloads.setScope(profileUUID: kept.user.uuid, serverMachineIdentifier: last.machineIdentifier)
        // Only now: another profile's servers are dropped with the scope.
        downloads.servers = kept.servers
        player.server = last
        room.session = session
        room.server = last
        room.servers = kept.servers
        usePictures()
        guard let scope = serverScope else { return false }
        homeLoads += 1
        let load = homeLoads
        await applyRows(home, load: load, scope: scope, from: .lastTime)
        serverLibraries = servers.map { ServerLibraries(server: $0) }
        PictureStore.shared.drawAtOnce(for: .seconds(1))
        #if os(tvOS)
        // The system opens the sidebar for want of anything else with focus.
        router.awaitFocus()
        #endif
        phase = .ready
        watchServer()
        lookUpAccount(token: token)
        Task {
            await applyRest(home, load: load, scope: scope)
            await openLibrariesOfLastTime()
            for server in servers { reloadLibraries(on: server) }
            async let extras: Void = refreshAccountExtras()
            await refresh()
            await extras
        }
        if opensDownloads { showDownloads() }
        Task { await consumePendingDeepLink() }
        return true
    }

    /// Which libraries each server had, and the Watchlist, for the pages behind Home.
    private func openLibrariesOfLastTime() async {
        guard let scope = accountScope else { return }
        for server in servers {
            guard let catalog = try? await LibraryClient.catalog(lastTime, server), accountScope == scope else { continue }
            setLibraries(.loaded(sections: catalog.sections, hasLiveTV: catalog.hasLiveTV), on: server)
        }
        guard case let .success(items) = await Self.loadWatchlist(lastTime, token: scope.token), accountScope == scope, !isWatchlistKnown else { return }
        await findWatchlistTitles(for: items, from: .lastTime)
        guard accountScope == scope, !isWatchlistKnown else { return }
        watchlist = items
        isWatchlistKnown = true
    }

    /// Asks plex.tv who is signed in and where the servers are now, until it says so.
    private func lookUpAccount(token: String) {
        let link = Reconnect<OpenedAccount<Void>>(
            Reaching(),
            attempt: { [weak self] tries in
                guard let self else { return .refused }
                return await AccountOpener.open(self.context, token: token, preferred: self.server?.machineIdentifier, tries: tries) { _, _, _ in }
            },
            onChange: { _ in },
            onOpened: { [weak self] in self?.lookedUp($0) },
            onRefused: { [weak self] in self?.signInRefused(persist: true) }
        )
        lookup = link
        link.start()
    }

    private func lookedUp(_ opened: OpenedAccount<Void>) {
        lookup = nil
        guard let current = session?.user.uuid, current == opened.session.user.uuid else { return }
        session = opened.session
        servers = opened.servers
        room.session = session
        room.servers = servers
        keeper.use(profile: current, servers: servers, token: opened.session.token)
        usePictures()
        let known = serverLibraries
        serverLibraries = servers.map { server in known.first { $0.id == server.machineIdentifier } ?? ServerLibraries(server: server) }
        for server in servers where !known.contains(where: { $0.id == server.machineIdentifier }) { reloadLibraries(on: server) }
        guard opened.server != server else { return keepAccount() }
        if opened.server.machineIdentifier == server?.machineIdentifier {
            // It is somewhere else now, or wants another token.
            server = opened.server
            player.server = server
            room.server = server
            watchServer()
            serverAnswered(wasAway: true)
            keepAccount()
        } else {
            // The account no longer has the one that was open.
            Task { await switchServer(opened.server) }
        }
    }

    /// Remembers who is signed in and where, for the next start.
    private func keepAccount() {
        guard let session, let server, reachingAccount?.persist != false, store.load() == session.token else { return }
        accountStore.save(KeptAccount(
            user: session.user, servers: servers, current: server.machineIdentifier, pins: sidebarPins, profiles: homeUsers.isEmpty ? nil : homeUsers
        ))
    }

    private func usePictures() {
        PictureStore.shared.use(servers.isEmpty ? lastServers : servers) { [weak self] url in
            Task { @MainActor in
                guard let self, let server = self.server, url.host == server.uri.host, url.port == server.uri.port else { return }
                self.watch.doubt()
            }
        }
    }

    /// The library `section` of the current server, as it was left.
    func openLibrary(of section: LibrarySection) -> LibraryModel {
        if let open = openLibraries[section.key] { return open }
        let model = LibraryModel(section: section, app: self)
        openLibraries[section.key] = model
        return model
    }

    private func askForSignIn() {
        phase = .signedOut
        #if os(iOS)
        browserSignIn?.prepare()
        #endif
    }

    /// Opens Plex's own sign-in page on iPhone and iPad; elsewhere shows the code to enter at plex.tv/link.
    public func beginSignIn() {
        // What it says about the last sign-in is no longer true of this one.
        notice = nil
        #if os(iOS)
        if let browserSignIn { return browserSignIn.start() }
        #endif
        linkTask?.cancel()
        phase = .signingIn(page: nil)
        linkTask = Task {
            do throws(PlexError) {
                let pin = try await PlexAuth.createPin(context)
                phase = .linking(code: pin.code, link: context.endpoints.link)
                let token = try await PlexAuth.waitForToken(context, pin: pin)
                adopt(token: token, profileUUID: nil, userName: nil)
            } catch {
                if case .cancelled = error { return }
                phase = .failed(error)
            }
        }
    }

    public func cancelSignIn() {
        linkTask?.cancel()
        #if os(iOS)
        browserSignIn?.stop()
        #endif
        askForSignIn()
    }

    /// The app is in front again. Only a sign-in under way takes notice.
    func signInReturned() {
        #if os(iOS)
        browserSignIn?.check()
        #endif
    }

    #if os(iOS)
    func openSignInPage(_ page: URL) {
        signInSheet.open(page, onReturn: { [weak self] in self?.signInReturned() }, onClosed: { [weak self] in self?.browserSignIn?.pageClosed() })
    }

    private func follow(_ event: BrowserSignIn.Event) {
        switch event {
        case .requesting:
            phase = .signingIn(page: nil)
        case let .waiting(page, opens):
            phase = .signingIn(page: page)
            if opens { openSignInPage(page) }
        case .closed:
            askForSignIn()
        case let .signedIn(token):
            signInSheet.close()
            adopt(token: token, profileUUID: nil, userName: nil)
        case let .failed(error):
            signInSheet.close()
            phase = .failed(error)
        }
    }
    #endif

    public func signOut() {
        store.clear()
        for key in [activeProfileDefaultsKey, serverNameDefaultsKey, userNameDefaultsKey, Self.recentSearchesDefaultsKey] {
            UserDefaults.standard.removeObject(forKey: key)
        }
        recentSearches = RecentSearches()
        accountStore.clear()
        lastServers = []
        leaveAccount()
        Task { [keeper] in
            await keeper.wipe()
            await PictureStore.shared.wipe()
        }
    }

    private func leaveAccount() {
        notice = nil
        keeper.use(profile: nil, servers: [], token: nil)
        stopReaching()
        downloads.stopForSignOut()
        downloads.setScope(profileUUID: nil, serverMachineIdentifier: nil)
        closeAccount()
        askForSignIn()
    }

    /// Goes back to Home with nobody signed in, so that no page asks for the last profile while the next one opens.
    private func closeAccount() {
        player.stop()
        player.server = nil
        room.reset()
        room.session = nil
        room.server = nil
        room.servers = []
        session = nil
        servers = []
        server = nil
        router.reset()
        clearAccountState()
    }

    /// Drops everything shown for the current profile, so nothing from it stays visible while
    /// (or if) another profile fails to load. The page the viewer went to meanwhile stays open.
    private func clearAccountState() {
        serverLibraries = []
        sidebarPins = nil
        pinChangeInFlight = nil
        watchlistChangeInFlight = nil
        homeUsers = []
        friends = []
        watchlistTask?.cancel()
        watchlist = []
        isWatchlistKnown = false
        watchlistProblem = nil
        clearServerState()
    }

    /// Drops everything shown for the current server.
    private func clearServerState() {
        continueWatching = []
        homeHubs = []
        libraries = []
        playlists = []
        lineup = nil
        guide = []
        hasHomeAnswered = false
        isLineupKnown = false
        openLibraries = [:]
    }

    /// Switches the active Plex Home profile, surfacing any failure as a notice.
    @discardableResult
    public func switchHomeUser(_ user: HomeUser, pin: String?) async -> Bool {
        switch await switchHomeProfile(user, pin: pin) {
        case .success:
            return true
        case let .failure(error):
            present(error, after: "The profile was not switched.")
            return false
        }
    }

    /// Switches the active Plex Home profile (`POST /api/v2/home/users/{uuid}/switch`). Protected
    /// profiles need their 4-digit PIN; a wrong PIN fails with `homePinRejected` and keeps the
    /// current profile.
    public func switchHomeProfile(_ user: HomeUser, pin: String?) async -> Result<Void, PlexError> {
        guard let session = signedIn else { return .failure(.cancelled(operation: "Switch Plex Home user")) }
        do throws(PlexError) {
            let switched = try await PlexHomeClient.switchUser(
                context,
                token: session.token,
                userUUID: user.uuid,
                pin: pin,
                profileName: user.displayName
            )
            closeAccount()
            adopt(token: switched.token, profileUUID: user.uuid, userName: user.displayName)
            return .success(())
        } catch {
            return .failure(error)
        }
    }

    /// Keeps a sign-in plex.tv just gave, before anything else has to answer, and connects with it.
    private func adopt(token: String, profileUUID: String?, userName: String?) {
        let saved = store.save(token)
        if saved != errSecSuccess {
            presentNotice(Problem("You are signed in, but this device could not save it. You will need to sign in again next time.", details: "Keychain status \(saved)"))
        }
        UserDefaults.standard.set(profileUUID, forKey: activeProfileDefaultsKey)
        UserDefaults.standard.set(userName, forKey: userNameDefaultsKey)
        downloads.setScope(profileUUID: profileUUID, serverMachineIdentifier: preferredServer)
        connect(token: token, persist: true)
    }

    // MARK: Reaching the server

    /// Machine identifier of the server browsed last.
    private var preferredServer: String? { UserDefaults.standard.string(forKey: Self.selectedServerDefaultsKey) }

    /// Opens the account, trying again until its server answers. Only plex.tv refusing the sign-in
    /// asks for a new one.
    private func connect(token: String, persist: Bool) {
        stopReaching()
        reachingAccount = (token, persist)
        let link = Reconnect<OpenedAccount<HomeLoad>>(
            remembered,
            attempt: { [weak self] tries in
                guard let self else { return .refused }
                return await self.openAccount(token: token, persist: persist, on: self.preferredServer, tries: tries)
            },
            onChange: { [weak self] in self?.reaching($0) },
            onOpened: { [weak self] opened in self?.show(opened, persist: persist) },
            onRefused: { [weak self] in self?.signInRefused(persist: persist) }
        )
        reconnect = link
        link.start()
    }

    private func reaching(_ state: Reaching) {
        phase = .reaching(state)
        // The card offers them. A try that only starts has nothing new to ask with.
        if state.hasCard, homeUsers.isEmpty, state.failure == nil || state.next != .trying { Task { await loadHomeUsers() } }
    }

    private func openAccount(token: String, persist: Bool, on server: String?, tries: Int) async -> Attempt<OpenedAccount<HomeLoad>> {
        await AccountOpener.open(
            context,
            token: token,
            preferred: server,
            tries: tries,
            onSignedIn: { session in
                arriving = session
                reconnect?.progressed()
                guard persist else { return }
                UserDefaults.standard.set(session.user.uuid, forKey: activeProfileDefaultsKey)
                downloads.setScope(profileUUID: session.user.uuid, serverMachineIdentifier: server)
            },
            onFound: {
                foundServers = $0.choices
                reconnect?.progressed()
            },
            load: { session, server, servers async throws(PlexError) in
                await flushPendingOfflineProgress(profileUUID: session.user.uuid, servers: servers)
                keeper.use(profile: session.user.uuid, servers: servers, token: session.token)
                let isShown = self.session?.token == token && self.server?.machineIdentifier == server.machineIdentifier
                let rooms = Task { await room.refreshRooms(of: session) { signedIn == session } }
                let home = try await Self.loadHome(context, server, token: session.token, keeping: isShown ? libraries : [])
                // Home opens complete, and a server that goes quiet here still counts as slow.
                await home.settle()
                // They stand above everything else, but Home does not wait long for them.
                await rooms.wait(atMost: .seconds(2))
                return home
            }
        )
    }

    private func show(_ opened: OpenedAccount<HomeLoad>, persist: Bool) {
        stopReaching()
        let (session, selected) = (opened.session, opened.server)
        if accountScope != AccountScope(userUUID: session.user.uuid, token: session.token) {
            clearAccountState()
        } else if server?.machineIdentifier != selected.machineIdentifier {
            clearServerState()
        }
        downloads.setScope(profileUUID: session.user.uuid, serverMachineIdentifier: selected.machineIdentifier)
        self.session = session
        servers = opened.servers
        server = selected
        if persist {
            UserDefaults.standard.set(session.user.uuid, forKey: activeProfileDefaultsKey)
            UserDefaults.standard.set(session.user.title, forKey: userNameDefaultsKey)
        }
        remember(selected)
        keeper.use(profile: session.user.uuid, servers: opened.servers, token: session.token)
        usePictures()
        player.server = selected
        room.session = session
        room.server = selected
        room.servers = opened.servers
        guard let scope = serverScope else { return }
        homeLoads += 1
        let load = homeLoads
        Task {
            await applyRows(opened.home, load: load, scope: scope)
            // A newer sign-in or profile switch owns the phase now.
            guard accountScope == scope.account, reconnect == nil else { return }
            phase = .ready
            watchServer()
            keepAccount()
            if opensDownloads { showDownloads() }
            loadServerLibraries()
            refreshWatchlistInBackground()
            await applyRest(opened.home, load: load, scope: scope)
            await refreshGuide()
            await refreshAccountExtras()
            await consumePendingDeepLink()
        }
    }

    private func signInRefused(persist: Bool) {
        if persist { signOut() } else { leaveAccount() }
        presentNotice(ReachCopy.refused)
    }

    private func stopReaching() {
        reconnect?.stop()
        reconnect = nil
        reachingAccount = nil
        arriving = nil
        foundServers = []
        pickTask?.cancel()
        serverPick = nil
        lookup?.stop()
        lookup = nil
        watch.follow(nil)
        PictureStore.shared.setAway(nil)
    }

    /// Tries now, for a viewer who asks for it or is back in front.
    func tryAgain() {
        reconnect?.again()
    }

    /// Whether the viewer is choosing a server or using a download, and nothing may move away under them.
    func holdReaching(_ on: Bool) {
        if !on { stopPicking() }
        reconnect?.hold(on)
    }

    func stopPicking() {
        pickTask?.cancel()
        serverPick = nil
    }

    /// Opens `choice` instead of the server that does not answer.
    func pickServer(_ choice: ServerChoice) {
        pickTask?.cancel()
        guard let account = reachingAccount else { return move(to: choice) }
        let (token, persist) = account
        serverPick = .opening(choice.id)
        pickTask = Task {
            let opened = await openAccount(token: token, persist: persist, on: choice.id, tries: 1)
            guard !Task.isCancelled else { return }
            switch opened {
            case let .opened(account): show(account, persist: persist)
            case .refused: signInRefused(persist: persist)
            case .failed: serverPick = .failed(choice.id)
            }
        }
    }

    /// The next start opens `server` again.
    private func remember(_ server: VerifiedServer) {
        UserDefaults.standard.set(server.machineIdentifier, forKey: Self.selectedServerDefaultsKey)
        UserDefaults.standard.set(server.name, forKey: serverNameDefaultsKey)
    }

    /// Flushes any locally recorded offline progress to their matching PMS.
    private func flushPendingOfflineProgress(profileUUID: String, servers: [VerifiedServer]) async {
        let failures = await downloads.flushPendingOfflineProgress(
            profileUUID: profileUUID,
            servers: servers,
            context: context,
            playing: player.playingKey
        )
        for failure in failures {
            Self.log.error("Deferred offline progress flush failed for \(failure.key.ratingKey, privacy: .public): \(failure.error.description, privacy: .public)")
        }
    }

    private func loadHomeUsers() async {
        guard let token = signedIn?.token else { return }
        do throws(PlexError) {
            let users = try await PlexHomeClient.users(context, token: token)
            guard signedIn?.token == token, homeUsers != users else { return }
            homeUsers = users
            keepAccount()
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            if signedIn?.token == token { homeUsers = [] }
        } catch {
            Self.log.error("Plex Home users unavailable: \(error.description, privacy: .public)")
        }
    }

    public func refreshAccountExtras() async {
        guard let session, let scope = accountScope else { return }
        await loadHomeUsers()
        do throws(PlexError) {
            let list = try await FriendsClient.list(context, token: session.token)
            if accountScope == scope { friends = list }
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            if accountScope == scope { friends = [] }
        } catch {
            Self.log.error("Plex friends unavailable: \(error.description, privacy: .public)")
        }
    }

    public func switchServer(_ next: VerifiedServer) async {
        guard activate(next) else { return }
        await refresh()
    }

    /// Makes `next` the current server at once, without waiting for its libraries. `false` when it
    /// already is.
    private func activate(_ next: VerifiedServer) -> Bool {
        guard next.machineIdentifier != server?.machineIdentifier else { return false }
        player.stop()
        // Joining a room on `next` switches to it on the way in, and must not stop that join.
        if room.isActive { room.close() }
        server = next
        downloads.setScope(profileUUID: session?.user.uuid ?? downloads.activeProfileUUID, serverMachineIdentifier: next.machineIdentifier)
        player.server = next
        room.server = next
        clearServerState()
        router.clearPages()
        remember(next)
        watchServer()
        keepAccount()
        return true
    }

    // MARK: A server that went away

    private func serverAnswered(wasAway: Bool) {
        PictureStore.shared.setAway(nil)
        lookup?.again()
        if let unsaid, let problem = unsaid.error.notice(after: unsaid.context), !wasAway { presentNotice(problem) }
        unsaid = nil
        player.askServerAgain()
        guard wasAway else {
            // A healthy server is not asked for everything again because one request was lost.
            Task { if await sendKeptPlaces() { await refreshContinueWatching() } }
            return
        }
        serverReturns += 1
        downloads.pump()
        if let server { reloadLibraries(on: server) }
        Task { await refresh() }
    }

    func set(_ mark: Mark?, of id: UUID) {
        if marks[id] != mark { marks[id] = mark }
    }

    /// Whether the notice on the page says already why something is not here.
    func isExplained(_ problem: Problem) -> Bool { problem.isPassing && watch.away != nil }

    /// The viewer is back in front, or opened something.
    func viewerAsks() { watch.viewerAsks() }

    /// Looks after the current server from now on.
    private func watchServer() {
        unsaid = nil
        watch.follow(server, others: servers, user: session?.user.title)
    }

    /// Every server of the account, and whether it answers now.
    func lookForServers() async -> [ServerChoice] {
        let known = servers.map { ServerChoice($0, reachable: $0.machineIdentifier != server?.machineIdentifier || watch.away == nil) }
        guard let session, let scope = accountScope else { return known }
        do throws(PlexError) {
            let found = try await Discovery.survey(context, token: session.token)
            guard accountScope == scope else { return known }
            found.verified.forEach(join)
            return found.choices
        } catch {
            return known
        }
    }

    /// Goes to `choice` if it answers, and stays otherwise.
    private func move(to choice: ServerChoice) {
        serverPick = .opening(choice.id)
        pickTask = Task {
            guard let next = servers.first(where: { $0.machineIdentifier == choice.id }), await Discovery.check(context, next) == nil else {
                if !Task.isCancelled { serverPick = .failed(choice.id) }
                return
            }
            guard !Task.isCancelled else { return }
            serverPick = nil
            router.sheet = nil
            if next.machineIdentifier == server?.machineIdentifier { viewerAsks() } else { await switchServer(next) }
        }
    }

    /// Tells the servers the places they have not heard of. Not while they send something: at a report that a
    /// title has stopped, a Plex server ends every file on its way to the account. Returns whether any went.
    @discardableResult
    private func sendKeptPlaces() async -> Bool {
        guard let profileUUID = session?.user.uuid, !servers.isEmpty, !player.isStreaming, !player.isSayingGoodbye, !isSendingPlaces else { return false }
        isSendingPlaces = true
        defer { isSendingPlaces = false }
        let before = downloads.pendingProgress.count
        await flushPendingOfflineProgress(profileUUID: profileUUID, servers: servers)
        return downloads.pendingProgress.count < before
    }

    /// `item` where the viewer left it, also when its server does not know yet.
    func placed(_ item: MediaItem) -> MediaItem {
        guard let server, let profileUUID = session?.user.uuid else { return item }
        return item.placed(at: downloads.offlineProgress(for: DownloadKey(
            profileUUID: profileUUID, serverMachineIdentifier: server.machineIdentifier, ratingKey: item.ratingKey
        )))
    }

    // MARK: Opening pages

    /// Opens `item` in the selected tab: photos in the lightbox, music and channels in the player,
    /// everything else on its page. An item on another server makes that server current first.
    public func open(_ item: MediaItem, on source: VerifiedServer? = nil) {
        viewerAsks()
        if let source, activate(source) { Task { await refresh() } }
        switch item.playable {
        case .image: router.lightbox = item
        case .audio, .live: play(item)
        case .video, nil: router.push(PlexCollection(item).map { AppRoute.curated(.collection($0)) } ?? .item(item))
        }
    }

    /// Opens the page of a title of which only the number is known, as of the show an episode belongs to.
    func open(ratingKey: String) async {
        if let item = await metadata(for: ratingKey) { open(item) }
    }

    /// Opens everything somebody search found is in, on the server they were found on.
    func open(_ person: PersonResult) {
        if activate(person.server) { Task { await refresh() } }
        router.push(Person(person).map(AppRoute.person) ?? .hub(title: person.name, key: person.path))
    }

    /// The library `item` is in, when Plex says or its page was opened from it.
    func libraryRef(for item: MediaItem) -> LibraryRef? {
        guard let server else { return nil }
        if let id = item.librarySectionID { return .section(server: server.machineIdentifier, key: id.key) }
        let keys = Set([item.ratingKey, item.parentRatingKey, item.grandparentRatingKey].compactMap { $0 })
        let home = libraries.first { library in library.items.contains { keys.contains($0.ratingKey) } }
        return home.map { .section(server: server.machineIdentifier, key: $0.section.key) }
    }

    func section(for ref: LibraryRef) -> LibrarySection? {
        guard case let .section(machine, key) = ref else { return nil }
        return serverLibraries.first { $0.id == machine }?.sections.first { $0.key == key }
            ?? (machine == server?.machineIdentifier ? libraries.first { $0.section.key == key }?.section : nil)
    }

    /// The library the Library tab shows: the last one used on the current server, else its first
    /// pinned one.
    var currentLibrary: LibraryRef? {
        LibraryRef.opening(
            last: lastLibrary,
            pins: pinnedSources,
            servers: serverLibraries,
            activeServer: server?.machineIdentifier,
            isInUse: isServerInUse
        )
    }

    /// Whether leaving the current server would stop playback or leave a room.
    var isServerInUse: Bool { room.isActive || player.current != nil }

    private var lastLibrary: LibraryRef? = UserDefaults.standard.data(forKey: AppModel.lastLibraryDefaultsKey)
        .flatMap { try? JSONDecoder().decode(LibraryRef.self, from: $0) }
        // Until 2027 Downloads was one of the libraries.
        .flatMap { $0 == .downloads ? nil : $0 }

    /// Shows `ref` in the Library tab and remembers it. A library on another server makes that
    /// server current.
    func openLibrary(_ ref: LibraryRef) {
        viewerAsks()
        if let owner = servers.first(where: { $0.machineIdentifier == ref.server }), activate(owner) {
            Task { await refresh() }
        }
        lastLibrary = ref
        if let data = try? JSONEncoder().encode(ref) { UserDefaults.standard.set(data, forKey: Self.lastLibraryDefaultsKey) }
        router.show(library: ref)
    }

    #if os(tvOS)
    /// Makes the server holding `ref` current, for a library picked from another server.
    func useServer(of ref: LibraryRef) {
        guard let owner = servers.first(where: { $0.machineIdentifier == ref.server }), activate(owner) else { return }
        Task { await refresh() }
    }
    #endif

    /// Invites friends to watch `item`. A show or season invites them to the episode Play starts.
    func inviteToWatch(_ item: MediaItem) {
        if item.playable == .video {
            router.sheet = .invite(item)
            return
        }
        Task {
            if let target = await playTarget(for: item) { router.sheet = .invite(target.episode) }
        }
    }

    // MARK: Libraries on every server

    /// Loads each connected server's libraries for the switcher, side by side.
    private func loadServerLibraries() {
        serverLibraries = servers.map { ServerLibraries(server: $0) }
        for server in servers { reloadLibraries(on: server) }
    }

    func reloadLibraries(on server: VerifiedServer) {
        guard let scope = accountScope else { return }
        let known = serverLibraries.first { $0.id == server.machineIdentifier }?.load
        let isKnown = if case .loaded? = known { true } else { false }
        if !isKnown { setLibraries(.loading, on: server) }
        Task { [context] in
            let load: ServerLibraries.Load
            do throws(PlexError) {
                let catalog = try await LibraryClient.catalog(context, server)
                load = .loaded(sections: catalog.sections, hasLiveTV: catalog.hasLiveTV)
            } catch {
                Self.log.error("Libraries on \(server.name, privacy: .public) unavailable: \(error.description, privacy: .public)")
                load = .failed
            }
            // What was listed before stays when it cannot be listed again.
            if accountScope == scope, load != .failed || !isKnown { setLibraries(load, on: server) }
        }
    }

    private func setLibraries(_ load: ServerLibraries.Load, on server: VerifiedServer) {
        guard let index = serverLibraries.firstIndex(where: { $0.id == server.machineIdentifier }) else { return }
        serverLibraries[index].load = load
    }

    // MARK: Library

    /// What Home shows of one server. Only its libraries are required; the rest arrives on its own.
    private struct HomeLoad: Sendable {
        let libraries: [Library]
        let parts: HomeParts

        /// Waits until every row of Home has answered or failed.
        func settle() async { _ = await (parts.hubs.value, parts.continueWatching.value) }
    }

    private struct HomeParts: Sendable {
        let pins: Task<Result<SidebarPins, PlexError>, Never>
        let playlists: Task<Result<[PlexPlaylist], PlexError>, Never>
        let hubs: Task<Result<[SearchHub], PlexError>, Never>
        let continueWatching: Task<Result<[MediaItem], PlexError>, Never>
        let liveTV: Task<Result<LiveTVLineup?, PlexError>, Never>

        func cancel() {
            pins.cancel()
            playlists.cancel()
            hubs.cancel()
            continueWatching.cancel()
            liveTV.cancel()
        }
    }

    /// Asks `server` for each part of Home at once, and returns with its libraries.
    nonisolated private static func loadHome(
        _ context: PlexContext,
        _ server: VerifiedServer,
        token: String,
        keeping known: [Library]
    ) async throws(PlexError) -> HomeLoad {
        // What Home shows is asked for first: a server answers a few requests at a time.
        let hubs = Task { await loadHomeHubs(context, server) }
        let continueWatching = Task { await loadContinueWatching(context, server) }
        let libraries = Task { await loadLibraries(context, server, keeping: known) }
        let parts = HomeParts(
            pins: Task { await loadSidebarPins(context, token: token) },
            playlists: Task { await loadPlaylists(context, server) },
            hubs: hubs,
            continueWatching: continueWatching,
            liveTV: Task { await loadLiveTV(context, server) }
        )
        switch await libraries.value {
        case let .success(libraries):
            return HomeLoad(libraries: libraries, parts: parts)
        case let .failure(error):
            parts.cancel()
            throw error
        }
    }

    nonisolated private static func loadLibraries(
        _ context: PlexContext, _ server: VerifiedServer, keeping known: [Library]
    ) async -> Result<[Library], PlexError> {
        do throws(PlexError) {
            return .success(try await LibraryClient.libraries(context, server, keeping: known))
        } catch {
            return .failure(error)
        }
    }

    /// Reloads the current server, asking for each part at once. Results that arrive after the
    /// profile or server changed are dropped; the newer load fills them in.
    public func reload() async throws(PlexError) {
        guard let server, let session, let scope = serverScope else { return }
        homeLoads += 1
        let load = homeLoads
        if libraries.isEmpty, let home = try? await Self.loadHome(lastTime, server, token: session.token, keeping: []) {
            await home.settle()
            await apply(home, load: load, scope: scope, from: .lastTime)
        }
        let home = try await Self.loadHome(context, server, token: session.token, keeping: libraries)
        await apply(home, load: load, scope: scope)
        await refreshGuide()
    }

    /// Shows `home`. `load` is its number among `homeLoads`.
    private func apply(_ home: HomeLoad, load: Int, scope: ServerScope, from source: Source = .server) async {
        await applyRows(home, load: load, scope: scope, from: source)
        await applyRest(home, load: load, scope: scope)
    }

    /// The rows of Home, all at once.
    private func applyRows(_ home: HomeLoad, load: Int, scope: ServerScope, from source: Source = .server) async {
        guard serverScope == scope else { return }
        let hubs = await home.parts.hubs.value
        let resuming = await home.parts.continueWatching.value
        guard serverScope == scope else { return }
        libraries = home.libraries
        applyLoadedHomeHubs(hubs, scope: scope)
        // Something newer asked since, perhaps after a watched change this answer may be missing.
        if homeLoads == load {
            applyLoadedContinueWatching(resuming, scope: scope)
        } else {
            await refreshContinueWatching()
        }
        // Not before Continue Watching is in, or Home could say that there is nothing while it is on its way.
        switch hubs {
        case .success where source == .server, .failure(.httpStatus(_, _, 404)): hasHomeAnswered = true
        case .success, .failure: break
        }
    }

    /// What came with it for other pages.
    private func applyRest(_ home: HomeLoad, load: Int, scope: ServerScope) async {
        guard let server, serverScope == scope else { return }
        Task { await findWatchlistTitles(for: watchlist) }
        applyLoadedSidebarPins(await home.parts.pins.value, scope: scope.account)
        applyLoadedPlaylists(await home.parts.playlists.value, scope: scope)
        var liveTV = await home.parts.liveTV.value
        if homeLoads != load { liveTV = await Self.loadLiveTV(context, server) }
        guard serverScope == scope else { return }
        switch liveTV {
        case let .success(loaded):
            lineup = loaded
            isLineupKnown = true
        // Live TV is optional: servers without a DVR (or without Plex Pass) answer 403/404.
        case .failure(.httpStatus(_, _, 403)), .failure(.httpStatus(_, _, 404)):
            lineup = nil
            isLineupKnown = true
        case let .failure(error):
            present(error)
        }
    }

    /// Pull-to-refresh: flushes pending offline progress and reloads libraries, continue watching,
    /// guide and Watch Together rooms.
    public func refresh() async {
        viewerAsks()
        let rooms = Task { await self.room.refreshRooms() }
        await sendKeptPlaces()
        refreshWatchlistInBackground()
        do throws(PlexError) {
            try await reload()
        } catch {
            present(error)
        }
        await rooms.value
    }

    public func refreshContinueWatching() async {
        guard let server, let scope = serverScope else { return }
        homeLoads += 1
        applyLoadedContinueWatching(await Self.loadContinueWatching(context, server), scope: scope)
    }

    nonisolated private static func loadContinueWatching(_ context: PlexContext, _ server: VerifiedServer) async -> Result<[MediaItem], PlexError> {
        do throws(PlexError) {
            return .success(try await PlexLibrary.continueWatching(context, server))
        } catch {
            return .failure(error)
        }
    }

    private func applyLoadedContinueWatching(_ result: Result<[MediaItem], PlexError>, scope: ServerScope) {
        guard serverScope == scope else { return }
        switch result {
        case let .success(items):
            continueWatching = items
        case .failure(.httpStatus(_, _, 404)):
            continueWatching = []
        case let .failure(error):
            present(error)
        }
    }

    nonisolated private static func loadLiveTV(_ context: PlexContext, _ server: VerifiedServer) async -> Result<LiveTVLineup?, PlexError> {
        do throws(PlexError) {
            return .success(try await LibraryClient.lineup(context, server))
        } catch {
            return .failure(error)
        }
    }

    nonisolated private static func loadHomeHubs(_ context: PlexContext, _ server: VerifiedServer) async -> Result<[SearchHub], PlexError> {
        do throws(PlexError) {
            return .success(try await LibraryClient.homeHubs(context, server))
        } catch {
            return .failure(error)
        }
    }

    private func applyLoadedHomeHubs(_ result: Result<[SearchHub], PlexError>, scope: ServerScope) {
        guard serverScope == scope else { return }
        switch result {
        case let .success(hubs):
            homeHubs = hubs
        case .failure(.httpStatus(_, _, 404)):
            homeHubs = []
        case let .failure(error):
            present(error, after: "Some of Home could not be loaded.")
        }
    }

    /// Clears `item`'s resume point on the server so it leaves Continue Watching. Watched state
    /// is unchanged.
    @discardableResult
    public func removeFromContinueWatching(_ item: MediaItem) async -> Bool {
        guard let server, let scope = serverScope else { return false }
        do throws(PlexError) {
            try await LibraryClient.removeFromContinueWatching(context, server, ratingKey: item.ratingKey)
            guard serverScope == scope else { return true }
            updateCached(item.ratingKey) { $0.clearingResumePoint() }
            continueWatching.removeAll { $0.ratingKey == item.ratingKey }
            libraryRevision += 1
            await refreshContinueWatching()
            return true
        } catch {
            guard serverScope == scope else { return false }
            present(error, after: "\"\(item.title)\" is still in Continue Watching.")
            return false
        }
    }

    public func refreshGuide(now: Date = Date()) async {
        guard let server, let lineup, let scope = serverScope else {
            guide = []
            return
        }
        let slotMinutes = MultiplexTokens.Primitive.epgSlotMinutes
        // From the top of the hour, which is where the guide's first column starts.
        let start = EpgGuide.windowStart(containing: now, slotMinutes: 60)
        let end = start.addingTimeInterval(TimeInterval(slotMinutes * 60 * Self.guideSlots))
        do throws(PlexError) {
            let airings = try await LibraryClient.guide(context, server, lineup: lineup, from: start, to: end)
            guard serverScope == scope, self.lineup == lineup else { return }
            guide = EpgGuide.refreshed(guide, with: airings, from: start, at: now)
        } catch let .httpStatus(_, _, status) where status == 403 || status == 404 {
            if serverScope == scope { guide = [] }
        } catch {
            if serverScope == scope { present(error) }
        }
    }

    /// Reads the guide now and every few minutes, until cancelled. Plex corrects its listings as it
    /// goes, and what is on ends while nobody presses anything.
    public func keepGuideCurrent() async {
        while !Task.isCancelled {
            await refreshGuide()
            try? await Task.sleep(for: Self.guideAge)
        }
    }

    private static let guideAge = Duration.seconds(300)

    /// Guide width, in `epgSlotMinutes` slots.
    public static let guideSlots = 8

    // MARK: Pinned libraries (Plex-synced sidebar pins)

    /// Pins in exact Plex order, across every server on the account.
    public var pinnedSources: [PinnedSource] {
        sidebarPins?.pinnedSources ?? []
    }

    func isPinned(_ section: LibrarySection, on server: VerifiedServer) -> Bool {
        sidebarPins?.isPinned(.library(machineIdentifier: server.machineIdentifier, sectionKey: section.key)) ?? false
    }

    /// Pins or unpins a library in Plex. The change shows at once and is rolled back, with a
    /// notice, if Plex does not save it.
    func togglePin(_ section: LibrarySection, on server: VerifiedServer) async {
        guard let session, let scope = accountScope, pinChangeInFlight == nil else { return }
        let source = PinnedSource(section: section, server: server)
        let pin = !isPinned(section, on: server)
        let before = sidebarPins
        pinChangeInFlight = source.identity
        defer { if accountScope == scope { pinChangeInFlight = nil } }
        let current = before ?? SidebarPins()
        sidebarPins = pin ? current.pinning(source) : current.unpinning(source.identity)
        do throws(PlexError) {
            let saved = try await PlexSidebarPins.setPinned(pin, source, context, token: session.token)
            guard accountScope == scope else { return }
            sidebarPins = saved
        } catch {
            guard accountScope == scope else { return }
            sidebarPins = before
            let outcome = pin
                ? "Could not pin \"\(section.title)\" in Plex, so it is still unpinned."
                : "Could not unpin \"\(section.title)\" in Plex, so it is still pinned."
            present(error, after: outcome)
        }
    }

    nonisolated private static func loadSidebarPins(_ context: PlexContext, token: String) async -> Result<SidebarPins, PlexError> {
        do throws(PlexError) {
            return .success(try await PlexSidebarPins.fetch(context, token: token))
        } catch {
            return .failure(error)
        }
    }

    /// Pins are optional: libraries still load when they cannot be read, just in server order.
    private func applyLoadedSidebarPins(_ result: Result<SidebarPins, PlexError>, scope: AccountScope) {
        guard accountScope == scope, pinChangeInFlight == nil else { return }
        switch result {
        case let .success(pins):
            guard pins != sidebarPins else { return }
            sidebarPins = pins
            keepAccount()
        case let .failure(error):
            Self.log.error("Pinned libraries unavailable: \(error.description, privacy: .public)")
        }
    }

    // MARK: Watchlist (Plex Discover)

    /// Reloads the Watchlist without blocking the caller. A failure keeps the last known list
    /// and is only logged: Home never waits on Discover.
    public func refreshWatchlist() async {
        refreshWatchlistInBackground()
        await watchlistTask?.value
    }

    public func refreshWatchlistInBackground() {
        guard let scope = accountScope else { return }
        watchlistTask?.cancel()
        watchlistProblem = nil
        watchlistTask = Task { [context] in
            let result = await Self.loadWatchlist(context, token: scope.token)
            guard !Task.isCancelled, self.accountScope == scope else { return }
            switch result {
            case let .success(items):
                // Matched before it shows, so no title reads as missing from the server while it loads.
                await self.findWatchlistTitles(for: items)
                guard !Task.isCancelled, self.accountScope == scope else { return }
                self.watchlist = items
                self.isWatchlistKnown = true
            case let .failure(error):
                self.watchlistProblem = Problem(error)
                Self.log.error("Watchlist unavailable: \(error.description, privacy: .public)")
            }
        }
    }

    /// Finds which Watchlist titles the current server has, so their cards open them. A failure
    /// keeps the titles already found.
    private func findWatchlistTitles(for entries: [WatchlistItem], from source: Source = .server) async {
        let guids = Set(entries.compactMap(\.guid))
        guard let server, let scope = serverScope, !guids.isEmpty else { return }
        let found = await LibraryClient.withTitles(source == .server ? context : lastTime, server, libraries, guids: guids)
        guard serverScope == scope else { return }
        libraries = libraries.map { library in found.libraries.first { $0.id == library.id } ?? library }
        for failure in found.failures {
            Self.log.error("Watchlist titles in \(failure.title, privacy: .public) not looked up: \(failure.error.description, privacy: .public)")
        }
    }

    nonisolated private static func loadWatchlist(_ context: PlexContext, token: String) async -> Result<[WatchlistItem], PlexError> {
        do throws(PlexError) {
            return .success(try await WatchlistClient.all(context, token: token))
        } catch {
            return .failure(error)
        }
    }

    /// Whether `item` can be watchlisted (a movie or show with a Plex agent GUID).
    public func canWatchlist(_ item: MediaItem) -> Bool {
        WatchlistClient.discoverRatingKey(for: item) != nil
    }

    public func isOnWatchlist(_ item: MediaItem) -> Bool {
        guard let key = WatchlistClient.discoverRatingKey(for: item) else { return false }
        return watchlist.contains { $0.ratingKey == key || ($0.guid != nil && $0.guid == item.guid) }
    }

    /// The library item on the current server for a Watchlist entry, matched by GUID.
    public func libraryItem(for entry: WatchlistItem) -> MediaItem? {
        guard let guid = entry.guid else { return nil }
        for library in libraries {
            if let match = library.items.first(where: { $0.guid == guid }) { return match }
        }
        return nil
    }

    /// Why a Watchlist entry without a library item does not open. Nobody can tell what a server has that is away.
    func watchlistNote(on entry: WatchlistItem) -> (short: String?, full: String) {
        if watch.away != nil, let server {
            return (nil, "\"\(entry.title)\" can be opened once \(server.name) is back. It is still on your Watchlist.")
        }
        return ("Not in your libraries", "\"\(entry.title)\" is not in your libraries, so there is nothing to play yet. It stays on your Watchlist.")
    }

    /// Adds or removes `item` on the Watchlist. The change shows at once and is rolled back,
    /// with a notice, if Discover does not save it.
    public func toggleWatchlist(_ item: MediaItem) async {
        guard let key = WatchlistClient.discoverRatingKey(for: item) else { return }
        let entry = WatchlistItem(ratingKey: key, guid: item.guid, type: item.type, title: item.title, year: item.year, thumb: item.thumb, art: item.art)
        await setWatchlisted(!isOnWatchlist(item), entry: entry)
    }

    /// Removes an entry from the Watchlist's page.
    public func removeFromWatchlist(_ entry: WatchlistItem) async {
        await setWatchlisted(false, entry: entry)
    }

    private func setWatchlisted(_ add: Bool, entry: WatchlistItem) async {
        guard let session, let scope = accountScope, watchlistChangeInFlight == nil else { return }
        let before = watchlist
        watchlistChangeInFlight = entry.ratingKey
        defer { if accountScope == scope { watchlistChangeInFlight = nil } }
        watchlist = add
            ? [entry] + before.filter { $0.ratingKey != entry.ratingKey }
            : before.filter { $0.ratingKey != entry.ratingKey && ($0.guid == nil || $0.guid != entry.guid) }
        do throws(PlexError) {
            if add {
                try await WatchlistClient.add(context, token: session.token, ratingKey: entry.ratingKey)
                Task { await findWatchlistTitles(for: watchlist) }
            } else {
                try await WatchlistClient.remove(context, token: session.token, ratingKey: entry.ratingKey)
            }
        } catch {
            guard accountScope == scope else { return }
            watchlist = before
            let outcome = add
                ? "Could not add \"\(entry.title)\" to your Watchlist."
                : "Could not remove \"\(entry.title)\" from your Watchlist, so it is still there."
            present(error, after: outcome)
        }
    }

    // MARK: Library requests and playlists

    /// Where a page reads from. What was here last time draws at once, and the server's answer replaces it.
    enum Source {
        case lastTime, server

        /// For a page that `isEmpty`, or shows something already.
        static func order(isEmpty: Bool) -> [Source] { isEmpty ? [.lastTime, .server] : [.server] }
    }

    /// Runs one library request against the current server for a page that shows its own failure. One that is
    /// away still has what it said last time. `lastTime` fails as if nobody had asked when there is nothing.
    func fetch<T: Sendable>(
        from source: Source = .server,
        _ work: (PlexContext, VerifiedServer) async throws(PlexError) -> T
    ) async -> Result<T, PlexError> {
        guard let server else { return .failure(.noServerFound) }
        do throws(PlexError) {
            return .success(try await work(source == .server ? context : lastTime, server))
        } catch {
            guard source == .server, error.isSilence(of: server), watch.isDoubted, let kept = try? await work(lastTime, server) else { return .failure(error) }
            return .success(kept)
        }
    }

    /// Playlists holding `kind` on the current server.
    public func playlists(of kind: PlexPlaylist.Kind) -> [PlexPlaylist] {
        playlists.filter { $0.kind == kind }
    }

    public func refreshPlaylists() async {
        guard let server, let scope = serverScope else { return }
        playlistLoads += 1
        let load = playlistLoads
        let loaded = await Self.loadPlaylists(context, server)
        // One asked for later knows of more changes.
        guard load == playlistLoads else { return }
        applyLoadedPlaylists(loaded, scope: scope)
        if serverScope == scope, case .success = loaded { showPlaylists() }
    }

    /// Libraries that are open have lists of their own, with how much is in each playlist.
    private func showPlaylists() {
        for library in openLibraries.values { library.show(playlists) }
    }

    /// Creates a playlist named `title` holding `item`.
    @discardableResult
    public func createPlaylist(titled title: String, with item: MediaItem) async -> Bool {
        guard let server, let scope = serverScope, let kind = PlexPlaylist.kind(for: item) else { return false }
        do throws(PlexError) {
            let created = try await PlaylistClient.create(context, server, title: title, kind: kind, ratingKeys: [item.ratingKey])
            guard serverScope == scope else { return true }
            playlists.append(created)
            await refreshPlaylists()
            return true
        } catch {
            guard serverScope == scope else { return false }
            present(error, after: "No playlist was created.")
            return false
        }
    }

    @discardableResult
    public func add(_ item: MediaItem, to playlist: PlexPlaylist) async -> Bool {
        guard let server, let scope = serverScope else { return false }
        do throws(PlexError) {
            try await PlaylistClient.add(context, server, playlist: playlist.ratingKey, ratingKeys: [item.ratingKey])
            guard serverScope == scope else { return true }
            await refreshPlaylists()
            return true
        } catch {
            guard serverScope == scope else { return false }
            present(error, after: "\"\(item.title)\" was not added to \"\(playlist.title)\".")
            return false
        }
    }

    /// Deletes a playlist. Its library items are untouched.
    @discardableResult
    public func delete(_ playlist: PlexPlaylist) async -> Bool {
        guard let server, let scope = serverScope else { return false }
        do throws(PlexError) {
            try await PlaylistClient.delete(context, server, playlist: playlist.ratingKey)
            if serverScope == scope {
                playlists.removeAll { $0.ratingKey == playlist.ratingKey }
                showPlaylists()
            }
            return true
        } catch {
            guard serverScope == scope else { return false }
            present(error, after: "\"\(playlist.title)\" was not deleted.")
            return false
        }
    }

    /// Puts an entry of `playlist` in another place.
    func move(_ move: PlaylistMove, in playlist: PlexPlaylist) async -> Bool {
        await change(playlist, orSay: "The order of \"\(playlist.title)\" was not changed.") { ctx, server throws(PlexError) in
            try await PlaylistClient.move(ctx, server, playlist: playlist.ratingKey, move)
        }
    }

    /// Takes the entry numbered `id` out of `playlist`.
    func remove(_ item: MediaItem, id: Int, from playlist: PlexPlaylist) async -> Bool {
        await change(playlist, orSay: "\"\(item.title)\" was not removed from \"\(playlist.title)\".") { ctx, server throws(PlexError) in
            try await PlaylistClient.remove(ctx, server, playlist: playlist.ratingKey, item: id)
        }
    }

    private func change(
        _ playlist: PlexPlaylist, orSay failure: String, _ work: (PlexContext, VerifiedServer) async throws(PlexError) -> Void
    ) async -> Bool {
        guard let server, let scope = serverScope else { return false }
        do throws(PlexError) {
            try await work(context, server)
            // Not waited for: the next change is on hold until this one is done.
            if serverScope == scope { Task { await refreshPlaylists() } }
            return true
        } catch {
            if serverScope == scope { present(error, after: failure) }
            return false
        }
    }

    nonisolated private static func loadPlaylists(_ context: PlexContext, _ server: VerifiedServer) async -> Result<[PlexPlaylist], PlexError> {
        do throws(PlexError) {
            return .success(try await PlaylistClient.list(context, server))
        } catch {
            return .failure(error)
        }
    }

    /// Playlists are optional: a server that cannot list them still browses normally.
    private func applyLoadedPlaylists(_ result: Result<[PlexPlaylist], PlexError>, scope: ServerScope) {
        guard serverScope == scope else { return }
        switch result {
        case let .success(loaded):
            playlists = loaded
        case let .failure(error):
            Self.log.error("Playlists unavailable: \(error.description, privacy: .public)")
        }
    }

    // MARK: Search

    private var recentSearches: RecentSearches = UserDefaults.standard.data(forKey: AppModel.recentSearchesDefaultsKey)
        .flatMap { try? JSONDecoder().decode(RecentSearches.self, from: $0) } ?? RecentSearches()

    /// The profile signed in, also while its server has not answered yet.
    private var profileUUID: String? { session?.user.uuid ?? UserDefaults.standard.string(forKey: activeProfileDefaultsKey) }

    /// What this profile searched for last on this device, newest first.
    var recent: [String] { profileUUID.map(recentSearches.of) ?? [] }

    /// Remembers a search that led somewhere, or that the viewer sent off.
    func remember(search: String) { changeRecent { $0.remember(search, for: $1) } }
    func forget(search: String) { changeRecent { $0.forget(search, for: $1) } }
    func forgetSearches() { changeRecent { $0.forgetAll(for: $1) } }

    private func changeRecent(_ change: (inout RecentSearches, String) -> Void) {
        guard let profileUUID else { return }
        change(&recentSearches, profileUUID)
        if let data = try? JSONEncoder().encode(recentSearches) { UserDefaults.standard.set(data, forKey: Self.recentSearchesDefaultsKey) }
    }

    /// The libraries whose categories the search page shows before anybody types, each as its own page has it;
    /// `nil` while nobody knows which there are.
    var librariesToBrowse: [LibraryModel]? {
        guard let server, let here = serverLibraries.first(where: { $0.id == server.machineIdentifier }), here.load != .loading else { return nil }
        return here.toBrowse(pins: pinnedSources).map { openLibrary(of: $0) }
    }

    /// Searches every connected server.
    func searchEverywhere(_ query: String) async -> Result<SearchResults, PlexError> {
        do throws(PlexError) {
            return .success(try await LibraryClient.search(context, servers, query: query))
        } catch {
            return .failure(error)
        }
    }

    /// What Play starts for `item`: itself, or the next episode of a show or season.
    /// - Parameter known: The seasons of a show, when its page has just read them.
    func playTarget(for item: MediaItem, seasons known: [MediaItem] = [], from source: Source = .server) async -> NextEpisode.Target? {
        if item.playable != nil { return NextEpisode.Target(episode: item, season: []) }
        let result: Result<NextEpisode.Target?, PlexError> = await fetch(from: source) { ctx, server throws(PlexError) in
            switch item.type {
            case "season":
                let episodes = try await LibraryClient.children(ctx, server, of: item.ratingKey)
                return NextEpisode.pick(from: episodes).map { NextEpisode.Target(episode: $0, season: episodes) }
            case "show":
                let seasons = known.isEmpty ? try await LibraryClient.children(ctx, server, of: item.ratingKey, includeMarkers: false) : known
                return try await NextEpisode.target(inShowSeasons: seasons) { season throws(PlexError) in
                    try await LibraryClient.children(ctx, server, of: season.ratingKey)
                }
            default:
                return nil
            }
        }
        switch result {
        case let .success(target): return target
        case let .failure(error):
            present(error, after: "Could not find an episode of \"\(item.title)\" to play.")
            return nil
        }
    }

    /// What is in `item`: a show's seasons, an album's songs.
    func children(of item: MediaItem, from source: Source = .server) async -> Loadable<[MediaItem]> {
        Loadable(await fetch(from: source) { ctx, server throws(PlexError) in try await LibraryClient.children(ctx, server, of: item.ratingKey) })
    }

    /// Watches a program on now by tuning its channel.
    public func watch(_ airing: EpgAiring) async {
        guard let channel = channels.first(where: { $0.id == airing.channelIdentifier }) else {
            presentNotice("\(airing.title) is on a channel your DVR no longer lists. Refresh Live TV, then try again.")
            return
        }
        await tune(channel)
    }

    /// Tunes a Live TV channel on the server's DVR and plays the tuned session.
    public func tune(_ channel: LiveChannel) async {
        if let failure = await openChannel(channel) { presentNotice(Problem(failure)) }
    }

    /// Returns why nothing plays, if nothing does.
    private func openChannel(_ channel: LiveChannel) async -> PlexError? {
        guard let server, let dvr = lineup?.dvr(for: channel.id), let scope = serverScope, tuning == nil else { return nil }
        tuning = channel.id
        defer { tuning = nil }
        do throws(PlexError) {
            // Tuning the channel that is playing opens its session again, which answers to its own name only.
            let playing = liveChannel == channel ? player.tunedSession?.id : nil
            let session = try await LibraryClient.tune(context, server, dvr: dvr, channel: channel, id: playing ?? UUID().uuidString)
            guard serverScope == scope, !Task.isCancelled else {
                player.release(session)
                return nil
            }
            if room.isActive { room.close() }
            tuned = (channel, session.item.key)
            player.play(session)
            return nil
        } catch {
            return error
        }
    }

    /// The channel playing now; `nil` when what plays is not one.
    public var liveChannel: LiveChannel? {
        guard let tuned, player.current?.key == tuned.key else { return nil }
        return tuned.channel
    }

    /// The program on screen at `now`. The guide's own times decide: the tuned session names what
    /// was on when it opened, in a window of its own. A paused channel falls behind its broadcast.
    public func liveProgram(at now: Date) -> EpgAiring? {
        liveChannel.flatMap { EpgGuide.airing(on: $0.id, at: player.broadcastTime(at: now), in: guide) }
    }

    /// Tunes the playing channel again, after its stream was lost. Returns whether one is playing.
    private func retune() -> Bool {
        guard let channel = liveChannel else { return false }
        Task {
            // The player is still open, so it says why.
            if let failure = await openChannel(channel) { player.fail(failure) }
        }
        return true
    }

    func metadata(for ratingKey: String, from source: Source = .server) async -> MediaItem? {
        let result = await fetch(from: source) { ctx, server throws(PlexError) in
            try await PlexLibrary.metadata(ctx, server, ratingKey: ratingKey, includeMarkers: true)
        }
        switch result {
        case let .success(item): return item
        case let .failure(error):
            present(error)
            return nil
        }
    }

    /// Marks `item` watched or unwatched in Plex. Shelves and grids show the change at once and
    /// are rolled back, with a notice, if Plex does not save it.
    @discardableResult
    public func setWatched(_ watched: Bool, for item: MediaItem) async -> Bool {
        guard let server, let scope = serverScope else { return false }
        updateCached(item.ratingKey) { $0.markingWatched(watched) }
        do throws(PlexError) {
            if watched {
                try await PlexLibrary.scrobble(context, server, ratingKey: item.ratingKey)
            } else {
                try await PlexLibrary.unscrobble(context, server, ratingKey: item.ratingKey)
            }
        } catch {
            guard serverScope == scope else { return false }
            updateCached(item.ratingKey) { _ in item }
            let state = watched ? "watched" : "unwatched"
            present(error, after: "\"\(item.title)\" was not marked \(state).")
            return false
        }
        guard serverScope == scope else { return true }
        libraryRevision += 1
        await refreshContinueWatching()
        await refreshCachedShow(of: item)
        return true
    }

    /// Applies `transform` to every copy of the item `ratingKey` that shelves and grids show.
    private func updateCached(_ ratingKey: String, _ transform: (MediaItem) -> MediaItem) {
        libraries = libraries.map { $0.updatingItem(ratingKey, transform) }
        continueWatching = continueWatching.map { $0.ratingKey == ratingKey ? transform($0) : $0 }
        homeHubs = homeHubs.map { $0.updatingItem(ratingKey, transform) }
    }

    /// Reloads the show an episode or season belongs to, so its tile carries the new count of
    /// watched episodes. A failure only leaves that count behind until the next refresh.
    private func refreshCachedShow(of item: MediaItem) async {
        guard let server, let scope = serverScope,
              let showKey = item.grandparentRatingKey ?? item.parentRatingKey,
              libraries.contains(where: { library in library.items.contains { $0.ratingKey == showKey } })
              || homeHubs.contains(where: { hub in hub.items.contains { $0.ratingKey == showKey } })
        else { return }
        do throws(PlexError) {
            let show = try await PlexLibrary.metadata(context, server, ratingKey: showKey, includeMarkers: false)
            guard serverScope == scope else { return }
            updateCached(showKey) { _ in show }
        } catch {
            Self.log.error("Show \(showKey, privacy: .public) not refreshed after a watched change: \(error.description, privacy: .public)")
        }
    }

    /// Server image transcode at the tile's pixel size, from the active server unless `source`
    /// names another. `nil` renders the tile placeholder.
    public func artwork(_ path: String?, width: CGFloat, aspect: MultiplexAspect, from source: VerifiedServer? = nil) -> URL? {
        guard let server = source ?? server, let path, width > 0 else { return nil }
        let w = min(3840, max(1, Int(width.rounded())))
        let h = min(3840, max(1, Int((Double(w) / aspect.ratio).rounded())))
        return try? LibraryClient.imageURL(server, path: path, width: w, height: h)
    }

    /// Server image transcode using explicit physical Retina pixel dimensions (e.g. hero backdrops).
    /// `isBackground` is for one that stands behind a page.
    public func artwork(
        _ path: String?, pixelWidth: Int, pixelHeight: Int, isBackground: Bool = false, from source: VerifiedServer? = nil
    ) -> URL? {
        guard let server = source ?? server, let path, pixelWidth > 0, pixelHeight > 0 else { return nil }
        let w = min(3840, pixelWidth)
        let h = min(3840, pixelHeight)
        return try? LibraryClient.imageURL(server, path: path, width: w, height: h, isBackground: isBackground)
    }

    public func presentNotice(_ problem: Problem) {
        notice = problem
    }

    public func presentNotice(_ message: String) {
        presentNotice(Problem(message))
    }

    /// Says that something failed, but not when it only stopped because the viewer left its page. That the
    /// server is away is said once, in a notice of its own, so then only what it kept from happening is.
    private func present(_ error: PlexError, after context: String? = nil) {
        guard let problem = error.notice(after: context) else { return }
        guard phase == .ready, let server, error.isSilence(of: server) else { return presentNotice(problem) }
        watch.doubt()
        if watch.away == nil {
            unsaid = (error, context)
        } else if let context {
            presentNotice(Problem(context, details: error.description))
        }
    }

    public func dismissNotice() {
        notice = nil
        room.clearError()
        player.clearError()
    }

    // MARK: Playback (routes through Watch Together when a room is active)

    /// Plays `item`. The active room's own title returns to the room; any other title closes the
    /// room first, so solo playback never routes play, pause or seek to an old room.
    public func play(_ item: MediaItem, queue: [MediaItem] = [], episodeQueue: [MediaItem] = [], fromStart: Bool = false) {
        if room.isActive {
            if room.room?.source?.key == item.key {
                room.reopenPlayer()
                return
            }
            room.close()
        }
        player.play(item, queue: queue, episodeQueue: episodeQueue, fromStart: fromStart)
    }

    /// Plays a list from its first title. Songs go on through it, or through `shuffled` in any order.
    func play(_ list: PlayList, shuffled: Bool = false) {
        if shuffled {
            let songs = list.shuffles.shuffled()
            if let first = songs.first { play(first, queue: songs) }
        } else if let first = list.first {
            play(first, queue: first.playable == .audio ? list.items : [])
        }
    }

    /// What the current server has with `person` in it.
    func appearances(of person: Person, from source: Source = .server) async -> Loadable<Appearances> {
        Loadable(await fetch(from: source) { ctx, server throws(PlexError) in try await Appearances.load(ctx, server, person: person.id) })
    }

    /// Every song of an artist.
    func songs(by artist: MediaItem, from source: Source = .server) async -> [MediaItem] {
        Loadable(await fetch(from: source) { ctx, server throws(PlexError) in
            try await LibraryClient.songs(ctx, server, by: artist.ratingKey)
        }).value ?? []
    }

    /// Plays `item` from the beginning, ignoring its resume point.
    func restart(_ item: MediaItem) {
        play(item.clearingResumePoint(), fromStart: true)
    }

    /// Whether Play Next and Add to Queue apply to `item`: only while something like it plays from this server.
    func canQueue(_ item: MediaItem) -> Bool {
        QueueAction.isAvailable(
            for: item, playing: player.current,
            isPlayingFromServer: player.hasMatchingPlaybackServer, isInRoom: player.isRoomActive
        )
    }

    /// Adds `item` to the playing queue: an album's tracks, or the episode Play would start for a show or season.
    func enqueue(_ item: MediaItem, next: Bool) async {
        let items: [MediaItem]
        if item.type == "album" {
            switch await children(of: item) {
            case let .loaded(songs): items = songs
            case let .failed(problem): return presentNotice(problem.after("Nothing was added to the queue."))
            case .loading: return
            }
        } else {
            items = await playTarget(for: item).map { [$0.episode] } ?? []
        }
        // What was playing may have ended while the items loaded.
        guard !items.isEmpty, canQueue(item) else { return }
        player.enqueue(items, next: next)
        confirmation = next ? "\(item.title) plays next" : "\(item.title) added to the queue"
    }

    /// Leaves the player and keeps the video going in the mini player. A room's video closes, and
    /// so does one that failed: there is nothing to keep playing.
    public func minimizePlayer() {
        if room.isActive || player.error != nil { return closePlayer() }
        if case .failed = player.controller.state.status { return closePlayer() }
        player.isFullScreen = false
    }

    /// Closes the player. A Watch Together room stays open, one tap away on Home's Watch Together
    /// shelf; only Leave Room takes you out of it.
    public func closePlayer() {
        room.detachPlayer()
        player.stop()
    }

    /// Leave Room, from the player or the lobby: the video was the room's, so it stops, and what is
    /// left is the page the room was opened from.
    func leaveRoom() {
        room.leave()
        player.stop()
    }

    /// Where a download stands, in the words every screen uses.
    func standing(of entry: DownloadEntry) -> String {
        entry.status.summary(waitingFor: downloads.wait(of: entry, isOffline: connectivity.isOffline))
    }

    /// The server a download is from, when it is known.
    func server(of entry: DownloadEntry) -> VerifiedServer? {
        (servers.isEmpty ? lastServers : servers).first { $0.machineIdentifier == entry.key.serverMachineIdentifier }
    }

    /// How far a download has come, and once it is here, how far it was watched.
    func progress(of entry: DownloadEntry) -> Double? {
        entry.status.progress
            ?? (entry.isComplete ? entry.item.placed(at: downloads.offlineProgress(for: entry.key)).progressFraction : nil)
    }

    /// Plays a downloaded item directly using its exact `(profileUUID, serverMachineIdentifier, ratingKey)` key,
    /// working both online and during airplane-mode cold start.
    public func playDownloaded(_ entry: DownloadEntry) {
        if room.isActive { room.close() }
        player.playDownloaded(entry)
    }

    public func togglePlay() {
        let paused = player.controller.state.isUnderWay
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
        if marker.kind == .credits, marker.isFinal, player.upNextItem != nil, !room.isActive {
            player.playUpNext()
            return
        }
        seek(to: marker.endTimeOffset)
    }
}

extension Task where Success == Void, Failure == Never {
    /// Waits until this is done, or until `limit` is over. It goes on either way.
    @MainActor fileprivate func wait(atMost limit: Duration) async {
        let (ends, end) = AsyncStream.makeStream(of: Void.self)
        let work = Task<Void, Never> { await value; end.finish() }
        let clock = Task<Void, Never> { try? await Task<Never, Never>.sleep(for: limit); end.finish() }
        for await _ in ends {}
        work.cancel()
        clock.cancel()
    }
}
#endif
