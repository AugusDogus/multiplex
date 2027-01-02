package gg.multiplex.android

import android.app.Application
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import coil3.SingletonImageLoader
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.PartsKept
import gg.multiplex.android.playback.AndroidDecoderSupport
import gg.multiplex.android.playback.ExoPlayerEngine
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.playback.TrackSwitcher
import gg.multiplex.android.playback.Transport
import gg.multiplex.android.playback.VideoPlayback
import gg.multiplex.android.ui.tv.isTelevision
import gg.multiplex.core.account.Friend
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.auth.PinStatus
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.UnreachableServer
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.MediaReport
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistTitle
import gg.multiplex.core.media.SearchResults
import gg.multiplex.core.media.Section
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.media.TunedSession
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.DownloadTicket
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.offline.OfflineSync
import gg.multiplex.core.offline.ProgressQueue
import gg.multiplex.core.playback.AutoPlay
import gg.multiplex.core.playback.Language
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackDefaults
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.ProgressReport
import gg.multiplex.core.playback.ProgressSample
import gg.multiplex.core.playback.ProgressTracker
import gg.multiplex.core.playback.QueueKind
import gg.multiplex.core.playback.ViewingReporter
import gg.multiplex.core.playback.Viewport
import gg.multiplex.core.reach.Attempt
import gg.multiplex.core.reach.LastVisit
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.Reconnect
import gg.multiplex.core.reach.ServerChoice
import gg.multiplex.core.reach.ServerLoss
import gg.multiplex.core.reach.ServerWatch
import gg.multiplex.core.reach.Servers
import gg.multiplex.core.reach.Unreached
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.GoOn
import gg.multiplex.core.together.NextRoom
import gg.multiplex.core.together.NextRoomTimes
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomHere
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SeatName
import gg.multiplex.core.together.Seated
import gg.multiplex.core.together.SourceUri
import gg.multiplex.core.together.Succession
import gg.multiplex.tokens.MultiplexTokens
import java.util.Locale
import java.util.UUID
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.cancelChildren
import kotlinx.coroutines.channels.Channel as EventQueue
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharingStarted
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.filterNotNull
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.stateIn
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull

/** A server's channels, from every DVR it has, and what they air in the window. */
data class LiveTv(val lineups: List<Pair<Dvr, List<Channel>>>, val guide: List<EpgAiring>, val windowStartMs: Long, val windowEndMs: Long, val loadedAtMs: Long = windowStartMs) {
    private val owners: Map<String, Dvr> = lineups.asReversed().flatMap { (dvr, channels) -> channels.map { it.id to dvr } }.toMap()

    /** A channel two DVRs both carry is listed once, on the first of them. */
    val channels: List<Channel> = lineups.flatMap { it.second }.distinctBy { it.id }

    /** The DVR that tunes [channel]; the first one for a channel only its guide names. */
    fun dvr(channel: Channel): Dvr = owners[channel.id] ?: lineups.first().first

    /**
     * Whether the guide is fresh and still starts at the present half hour. Plex corrects its
     * listings as it goes, and an app left open all evening outlives them.
     */
    fun isCurrent(nowMs: Long): Boolean = nowMs - windowStartMs in 0 until 2 * MultiplexTokens.Primitive.EpgSlotMinutes * 60_000L && nowMs - loadedAtMs < MAX_AGE_MS

    companion object {
        const val MAX_AGE_MS = 5 * 60_000L
    }
}

data class Home(
    val session: Session,
    val server: VerifiedServer,
    /** Every verified server on the account, owned first; [server] is one of them. */
    val servers: List<VerifiedServer>,
    val libraries: List<Library>,
    val continueWatching: List<MediaItem>,
    val liveTv: LiveTv?,
    /** The server's Home rows, under the titles Plex gives them. */
    val hubs: List<Hub> = emptyList(),
) {
    val scope = OfflineScope(session.user.uuid, server.machineIdentifier)
}

sealed interface SearchState {
    data object Idle : SearchState
    data class Searching(val query: String) : SearchState
    data class Results(val query: String, val results: SearchResults) : SearchState
    data class Failed(val query: String, val error: PlexError) : SearchState
}

/** Full metadata (streams, markers) of the playing video and what plays after it, if anything. */
data class PlayingDetails(val item: MediaItem, val next: MediaItem?)

sealed interface SignInStep {
    data object Idle : SignInStep
    data object Requesting : SignInStep
    data class Code(val code: String, val linkUrl: String) : SignInStep

    /** Plex's own sign-in [page] is waited for. It no longer [isOpen] once the viewer is back from it, as far as the app can tell. */
    data class Browser(val page: String, val isOpen: Boolean = true) : SignInStep
}

sealed interface Phase {
    data object Starting : Phase
    data class SignIn(val step: SignInStep) : Phase

    /** Signed in, but the server has not answered yet. The downloads of [offlineProfile] need none. */
    data class Reaching(val state: gg.multiplex.core.reach.Reaching, val offlineProfile: String?, private val user: PlexUser? = null) : Phase {
        /** Who is signed in: as Plex says by now, or by the name that this device remembers. */
        val profile: PlexUser? get() = user ?: state.user?.let { PlexUser(0, offlineProfile.orEmpty(), it, it) }
    }
    data class Ready(val home: Home) : Phase

    /** Signing in went wrong. */
    data class Failed(val error: PlexError) : Phase
}

/** A server picked while the wanted one does not answer: on its way, or no more reachable than that. */
data class ServerPick(val machineIdentifier: String, val failed: Boolean)

/** A room being opened: its card or title shows progress until the room's video is ready or Plex refuses. */
sealed interface RoomRequest {
    data class Joining(val roomId: String) : RoomRequest
    data class Starting(val ratingKey: String) : RoomRequest
}

/** Something on its way to the player: a title being looked up, or a channel being tuned, which can take over ten seconds. */
sealed interface Opening {
    data class Title(val ratingKey: String) : Opening
    data class Channel(val airing: EpgAiring) : Opening
}

/** The channel playing, and the session that holds its tuner; the emulator's guide streams need none. */
data class LiveChannel(val server: VerifiedServer, val channel: Channel, val session: TunedSession?)

/** What a room plays, on whichever server of the account its source names. */
data class RoomMedia(val server: VerifiedServer, val item: MediaItem)

/** What friends are being picked for. With [goesOn] it plays here already, and goes on in its room from there. */
data class FriendPick(val media: RoomMedia, val goesOn: Boolean = false)

sealed interface TogetherState {
    data class Lobby(val rooms: List<Room>) : TogetherState
    data class InRoom(
        val room: Room,
        val session: SyncPlaySession,
        val itemRatingKey: String?,
        // Whether this account made the room. The roster does not say: a successful create does, or live Plex naming the creator.
        val hosting: Boolean,
        /** Whether the viewer came here in the player: from the episode before, as the others do, or with what already played. */
        val arriving: Boolean = false,
    ) : TogetherState
}

/** Something the app has to say. [details] is the technical part, shown only when asked for. */
data class AppNotice(val message: String, val details: String? = null)

data class Lightbox(val server: VerifiedServer, val photos: List<MediaItem>, val index: Int)

/** A plex.tv list the UI loads on demand (Plex Home profiles, friends). */
sealed interface Remote<out T> {
    data object Idle : Remote<Nothing>
    data object Loading : Remote<Nothing>
    data class Loaded<out T>(val value: T) : Remote<T>
    data class Failed(val error: PlexError) : Remote<Nothing>
}

/** Opening an item, tuning a channel and switching quality share one job, so the newest wins. The player keeps its current quality until reload. */
internal class PlaybackRequests(private val scope: CoroutineScope) {
    private var job: Job? = null
    private var target: PlaybackQuality? = null
    private val _opening = MutableStateFlow<Opening?>(null)

    val opening: StateFlow<Opening?> = _opening.asStateFlow()

    fun cancel() {
        job?.cancel()
        target = null
        _opening.value = null
    }

    /** Null when nothing was opened. */
    fun open(what: Opening, block: suspend () -> Unit): Job? {
        // Each tune can take another of the server's tuners, so one is waited for.
        if (what is Opening.Channel && _opening.value is Opening.Channel) return null
        cancel()
        return scope.launch {
            _opening.value = what
            block()
            _opening.value = null
        }.also { job = it }
    }

    fun changeQuality(current: PlaybackQuality, requested: PlaybackQuality, block: suspend () -> Unit) {
        // A cancelled PUT may still be draining. Only the current job can have a pending target.
        val pendingQuality = target.takeIf { job?.isActive == true }
        if (requested == (pendingQuality ?: current)) return
        cancel()
        if (requested == current) return
        target = requested
        job = scope.launch { block() }
    }
}

/** Loads made with one account's tokens. Another account ends them, so a late answer never lands in the next profile. */
internal class AccountLoads(scope: CoroutineScope) {
    private val loads = CoroutineScope(scope.coroutineContext + SupervisorJob(scope.coroutineContext[Job]))

    fun launch(block: suspend () -> Unit): Job = loads.launch { block() }

    fun cancel() = loads.coroutineContext.cancelChildren()
}

class AppViewModel(application: Application) : AndroidViewModel(application) {
    private val graph = (application as MultiplexApplication).graph
    private val exo = ExoPlayerEngine(application)
    val engine: PlaybackEngine = exo
    private val decoders = AndroidDecoderSupport()

    /** Audio, subtitle and quality switches of the playing on-demand video. */
    private val switcher = TrackSwitcher(
        graph.identity,
        graph.library,
        graph.transcodes,
        exo,
        decoders,
        viewModelScope,
        onNotice = ::notify,
        isOnline = { graph.network.online.value },
    )
    val videoPlayback = switcher.video

    private val _phase = MutableStateFlow<Phase>(Phase.Starting)
    val phase: StateFlow<Phase> = _phase.asStateFlow()

    private val _together = MutableStateFlow<TogetherState>(TogetherState.Lobby(emptyList()))
    val together: StateFlow<TogetherState> = _together.asStateFlow()

    /** One room opens at a time, so a second tap never creates or joins another. */
    private val _roomRequest = MutableStateFlow<RoomRequest?>(null)
    val roomRequest: StateFlow<RoomRequest?> = _roomRequest.asStateFlow()

    /** Resolved room media by room id, for card artwork and for reopening the room's video. */
    private val _roomMedia = MutableStateFlow<Map<String, RoomMedia>>(emptyMap())
    val roomMedia: StateFlow<Map<String, RoomMedia>> = _roomMedia.asStateFlow()

    /** The title whose Watch Together friend picker is open; the room is made once it is confirmed. */
    private val _friendPicker = MutableStateFlow<FriendPick?>(null)
    val friendPicker: StateFlow<FriendPick?> = _friendPicker.asStateFlow()

    private val _lightbox = MutableStateFlow<Lightbox?>(null)
    val lightbox: StateFlow<Lightbox?> = _lightbox.asStateFlow()

    private val _notice = MutableStateFlow<AppNotice?>(null)
    val notice: StateFlow<AppNotice?> = _notice.asStateFlow()

    private val _search = MutableStateFlow<SearchState>(SearchState.Idle)
    val search: StateFlow<SearchState> = _search.asStateFlow()

    private val _playing = MutableStateFlow<PlayingDetails?>(null)

    /**
     * Videos the viewer lined up behind the one playing. The player plans one video at a time, so
     * they wait here; songs wait in the engine's own queue.
     */
    private val videoQueue = MutableStateFlow<List<MediaItem>>(emptyList())

    /** What plays, followed by what the viewer queued before the show's own next episode. */
    val playing: StateFlow<PlayingDetails?> = combine(_playing, videoQueue) { playing, queued -> playing?.copy(next = queued.firstOrNull() ?: playing.next) }
        .stateIn(viewModelScope, SharingStarted.Eagerly, null)

    /** What is on its way to the player; null once it plays or could not. */
    val opening: StateFlow<Opening?> get() = playbackRequests.opening

    /** Bumps whenever watch state may have changed on the server, so open lists can reload. */
    private val _progressVersion = MutableStateFlow(0)
    val progressVersion: StateFlow<Int> = _progressVersion.asStateFlow()

    /** Personal video quality; capped steps transcode through the PMS universal transcoder. */
    private val _quality = MutableStateFlow(PlaybackQuality.Original)
    val quality: StateFlow<PlaybackQuality> = _quality.asStateFlow()

    private val _profiles = MutableStateFlow<Remote<List<HomeUser>>>(Remote.Idle)
    val profiles: StateFlow<Remote<List<HomeUser>>> = _profiles.asStateFlow()

    /** The last refused Plex Home PIN, shown inline next to the PIN field. */
    private val _profilePinError = MutableStateFlow<PlexError.ProfilePin?>(null)
    val profilePinError: StateFlow<PlexError.ProfilePin?> = _profilePinError.asStateFlow()

    private val _friends = MutableStateFlow<Remote<List<Friend>>>(Remote.Idle)
    val friends: StateFlow<Remote<List<Friend>>> = _friends.asStateFlow()

    /** Plex's synced sidebar pins for the signed-in account, shared with every Plex app. */
    private val _pinnedLibraries = MutableStateFlow(PinnedLibraries.None)
    val pinnedLibraries: StateFlow<PinnedLibraries> = _pinnedLibraries.asStateFlow()
    private val pinWrites = Mutex()

    /** The account's Discover Watchlist; loaded beside Home and never blocking it. */
    private val _watchlist = MutableStateFlow<Remote<Watchlist>>(Remote.Idle)
    val watchlist: StateFlow<Remote<Watchlist>> = _watchlist.asStateFlow()
    private var watchlistJob: Job? = null
    private val watchlistPictures = mutableMapOf<String, String?>()

    /** Playlists by server; the current server's load with its libraries, others once asked for. */
    private val _playlists = MutableStateFlow<Map<String, Remote<List<Playlist>>>>(emptyMap())
    val playlists: StateFlow<Map<String, Remote<List<Playlist>>>> = _playlists.asStateFlow()

    /** Every server on the account with its libraries, the current one first. */
    private val _shelves = MutableStateFlow<List<ServerShelf>>(emptyList())
    val shelves: StateFlow<List<ServerShelf>> = _shelves.asStateFlow()
    private var unreachable: List<UnreachableServer> = emptyList()

    /** The profiles that have Live TV, or had it when their servers were asked last. */
    private val liveTvProfiles = MutableStateFlow(graph.preferences.liveTv.map { it.profile }.toSet())

    private val homeLoader = HomeLoader(graph.library, graph.sidebarPins, graph.together::list)
    private val opener = AccountOpener(graph.auth, graph.discovery, homeLoader)

    /** Watch changes a server confirmed, also while Home is still loading and has nothing to refresh. */
    private var watchChanges = 0

    /** Libraries, grids and items opened so far. */
    val catalog = Catalog(graph.library, viewModelScope)

    /** Where profile and friend photos given as paths are served from. */
    val photoOrigin: String = graph.plex.endpoints.plexTv.trimEnd('/')

    val online: StateFlow<Boolean> = graph.network.online
    val autoPlayEnabled: StateFlow<Boolean> = graph.preferences.autoPlay
    val playbackDefaults: StateFlow<PlaybackDefaults> = graph.preferences.playback

    /** What Auto Play is about to do for the playing episode. */
    private val _autoPlay = MutableStateFlow<AutoPlay>(AutoPlay.Idle)
    val autoPlay: StateFlow<AutoPlay> = _autoPlay.asStateFlow()

    /** What this viewer does about the next episode of the room they are in. */
    private val _goingOn = MutableStateFlow<GoingOn>(GoingOn.Staying)
    val goingOn: StateFlow<GoingOn> = _goingOn.asStateFlow()

    /** What is under way there, until the player closes or the room is left. */
    private var goingOnJob: Job? = null

    /** Whether the player shows. In a room's lobby nobody is taken along to the next episode. */
    private val playerShown = MutableStateFlow(false)

    /** The episode whose Up Next was cancelled, or already followed, so it is not offered twice. */
    private var autoPlaySettled: String? = null

    val downloads = graph.downloads.states
    val offlineProgress = graph.progress.queue
    private val reporting = Mutex()
    private var playbackScope: OfflineScope? = null

    private var roomScope: CoroutineScope? = null
    private var roomsJob: Job? = null
    private var resumeJob: Job? = null
    private var connectJob: Job? = null
    private var linkJob: Job? = null

    private val _signInPages = EventQueue<SignInPage>(EventQueue.UNLIMITED)

    /** What the activity does with Plex's sign-in page. */
    val signInPages: Flow<SignInPage> = _signInPages.receiveAsFlow()

    /** Null where a code is entered instead: on television, and against the emulator. */
    private val browserSignIn: BrowserSignIn? = if (isTelevision(application) || graph.plex.endpoints.signInPage == null) null else BrowserSignIn(
        graph.auth,
        graph.credentials::pendingPin,
        viewModelScope,
        onStep = { _phase.value = Phase.SignIn(it) },
        onOpen = { _signInPages.trySend(SignInPage.Open(it)) },
        onEnd = { token ->
            _signInPages.trySend(SignInPage.Close)
            when (token) {
                is PlexResult.Err -> fail(token.error)
                is PlexResult.Ok -> signInWithToken(token.value)
            }
        },
    )
    private var searchJob: Job? = null
    private var detailsJob: Job? = null
    private val playbackRequests = PlaybackRequests(viewModelScope)
    private val accountLoads = AccountLoads(viewModelScope)

    /** Keeps the player with the room this device is in. */
    private var follower: RoomFollower? = null

    /** A room link that arrived before sign-in, or while another room was opening; joined next. */
    private var pendingRoomId: String? = null

    /** A link to a title that arrived before the account was open. */
    private var pendingLink: TitleLink? = null
    private val _linkedTitle = MutableStateFlow<LinkedTitle?>(null)

    /** The title a link led to, until a screen has opened it. */
    val linkedTitle: StateFlow<LinkedTitle?> = _linkedTitle.asStateFlow()

    private var progress: ProgressTracker = ProgressTracker.Idle
    private val viewings = ViewingReporter(graph.library)
    private var playbackServer: VerifiedServer? = null

    /** The last guide read of each server, by machine identifier. */
    private val guides = mutableMapOf<String, LiveTv>()
    private val _liveChannel = MutableStateFlow<LiveChannel?>(null)

    /** The channel playing; null when what plays is not one. */
    val liveChannel: StateFlow<LiveChannel?> = _liveChannel.asStateFlow()

    /** The tries of an app that has nothing to show yet. */
    private var reconnect: Reconnect<OpenedAccount>? = null

    /** The servers as they are reached now, for whatever makes an address of one. */
    val servers: StateFlow<Servers.Known> = graph.servers.known

    private var lookedAt: String? = null

    /** What came of looking for a server that was gone. */
    private sealed interface Regained {
        data class Account(val opened: OpenedAccount) : Regained
        data class One(val server: VerifiedServer) : Regained
    }

    private val watch = ServerWatch<Regained>(
        viewModelScope,
        SystemClock::elapsedRealtime,
        isWatched = { it == home?.server?.machineIdentifier || it == lookedAt },
        look = ::lookAt,
        reopen = ::reopen,
        first = { id, why -> Reaching(serverNamed(id)?.name, home?.session?.user?.title, why) },
        onEnd = { id, end ->
            when (end) {
                is Attempt.Opened -> when (val regained = end.value) {
                    is Regained.Account -> settle(Attempt.Opened(regained.opened))
                    is Regained.One -> regain(regained.server)
                }
                Attempt.Refused -> settle(Attempt.Refused)
                is Attempt.Failed, Attempt.Over -> Unit
            }
            graph.servers.setGone(id, null)
        },
        onBack = ::isBack,
    )

    /** The servers that do not answer, and how the tries go. */
    val gone: StateFlow<Map<String, Reaching>> = watch.gone
    val doubted: StateFlow<Set<String>> = watch.doubted

    /** Bumps when a server answers again, so what failed meanwhile is asked for once more. */
    private val _returns = MutableStateFlow(0)
    val returns: StateFlow<Int> = _returns.asStateFlow()
    private var pickJob: Job? = null
    private val _serverPick = MutableStateFlow<ServerPick?>(null)
    val serverPick: StateFlow<ServerPick?> = _serverPick.asStateFlow()

    init {
        exo.connect()
        viewModelScope.launch { graph.transcodes.errors.collect { if (ServerLoss.of(it) == null) notify("Your server was not told that the last video ended, so it may go on preparing it for a few minutes.", it) } }
        viewModelScope.launch {
            val loaded = graph.progress.load()
            if (loaded is PlexResult.Err) notify("Watch progress saved on this device could not be read.", loaded.error)
            monitorProgressSync()
        }
        viewModelScope.launch { exo.samplePositions() }
        // Track picks update the playing item's selection, so the sheet and later re-plans follow it.
        viewModelScope.launch {
            switcher.video.collect { video ->
                val details = _playing.value ?: return@collect
                if (video != null && video.item.ratingKey == details.item.ratingKey && video.item != details.item) {
                    _playing.value = details.copy(item = video.item)
                }
            }
        }
        viewModelScope.launch {
            combine(engine.status, playing, autoPlayEnabled) { status, playing, enabled -> stepAutoPlay(status, playing, enabled) }.collect {}
        }
        viewModelScope.launch {
            while (true) {
                stepProgress(progressSample())
                delay(PROGRESS_TICK_MS)
            }
        }
        viewModelScope.launch { reportLive() }
        // A network that is back also gives up on a try from before it was.
        viewModelScope.launch { graph.network.online.drop(1).collect { if (it) againAll(restart = true) } }
        graph.servers.listener = object : Servers.Listener {
            private fun hear(block: () -> Unit) {
                viewModelScope.launch(Dispatchers.Main.immediate) { block() }
            }

            override fun onAnswer(machineIdentifier: String, loss: ServerLoss?) {
                if (loss != null) hear { watch.doubt(machineIdentifier, missed = true) }
            }

            override fun onSlow(machineIdentifier: String) = hear { watch.doubt(machineIdentifier, missed = false) }

            override fun onWanted(machineIdentifier: String) = hear { watch.wanted(machineIdentifier) }
        }
        viewModelScope.launch { watch.gone.collect(::noteGone) }
        // The player finds out first when it is what asks the most.
        viewModelScope.launch {
            engine.status.map { (it as? PlaybackStatus.Active)?.waitsFor != null }.distinctUntilChanged().collect { waits ->
                playbackServer?.takeIf { waits }?.let { watch.doubt(it.machineIdentifier, missed = false) }
            }
        }
        viewModelScope.launch {
            combine(_phase, _watchlist) { phase, watchlist -> (phase as? Phase.Ready)?.home?.scope to Watchlist.guids(watchlist) }
                .distinctUntilChanged()
                .collectLatest { (scope, guids) ->
                    if (scope == null) return@collectLatest
                    // One request for each library. Nothing on Home needs them, so its rows and pictures go first.
                    delay(WATCHLIST_AFTER_MS)
                    findWatchlistTitles(guids)
                }
        }
        // A sign-in the app was stopped in the middle of replaces whatever was saved before it.
        if (browserSignIn?.resume() != true) {
            val token = graph.credentials.token
            if (token == null) {
                askForSignIn()
                if (graph.credentials.isUnreadable) notify("This device can no longer read its saved sign-in. Nothing on your server changed. Sign in again to continue.")
            } else {
                connect(token)
            }
        }
        // Each newly failed download is announced once; the details sheet keeps showing the reason.
        viewModelScope.launch {
            var announced = emptySet<DownloadKey>()
            graph.downloads.states.collect { states ->
                val failed = states.mapNotNull { (key, state) -> (state as? DownloadState.Failed)?.let { key to it } }
                failed.filter { (key, _) -> key.scope == home?.scope && key !in announced }.forEach { (_, state) -> notify(state.error) }
                announced = failed.map { it.first }.toSet()
            }
        }
    }

    override fun onCleared() {
        graph.servers.listener = null
        closeRoom()
        if ((engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.track == MediaTrack.Video) stopPlayback()
        exo.release()
    }

    fun notify(message: String) {
        _notice.value = AppNotice(message)
    }

    private fun notify(error: PlexError) {
        _notice.value = AppNotice(error.message, error.details)
    }

    /** [what] says what did not work and what that leaves as it was; [error] says why and what to do. */
    private fun notify(what: String, error: PlexError) {
        _notice.value = AppNotice("$what ${error.message}", error.details)
    }

    fun dismissNotice() {
        _notice.value = null
    }

    fun signInAgain() = askForSignIn()

    private fun askForSignIn() {
        _phase.value = Phase.SignIn(SignInStep.Idle)
        browserSignIn?.prepare()
    }

    /** Whether this launch already asked for the home network. Kept here so turning the phone does not ask again. */
    var localNetworkAsked = false

    private val _homeBlocked = MutableStateFlow(false)

    /** Whether Android keeps the app from the home network. */
    val homeBlocked: StateFlow<Boolean> = _homeBlocked.asStateFlow()

    private val _homeRequests = EventQueue<Unit>(EventQueue.CONFLATED)

    /** The viewer wants to allow the home network. */
    val homeRequests: Flow<Unit> = _homeRequests.receiveAsFlow()

    fun allowHome() {
        _homeRequests.trySend(Unit)
    }

    /** What Android says now, which can have changed in its settings. */
    fun setHomeBlocked(blocked: Boolean) {
        val opened = _homeBlocked.value && !blocked
        _homeBlocked.value = blocked
        if (opened) localNetworkGranted()
    }

    /** Looks for servers again: those at home could not answer before. */
    private fun localNetworkGranted() {
        val token = graph.credentials.token ?: return
        // A try under way can be waiting for an address that was blocked when it began.
        val h = home ?: return reconnect?.again(restart = true) ?: Unit
        if (watch.gone.value.isNotEmpty()) return watch.againAll(restart = true)
        val isBusy = _together.value is TogetherState.InRoom || _roomRequest.value != null || engine.status.value !is PlaybackStatus.Idle
        if (h.server.local || isBusy) {
            unreachable.forEach { retryShelf(it.resource.clientIdentifier) }
        } else {
            // It was reached the long way round. One still being tried while blocked would fail late, over the answer it gives now.
            accountLoads.cancel()
            connect(token)
        }
    }

    /** Opens Plex's own sign-in page; elsewhere shows the short code, and polls until the user links it at plex.tv/link. */
    fun startLink() {
        if (browserSignIn != null) return browserSignIn.start()
        linkJob?.cancel()
        _phase.value = Phase.SignIn(SignInStep.Requesting)
        linkJob = viewModelScope.launch {
            val pin = when (val created = graph.auth.createPin()) {
                is PlexResult.Err -> return@launch fail(created.error)
                is PlexResult.Ok -> created.value
            }
            val code = (pin.status(System.currentTimeMillis()) as? PinStatus.Pending)?.code ?: pin.code
            _phase.value = Phase.SignIn(SignInStep.Code(code, graph.plex.endpoints.linkUrl))
            when (val token = graph.auth.waitForToken(pin.id, intervalMs = PIN_POLL_MS, timeoutMs = PIN_TIMEOUT_MS)) {
                is PlexResult.Err -> fail(token.error)
                is PlexResult.Ok -> signInWithToken(token.value)
            }
        }
    }

    /** Stops waiting for the code to be linked and goes back to the sign-in button; an unlinked code just expires. */
    fun cancelLink() {
        if (_phase.value !is Phase.SignIn) return
        linkJob?.cancel()
        browserSignIn?.stop()
        askForSignIn()
    }

    /** The app is in front again. Only a sign-in under way takes notice. */
    fun signInReturned() {
        browserSignIn?.checkNow()
    }

    fun signInPageClosed() {
        browserSignIn?.pageClosed()
    }

    /** Stores a plex.tv token and connects with it. Also the debug-build `mpx_debug_token` entry point. */
    fun signInWithToken(token: String) {
        browserSignIn?.stop()
        if (graph.credentials.token != token) {
            closeRoom()
            stopPlayback()
            clearSearch()
            resetAccountLists()
            pauseDownloads()
            forgetKept()
            graph.credentials.saveIdentity(token)
        }
        connect(token)
    }

    fun signOut() {
        closeRoom()
        stopPlayback()
        clearSearch()
        resetAccountLists()
        stopReaching()
        pauseDownloads()
        forgetKept()
        graph.credentials.saveIdentity(null)
        askForSignIn()
    }

    /** Nothing of an account that is signed out stays on the device. */
    private fun forgetKept() {
        graph.answers.wipe()
        graph.preferences.forgetSearches()
        graph.appScope.launch(Dispatchers.IO) { SingletonImageLoader.get(getApplication<Application>()).run { diskCache?.clear(); memoryCache?.clear() } }
    }

    private fun resetAccountLists() {
        accountLoads.cancel()
        watch.leaveAll()
        graph.servers.close()
        _linkedTitle.value = null
        _notice.value = null
        _friendPicker.value = null
        _profiles.value = Remote.Idle
        _profilePinError.value = null
        _friends.value = Remote.Idle
        _pinnedLibraries.value = PinnedLibraries.None
        watchlistJob?.cancel()
        _watchlist.value = Remote.Idle
        watchlistPictures.clear()
        _playlists.value = emptyMap()
        _shelves.value = emptyList()
        unreachable = emptyList()
        catalog.clear()
        roomsJob?.cancel()
        _roomMedia.value = emptyMap()
        if (_together.value !is TogetherState.InRoom) _together.value = TogetherState.Lobby(emptyList())
    }

    private fun fail(error: PlexError) {
        _phase.value = Phase.Failed(error)
    }

    // Reaching the server

    private suspend fun openAccount(token: String, preferred: String?, tries: Int) = opener.open(
        token,
        preferred,
        tries,
        // A room link may be for any server, so it waits for all of them.
        hurry = pendingRoomId == null,
        watchChanges = { watchChanges },
        onSignedIn = { session ->
            graph.credentials.saveIdentity(token, session.user.uuid)
            (_phase.value as? Phase.Reaching)?.let {
                _phase.value = it.copy(offlineProfile = session.user.uuid, user = session.user)
                if (_profiles.value !is Remote.Loaded) loadProfiles()
            }
        },
    )

    /** Opens the account, trying again until its server answers. Only a refused sign-in asks for a new one. */
    private fun connect(token: String) {
        stopReaching()
        val credentials = graph.credentials
        val link = Reconnect(Reaching(credentials.serverName, credentials.userName), SystemClock::elapsedRealtime) { tries ->
            openAccount(token, credentials.preferredServer, tries)
        }
        reconnect = link
        connectJob = viewModelScope.launch {
            val kept = openKept(token)
            if (kept != null) {
                reconnect = null
                watch.starting(kept, link)
            }
            val shown = launch {
                link.state.collect { if (kept == null) _phase.value = reaching(it) else watch.show(kept, it) }
            }
            val end = link.run()
            shown.cancel()
            kept?.let(watch::settled)
            settle(end)
            if (kept != null && end is Attempt.Opened) isBack(kept)
        }
    }

    /** Waiting, as [state] has it, by whoever is known to wait already. */
    private fun reaching(state: Reaching) = (_phase.value as? Phase.Reaching)?.copy(state = state) ?: Phase.Reaching(state, graph.credentials.profileUuid)

    /** Opens on what was here last time. The server it is of, or null when nothing was kept. */
    private suspend fun openKept(token: String): String? {
        val profile = graph.credentials.profileUuid ?: return null
        // The main thread is busy with the first frame, and each step that came back to it would wait for that.
        val (visit, parts) = withContext(Dispatchers.Default) {
            val visit = graph.lastVisits.read(profile, graph.credentials.preferredServer) ?: return@withContext null
            homeLoader.kept(visit)?.let { visit to it }
        } ?: return null
        graph.servers.open(profile, visit.servers)
        show(OpenedAccount(Session(visit.user, token), visit.server, visit.servers, emptyList(), parts), isKept = true)
        return visit.server.machineIdentifier
    }

    // A server that goes while the app is open

    private fun serverNamed(id: String): VerifiedServer? = home?.servers?.firstOrNull { it.machineIdentifier == id }?.let(graph.servers::current)

    /** Whether the server is there, by one light request. A refusal is an answer too. */
    private suspend fun lookAt(id: String): Unreached? {
        val h = home ?: return null
        val server = serverNamed(id) ?: return null
        val asked = withTimeoutOrNull(LOOK_MS) {
            graph.discovery.verify(server).flatMap { graph.library.direct(h.session.user.uuid).sections(server) }
        }
        val loss = if (asked == null) ServerLoss.Silent else asked.errorOrNull()?.let(ServerLoss::of) ?: return null
        val others = h.servers.map { ServerChoice(it.machineIdentifier, it.name, reachable = it.machineIdentifier != id && it.machineIdentifier !in graph.servers.known.value.gone) }
        return Unreached(if (loss == ServerLoss.Failing) ReachWhy.ServerError else ReachWhy.Server, others.firstOrNull { it.machineIdentifier == id }, others)
    }

    /** One try to get back to a server: where it was, which needs no plex.tv, and then wherever plex.tv says it is. */
    private suspend fun reopen(id: String, tries: Int): Attempt<Regained> {
        val h = home ?: return Attempt.Over
        val server = serverNamed(id)
        val why = lookAt(id)
        if (server != null && why == null) {
            if (id != h.server.machineIdentifier) return Attempt.Opened(Regained.One(server))
            val parts = homeLoader.load(h.session, server) { watchChanges }
            if (parts is PlexResult.Ok) return Attempt.Opened(Regained.Account(OpenedAccount(h.session, server, h.servers.map(graph.servers::current), unreachable, parts.value)))
        }
        val gone = why ?: Unreached(ReachWhy.ServerError, ServerChoice(id, server?.name.orEmpty(), reachable = false))
        if (id != h.server.machineIdentifier) {
            val found = graph.discovery.find(id, h.session.token, Reconnect.identityTimeoutMs(tries))
            return if (found is PlexResult.Ok) Attempt.Opened(Regained.One(found.value)) else Attempt.Failed(gone)
        }
        return when (val opened = openAccount(h.session.token, id, tries)) {
            is Attempt.Opened -> Attempt.Opened(Regained.Account(opened.value))
            // plex.tv would only say where it is.
            is Attempt.Failed -> Attempt.Failed(if (opened.why.why == ReachWhy.Plex || opened.why.why == ReachWhy.PlexError) gone else opened.why)
            Attempt.Refused -> Attempt.Refused
            Attempt.Over -> Attempt.Over
        }
    }

    /** Another server than Home's answers again. */
    private fun regain(server: VerifiedServer) {
        graph.servers.add(server)
        home?.let { h -> _phase.value = Phase.Ready(h.copy(servers = h.servers.map { if (it.machineIdentifier == server.machineIdentifier) server else it })) }
    }

    /** Nothing more is asked of what is gone. Until an account is reached, that is all of its servers. */
    private fun noteGone(gone: Map<String, Reaching>) {
        val known = graph.servers.known.value
        val losses = gone.mapNotNull { (id, reaching) -> reaching.failure?.let { id to if (it.why == ReachWhy.ServerError) ServerLoss.Failing else ServerLoss.Silent } }.toMap()
        val unreached = known.servers.values.filter { it.accessToken.isEmpty() }.map { it.machineIdentifier }.takeIf { losses.isNotEmpty() }.orEmpty()
        for (id in known.servers.keys) graph.servers.setGone(id, losses[id] ?: ServerLoss.Silent.takeIf { id in unreached })
    }

    /** Reads again what failed, and what may have changed, now that the server with [id] answers. */
    private fun isBack(id: String) {
        val h = home ?: return
        _returns.value++
        _progressVersion.value++
        catalog.refresh(id)
        _playlists.value.keys.filter { it == id }.forEach { key -> h.servers.firstOrNull { it.machineIdentifier == key }?.let { loadPlaylists(it, again = true) } }
        val shelf = _shelves.value.firstOrNull { it.id == id }
        if (shelf != null && shelf.libraries !is Remote.Loaded) retryShelf(id)
        val searched = _search.value
        if (searched is SearchState.Failed) search(searched.query) else if (searched is SearchState.Results && searched.results.failures.isNotEmpty()) search(searched.query)
        if (id == h.server.machineIdentifier) accountLoads.launch { findWatchlistTitles(Watchlist.guids(_watchlist.value)) }
    }

    /** Whose page is open, which can be another server than Home's. */
    fun lookAtServer(id: String?) {
        lookedAt = id
        watch.leaveUnwatched()
    }

    /** What the last try, or a server picked meanwhile, came to. False when that one does not answer either. */
    private fun settle(end: Attempt<OpenedAccount>): Boolean {
        when (end) {
            is Attempt.Failed, Attempt.Over -> return false
            is Attempt.Opened -> show(end.value)
            Attempt.Refused -> {
                watch.leaveAll()
                forgetKept()
                askForSignIn()
                notify("Plex no longer accepts this device's saved sign-in. Nothing on your server changed. Sign in again to continue.")
            }
        }
        reconnect = null
        _serverPick.value = null
        return true
    }

    private fun stopReaching() {
        connectJob?.cancel()
        pickJob?.cancel()
        watch.leaveAll()
        reconnect = null
        _serverPick.value = null
    }

    fun tryAgain() = againAll()

    private fun againAll(restart: Boolean = false) {
        reconnect?.again(restart)
        watch.againAll(restart)
    }

    /** The app is in front again: a viewer who is back need not sit out the wait. */
    fun cameToFront() {
        inFront = true
        updateHold()
        tryAgain()
    }

    /** With nobody there to see it, no server is asked whether it is back. */
    fun leftFront() {
        inFront = false
        updateHold()
    }

    private var inFront = true
    private var isChoosing = false

    private fun updateHold() {
        val hold = isChoosing || !inFront
        reconnect?.hold(hold)
        watch.hold(hold)
    }

    /** Whether the viewer is choosing a server or using a download, and nothing may move away under them. */
    fun holdReaching(on: Boolean) {
        if (!on) {
            pickJob?.cancel()
            _serverPick.value = null
        }
        isChoosing = on
        updateHold()
    }

    /** Opens [server] instead of the one that does not answer. */
    fun pickServer(server: ServerChoice) {
        val token = graph.credentials.token ?: return
        pickJob?.cancel()
        _serverPick.value = ServerPick(server.machineIdentifier, failed = false)
        pickJob = viewModelScope.launch {
            val opened = openAccount(token, server.machineIdentifier, tries = 1)
            if (opened is Attempt.Failed) {
                _serverPick.value = ServerPick(server.machineIdentifier, failed = true)
            } else {
                connectJob?.cancel()
                watch.leaveAll()
                settle(opened)
            }
        }
    }

    /** Home of [server], for a viewer who is signed in and browsing already. */
    private suspend fun loadServer(session: Session, servers: List<VerifiedServer>, server: VerifiedServer) {
        // Only remembered, it has to be found first.
        if (server.accessToken.isEmpty()) return connect(session.token)
        _phase.value = Phase.Reaching(Reaching(server.name, session.user.title), session.user.uuid, session.user)
        when (val loaded = homeLoader.load(session, server) { watchChanges }) {
            // It is waited for like any other, and the others are offered.
            is PlexResult.Err -> connect(session.token)
            is PlexResult.Ok -> show(OpenedAccount(session, server, servers, unreachable, loaded.value))
        }
    }

    /** What [opened] is of the same profile and server as before shows on, brought up to date. [isKept] is what was here last time. */
    private fun show(opened: OpenedAccount, isKept: Boolean = false) {
        val (session, server, servers, missing, parts) = opened
        val before = home?.takeIf { it.scope == OfflineScope(session.user.uuid, server.machineIdentifier) }
        if (!isKept) {
            graph.credentials.saveOpened(server, session.user.title)
            graph.servers.open(session.user.uuid, servers)
        }
        unreachable = missing
        parts.rooms?.valueOrNull()?.let { showRooms(it) }
        if (before == null) {
            catalog.clear()
            // Another profile may not have the channels of this one.
            guides.clear()
        }
        if (before == null || _watchlist.value !is Remote.Loaded) loadWatchlist(session)
        if (before == null) _pinnedLibraries.value = PinnedLibraries.None
        // The titles of the Watchlist are looked up apart, and stay until they are again.
        val libraries = parts.libraries.map { library -> library.copy(items = before?.libraries?.firstOrNull { it.section.key == library.section.key }?.items.orEmpty()) }
        val shown = Home(session, server, servers, libraries, before?.continueWatching.orEmpty(), before?.liveTv, before?.hubs.orEmpty()).updatedBy(parts)
        _phase.value = Phase.Ready(shown)
        if (!isKept) saveVisit(opened, parts)
        parts.rest?.let { rest ->
            accountLoads.launch {
                try {
                    val late = rest.await()
                    val current = home?.takeIf { it.scope == OfflineScope(session.user.uuid, server.machineIdentifier) } ?: return@launch
                    if (!isKept) saveVisit(opened, late)
                    // Only what was missing, and only if nothing newer has come or been changed meanwhile.
                    val rows = late.hubs.takeIf { current.hubs === shown.hubs }
                    _phase.value = Phase.Ready(current.updatedBy(late.copy(pins = late.pins.takeIf { parts.pins == null }, hubs = rows, continueWatching = late.continueWatching.takeIf { parts.continueWatching == null })))
                } finally {
                    rest.cancel()
                }
            }
        }
        loadPlaylists(server)
        if (!isKept) viewModelScope.launch { resumeDownloads(session.user.uuid) }
        loadShelves()
        // Nothing on Home waits for Live TV, and a guide is the longest answer of all.
        if (!isKept) accountLoads.launch { liveTv(server) }
        if (_profiles.value !is Remote.Loaded) loadProfiles()
        roomsJob?.cancel()
        refreshRooms()
        joinPendingRoom()
        openPendingLink()
        // What was typed before there was a server to ask.
        (_search.value as? SearchState.Searching)?.takeIf { searchJob?.isActive != true }?.let { search(it.query) }
    }

    /** What the next start needs besides the library. */
    private fun saveVisit(opened: OpenedAccount, parts: HomeParts) {
        val pins = parts.pins?.valueOrNull() ?: return
        val visit = LastVisit(opened.session.user, opened.server, opened.servers, pins, parts.hubs?.valueOrNull().orEmpty())
        val asked = graph.answers.season
        graph.appScope.launch { graph.lastVisits.save(visit, opened.session.token, asked) }
    }

    /** This Home with what loaded of [parts]. What failed is said, and stays as it was. */
    private fun Home.updatedBy(parts: HomeParts): Home {
        when (val loaded = parts.pins) {
            is PlexResult.Ok -> _pinnedLibraries.value = PinnedLibraries(loaded.value)
            is PlexResult.Err -> notify("Your pinned libraries could not be loaded.", loaded.error)
            null -> Unit
        }
        parts.continueWatching?.errorOrNull()?.let { notify("Continue Watching could not be loaded.", it) }
        parts.hubs?.errorOrNull()?.let { notify("Some of Home could not be loaded.", it) }
        return copy(continueWatching = parts.continueWatching?.valueOrNull() ?: continueWatching, hubs = parts.hubs?.valueOrNull() ?: hubs)
    }

    // Discover Watchlist

    /** Loads the Watchlist on its own job: Discover being down never holds up Home. */
    private fun loadWatchlist(session: Session) {
        watchlistJob?.cancel()
        // A server switch keeps the account's list on screen while it refreshes.
        if (_watchlist.value !is Remote.Loaded) _watchlist.value = Remote.Loading
        watchlistJob = viewModelScope.launch {
            _watchlist.value = when (val loaded = graph.watchlist.all(session)) {
                is PlexResult.Ok -> Remote.Loaded(Watchlist(loaded.value))
                is PlexResult.Err -> Remote.Failed(loaded.error)
            }
        }
    }

    fun retryWatchlist() {
        session?.let(::loadWatchlist)
    }

    /** The picture of [entry] as long as its account is open: that of its [owned] title if it is known by then, and never another one later. */
    fun watchlistPicture(entry: WatchlistItem, owned: MediaItem?): String? = watchlistPictures.getOrPut(entry.ratingKey) { owned?.let(MediaFacts::poster) ?: entry.thumb }

    /** Finds which Watchlist titles the current server has, so their tiles open them. Home is already on screen. */
    private suspend fun findWatchlistTitles(guids: Set<String>) {
        val h = home ?: return
        if (guids.isEmpty()) return
        val found = graph.library.withTitles(h.server, h.libraries, guids)
        val current = home?.takeIf { it.scope == h.scope } ?: return
        when (found) {
            is PlexResult.Ok -> _phase.value = Phase.Ready(current.copy(libraries = found.value))
            // It is looked up again once the server is back.
            is PlexResult.Err -> if (ServerLoss.of(found.error) == null) notify("Multiplex could not check which Watchlist titles are on ${h.server.name}.", found.error)
        }
    }

    /**
     * Adds [entry] to the Watchlist or removes it. The toggle flips at once; if Discover refuses,
     * it flips back and the reason is shown.
     */
    fun toggleWatchlist(entry: WatchlistItem) {
        val h = home ?: return
        val key = entry.discoverKey ?: return
        val list = (_watchlist.value as? Remote.Loaded)?.value ?: return
        val change = list.toggle(entry) ?: return
        _watchlist.value = Remote.Loaded(list.request(change))
        viewModelScope.launch {
            val saved = if (change.add) graph.watchlist.add(h.session, key) else graph.watchlist.remove(h.session, key)
            if (home?.session?.user?.uuid != h.session.user.uuid) return@launch
            val current = (_watchlist.value as? Remote.Loaded)?.value ?: return@launch
            _watchlist.value = Remote.Loaded(
                when (saved) {
                    is PlexResult.Ok -> current.confirm(change)
                    is PlexResult.Err -> {
                        val verb = if (change.add) "added to" else "removed from"
                        notify("${entry.title} was not $verb your Watchlist, which is unchanged.", saved.error)
                        current.fail(change)
                    }
                },
            )
        }
    }

    // Playlists

    private fun setPlaylists(server: VerifiedServer, playlists: Remote<List<Playlist>>) {
        _playlists.value += server.machineIdentifier to playlists
    }

    private fun playlistsOn(server: VerifiedServer): List<Playlist> =
        (_playlists.value[server.machineIdentifier] as? Remote.Loaded)?.value.orEmpty()

    /** Loads the playlists of [server], unless they are here or on their way. [again] reads those that are here once more. */
    fun loadPlaylists(server: VerifiedServer, again: Boolean = false): Job? {
        val known = _playlists.value[server.machineIdentifier]
        if (known is Remote.Loading || (known is Remote.Loaded && !again)) return null
        val shown = MutableStateFlow(known ?: Remote.Idle)
        return accountLoads.launch {
            val showing = viewModelScope.launch { shown.collect { if (it !is Remote.Idle) setPlaylists(server, it) } }
            shown.fill(graph.library) { it.playlists(server) }
            showing.cancel()
            setPlaylists(server, shown.value)
        }
    }

    /** Creates a playlist named [rawTitle] with [item] in it; returns whether the server made it. */
    suspend fun createPlaylist(server: VerifiedServer, rawTitle: String, item: MediaItem): Boolean {
        val title = PlaylistTitle.parse(rawTitle)
        if (title == null) {
            notify("Name the playlist first. Nothing was created.")
            return false
        }
        return when (val created = graph.library.createPlaylist(server, title, item)) {
            is PlexResult.Ok -> {
                setPlaylists(server, Remote.Loaded(playlistsOn(server).filterNot { it.ratingKey == created.value.ratingKey } + created.value))
                notify("Added ${item.title} to ${created.value.title}.")
                true
            }
            is PlexResult.Err -> {
                notify("The playlist was not created.", created.error)
                false
            }
        }
    }

    suspend fun addToPlaylist(server: VerifiedServer, playlist: Playlist, item: MediaItem): Boolean =
        when (val updated = graph.library.addToPlaylist(server, playlist, item)) {
            is PlexResult.Ok -> {
                setPlaylists(server, Remote.Loaded(playlistsOn(server).map { if (it.ratingKey == updated.value.ratingKey) updated.value else it }))
                notify("Added ${item.title} to ${playlist.title}.")
                true
            }
            is PlexResult.Err -> {
                notify("${item.title} was not added to ${playlist.title}.", updated.error)
                false
            }
        }

    /** Deletes [playlist]; it leaves the library at once and returns if the server refuses. */
    fun deletePlaylist(server: VerifiedServer, playlist: Playlist) {
        val (remaining, removal) = Removal.take(playlistsOn(server)) { it.ratingKey == playlist.ratingKey } ?: return
        setPlaylists(server, Remote.Loaded(remaining))
        viewModelScope.launch {
            val deleted = graph.library.deletePlaylist(server, playlist)
            if (deleted is PlexResult.Err) {
                setPlaylists(server, Remote.Loaded(removal.restore(playlistsOn(server)) { a, b -> a.ratingKey == b.ratingKey }))
                notify("${playlist.title} was not deleted.", deleted.error)
            }
        }
    }

    /** Changes to playlists reach the server in the order they were made, since each names the entry it goes behind. */
    private val playlistEdits = Mutex()

    /** Puts [item] of [playlist] behind the entry numbered [after], or first. It is there at once, and goes back if the server refuses. */
    fun movePlaylistItem(server: VerifiedServer, playlist: MediaItem, item: MediaItem, after: Long?) {
        val id = item.playlistItemID ?: return
        val listed = catalog.details(server, playlist).value.children.orEmpty()
        val before = listed.getOrNull(listed.indexOfFirst { it.playlistItemID == id } - 1)?.playlistItemID
        fun place(behind: Long?) = catalog.arrange(server, playlist) { list -> list.placed({ it.playlistItemID == id }, { behind != null && it.playlistItemID == behind }) }
        place(after)
        viewModelScope.launch {
            val moved = playlistEdits.withLock { graph.library.movePlaylistItem(server, playlist.ratingKey, id, after) }
            if (moved is PlexResult.Err) {
                place(before)
                notify("${item.title} was not moved.", moved.error)
            }
        }
    }

    /** Takes [item] out of [playlist]; it leaves the page at once and returns if the server refuses. */
    fun removePlaylistItem(server: VerifiedServer, playlist: MediaItem, item: MediaItem) {
        val id = item.playlistItemID ?: return
        val (_, removal) = Removal.take(catalog.details(server, playlist).value.children.orEmpty()) { it.playlistItemID == id } ?: return
        catalog.arrange(server, playlist) { list -> list.filterNot { it.playlistItemID == id } }
        viewModelScope.launch {
            val removed = playlistEdits.withLock { graph.library.removePlaylistItem(server, playlist.ratingKey, id) }
            if (removed is PlexResult.Err) {
                catalog.arrange(server, playlist) { list -> removal.restore(list) { a, b -> a.playlistItemID == b.playlistItemID } }
                notify("${item.title} was not removed from ${playlist.title}.", removed.error)
            } else {
                loadPlaylists(server, again = true)
            }
        }
    }

    // Libraries on every server

    /** Whether a server of the profile has Live TV, which is known from the last time before any answers. Once it was there it stays until the app starts again, so that the bar holds still. */
    val hasLiveTv: StateFlow<Boolean> = combine(_phase, liveTvProfiles) { _, profiles -> graph.credentials.profileUuid in profiles }
        .stateIn(viewModelScope, SharingStarted.Eagerly, graph.credentials.profileUuid in liveTvProfiles.value)

    private fun noteLiveTv() {
        val profile = home?.session?.user?.uuid ?: return
        val known = LiveTvServer.after(graph.preferences.liveTv, profile, _shelves.value)
        graph.preferences.liveTv = known
        liveTvProfiles.update { it + known.map(LiveTvServer::profile) }
    }

    /** Lists each server's libraries for the switcher. The current server's are already here; the others load beside Home. */
    private fun loadShelves() {
        val h = home ?: return
        val others = h.servers.filter { it.machineIdentifier != h.server.machineIdentifier }
        _shelves.value = listOf(shelfOf(h)) +
            others.map { other -> ServerShelf(other.machineIdentifier, other.name, _shelves.value.firstOrNull { it.id == other.machineIdentifier }?.libraries as? Remote.Loaded ?: Remote.Loading) } +
            unreachable.map { ServerShelf.failed(it.resource.clientIdentifier, it.resource.name, it.error) }
        noteLiveTv()
        others.forEach { server -> accountLoads.launch { loadShelf(server) } }
        unreachable.filter { it.late }.forEach { retryShelf(it.resource.clientIdentifier) }
    }

    /** Reads Home again, in place of what shows, and returns once it is here. */
    suspend fun refreshHome() {
        val h = home ?: return
        when (val loaded = homeLoader.load(h.session, h.server) { watchChanges }) {
            // That the server is gone is said already.
            is PlexResult.Err -> if (ServerLoss.of(loaded.error) == null) notify("Home could not be refreshed. It shows what was here before.", loaded.error)
            is PlexResult.Ok -> home?.takeIf { it.scope == h.scope }?.let {
                show(OpenedAccount(it.session, it.server, it.servers, unreachable, loaded.value))
                loaded.value.rest?.join()
            }
        }
    }

    /** The libraries of Home's own server, which came with it. Until it says that it has no Live TV, it has it if it had it last time. */
    private fun shelfOf(home: Home, hasLiveTv: Boolean = home.liveTv?.channels?.isNotEmpty() == true || LiveTvServer(home.session.user.uuid, home.server.machineIdentifier) in graph.preferences.liveTv): ServerShelf =
        ServerShelf(home.server.machineIdentifier, home.server.name, Remote.Loaded(LibrarySource.of(home.server, home.libraries.map { it.section }, hasLiveTv)))

    private fun setShelf(shelf: ServerShelf) {
        _shelves.value = _shelves.value.map { if (it.id == shelf.id) shelf else it }
        noteLiveTv()
    }

    private suspend fun loadShelf(server: VerifiedServer) {
        fun shelf(sections: List<Section>): ServerShelf {
            val hasLiveTv = sections.any { MediaKind.fromSectionType(it.type) == MediaKind.LiveTv }
            return ServerShelf(server.machineIdentifier, server.name, Remote.Loaded(LibrarySource.of(server, sections, hasLiveTv)))
        }
        graph.library.kept().sections(server).valueOrNull()?.let { setShelf(shelf(it)) }
        when (val sections = graph.library.sections(server)) {
            is PlexResult.Err -> if (_shelves.value.none { it.id == server.machineIdentifier && it.libraries is Remote.Loaded }) setShelf(ServerShelf.failed(server.machineIdentifier, server.name, sections.error))
            is PlexResult.Ok -> setShelf(shelf(sections.value))
        }
    }

    /** Tries a server that did not answer again; once it does, its libraries and search join the others. */
    fun retryShelf(id: String) {
        val h = home ?: return
        val shelf = _shelves.value.firstOrNull { it.id == id } ?: return
        setShelf(shelf.copy(libraries = Remote.Loading))
        accountLoads.launch {
            h.servers.firstOrNull { it.machineIdentifier == id }?.let { return@launch loadShelf(it) }
            val resource = unreachable.firstOrNull { it.resource.clientIdentifier == id }?.resource ?: return@launch
            when (val connected = graph.discovery.connect(resource, h.session.token)) {
                is PlexResult.Err -> {
                    unreachable = unreachable.map { if (it.resource.clientIdentifier == id) UnreachableServer(resource, connected.error) else it }
                    setShelf(ServerShelf.failed(id, shelf.name, connected.error))
                }
                is PlexResult.Ok -> if (home?.session?.user?.uuid == h.session.user.uuid) join(connected.value)
            }
        }
    }

    /** The library used last on this device; the Library tab reopens it. */
    var lastLibrary: LibraryRef?
        get() = graph.preferences.lastLibrary
        set(value) {
            graph.preferences.lastLibrary = value
        }

    // Deep links

    /** A room link parsed by [RoomDeepLink]: join now, or once signed in. */
    fun openRoomDeepLink(roomId: String) {
        pendingRoomId = roomId
        if (home != null) {
            joinPendingRoom()
        } else {
            if (_phase.value is Phase.SignIn) notify("Sign in with Plex to join the Watch Together room you opened.")
        }
    }

    /** Opens the title [link] names on its own server: now, or once signed in. */
    fun openTitleLink(link: TitleLink) {
        pendingLink = link
        // What the last link came to would read as if it were about this one.
        dismissNotice()
        if (home != null) openPendingLink() else if (_phase.value is Phase.SignIn) notify("Sign in with Plex to open the link.")
    }

    fun linkOpened() {
        _linkedTitle.value = null
    }

    private fun openPendingLink() {
        val link = pendingLink ?: return
        pendingLink = null
        accountLoads.launch {
            val server = serverOf(link) ?: return@launch
            if (link is TitleLink.Collection) {
                val collection = MediaCollection(link.ratingKey, "/library/collections/${link.ratingKey}/children", link.title)
                _linkedTitle.value = LinkedTitle(server, collection.asItem(), play = false)
                return@launch
            }
            when (val item = graph.library.metadata(server, link.ratingKey)) {
                is PlexResult.Ok -> _linkedTitle.value = LinkedTitle(server, item.value, play = link is TitleLink.Watch)
                is PlexResult.Err -> notify("The title from the link was not opened.", item.error)
            }
        }
    }

    /** The server [link] names, and never another: the same key is a different title there. */
    private suspend fun serverOf(link: TitleLink): VerifiedServer? {
        val h = home ?: return null
        val id = link.server ?: return h.server
        h.servers.firstOrNull { it.machineIdentifier == id }?.let { return it }
        // It may have been off when the app started, or be shared only since.
        val found = when (val asked = graph.discovery.survey(h.session.token)) {
            is PlexResult.Ok -> asked.value
            is PlexResult.Err -> {
                notify("The title from the link was not opened.", asked.error)
                return null
            }
        }
        found.verified.firstOrNull { it.machineIdentifier == id }?.let { server ->
            join(server)
            return server
        }
        val name = found.unreachable.firstOrNull { it.resource.clientIdentifier == id }?.resource?.name
        notify(
            if (name != null) {
                "The title from the link is on $name, which does not answer right now. Nothing was opened. Follow the link again once that server is on."
            } else {
                "The title from the link is on a Plex server this account cannot use. Nothing was opened. Ask whoever sent it to share that server with you."
            },
        )
        return null
    }

    /** Adds a server that answers only now to the others. */
    private fun join(server: VerifiedServer) {
        val current = home ?: return
        val id = server.machineIdentifier
        if (current.servers.any { it.machineIdentifier == id }) return
        unreachable = unreachable.filterNot { it.resource.clientIdentifier == id }
        _phase.value = Phase.Ready(current.copy(servers = current.servers + server))
        if (_shelves.value.none { it.id == id }) _shelves.value += ServerShelf(id, server.name, Remote.Loading)
        accountLoads.launch { loadShelf(server) }
    }

    // Plex Home profiles

    fun loadProfiles() {
        val session = session ?: return
        _profiles.value = Remote.Loading
        accountLoads.launch {
            _profiles.value = when (val users = graph.plexHome.users(session)) {
                is PlexResult.Ok -> Remote.Loaded(users.value)
                // Another request may have had an answer meanwhile.
                is PlexResult.Err -> _profiles.value as? Remote.Loaded ?: Remote.Failed(users.error)
            }
        }
    }

    /**
     * Switches the whole app to another Plex Home profile. Protected profiles need their PIN; a
     * refused PIN keeps the current profile signed in and shows the error next to the PIN field.
     */
    fun switchProfile(user: HomeUser, rawPin: String?) {
        val session = session ?: return
        val scope = home?.scope
        if (user.uuid == session.user.uuid) return
        val pin = rawPin?.let(HomePin::parse)
        if (user.pinProtected && pin == null) {
            _profilePinError.value = PlexError.ProfilePin(user.uuid, "Enter the 4-digit PIN for ${user.title}. You are still signed in as ${session.user.title}.")
            return
        }
        _profilePinError.value = null
        viewModelScope.launch {
            when (val switched = graph.plexHome.switch(session, user, pin)) {
                is PlexResult.Err -> when (val error = switched.error) {
                    is PlexError.ProfilePin -> _profilePinError.value = error
                    else -> notify("The profile was not switched. You are still ${session.user.title}.", error)
                }
                is PlexResult.Ok -> {
                    if (home?.scope != scope || graph.credentials.token != session.token) return@launch
                    closeRoom()
                    stopPlayback()
                    clearSearch()
                    resetAccountLists()
                    pauseDownloads()
                    graph.credentials.saveIdentity(switched.value.token, switched.value.user.uuid)
                    // The card of the profile that was left goes with it.
                    if (_phase.value is Phase.Reaching) _phase.value = Phase.Reaching(Reaching(), switched.value.user.uuid, switched.value.user)
                    connect(switched.value.token)
                }
            }
        }
    }

    fun clearProfilePinError() {
        _profilePinError.value = null
    }

    // Friends for Watch Together invites

    fun loadFriends() {
        val h = home ?: return
        if (_friends.value is Remote.Loading || _friends.value is Remote.Loaded) return
        _friends.value = Remote.Loading
        accountLoads.launch {
            _friends.value = when (val found = graph.friends.friends(h.session)) {
                is PlexResult.Ok -> Remote.Loaded(found.value.sortedBy { it.displayName.lowercase() })
                is PlexResult.Err -> Remote.Failed(found.error)
            }
        }
    }

    fun retryFriends() {
        _friends.value = Remote.Idle
        loadFriends()
    }

    // Offline downloads

    /** Downloads a movie, episode or track into app storage: the original file, or a converted copy when this device cannot play it. */
    fun download(server: VerifiedServer, item: MediaItem) {
        val scope = scopeOn(server) ?: return
        viewModelScope.launch {
            val full = if (item.firstPart == null) graph.library.metadata(server, item.ratingKey).valueOrNull() ?: item else item
            if (scopeOn(server) != scope) return@launch
            if (!graph.preferences.hasAskedForNotices) _noticeRequests.trySend(Unit)
            graph.downloads.start(scope.key(full.ratingKey), server.name, full)
            graph.downloadHost.begin()
        }
    }

    /** Downloads everything in [item], a show, a season or an album, that is not here or on its way. They run one after another. */
    fun downloadAll(server: VerifiedServer, item: MediaItem) {
        val scope = scopeOn(server) ?: return
        viewModelScope.launch {
            val parts = when (val listed = if (item.type == "show") graph.library.leaves(server, item.ratingKey) else graph.library.children(server, item.ratingKey)) {
                is PlexResult.Err -> return@launch notify("${item.title} was not downloaded.", listed.error)
                is PlexResult.Ok -> listed.value.filter { graph.downloads.states.value[scope.key(it.ratingKey)] !is DownloadState.Done }
            }
            if (scopeOn(server) != scope) return@launch
            if (parts.isEmpty()) return@launch notify("${item.title} has nothing more to download.")
            graph.downloads.shortOfRoom(scope, parts)?.let { (needed, free) ->
                return@launch notify("${item.title} needs ${MediaReport.fileSize(needed)}, and this device has room for ${MediaReport.fileSize(free)}. Nothing of it was downloaded. Free up some space, or download less of it.")
            }
            if (!graph.preferences.hasAskedForNotices) _noticeRequests.trySend(Unit)
            startEach(parts) { part ->
                val full = if (part.firstPart == null) graph.library.metadata(server, part.ratingKey).valueOrNull() ?: part else part
                if (scopeOn(server) == scope) graph.downloads.start(scope.key(full.ratingKey), server.name, full)
            }
        }
    }

    /** Goes on with what stopped of [item], and asks for nothing that was not asked for before. */
    fun resumeDownloads(server: VerifiedServer, item: MediaItem) {
        val scope = scopeOn(server) ?: return
        viewModelScope.launch { startEach(openWithin(scope, item).filter { it.failure != null }, ::retry) }
    }

    /** The system is asked for time with the first and the last of [all]: an app that asks hundreds of times in a row gets less of it. */
    private suspend fun <T> startEach(all: List<T>, start: suspend (T) -> Unit) = all.forEachIndexed { index, one ->
        start(one)
        if (index == 0 || index == all.lastIndex) graph.downloadHost.begin()
    }

    private fun openWithin(scope: OfflineScope, item: MediaItem): List<DownloadTicket> =
        openDownloads.value.filter { it.key.scope == scope && it.record.item.isWithin(item.ratingKey) }

    private fun doneWithin(scope: OfflineScope, item: MediaItem): List<MediaItem> =
        DownloadManager.scoped(graph.downloads.states.value, scope).values.filterIsInstance<DownloadState.Done>().map { it.item }.filter { it.isWithin(item.ratingKey) }

    /** How much of [item], a show, a season or an album, is on this device or on its way. */
    fun partsKept(server: VerifiedServer, item: MediaItem): PartsKept {
        val scope = scopeOn(server) ?: return PartsKept()
        val open = openWithin(scope, item)
        return PartsKept(doneWithin(scope, item).size, open.size, open.count { it.failure != null })
    }

    /** Ends what is on its way of [item], and keeps what is here. */
    fun cancelDownloads(server: VerifiedServer, item: MediaItem) {
        val scope = scopeOn(server) ?: return
        // From the last to the first, so that no other one starts meanwhile.
        viewModelScope.launch { openWithin(scope, item).asReversed().forEach { graph.downloads.delete(it.key) } }
    }

    /** Removes what is here of [item]. */
    fun deleteDownloads(server: VerifiedServer, item: MediaItem) {
        val scope = scopeOn(server) ?: return
        viewModelScope.launch { doneWithin(scope, item).forEach { graph.downloads.delete(scope.key(it.ratingKey)) } }
    }

    private val _noticeRequests = EventQueue<Unit>(EventQueue.CONFLATED)

    /** Asks the viewer whether the app may show how downloads are doing. They run either way. */
    val noticeRequests: Flow<Unit> = _noticeRequests.receiveAsFlow()

    fun askedForNotices() {
        graph.preferences.hasAskedForNotices = true
    }

    private val _downloadsAsked = MutableStateFlow(false)

    /** Whether a notice asked for the Downloads page, until it is open. */
    val downloadsAsked: StateFlow<Boolean> = _downloadsAsked.asStateFlow()

    fun askForDownloads() {
        _downloadsAsked.value = true
    }

    fun downloadsOpened() {
        _downloadsAsked.value = false
    }

    /** What is not finished of this profile's downloads, in the order it runs. */
    val openDownloads: StateFlow<List<DownloadTicket>> = graph.downloads.tickets

    /** Goes on with a download that stopped, on whichever server it is from. */
    fun retryDownload(ticket: DownloadTicket) {
        viewModelScope.launch { startEach(listOf(ticket), ::retry) }
    }

    private suspend fun retry(ticket: DownloadTicket) {
        val old = ticket.record.item
        val server = home?.servers?.firstOrNull { it.machineIdentifier == ticket.key.serverMachineId }
        // A file that was replaced meanwhile can have another address.
        val item = server?.let { graph.library.metadata(it, old.ratingKey).valueOrNull() } ?: old
        graph.downloads.start(ticket.key, ticket.record.serverName, item)
    }

    fun cancelDownload(key: DownloadKey) {
        viewModelScope.launch { graph.downloads.delete(key) }
    }

    /** Downloads belong to one profile: they stop with it, and go on once it is back. */
    private fun pauseDownloads() {
        graph.downloads.stop()
        graph.downloadHost.end()
    }

    private suspend fun resumeDownloads(profileUuid: String) {
        graph.downloads.restore().join()
        if (graph.downloads.hasWork(profileUuid)) graph.downloadHost.begin()
    }

    /** Where this profile's copies and resume points for [server] are kept. */
    fun scopeOn(server: VerifiedServer): OfflineScope? = home?.let { OfflineScope(it.session.user.uuid, server.machineIdentifier) }

    fun deleteDownload(server: VerifiedServer, item: MediaItem) {
        val key = scopeOn(server)?.key(item.ratingKey) ?: return
        viewModelScope.launch { graph.downloads.delete(key) }
    }

    /** Switches every screen to another verified server; playback and rooms on the old one end first. */
    fun switchServer(server: VerifiedServer) {
        val h = home ?: return
        if (server.machineIdentifier == h.server.machineIdentifier) return
        closeRoom()
        stopPlayback()
        clearSearch()
        graph.credentials.preferredServer = server.machineIdentifier
        stopReaching()
        connectJob = viewModelScope.launch { loadServer(h.session, h.servers, server) }
    }

    /**
     * Pins or unpins [library] in Plex's synced sidebar. It moves in the switcher at
     * once; if Plex refuses the save, it moves back and the reason is shown. Saves run one at a
     * time on top of the latest stored settings, so pins made in other Plex apps are kept.
     */
    fun togglePinnedLibrary(library: LibrarySource.OnServer) {
        val h = home ?: return
        val change = _pinnedLibraries.value.toggle(library.pin ?: return) ?: return
        _pinnedLibraries.value = _pinnedLibraries.value.request(change)
        viewModelScope.launch {
            val saved = pinWrites.withLock { graph.sidebarPins.setPinned(h.session, change.source, change.pinned) }
            // A profile switch or sign-out since the tap owns the pins now.
            if (home?.session?.user?.uuid != h.session.user.uuid) return@launch
            _pinnedLibraries.value = when (saved) {
                is PlexResult.Ok -> _pinnedLibraries.value.confirm(change, saved.value)
                is PlexResult.Err -> {
                    val verb = if (change.pinned) "pinned" else "unpinned"
                    notify("${library.title} was not $verb. Your pins are unchanged.", saved.error)
                    _pinnedLibraries.value.fail(change)
                }
            }
        }
    }

    private fun refreshContinueWatching() {
        _progressVersion.value += 1
        val source = home ?: return
        // Only the newest answer may land: an older one would bring back an item just marked or removed.
        resumeJob?.cancel()
        resumeJob = viewModelScope.launch {
            val loaded = graph.library.continueWatching(source.server)
            val current = home ?: return@launch
            if (current.scope != source.scope) return@launch
            when (loaded) {
                is PlexResult.Ok -> _phase.value = Phase.Ready(current.withContinueWatching(loaded.value))
                is PlexResult.Err -> if (ServerLoss.of(loaded.error) == null) notify("Continue Watching may be out of date.", loaded.error)
            }
        }
    }

    /** What loaded of Live TV; a guide that did not says why. */
    private fun shown(loaded: LiveTvLoad): LiveTv? {
        loaded.guideError?.let { notify("The TV guide could not be loaded.", it) }
        return loaded.liveTv
    }

    private val home: Home? get() = (_phase.value as? Phase.Ready)?.home

    /** Who is signed in, whether or not their server has answered. */
    private val session: Session?
        get() = home?.session ?: graph.credentials.token?.let { token -> (_phase.value as? Phase.Reaching)?.profile?.let { Session(it, token) } }

    /** The guide of [server]: the current server's is already loaded. [again] reads it anew. */
    suspend fun liveTv(server: VerifiedServer, again: Boolean = false): LiveTv? {
        fun known() = home?.takeIf { it.server.machineIdentifier == server.machineIdentifier }
        val before = guides[server.machineIdentifier] ?: known()?.liveTv
        val now = System.currentTimeMillis()
        if (!again && before?.isCurrent(now) == true) return before.also { if (known()?.liveTv !== it) setLiveTv(server, it) }
        val loaded = homeLoader.liveTv(server)
        // A guide that cannot be read again is still right about what it lists.
        if ((loaded.guideError != null || !loaded.isAnswered) && before != null && now < before.windowEndMs) return before
        // Only a server that says so has no Live TV. One that was late or failed once keeps its place.
        if (loaded.isAnswered && loaded.liveTv?.channels.isNullOrEmpty()) known()?.let { setShelf(shelfOf(it, hasLiveTv = false)) }
        val fresh = shown(loaded) ?: return null
        val guide = if (before == null) fresh else fresh.copy(guide = EpgGrid.refreshed(before.guide, fresh.guide, fresh.windowStartMs, now))
        guides[server.machineIdentifier] = guide
        setLiveTv(server, guide)
        return guide
    }

    /** Puts [tv] where Home and the list of libraries find it, if [server] is Home's. */
    private fun setLiveTv(server: VerifiedServer, tv: LiveTv) {
        val current = home?.takeIf { it.server.machineIdentifier == server.machineIdentifier } ?: return
        val now = current.copy(liveTv = tv)
        _phase.value = Phase.Ready(now)
        setShelf(shelfOf(now))
    }

    /** Loads everything [item]'s page shows. */
    suspend fun loadDetails(server: VerifiedServer, item: MediaItem) = catalog.load(server, item)

    /**
     * Marks an item watched or unwatched on its server; returns whether the server accepted it.
     * Every open screen updates at once, then Continue Watching reloads for what comes next.
     */
    suspend fun setWatched(server: VerifiedServer, item: MediaItem, watched: Boolean): Boolean {
        val scope = scopeOn(server) ?: return false
        val result = if (watched) graph.library.scrobble(server, item.ratingKey) else graph.library.unscrobble(server, item.ratingKey)
        return when (result) {
            is PlexResult.Ok -> {
                watchChanges++
                home?.takeIf { it.scope == scope }?.let { current -> _phase.value = Phase.Ready(current.withWatched(item, watched)) }
                catalog.change(server) { it.after(item, watched) }
                resetLocalProgress(scope, item)
                refreshContinueWatching()
                true
            }
            is PlexResult.Err -> {
                notify("${item.title} was not marked ${if (watched) "watched" else "unwatched"}.", result.error)
                false
            }
        }
    }

    /** Drops local resume points under [item], so neither a replay nor a later sync restores them. */
    private suspend fun resetLocalProgress(scope: OfflineScope, item: MediaItem) {
        val copies = DownloadManager.scoped(graph.downloads.states.value, scope).values
            .filterIsInstance<DownloadState.Done>().map { it.item }.filter { it.isWithin(item.ratingKey) }.map { it.ratingKey }.toSet()
        saveProgress { queue -> (copies + item.ratingKey).fold(queue) { q, key -> q.reset(scope.key(key), downloaded = key in copies) } }
    }

    /** Fire-and-forget wrapper around [setWatched] for poster and shelf context menus. */
    fun markWatched(server: VerifiedServer, item: MediaItem, watched: Boolean) {
        viewModelScope.launch { setWatched(server, item, watched) }
    }

    /**
     * Drops [item] from Continue Watching on the server. The shelf updates at once; if the server
     * refuses, the item returns to its place and the reason is shown.
     */
    fun removeFromContinueWatching(server: VerifiedServer, item: MediaItem) {
        val h = home ?: return
        val onHome = server.machineIdentifier == h.server.machineIdentifier
        val taken = if (onHome) Removal.take(h.continueWatching) { it.ratingKey == item.ratingKey } else null
        taken?.let { (remaining, _) -> _phase.value = Phase.Ready(h.copy(continueWatching = remaining)) }
        viewModelScope.launch {
            val removed = graph.library.removeFromContinueWatching(server, item.ratingKey)
            if (removed is PlexResult.Ok) watchChanges++
            val current = home ?: return@launch
            if (current.scope != h.scope) return@launch
            when (removed) {
                is PlexResult.Ok -> {
                    catalog.change(server) { if (it.ratingKey == item.ratingKey) it.copy(viewOffset = null) else it }
                    refreshContinueWatching()
                }
                is PlexResult.Err -> {
                    taken?.let { (_, removal) ->
                        _phase.value = Phase.Ready(current.copy(continueWatching = removal.restore(current.continueWatching) { a, b -> a.ratingKey == b.ratingKey }))
                    }
                    notify("${item.title} was not removed from Continue Watching. Its place is kept.", removed.error)
                }
            }
        }
    }

    // Search

    /** Debounced search across every connected server. */
    fun search(query: String) {
        searchJob?.cancel()
        val trimmed = query.trim()
        if (trimmed.isEmpty()) {
            _search.value = SearchState.Idle
            return
        }
        _search.value = SearchState.Searching(trimmed)
        // Without a server yet it waits for one.
        val h = home ?: return
        searchJob = viewModelScope.launch {
            delay(SEARCH_DEBOUNCE_MS)
            // The current server's matches come first, then the others in account order.
            val servers = listOf(h.server) + h.servers.filter { it.machineIdentifier != h.server.machineIdentifier }
            _search.value = when (val found = SearchResults.search(graph.library, servers, trimmed)) {
                is PlexResult.Ok -> SearchState.Results(trimmed, found.value)
                is PlexResult.Err -> SearchState.Failed(trimmed, found.error)
            }
        }
    }

    /** What this profile searched for last on this device, newest first. */
    val recentSearches: StateFlow<List<String>> = combine(_phase, graph.preferences.searches) { _, all -> graph.credentials.profileUuid?.let(all::get).orEmpty() }
        .stateIn(viewModelScope, SharingStarted.Eagerly, emptyList())

    /** Keeps [words], which led somewhere, among the recent searches. */
    fun rememberSearch(words: String) = setSearches { AppPreferences.remembering(words, it) }

    fun forgetSearch(words: String) = setSearches { it - words }

    fun forgetSearches() = setSearches { emptyList() }

    private fun setSearches(change: (List<String>) -> List<String>) {
        val profile = graph.credentials.profileUuid ?: return
        graph.preferences.setSearches(profile, change(graph.preferences.searches.value[profile].orEmpty()))
    }

    fun clearSearch() {
        searchJob?.cancel()
        _search.value = SearchState.Idle
    }

    /** Plays [item] from [server]; photos open in the lightbox among their [siblings] instead. */
    fun open(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item), autoPlay: Boolean = true, startMs: Long? = null) {
        if (item.type != "photo") {
            videoQueue.value = emptyList()
            startAtDefaultQuality(server)
        }
        start(server, item, siblings, autoPlay, startMs)
    }

    /** A quality picked in the player lasts through what follows by itself, and ends with what the viewer opens next. */
    private fun startAtDefaultQuality(server: VerifiedServer) {
        _quality.value = playbackDefaults.value.quality(server)
    }

    /** [open], keeping what is queued. */
    private fun start(server: VerifiedServer, item: MediaItem, siblings: List<MediaItem> = listOf(item), autoPlay: Boolean = true, startMs: Long? = null) {
        if (item.type == "photo") {
            val photos = siblings.filter { it.type == "photo" && it.isPlayable }
            _lightbox.value = Lightbox(server, photos, maxOf(0, photos.indexOfFirst { it.ratingKey == item.ratingKey }))
            return
        }
        val scope = scopeOn(server) ?: return playbackRequests.cancel()
        playbackRequests.open(Opening.Title(item.ratingKey)) { play(item, siblings, autoPlay, startMs ?: placeOf(scope, item), server = server) }
    }

    /** Where [item] goes on from: what this device still has to tell the server comes before what the server said. */
    private fun placeOf(scope: OfflineScope, item: MediaItem): Long {
        val key = scope.key(item.ratingKey)
        val resume = offlineProgress.value.of(key)?.takeUnless { it.isOutdatedBy(item) }?.startMs
            ?: offlineProgress.value.resume(key)?.startMs?.takeIf { graph.downloads.local(key)?.item == item }
        return item.placeOf(resume ?: item.viewOffset)
    }

    /** Only a verified, persisted identity may play its own copies after a cold-start failure. */
    fun openOffline(key: DownloadKey) {
        if ((_phase.value as? Phase.Reaching)?.offlineProfile != key.profileUuid) return
        val local = graph.downloads.local(key) ?: return
        val resume = local.item.placeOf(offlineProgress.value.resume(key)?.startMs ?: local.item.viewOffset)
        val entry = localEntry(local)
        startPlayback(key.scope, null, listOf(entry), 0, resume, true)
        if (entry.nowPlaying.track == MediaTrack.Video) switcher.track(VideoPlayback(null, withPreferredTracks(key.scope, local.item), entry, _quality.value))
        _playing.value = PlayingDetails(local.item, next = null)
    }

    /**
     * Loads full metadata for videos first (streams for sidecar subtitles and track names, markers
     * for Skip Intro), then plans and plays. Downloaded items play from their local file, and
     * [resolved] skips the metadata round trip when the caller already has it.
     */
    private suspend fun play(
        item: MediaItem,
        siblings: List<MediaItem>,
        autoPlay: Boolean,
        startMs: Long,
        resolved: MediaItem? = null,
        server: VerifiedServer? = null,
        live: LiveChannel? = null,
    ) {
        detailsJob?.cancel()
        val signedIn = home ?: return
        // A Watch Together room may play from another discovered server than the selected one.
        val wanted = server ?: signedIn.server
        val local = graph.downloads.local(OfflineScope(signedIn.session.user.uuid, wanted.machineIdentifier).key(item.ratingKey))
        val h = signedIn.copy(server = if (local != null) wanted else reached(wanted))
        val full = resolved ?: local?.item?.let { withPreferredTracks(h.scope, it) } ?: if (item.type == "movie" || item.type == "episode") {
            when (val loaded = graph.library.metadata(h.server, item.ratingKey)) {
                is PlexResult.Ok -> loaded.value
                is PlexResult.Err -> {
                    // Without its server it does not play at all, and the player says so.
                    if (ServerLoss.of(loaded.error) == null) notify("${item.title} plays without Skip Intro and a choice of subtitles.", loaded.error)
                    graph.library.kept().metadata(h.server, item.ratingKey).valueOrNull() ?: item
                }
            }
        } else {
            item
        }
        val playing = if (local != null || resolved != null || live != null) Starting(full) else withPreferredTracks(h, full)
        val queue = if (item.type == "track") siblings.filter { it.type == "track" } else listOf(playing.item)
        val entries = playing.entry?.let(::listOf) ?: queue.mapNotNull { entry(h, it, live?.session?.id) }
        val start = entries.indexOfFirst { it.nowPlaying.ratingKey == item.ratingKey }
        if (start < 0 || home?.scope != signedIn.scope) {
            live?.let(::release)
            return
        }
        startPlayback(h.scope, h.server, entries, start, startMs, autoPlay, live)
        val video = entries[start].takeIf { it.nowPlaying.track == MediaTrack.Video && !it.nowPlaying.live }
        if (video != null) switcher.track(VideoPlayback(h.server, playing.item, video, _quality.value), playing.onServer)
        _playing.value = PlayingDetails(playing.item, next = null)
        if (full.type == "episode" && graph.network.online.value) {
            detailsJob = viewModelScope.launch {
                val next = nextEpisode(h, full)
                val current = _playing.value ?: return@launch
                if (current.item.ratingKey == full.ratingKey) _playing.value = current.copy(next = next)
            }
        }
    }

    /** [server] with its address, which one that is only remembered does not have until it is reached. */
    private suspend fun reached(server: VerifiedServer): VerifiedServer {
        val id = server.machineIdentifier
        return graph.servers.known.first { it.of(server).accessToken.isNotEmpty() || id !in it.servers }.of(server)
    }

    /** A video about to play: [entry] is how, once that is planned, and [onServer] what Plex has selected for it. */
    private class Starting(val item: MediaItem, val entry: QueueEntry? = null, val onServer: StreamSelection = StreamSelection.of(item.firstPart))

    /**
     * [item] with the tracks from this device's settings. Like a pick in the player, they are saved on
     * the server only when it makes the stream and reads them there: for a video that plays as it is,
     * what Plex and other apps have selected stays.
     */
    private suspend fun withPreferredTracks(h: Home, item: MediaItem): Starting {
        val part = item.firstPart?.id ?: return Starting(item)
        val wanted = preferredTracks(h.server.machineIdentifier, item) ?: return Starting(item)
        val chosen = item.withSelection(wanted)
        val entry = plan(h, chosen) ?: return Starting(item)
        when (Transport.of(entry.intent)) {
            Transport.Direct -> return Starting(chosen, entry, StreamSelection.of(item.firstPart))
            // Its tracks cannot be changed, so it plays the ones Plex has selected.
            Transport.Fixed -> return Starting(item)
            is Transport.Transcode -> Unit
        }
        return when (val saved = graph.library.selectStreams(h.server, part, wanted)) {
            is PlexResult.Ok -> Starting(chosen, entry)
            is PlexResult.Err -> {
                if (ServerLoss.of(saved.error) == null) notify("${item.title} plays with the audio and subtitles Plex chose, not the ones in your settings.", saved.error)
                Starting(item)
            }
        }
    }

    /** Null when [item] starts with the tracks it has already. */
    private fun preferredTracks(machineIdentifier: String, item: MediaItem): StreamSelection? {
        val part = item.firstPart ?: return null
        val id = part.id ?: return null
        if (graph.preferences.hasChosenTracks(machineIdentifier, id)) return null
        return playbackDefaults.value.tracks(part, Language.of(Locale.getDefault().language)).takeIf { it != StreamSelection.of(part) }
    }

    /** A copy on this device holds every track, so nothing has to be asked of the server. */
    private fun withPreferredTracks(scope: OfflineScope, copy: MediaItem): MediaItem =
        preferredTracks(scope.serverMachineId, copy)?.let(copy::withSelection) ?: copy

    private fun startPlayback(scope: OfflineScope, server: VerifiedServer?, entries: List<QueueEntry>, start: Int, startMs: Long, autoPlay: Boolean, live: LiveChannel? = null) {
        flushProgress()
        show(live)
        // It was for what played before.
        if (_friendPicker.value?.goesOn == true) _friendPicker.value = null
        autoPlaySettled = null
        playbackScope = scope
        playbackServer = server
        switcher.track(null)
        follower?.end()
        graph.transcodes.replace(server, entries, start)
        // What follows a video that was left would play with nobody watching.
        val isUnseen = away && entries.getOrNull(start)?.nowPlaying?.track == MediaTrack.Video
        engine.load(entries, start, startMs, autoPlay && !isUnseen)
    }

    // Auto Play

    fun setAutoPlay(enabled: Boolean) = graph.preferences.setAutoPlay(enabled)

    fun setPlaybackDefaults(defaults: PlaybackDefaults) = graph.preferences.setPlayback(defaults)

    /** Keeps the credits rolling: Up Next stays out of the way for this video. */
    fun cancelAutoPlay() {
        autoPlaySettled = _playing.value?.item?.ratingKey
        _autoPlay.value = AutoPlay.Idle
    }

    /** Plays [next], and takes the room along when its episode is what plays. */
    fun playNext(next: MediaItem) = playNext(next, GoOn.Asked)

    private fun playNext(next: MediaItem, why: GoOn) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) return goOn(room, next, why)
        val server = playbackServer ?: return
        autoPlaySettled = _playing.value?.item?.ratingKey
        _autoPlay.value = AutoPlay.Idle
        if (videoQueue.value.firstOrNull()?.ratingKey == next.ratingKey) videoQueue.update { it.drop(1) }
        start(server, next)
    }

    /**
     * Auto Play decides about the show's next episode, not about what the viewer queued. In a room it
     * takes along whoever has the player open.
     */
    private fun stepAutoPlay(status: PlaybackStatus, playing: PlayingDetails?, enabled: Boolean) {
        val active = status as? PlaybackStatus.Active
        val room = _together.value as? TogetherState.InRoom
        val current = playing?.takeIf { it.item.ratingKey == active?.nowPlaying?.ratingKey }
        val allowed = (enabled || videoQueue.value.isNotEmpty()) && current != null && current.item.ratingKey != autoPlaySettled && active?.error == null && (room == null || !isPlayingRoomMedia(room) || playerShown.value)
        val step = AutoPlay.at(current?.next, active?.positionMs ?: 0, active?.durationMs, allowed)
        if (step is AutoPlay.PlayNow) playNext(step.next, GoOn.Due) else _autoPlay.value = step
    }

    // Queue

    /** What plays after the current song or video, as the queue lists it. */
    val upNext: StateFlow<List<NowPlaying>> = combine(engine.upNext, videoQueue) { songs, videos ->
        songs.ifEmpty { videos.map { nowPlaying(serverPlaying(), it, MediaTrack.Video, live = false) } }
    }.stateIn(viewModelScope, SharingStarted.Eagerly, emptyList())

    /** Whether [item] can join what is playing: the same kind, from the same server, and not in a room. */
    fun canQueue(server: VerifiedServer, item: MediaItem): Boolean {
        val active = engine.status.value as? PlaybackStatus.Active ?: return false
        val room = _together.value as? TogetherState.InRoom
        return !active.nowPlaying.live && playbackServer?.machineIdentifier == server.machineIdentifier &&
            QueueKind.of(active.nowPlaying.track).accepts(item.type) && (room == null || !isPlayingRoomMedia(room))
    }

    /** Queues [item]: an album's songs, or the episode Play would start for a show or season. */
    fun queue(server: VerifiedServer, item: MediaItem, next: Boolean) {
        val h = home?.copy(server = server) ?: return
        if (!canQueue(server, item)) return
        viewModelScope.launch {
            val items = queueable(server, item)
            // What was playing may have ended while the items loaded.
            if (!canQueue(server, item)) return@launch
            if (items.isEmpty()) return@launch notify("${item.title} has nothing to play yet, so the queue is unchanged.")
            when (QueueKind.of(items.first().let { if (it.type == "track") MediaTrack.Audio else MediaTrack.Video })) {
                QueueKind.Video -> videoQueue.update { if (next) items + it else it + items }
                // Each goes right after the current song, so the last goes in first.
                QueueKind.Music -> items.mapNotNull { entry(h, it) }.let { if (next) it.reversed() else it }.forEach {
                    graph.transcodes.add(it)
                    engine.enqueue(it, next)
                }
            }
            notify(if (next) "${item.title} plays next." else "${item.title} was added to the queue.")
        }
    }

    private suspend fun queueable(server: VerifiedServer, item: MediaItem): List<MediaItem> = when (item.type) {
        "album" -> when (val songs = graph.library.children(server, item.ratingKey)) {
            is PlexResult.Ok -> songs.value.filter { it.isPlayable }
            is PlexResult.Err -> emptyList()
        }
        "show", "season" -> {
            catalog.load(server, item)
            listOfNotNull((catalog.details(server, item).value.target as? PlayState.Ready)?.item)
        }
        else -> listOf(if (item.isPlayable) item else graph.library.metadata(server, item.ratingKey).valueOrNull() ?: item)
    }

    /** Plays what is [offset] places into [upNext], passing over what is before it. */
    fun playQueued(offset: Int) {
        val video = videoQueue.value.getOrNull(offset) ?: return engine.skipTo(offset)
        val server = playbackServer ?: return
        videoQueue.update { it.drop(offset + 1) }
        start(server, video)
    }

    fun removeQueued(offset: Int) {
        if (videoQueue.value.isEmpty()) engine.removeNext(offset) else videoQueue.update { it.filterIndexed { index, _ -> index != offset } }
    }

    private fun serverPlaying(): Home? = playbackServer?.let { home?.copy(server = it) }

    /** The next episode in the season, or the first episode of the next season. */
    private suspend fun nextEpisode(h: Home, episode: MediaItem): MediaItem? {
        fun List<MediaItem>.after(index: Int): MediaItem? = filter { (it.index ?: -1) > index }.minByOrNull { it.index ?: Int.MAX_VALUE }
        val season = episode.parentRatingKey ?: return null
        val index = episode.index ?: return null
        // A server that is gone may be back by the time this one ends.
        suspend fun children(key: String) = (graph.library.children(h.server, key).valueOrNull() ?: graph.library.kept().children(h.server, key).valueOrNull()).orEmpty()
        children(season).after(index)?.let { return it }
        val show = episode.grandparentRatingKey ?: return null
        val seasonIndex = episode.parentIndex ?: return null
        val nextSeason = children(show).after(seasonIndex) ?: return null
        return children(nextSeason.ratingKey).minByOrNull { it.index ?: Int.MAX_VALUE }
    }

    // Watch progress

    private fun progressSample(): ProgressSample? {
        val active = engine.status.value as? PlaybackStatus.Active ?: return null
        if (active.nowPlaying.live) return null
        val state = if (active.paused || active.error != null) TimelineState.Paused else TimelineState.Playing
        val now = SystemClock.elapsedRealtime()
        return ProgressSample(active.nowPlaying.ratingKey, state, active.positionAt(now), active.durationMs, now, active.nowPlaying.track, if (active.held) 0f else active.rate)
    }

    private fun stepProgress(sample: ProgressSample?) {
        val scope = playbackScope ?: return
        val step = progress.step(sample)
        progress = step.tracker
        if (step.reports.isEmpty()) return
        // With the sign-in of whoever watched, which is gone from [Servers] once they leave.
        val server = playbackServer?.let(graph.servers::current)
        // Reports outlive the activity. Preserve order across seeks, stops and profile changes.
        graph.appScope.launch(Dispatchers.Main.immediate) {
            reporting.withLock {
                for (report in step.reports) send(scope.key(report.ratingKey), server, report)
            }
        }
    }

    /** Makes [live] the channel playing, and hands back the tuner of the one before it. */
    private fun show(live: LiveChannel?) {
        val before = _liveChannel.value
        _liveChannel.value = live
        // Tuning the same channel again returns the same session, which must stay.
        if (before != null && before.session?.key != live?.session?.key) release(before)
    }

    /** Hands the tuner of [live] back. The report outlives the screen that asked for it. */
    private fun release(live: LiveChannel) {
        val session = live.session ?: return
        graph.appScope.launch { graph.library.timeline(live.server, session, TimelineState.Stopped, 0, 1) }
    }

    /** Keeps Plex told that a channel is being watched, paused or not. */
    private suspend fun reportLive() {
        while (true) {
            val live = _liveChannel.value
            val active = engine.status.value as? PlaybackStatus.Active
            if (live?.session != null && active != null) {
                val moment = active.broadcastAt(System.currentTimeMillis(), SystemClock.elapsedRealtime())
                val program = guides[live.server.machineIdentifier]?.guide?.let { EpgGrid.airing(it, live.channel.id, moment) }?.takeIf { it.isTimed }
                val state = if (active.paused || active.error != null) TimelineState.Paused else TimelineState.Playing
                graph.library.timeline(live.server, live.session, state, program?.let { moment - it.startsAtMs } ?: 0, program?.let { it.endsAtMs - it.startsAtMs } ?: 1)
            }
            delay(LIVE_REPORT_MS)
        }
    }

    private fun flushProgress() {
        if (playbackScope == null) return
        stepProgress(progressSample())
        stepProgress(null)
        playbackScope = null
        playbackServer = null
    }

    private suspend fun send(key: DownloadKey, server: VerifiedServer?, report: ProgressReport) {
        val downloaded = graph.downloads.local(key) != null
        val offline = server == null || !graph.network.online.value
        val owed = viewings.owes(key, report)
        val now = System.currentTimeMillis()
        // The app can be closed right after the film, before a server that is gone has been given up on.
        val first = downloaded || offline || report.state == TimelineState.Stopped
        if (first) saveProgress { it.record(key, report, downloaded, owed, now) }
        if (server == null) return
        if (report.finishes) showWatched(key, server)
        if (offline) return
        when (viewings.send(server, key, report)) {
            // The report stays queued and [monitorProgressSync] retries it, so there is nothing for the viewer to do.
            is PlexResult.Err -> {
                if (!first) saveProgress { it.record(key, report, owed = owed, nowMs = now) }
                if (report.state == TimelineState.Stopped && !report.watched) showPlace(key, server, report.timeMs)
            }
            is PlexResult.Ok -> {
                saveProgress { it.acknowledge(key, report) }
                val settled = report.finishes || report.state == TimelineState.Stopped
                if (settled) watchChanges++
                if (settled && home?.scope == key.scope) refreshContinueWatching()
            }
        }
    }

    /** Shows what is playing as watched on every open screen; the server's own answer follows. */
    private fun showWatched(key: DownloadKey, server: VerifiedServer) {
        val item = _playing.value?.item?.takeIf { it.ratingKey == key.ratingKey } ?: return
        home?.takeIf { it.scope == key.scope }?.let { _phase.value = Phase.Ready(it.withWatched(item, watched = true)) }
        catalog.change(server) { it.after(item, watched = true) }
    }

    /** Shows where a film was left that its server has not heard of yet. */
    private fun showPlace(key: DownloadKey, server: VerifiedServer, placeMs: Long) {
        val left = { item: MediaItem -> if (item.ratingKey == key.ratingKey) item.copy(viewOffset = placeMs) else item }
        home?.takeIf { it.scope == key.scope }?.let { _phase.value = Phase.Ready(it.withContinueWatching(it.continueWatching.map(left))) }
        catalog.change(server, left)
    }

    /** What the player has loaded, whose reports go on. */
    private fun nowPlayingKey(): DownloadKey? =
        (engine.status.value as? PlaybackStatus.Active)?.let { playbackScope?.key(it.nowPlaying.ratingKey) }

    private suspend fun saveProgress(transform: (ProgressQueue) -> ProgressQueue) {
        val saved = graph.progress.update(transform)
        if (saved is PlexResult.Err) notify("Your place was not saved on this device.", saved.error)
    }

    /** Reconnect in the background so a local player never needs to exit to sync. */
    private suspend fun monitorProgressSync() {
        combine(phase, graph.network.online) { current, online ->
            if (!online) null else when (current) {
                is Phase.Ready -> current.home.session.user.uuid
                is Phase.Reaching -> current.offlineProfile
                else -> null
            }
        }.distinctUntilChanged().collectLatest { profile ->
            if (profile == null) return@collectLatest
            var servers = home?.servers.orEmpty().filter { it.accessToken.isNotEmpty() }
            while (true) {
                val pending = combine(offlineProgress, graph.servers.known) { queue, known ->
                    queue.takeIf { it.entries.any { entry -> entry.key.profileUuid == profile && entry.key.serverMachineId !in known.gone } }
                }.filterNotNull().first()
                val missing = pending.entries.any { entry ->
                    entry.key.profileUuid == profile && servers.none { it.machineIdentifier == entry.key.serverMachineId }
                }
                if (missing) servers = recoverServers(profile)
                if (servers.isNotEmpty()) {
                    reporting.withLock {
                        val result = OfflineSync.flush(graph.library, offlineProgress.value, profile, servers, nowPlayingKey())
                        if (result.synced.isNotEmpty()) {
                            saveProgress { it.without(result.synced) }
                            refreshContinueWatching()
                        }
                        // Undelivered entries stay queued; rediscover servers before the next silent retry.
                        if (result.failures.isNotEmpty()) servers = emptyList()
                    }
                }
                if (offlineProgress.value.entries.any { it.key.profileUuid == profile }) delay(SYNC_RETRY_MS)
            }
        }
    }

    private suspend fun recoverServers(profile: String): List<VerifiedServer> {
        val token = graph.credentials.token ?: return emptyList()
        val session = graph.auth.signIn(token).valueOrNull() ?: return emptyList()
        if (session.user.uuid != profile) return emptyList()
        return graph.discovery.allServers(token).valueOrNull().orEmpty()
    }

    fun openLightboxUrl(server: VerifiedServer, photo: MediaItem, widthPx: Float, heightPx: Float): String? {
        val planned = PlaybackPlanner.plan(graph.identity, graph.servers.current(server), photo, decoders, 0, Viewport(widthPx, heightPx))
        return ((planned as? PlexResult.Ok)?.value as? PlaybackIntent.Image)?.url
    }

    fun closeLightbox() {
        _lightbox.value = null
    }

    /**
     * Live Plex tunes the channel on the DVR first (`POST /livetv/dvrs/{dvr}/channels/{channel}/tune`)
     * and plays the session it returns. A guide that names no channel plays the part it lists.
     */
    fun tune(server: VerifiedServer, dvr: Dvr, airing: EpgAiring, channel: Channel?) {
        val scope = scopeOn(server) ?: return
        if (airing.channelIdentifier.isBlank()) {
            airing.partKey?.let { open(server, channelItem(airing, channel, it, it)) }
            return
        }
        val tuner = channel ?: Channel(airing.channelIdentifier, airing.title)
        playbackRequests.open(Opening.Channel(airing)) {
            // Tuning the channel that is playing opens its session again, which answers to its own name only.
            val id = _liveChannel.value?.takeIf { it.server.machineIdentifier == server.machineIdentifier && it.channel.id == tuner.id }?.session?.id ?: UUID.randomUUID().toString()
            when (val tuned = graph.library.tune(server, dvr, airing.channelIdentifier, id)) {
                is PlexResult.Ok -> {
                    val live = LiveChannel(server, tuner, TunedSession(id, tuned.value.key, tuned.value.ratingKey))
                    // Nobody is left to watch it.
                    if (scopeOn(server) != scope) return@open release(live)
                    videoQueue.value = emptyList()
                    startAtDefaultQuality(server)
                    val item = channelItem(airing, channel, tuned.value.key, tuned.value.firstPart?.key ?: tuned.value.key)
                    play(item, listOf(item), autoPlay = true, startMs = 0, server = server, live = live)
                }
                is PlexResult.Err -> notify("${tuner.title} could not be opened.", tuned.error)
            }
        }
    }

    private fun channelItem(airing: EpgAiring, channel: Channel?, key: String, part: String) = MediaItem(
        ratingKey = airing.ratingKey,
        key = key,
        type = "channel",
        title = channel?.title ?: airing.title,
        media = listOf(MediaInfo(container = "m3u8", parts = listOf(Part(part, "m3u8")))),
    )

    private fun entry(h: Home, item: MediaItem, tunedId: String? = null): QueueEntry? {
        val local = graph.downloads.local(h.scope.key(item.ratingKey))
        return (if (local != null) localEntry(local) else plan(h, item, tunedId))?.copy(placeMs = placeOf(h.scope, item))
    }

    private fun localEntry(local: DownloadState.Done): QueueEntry {
        val track = if (local.item.type == "track") MediaTrack.Audio else MediaTrack.Video
        return QueueEntry(
            PlaybackIntent.Direct(track, local.uri, local.container),
            nowPlaying(null, local.item, track, live = false).copy(local = true),
        )
    }

    private fun nowPlaying(h: Home?, item: MediaItem, track: MediaTrack, live: Boolean): NowPlaying {
        val art = h?.let { home -> (item.thumb ?: item.art)?.let { LibraryClient.imageUrl(graph.servers.current(home.server), it, ART_PX, ART_PX) } }
        return NowPlaying(item.ratingKey, item.title, item.grandparentTitle ?: item.parentTitle ?: item.year?.toString()?.takeIf { item.type == "movie" }, art, track, live)
    }

    private fun plan(h: Home, item: MediaItem, tunedId: String? = null): QueueEntry? {
        // Where it starts is for the player to say, once it opens the stream.
        val planned = PlaybackPlanner.plan(graph.identity, h.server, item, decoders, 0, Viewport(1f, 1f), _quality.value, tunedId = tunedId)
        return when (planned) {
            is PlexResult.Err -> {
                notify(planned.error)
                null
            }
            is PlexResult.Ok -> {
                val intent = planned.value
                val track = if (item.type == "track") MediaTrack.Audio else MediaTrack.Video
                val film = item.duration.takeIf { track == MediaTrack.Video && intent is PlaybackIntent.Hls && !intent.live }
                QueueEntry(intent, nowPlaying(h, item, track, live = intent is PlaybackIntent.Hls && intent.live), filmMs = film)
            }
        }
    }

    // Quality and recovery

    /**
     * Picks a personal quality and, when an on-demand video is playing, re-plans it through the
     * universal transcoder at the current position, keeping its audio and subtitle choice.
     * Downloaded files always play as they are.
     */
    fun setQuality(quality: PlaybackQuality) {
        val video = switcher.video.value
        if (video != null && !video.entry.nowPlaying.local) {
            playbackRequests.changeQuality(_quality.value, quality) {
                val failure = switcher.changeQuality(quality, graph.network.online.value)
                // Superseded switches also return null. Only publish what the player committed.
                if (failure != null) {
                    notify(failure)
                } else if (switcher.video.value?.quality == quality) {
                    _quality.value = quality
                }
            }
            return
        }
        if (_quality.value == quality) return
        _quality.value = quality
        val active = engine.status.value as? PlaybackStatus.Active ?: return
        val details = _playing.value?.takeIf { it.item.ratingKey == active.nowPlaying.ratingKey } ?: return
        if (active.nowPlaying.live || active.nowPlaying.track != MediaTrack.Video || active.nowPlaying.local) return
        val position = active.positionAt(SystemClock.elapsedRealtime())
        playbackRequests.open(Opening.Title(details.item.ratingKey)) {
            play(details.item, listOf(details.item), autoPlay = !active.paused, startMs = position, resolved = details.item, server = playbackServer)
        }
    }

    /** The playback error's "pick a lower quality" action: one step down, or 480p at the floor. */
    fun lowerQuality() = setQuality(_quality.value.lower() ?: PlaybackQuality.P480)

    fun retryPlayback() = engine.retry()

    /** Whether [room] is still the room this device is in; inviting someone replaces its roster, never its session. */
    private fun isIn(room: TogetherState.InRoom): Boolean = (_together.value as? TogetherState.InRoom)?.session === room.session

    private fun isPlayingRoomMedia(room: TogetherState.InRoom): Boolean =
        WatchTogether.syncs(room, (engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.ratingKey)

    private fun isOpeningRoomMedia(room: TogetherState.InRoom): Boolean =
        room.itemRatingKey != null && playbackRequests.opening.value == Opening.Title(room.itemRatingKey)

    // Transport, routed through SyncPlay when playing the room's bound item so unrelated media never leaks.

    fun setPaused(paused: Boolean, positionMs: Long) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) {
            val sent = room.session.setPaused(paused, positionMs)
            if (sent is PlexResult.Err) notify(sent.error)
        }
        if (paused) engine.pause() else engine.play()
        follower?.end()
    }

    /** Whether a video was paused by leaving it. The room plays on without this device until [returnToVideo]. */
    private var away = false

    /** Pauses a video nobody is watching here any more. A room is not told, and cannot start it again. */
    fun leaveVideo() {
        // A channel left open would keep a tuner from everyone else.
        if ((engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.live == true) return stopPlayback()
        away = true
        engine.pause()
        follower?.end()
    }

    /** The app is on screen again: a room's video left by [leaveVideo] catches up; a solo one stays paused. */
    fun returnToVideo() {
        if (!away) return
        away = false
        val room = _together.value as? TogetherState.InRoom ?: return
        if (isPlayingRoomMedia(room)) rejoinTimeline(room.session)
    }

    fun seek(positionMs: Long) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) {
            val sent = room.session.seek(positionMs)
            if (sent is PlexResult.Err) notify(sent.error) else follower?.sent(positionMs)
        }
        engine.seekTo(positionMs)
    }

    fun stopPlayback() {
        playbackRequests.cancel()
        detailsJob?.cancel()
        flushProgress()
        show(null)
        graph.transcodes.stop()
        switcher.track(null)
        engine.stop()
        videoQueue.value = emptyList()
        _playing.value = null
    }

    /**
     * Applies an audio or subtitle pick: saved on the server, switched in the player when it can
     * be, otherwise re-planned at the current position (a new transcode, or direct play again
     * once burned-in subtitles are turned off).
     */
    fun selectTrack(request: TrackRequest) {
        val before = switcher.video.value
        viewModelScope.launch {
            val message = switcher.select(request, graph.network.online.value)
            message?.let(::notify)
            val now = switcher.video.value?.takeIf { it.item.ratingKey == before?.item?.ratingKey } ?: return@launch
            // A switch that failed leaves the settings in charge.
            if (message == null || now.selection != before?.selection) rememberChosenTracks(now)
        }
    }

    private fun rememberChosenTracks(video: VideoPlayback) {
        val machine = playbackScope?.serverMachineId ?: return
        val part = video.item.firstPart?.id ?: return
        graph.preferences.rememberChosenTracks(machine, part)
    }

    fun disableSubtitles() = selectTrack(TrackRequest.SubtitlesOff)

    /** Playback speed is personal; inside a Watch Together room SyncPlay owns the rate. */
    fun setSpeed(rate: Double) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) return
        engine.setRate(rate)
    }

    // Watch Together

    /**
     * Reloads the open rooms behind Home's shelf. It runs in the background, so a failure keeps the
     * last known rooms and says nothing; the next refresh tries again.
     */
    fun refreshRooms() {
        val h = home ?: return
        if (_together.value is TogetherState.InRoom || roomsJob?.isActive == true) return
        roomsJob = viewModelScope.launch {
            val rooms = graph.together.list(h.session).valueOrNull() ?: return@launch
            if (home?.scope != h.scope) return@launch
            showRooms(rooms)
            rooms.filterNot { it.id in _roomMedia.value }.forEach { room ->
                launch {
                    val media = resolveMedia(h, room) ?: return@launch
                    if (home?.scope == h.scope) _roomMedia.value += room.id to media
                }
            }
        }
    }

    private fun showRooms(rooms: List<Room>) {
        if (_together.value is TogetherState.InRoom) return
        _together.value = TogetherState.Lobby(rooms)
        _roomMedia.value = _roomMedia.value.filterKeys { id -> rooms.any { it.id == id } }
    }

    /** The room may play from any server on the account, not only the selected one. */
    private suspend fun resolveMedia(h: Home, room: Room): RoomMedia? {
        val source = room.sourceUri?.let(SourceUri::parse) ?: return null
        val server = WatchTogether.serverFor(source, h.servers) ?: return null
        return graph.library.item(server, source.key).valueOrNull()?.let { RoomMedia(server, it) }
    }

    /** Runs [block] unless a room is already opening, showing [request] until it settles. */
    private fun requestRoom(request: RoomRequest, block: suspend () -> Unit): Boolean {
        if (!_roomRequest.compareAndSet(null, request)) return false
        viewModelScope.launch {
            try {
                block()
            } finally {
                _roomRequest.compareAndSet(request, null)
                joinPendingRoom()
            }
        }
        return true
    }

    /** Watch Together on [item]: pick friends first, then the room opens. */
    fun pickFriends(server: VerifiedServer, item: MediaItem) {
        loadFriends()
        if (item.isPlayable) {
            _friendPicker.value = FriendPick(RoomMedia(server, item))
            return
        }
        // A show or season is watched from where Play would start it.
        viewModelScope.launch {
            catalog.load(server, item)
            when (val target = catalog.details(server, item).value.target) {
                is PlayState.Ready -> _friendPicker.value = FriendPick(RoomMedia(server, target.item))
                else -> notify("${item.title} has nothing to play yet, so no room was made.")
            }
        }
    }

    /** Watch Together on what plays, which goes on while friends are picked. */
    fun pickFriendsHere() {
        val video = videoPlayback.value ?: return
        val server = video.server ?: return
        loadFriends()
        _friendPicker.value = FriendPick(RoomMedia(server, video.item), goesOn = true)
    }

    fun closeFriendPicker() {
        _friendPicker.value = null
    }

    /** Creates a room for [pick] with [invited] friends. The picker stays open, picks intact, if Plex refuses. */
    fun startWatchTogether(pick: FriendPick, invited: Set<Long>) {
        val h = home ?: return
        val media = pick.media
        val (server, item) = media
        requestRoom(RoomRequest.Starting(item.ratingKey)) {
            val input = WatchTogether.creation(item.title, SourceUri(server.machineIdentifier, item.key), invited)
            if (pick.goesOn) return@requestRoom goOnTogether(h, media, input)
            when (val created = graph.together.create(h.session, input)) {
                is PlexResult.Err -> notify("The room was not made.", created.error)
                is PlexResult.Ok -> {
                    _friendPicker.value = null
                    enter(h, created.value, media, hosting = true)
                }
            }
        }
    }

    /** Makes a room of what plays, and stays in the player. Whatever fails, the video goes on alone. */
    private suspend fun goOnTogether(h: Home, media: RoomMedia, input: RoomInput) {
        val item = media.item
        fun playing() = (engine.status.value as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.ratingKey == item.ratingKey && home?.scope == h.scope }
        val opened = RoomHere(AccountRooms(h.session, graph.together, graph.friends)).open(input, seat = { seatIn(h, it, item) }) {
            playing()?.let { RoomHere.Place(it.paused, it.positionAt(SystemClock.elapsedRealtime())) }
        }
        when (opened) {
            is PlexResult.Err -> notify("The room was not made.", opened.error)
            is PlexResult.Ok -> {
                _friendPicker.value = null
                val (room, session) = opened.value ?: return
                roomsJob?.cancel()
                closeRoom()
                videoQueue.value = emptyList()
                // The room sets the speed.
                if (playing()?.rate != 1f) engine.setRate(1.0)
                take(TogetherState.InRoom(room, session, item.ratingKey, hosting = true, arriving = true), media)
            }
        }
    }

    fun joinRoom(room: Room) {
        joinRoomById(room.id)
    }

    /** Takes you out of [room] for good, whoever made it. The others keep it. */
    fun removeRoom(room: Room) {
        val h = home ?: return
        viewModelScope.launch {
            when (val removed = graph.together.leave(h.session, room.id)) {
                is PlexResult.Err -> notify("${room.title} was not removed.", removed.error)
                is PlexResult.Ok -> refreshRooms()
            }
        }
    }

    private fun joinPendingRoom() {
        val id = pendingRoomId ?: return
        if (home != null && joinRoomById(id)) pendingRoomId = null
    }

    /** False when another room is still opening. */
    private fun joinRoomById(roomId: String): Boolean {
        val h = home ?: return false
        if ((_together.value as? TogetherState.InRoom)?.room?.id == roomId) {
            // Rejoining would give up the seat first, for nothing.
            notify("You are already in this Watch Together room. Open it from Home.")
            return true
        }
        return requestRoom(RoomRequest.Joining(roomId)) {
            val joined = when (val result = graph.together.join(h.session, roomId)) {
                is PlexResult.Err -> {
                    notify("The room could not be opened.", result.error)
                    // The room may have ended; its card goes with the reload.
                    refreshRooms()
                    return@requestRoom
                }
                is PlexResult.Ok -> result.value
            }
            val source = joined.sourceUri?.let(SourceUri::parse)
            val media = resolveMedia(h, joined)
            if (media == null && source != null) {
                val server = WatchTogether.serverFor(source, h.servers)
                notify(
                    if (server == null) {
                        "This room plays from a server your Plex account cannot reach. Ask the host to share that server, then rejoin the room."
                    } else {
                        "This room’s video is unavailable on ${server.name}. Check your server access and rejoin the room."
                    },
                )
            }
            // The host may be back after restarting the app.
            enter(h, joined, media, hosting = joined.createdBy == h.session.user.id)
        }
    }

    /**
     * Brings the room's video back to the player. When other media has replaced it since, it is
     * loaded again and moved to where the room is now.
     */
    fun reopenRoomVideo() {
        val room = _together.value as? TogetherState.InRoom ?: return
        val media = _roomMedia.value[room.room.id] ?: return
        // Started from the lobby, a room can play before its video has loaded here.
        if (isPlayingRoomMedia(room) || isOpeningRoomMedia(room)) return
        videoQueue.value = emptyList()
        playbackRequests.open(Opening.Title(media.item.ratingKey)) {
            val position = follower?.takeIf { room.session.hasAuthoritativeState }?.startMs(room.session.state.value.machine) ?: 0L
            play(media.item, listOf(media.item), autoPlay = false, startMs = position, server = media.server)
            // A paused room is already where it should be; a playing one moved on while this loaded.
            if (isIn(room) && !room.session.state.value.machine.paused) rejoinTimeline(room.session)
        }
    }

    private suspend fun enter(h: Home, room: Room, media: RoomMedia?, hosting: Boolean) {
        val item = media?.item
        if (home?.scope != h.scope) return
        roomsJob?.cancel()
        closeRoom()
        videoQueue.value = emptyList()
        val session = when (val seat = seatIn(h, room, item)) {
            is PlexResult.Err -> return run { notify(seat.error) }
            is PlexResult.Ok -> seat.value
        }
        val (inside, following) = take(TogetherState.InRoom(room, session, item?.ratingKey, hosting), media)
        inside.launch {
            // The room is open; connecting to SyncPlay shows in the room itself.
            _roomRequest.value = null
            val connected = session.connect()
            // Prepare the room's item paused; the room, not personal resume state, decides where to play. Opened
            // anywhere else, the player would have to load that place before it could leave it.
            if (media != null) {
                playbackRequests.open(Opening.Title(media.item.ratingKey)) {
                    startAtDefaultQuality(media.server)
                    val startMs = if (session.hasAuthoritativeState) following.startMs(session.state.value.machine) else 0
                    play(media.item, listOf(media.item), autoPlay = false, startMs = startMs, server = media.server)
                    if (connected is PlexResult.Ok) rejoinTimeline(session)
                }?.join()
            }
            if (connected is PlexResult.Err) notify(connected.error)
        }.join()
    }

    /** A seat in [room] for the player of [item], not connected yet. */
    private fun seatIn(h: Home, room: Room, item: MediaItem?): PlexResult<SyncPlaySession> = graph.together.syncplayUrl(room).map { url ->
        SyncPlaySession(
            SyncPlayOptions(
                url = url,
                // Live SyncPlay never receives the Plex token; only the emulator checks membership.
                token = h.session.token.takeIf { graph.plex.endpoints is Endpoints.Emulator },
                room = room.id,
                username = SeatName.of(h.session.user.id, graph.identity),
                sourceUri = room.sourceUri,
            ),
            graph.syncPlayTransport,
            // Statuses are sampled every 250ms; project to now so heartbeats see no sampling lag.
            localPositionMs = { if (follower?.isStill == true) null else WatchTogether.measuredPositionMs(engine.status.value, item?.ratingKey, SystemClock.elapsedRealtime()) },
        )
    }

    /** Makes [inRoom] the room this device is in, and keeps the player with it for as long as it is. */
    private fun take(inRoom: TogetherState.InRoom, media: RoomMedia?): Pair<CoroutineScope, RoomFollower> {
        val session = inRoom.session
        if (media != null) _roomMedia.value += inRoom.room.id to media
        _together.value = inRoom
        // Leaving cancels all of this: a video still loading must not open, nor its room be joined, afterwards.
        val inside = CoroutineScope(viewModelScope.coroutineContext + Job(viewModelScope.coroutineContext[Job]))
        roomScope = inside
        val following = RoomFollower(inside, engine, inRoom.itemRatingKey, System::currentTimeMillis, SystemClock::elapsedRealtime)
        follower = following
        inside.launch { engine.status.collect { following.settle() } }
        inside.launch { WatchTogether.reportReadiness(session, engine.status, inRoom.itemRatingKey, following) { rejoinTimeline(session) } }
        inside.launch { WatchTogether.rejoinDropped(session, SystemClock::elapsedRealtime) { rejoin(inRoom) } }
        inside.launch { WatchTogether.rejoinOnline(session, graph.network.online) { rejoin(inRoom) } }
        inside.launch {
            session.events.collect { event ->
                when (event) {
                    is SyncPlayEvent.Playback -> {
                        if (!away && isPlayingRoomMedia(inRoom)) following.follow(event.step)
                    }
                    is SyncPlayEvent.ProtocolError -> _notice.value = AppNotice("The room sent something Multiplex did not understand. Your video goes on. If you drift apart, leave the room and join it again.", event.details)
                    else -> Unit
                }
            }
        }
        if (media != null) {
            inside.launch { goAlong(inRoom, media) }
            inside.launch { noticeGone(inRoom, media) }
        }
        return inside to following
    }

    // The next episode of a room

    /** Tells whether the player shows. Closing it calls off a next episode that is still on its way. */
    fun showPlayer(shown: Boolean) {
        playerShown.value = shown
        if (!shown) stay()
    }

    private fun stay() {
        goingOnJob?.cancel()
        goingOnJob = null
        _goingOn.value = GoingOn.Staying
    }

    /**
     * Takes this viewer to the room of [next], which this seat or another one makes. They stay where they are
     * until it is there and its video too, so a failure leaves them in a room that works.
     */
    private fun goOn(from: TogetherState.InRoom, next: MediaItem, why: GoOn) {
        val h = home ?: return
        val server = _roomMedia.value[from.room.id]?.server ?: return
        if (goingOnJob?.isActive == true) return
        cancelAutoPlay()
        // What went wrong before no longer holds.
        if (_goingOn.value is GoingOn.Failed) dismissNotice()
        _goingOn.value = GoingOn.Opening(next)
        goingOnJob = viewModelScope.launch {
            var seat: SyncPlaySession? = null
            var isTaken = false
            fun failed(error: PlexError) {
                _goingOn.value = GoingOn.Failed(next)
                notify("The next episode did not open for the room, and you are still in this one.", error)
            }
            try {
                val snapshot = from.session.state.value
                val seated = Seated(from.room, snapshot.seats.keys.toList(), snapshot.machine.localDeviceId)
                // Before anybody has left for the next one.
                val awaited = Succession.others(seated.names, seated.own)
                val opened = when (val found = nextRoom(h).open(seated, next, SourceUri(server.machineIdentifier, next.key), why)) {
                    is PlexResult.Err -> return@launch failed(found.error)
                    is PlexResult.Ok -> found.value
                }
                val session = when (val made = seatIn(h, opened.room, next)) {
                    is PlexResult.Err -> return@launch failed(made.error)
                    is PlexResult.Ok -> made.value
                }
                seat = session
                val connected = session.connect()
                if (connected is PlexResult.Err) return@launch failed(connected.error)
                val startMs = follower?.takeIf { session.hasAuthoritativeState }?.startMs(session.state.value.machine) ?: 0
                play(next, listOf(next), autoPlay = false, startMs = startMs, server = server)
                if ((engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.ratingKey != next.ratingKey) {
                    // Why it does not play has been said already.
                    _goingOn.value = GoingOn.Failed(next)
                    return@launch
                }
                isTaken = true
                arrive(h, from.room, opened, session, RoomMedia(server, next), awaited)
            } finally {
                if (!isTaken) seat?.close()
            }
        }
    }

    /** The video of the next episode is in the player: moves to its room, and leaves the one before it. */
    private fun arrive(h: Home, before: Room, opened: NextRoom.Opened, session: SyncPlaySession, media: RoomMedia, awaited: List<String>) {
        goingOnJob = null
        roomsJob?.cancel()
        closeRoom()
        videoQueue.value = emptyList()
        val room = opened.room
        val inRoom = TogetherState.InRoom(room, session, media.item.ratingKey, hosting = room.hostId == h.session.user.id, arriving = true)
        val (inside, _) = take(inRoom, media)
        rejoinTimeline(session)
        inside.launch {
            if (NextRoom.awaitStart(session.state, { session.hasAuthoritativeState }, room, awaited)) play(inRoom, 0)
        }
        if (opened.leftOut.isNotEmpty()) {
            notify("${opened.leftOut.joinToString()} could not be invited to this episode, because Plex did not let you. Somebody who is friends with them on Plex has to start it for them.")
        }
        graph.appScope.launch(Dispatchers.Main.immediate) {
            val left = graph.together.leave(h.session, before.id)
            if (left is PlexResult.Err && home?.scope == h.scope) notify("The room of the last episode is still in your list.", left.error)
        }
    }

    private fun nextRoom(h: Home) = NextRoom(AccountRooms(h.session, graph.together, graph.friends))

    /** The room that others have made for the next episode of [room], if they have. A look that fails finds none. */
    private suspend fun lookForNext(room: TogetherState.InRoom, media: RoomMedia, next: MediaItem): Room? {
        val h = home ?: return null
        return nextRoom(h).look(room.room, SourceUri(media.server.machineIdentifier, next.key)).valueOrNull()
    }

    private fun nextOf(room: TogetherState.InRoom): MediaItem? = playing.value?.takeIf { it.item.ratingKey == room.itemRatingKey }?.next

    /**
     * With Auto Play on, goes along when somebody goes on while Up Next is up here too, and when the room has
     * played out while this player still loads. Not while the video was left: nobody here would see where it
     * goes, one episode after another.
     */
    private suspend fun goAlong(room: TogetherState.InRoom, media: RoomMedia) {
        while (true) {
            delay(NextRoomTimes().lookMs)
            val details = _playing.value?.takeIf { it.item.ratingKey == room.itemRatingKey } ?: continue
            val next = details.next ?: continue
            val dismissed = autoPlaySettled == details.item.ratingKey && _goingOn.value !is GoingOn.Failed
            if (dismissed || away || follower?.isStill == true || !playerShown.value || !autoPlayEnabled.value || goingOnJob?.isActive == true) continue
            val machine = room.session.state.value.machine
            val durationMs = (engine.status.value as? PlaybackStatus.Active)?.durationMs ?: details.item.duration
            val roomMs = machine.projectedPositionMs(System.currentTimeMillis())
            val isOver = _goingOn.value !is GoingOn.Failed && room.session.hasAuthoritativeState && !machine.paused && GoingOn.isOver(roomMs, durationMs)
            val positionMs = (engine.status.value as? PlaybackStatus.Active)?.positionMs ?: roomMs
            val hasOthers = Succession.others(room.session.state.value.seats.keys, machine.localDeviceId).isNotEmpty()
            if (isOver || (hasOthers && GoingOn.isOffered(details.item, next, positionMs, durationMs) && lookForNext(room, media, next) != null)) goOn(room, next, GoOn.Due)
        }
    }

    /** Offers to follow while this viewer sits in the lobby. Whoever goes on leaves the room, so one less in it can mean that. */
    private suspend fun noticeGone(room: TogetherState.InRoom, media: RoomMedia) {
        combine(room.session.state.map { it.seats.size }.distinctUntilChanged(), playerShown, playing.map { nextOf(room) }.distinctUntilChanged()) { _, shown, next -> next.takeUnless { shown } }
            .collectLatest { next ->
                if (goingOnJob?.isActive == true) return@collectLatest
                _goingOn.value = if (next != null && lookForNext(room, media, next) != null) GoingOn.LeftBehind(next) else GoingOn.Staying
            }
    }

    /** The lobby's Reconnect, for a link that dropped and did not come back by itself. */
    fun reconnectRoom() {
        val room = _together.value as? TogetherState.InRoom ?: return
        if (room.session.state.value.link == LinkState.Closed) rejoin(room)
    }

    /**
     * The session rolled back unacknowledged claims when its link dropped, so the room's replayed
     * state is accepted on reconnect. One attempt; a failure is shown, not retried.
     */
    private fun rejoin(inRoom: TogetherState.InRoom) {
        viewModelScope.launch {
            if (!isIn(inRoom)) return@launch
            notify("Lost the Watch Together connection. Reconnecting to the room.")
            when (val connected = inRoom.session.connect()) {
                is PlexResult.Err -> if (isIn(inRoom)) notify(connected.error)
                // Something else may be playing by now; only the room's video follows the room.
                is PlexResult.Ok -> if (isIn(inRoom) && isPlayingRoomMedia(inRoom)) rejoinTimeline(inRoom.session)
            }
        }
    }

    /** Moves the player to the latest authoritative room state once connected. */
    private fun rejoinTimeline(session: SyncPlaySession) {
        // Live rooms send counter-only State frames, so `commandId` can be 0 for a room already playing.
        if (away || !session.hasAuthoritativeState) return
        follower?.rejoin(session.state.value.machine)
    }

    /**
     * Invites [users] (plex.tv friend ids) to the room you are in: `POST /rooms/{id}/invite`.
     * Returns whether Plex accepted the invites; a refusal is shown and nobody is invited.
     */
    suspend fun inviteToRoom(users: Set<Long>): Boolean {
        val h = home ?: return false
        val room = _together.value as? TogetherState.InRoom ?: return false
        if (users.isEmpty()) return false
        return when (val invited = graph.together.invite(h.session, room.room.id, users.sorted())) {
            is PlexResult.Err -> {
                notify("Nobody was invited.", invited.error)
                false
            }
            is PlexResult.Ok -> {
                // The lobby lists everyone invited, so it needs the room as Plex has it now.
                graph.together.get(h.session, room.room.id).valueOrNull()?.let { fresh ->
                    val current = _together.value as? TogetherState.InRoom
                    if (current?.room?.id == fresh.id) _together.value = current.copy(room = fresh)
                }
                val names = (_friends.value as? Remote.Loaded)?.value.orEmpty().filter { it.id in users }.map { it.displayName }
                notify(if (names.isEmpty()) "Invites sent." else "Invited ${names.joinToString()}.")
                true
            }
        }
    }

    /** Start, for anyone in the lobby: plays the room's item for everyone. */
    fun startRoom() {
        val room = _together.value as? TogetherState.InRoom ?: return
        val snapshot = room.session.state.value
        if (WatchTogether.start(snapshot.link) != RoomStart.Ready) return
        val position = WatchTogether.startPositionMs(snapshot, engine.status.value, room.itemRatingKey, System.currentTimeMillis(), SystemClock.elapsedRealtime())
        play(room, position)
    }

    /** Plays [room] for everyone in it. */
    private fun play(room: TogetherState.InRoom, positionMs: Long) {
        when (val sent = room.session.setPaused(false, positionMs)) {
            is PlexResult.Err -> notify(sent.error)
            is PlexResult.Ok -> if (!away && isPlayingRoomMedia(room)) engine.play()
        }
    }

    /**
     * Leave Room: gives up the seat and takes this account out of the room for good, host or guest. The
     * others keep it. Runs on the app scope, so that Plex still hears it when the app closes right after.
     */
    fun leaveRoom() {
        val left = closeRoom() ?: return
        val h = home ?: return
        graph.appScope.launch(Dispatchers.Main.immediate) {
            val told = graph.together.leave(h.session, left.id)
            if (home?.scope == h.scope) {
                if (told is PlexResult.Err) notify("You left the room, but Plex was not told.", told.error)
                refreshRooms()
            }
        }
    }

    /** Gives up the seat only. The room stays among this account's rooms, to come back to. */
    private fun closeRoom(): Room? {
        val current = _together.value as? TogetherState.InRoom ?: return null
        stay()
        roomScope?.cancel()
        follower?.end()
        follower = null
        current.session.close()
        if (isPlayingRoomMedia(current)) stopPlayback() else if (isOpeningRoomMedia(current)) playbackRequests.cancel()
        _together.value = TogetherState.Lobby(emptyList())
        return current.room
    }

    private companion object {
        const val SYNC_RETRY_MS = 30_000L
        const val PIN_POLL_MS = 2_000L
        const val PIN_TIMEOUT_MS = 15 * 60_000L
        const val ART_PX = 512f
        const val PROGRESS_TICK_MS = 1_000L

        /** How often Plex hears that a channel is still watched. */
        const val LIVE_REPORT_MS = 10_000L
        const val SEARCH_DEBOUNCE_MS = 300L

        /** How long a server may take to say that it is there. */
        const val LOOK_MS = 5_000L

        /** How long the Watchlist's titles wait to be looked up in the libraries. */
        const val WATCHLIST_AFTER_MS = 1_000L
    }
}
