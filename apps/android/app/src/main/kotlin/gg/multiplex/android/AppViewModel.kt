package gg.multiplex.android

import android.app.Application
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import gg.multiplex.android.downloads.DownloadManager
import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.playback.AndroidDecoderSupport
import gg.multiplex.android.playback.ExoPlayerEngine
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.playback.TrackSwitcher
import gg.multiplex.android.playback.VideoPlayback
import gg.multiplex.core.account.Friend
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.account.PinnedSource
import gg.multiplex.core.auth.PinStatus
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.WatchlistItem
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
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistTitle
import gg.multiplex.core.media.Section
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.valueOrNull
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.offline.OfflineSync
import gg.multiplex.core.offline.ProgressQueue
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.ProgressAction
import gg.multiplex.core.playback.ProgressSample
import gg.multiplex.core.playback.ProgressTracker
import gg.multiplex.core.playback.Viewport
import gg.multiplex.core.syncplay.LivenessWatchdog
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.SourceUri
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock

data class LiveTv(val dvr: Dvr, val channels: List<Channel>, val guide: List<EpgAiring>, val windowStartMs: Long, val windowEndMs: Long)

data class Home(
    val session: Session,
    val server: VerifiedServer,
    /** Every verified server on the account, owned first; [server] is one of them. */
    val servers: List<VerifiedServer>,
    val libraries: List<Library>,
    val continueWatching: List<MediaItem>,
    val liveTv: LiveTv?,
) {
    val scope = OfflineScope(session.user.uuid, server.machineIdentifier)
}

sealed interface SearchState {
    data object Idle : SearchState
    data class Searching(val query: String) : SearchState
    data class Results(val query: String, val hubs: List<Hub>) : SearchState
    data class Failed(val query: String, val error: PlexError) : SearchState
}

/** Full metadata (streams, markers) of the playing video and what plays after it, if anything. */
data class PlayingDetails(val item: MediaItem, val next: MediaItem?)

sealed interface SignInStep {
    data object Idle : SignInStep
    data object Requesting : SignInStep
    data class Code(val code: String, val linkUrl: String) : SignInStep
}

enum class Retry { SignIn, Connect }

sealed interface Phase {
    data object Starting : Phase
    data class SignIn(val step: SignInStep) : Phase
    data class Connecting(val message: String) : Phase
    data class Ready(val home: Home) : Phase
    data class Failed(val error: PlexError, val retry: Retry, val offlineProfile: String?) : Phase
}

/** A room being opened: its card or title shows progress until the room's video is ready or Plex refuses. */
sealed interface RoomRequest {
    data class Joining(val roomId: String) : RoomRequest
    data class Starting(val ratingKey: String) : RoomRequest
}

/** What a room plays, on whichever server of the account its source names. */
data class RoomMedia(val server: VerifiedServer, val item: MediaItem)

sealed interface TogetherState {
    data class Lobby(val rooms: List<Room>) : TogetherState
    data class InRoom(
        val room: Room,
        val session: SyncPlaySession,
        val itemRatingKey: String?,
        // The room roster does not identify its creator. Only a successful create tells us who hosted.
        val hostUsername: String?,
    ) : TogetherState
}

data class Lightbox(val photos: List<MediaItem>, val index: Int)

/** A plex.tv list the UI loads on demand (Plex Home profiles, friends). */
sealed interface Remote<out T> {
    data object Idle : Remote<Nothing>
    data object Loading : Remote<Nothing>
    data class Loaded<out T>(val value: T) : Remote<T>
    data class Failed(val error: PlexError) : Remote<Nothing>
}

/** Opening an item and switching its quality share one job. The player keeps its current quality until reload. */
internal class PlaybackRequests(private val scope: CoroutineScope) {
    private var job: Job? = null
    private var target: PlaybackQuality? = null

    fun cancel() {
        job?.cancel()
        target = null
    }

    fun open(block: suspend () -> Unit) {
        cancel()
        job = scope.launch { block() }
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
    private val _friendPicker = MutableStateFlow<MediaItem?>(null)
    val friendPicker: StateFlow<MediaItem?> = _friendPicker.asStateFlow()

    private val _lightbox = MutableStateFlow<Lightbox?>(null)
    val lightbox: StateFlow<Lightbox?> = _lightbox.asStateFlow()

    private val _notice = MutableStateFlow<String?>(null)
    val notice: StateFlow<String?> = _notice.asStateFlow()

    private val _search = MutableStateFlow<SearchState>(SearchState.Idle)
    val search: StateFlow<SearchState> = _search.asStateFlow()

    private val _playing = MutableStateFlow<PlayingDetails?>(null)
    val playing: StateFlow<PlayingDetails?> = _playing.asStateFlow()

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

    /** Playlists on the current server, loaded after its libraries. */
    private val _playlists = MutableStateFlow<Remote<List<Playlist>>>(Remote.Idle)
    val playlists: StateFlow<Remote<List<Playlist>>> = _playlists.asStateFlow()

    val downloads = graph.downloads.states
    val offlineProgress = graph.progress.queue
    private val reporting = Mutex()
    private var playbackScope: OfflineScope? = null

    private var roomJob: Job? = null
    private var roomsJob: Job? = null
    private var resumeJob: Job? = null
    private var nudgeReset: Job? = null
    private var connectJob: Job? = null
    private var linkJob: Job? = null
    private var searchJob: Job? = null
    private var detailsJob: Job? = null
    private val playbackRequests = PlaybackRequests(viewModelScope)

    /** A room link that arrived before sign-in, or while another room was opening; joined next. */
    private var pendingRoomId: String? = null

    private var progress: ProgressTracker = ProgressTracker.Idle
    private var playbackServer: VerifiedServer? = null

    init {
        exo.connect()
        viewModelScope.launch { graph.transcodes.errors.collect { notify(it) } }
        viewModelScope.launch {
            val loaded = graph.progress.load()
            if (loaded is PlexResult.Err) notify(loaded.error.message)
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
            while (true) {
                stepProgress(progressSample())
                delay(PROGRESS_TICK_MS)
            }
        }
        val token = graph.credentials.token
        if (token == null) _phase.value = Phase.SignIn(SignInStep.Idle) else connect(token)
        // Each newly failed download is announced once; the details sheet keeps showing the reason.
        viewModelScope.launch {
            var announced = emptySet<DownloadKey>()
            graph.downloads.states.collect { states ->
                val failed = states.mapNotNull { (key, state) -> (state as? DownloadState.Failed)?.let { key to it } }
                failed.filter { (key, _) -> key.scope == home?.scope && key !in announced }.forEach { (_, state) -> _notice.value = state.error.message }
                announced = failed.map { it.first }.toSet()
            }
        }
    }

    override fun onCleared() {
        leaveRoom()
        if ((engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.track == MediaTrack.Video) stopPlayback()
        exo.release()
    }

    fun notify(message: String) {
        _notice.value = message
    }

    fun dismissNotice() {
        _notice.value = null
    }

    fun retry(retry: Retry) {
        val token = graph.credentials.token
        if (retry == Retry.Connect && token != null) connect(token) else _phase.value = Phase.SignIn(SignInStep.Idle)
    }

    /** PIN flow: show the short code, poll plex.tv until the user links it at plex.tv/link. */
    fun startLink() {
        linkJob?.cancel()
        _phase.value = Phase.SignIn(SignInStep.Requesting)
        linkJob = viewModelScope.launch {
            val pin = when (val created = graph.auth.createPin()) {
                is PlexResult.Err -> return@launch fail(created.error, Retry.SignIn)
                is PlexResult.Ok -> created.value
            }
            val code = (pin.status(System.currentTimeMillis()) as? PinStatus.Pending)?.code ?: pin.code
            _phase.value = Phase.SignIn(SignInStep.Code(code, graph.plex.endpoints.linkUrl))
            when (val token = graph.auth.waitForToken(pin.id, intervalMs = PIN_POLL_MS, timeoutMs = PIN_TIMEOUT_MS)) {
                is PlexResult.Err -> fail(token.error, Retry.SignIn)
                is PlexResult.Ok -> signInWithToken(token.value)
            }
        }
    }

    /** Stops waiting for the code to be linked and goes back to the sign-in button; an unlinked code just expires. */
    fun cancelLink() {
        if (_phase.value !is Phase.SignIn) return
        linkJob?.cancel()
        _phase.value = Phase.SignIn(SignInStep.Idle)
    }

    /** Stores a plex.tv token and connects with it. Also the debug-build `mpx_debug_token` entry point. */
    fun signInWithToken(token: String) {
        if (graph.credentials.token != token) {
            leaveRoom()
            stopPlayback()
            clearSearch()
            resetAccountLists()
            graph.credentials.saveIdentity(token)
        }
        connect(token)
    }

    fun signOut() {
        leaveRoom()
        stopPlayback()
        clearSearch()
        resetAccountLists()
        connectJob?.cancel()
        graph.credentials.saveIdentity(null)
        _phase.value = Phase.SignIn(SignInStep.Idle)
    }

    private fun resetAccountLists() {
        _notice.value = null
        _friendPicker.value = null
        _profiles.value = Remote.Idle
        _profilePinError.value = null
        _friends.value = Remote.Idle
        _pinnedLibraries.value = PinnedLibraries.None
        watchlistJob?.cancel()
        _watchlist.value = Remote.Idle
        _playlists.value = Remote.Idle
        roomsJob?.cancel()
        _roomMedia.value = emptyMap()
        if (_together.value !is TogetherState.InRoom) _together.value = TogetherState.Lobby(emptyList())
    }

    private fun fail(error: PlexError, retry: Retry) {
        _phase.value = Phase.Failed(error, retry, graph.credentials.profileUuid.takeIf { retry == Retry.Connect })
    }

    private fun connect(token: String) {
        connectJob?.cancel()
        connectJob = viewModelScope.launch {
            _phase.value = Phase.Connecting("Signing in to Plex")
            val session = when (val signedIn = graph.auth.signIn(token)) {
                is PlexResult.Err -> return@launch fail(signedIn.error, if (signedIn.error is PlexError.Http) Retry.SignIn else Retry.Connect)
                is PlexResult.Ok -> signedIn.value
            }
            graph.credentials.saveIdentity(token, session.user.uuid)
            _phase.value = Phase.Connecting("Finding your Plex Media Servers")
            val servers = when (val found = graph.discovery.allServers(token)) {
                is PlexResult.Err -> return@launch fail(found.error, Retry.Connect)
                is PlexResult.Ok -> found.value
            }
            val preferred = servers.firstOrNull { it.machineIdentifier == graph.credentials.preferredServer } ?: servers.firstOrNull()
                ?: return@launch fail(PlexError.NoServerFound("No media server on this account could be verified. Check a server is online, then retry."), Retry.Connect)
            loadServer(session, servers, preferred)
        }
    }

    private suspend fun loadServer(session: Session, servers: List<VerifiedServer>, server: VerifiedServer) {
        _phase.value = Phase.Connecting("Loading ${server.name}")
        _playlists.value = Remote.Idle
        loadWatchlist(session)
        // Pins belong to the account, not the server; they load next to the libraries they order.
        val (loadedLibraries, loadedPins) = coroutineScope {
            val pins = async { graph.sidebarPins.read(session) }
            graph.library.all(server) to pins.await()
        }
        val libraries = when (loadedLibraries) {
            is PlexResult.Err -> return fail(loadedLibraries.error, Retry.Connect)
            is PlexResult.Ok -> loadedLibraries.value
        }
        _pinnedLibraries.value = when (val loaded = loadedPins) {
            is PlexResult.Ok -> PinnedLibraries(loaded.value)
            is PlexResult.Err -> {
                _notice.value = "Pinned libraries are unavailable: ${loaded.error.message}"
                PinnedLibraries.None
            }
        }
        val resume = when (val loaded = graph.library.continueWatching(server)) {
            is PlexResult.Ok -> loaded.value
            is PlexResult.Err -> {
                _notice.value = "Continue Watching is unavailable: ${loaded.error.message}"
                emptyList()
            }
        }
        _phase.value = Phase.Ready(Home(session, server, servers, libraries, resume, loadLiveTv(server)))
        refreshPlaylists()
        roomsJob?.cancel()
        refreshRooms()
        joinPendingRoom()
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
                        notify("${entry.title} was not $verb your Watchlist: ${saved.error.message} Your Watchlist is unchanged.")
                        current.fail(change)
                    }
                },
            )
        }
    }

    // Playlists

    private fun refreshPlaylists() {
        val h = home ?: return
        if (_playlists.value !is Remote.Loaded) _playlists.value = Remote.Loading
        viewModelScope.launch {
            val loaded = graph.library.playlists(h.server)
            if (home?.scope != h.scope) return@launch
            _playlists.value = when (loaded) {
                is PlexResult.Ok -> Remote.Loaded(loaded.value)
                is PlexResult.Err -> Remote.Failed(loaded.error)
            }
        }
    }

    /** Creates a playlist named [rawTitle] with [item] in it. */
    fun createPlaylist(rawTitle: String, item: MediaItem) {
        val h = home ?: return
        val title = PlaylistTitle.parse(rawTitle) ?: return notify("Name the playlist first. Nothing was created.")
        viewModelScope.launch {
            val created = graph.library.createPlaylist(h.server, title, item)
            if (home?.scope != h.scope) return@launch
            when (created) {
                is PlexResult.Ok -> {
                    val playlists = (_playlists.value as? Remote.Loaded)?.value.orEmpty()
                    _playlists.value = Remote.Loaded(playlists.filterNot { it.ratingKey == created.value.ratingKey } + created.value)
                    notify("Added ${item.title} to ${created.value.title}.")
                }
                is PlexResult.Err -> notify(created.error.message)
            }
        }
    }

    fun addToPlaylist(playlist: Playlist, item: MediaItem) {
        val h = home ?: return
        viewModelScope.launch {
            val updated = graph.library.addToPlaylist(h.server, playlist, item)
            if (home?.scope != h.scope) return@launch
            when (updated) {
                is PlexResult.Ok -> {
                    val playlists = (_playlists.value as? Remote.Loaded)?.value.orEmpty()
                    _playlists.value = Remote.Loaded(playlists.map { if (it.ratingKey == updated.value.ratingKey) updated.value else it })
                    notify("Added ${item.title} to ${playlist.title}.")
                }
                is PlexResult.Err -> notify(updated.error.message)
            }
        }
    }

    /** Deletes [playlist]; it leaves the shelves at once and returns if the server refuses. */
    fun deletePlaylist(playlist: Playlist) {
        val h = home ?: return
        val playlists = (_playlists.value as? Remote.Loaded)?.value ?: return
        val (remaining, removal) = Removal.take(playlists) { it.ratingKey == playlist.ratingKey } ?: return
        _playlists.value = Remote.Loaded(remaining)
        viewModelScope.launch {
            val deleted = graph.library.deletePlaylist(h.server, playlist)
            if (home?.scope != h.scope) return@launch
            if (deleted is PlexResult.Err) {
                val current = (_playlists.value as? Remote.Loaded)?.value.orEmpty()
                _playlists.value = Remote.Loaded(removal.restore(current) { a, b -> a.ratingKey == b.ratingKey })
                notify("${playlist.title} was not deleted: ${deleted.error.message} The playlist is unchanged.")
            }
        }
    }

    // Library sections

    /** A section's own hubs and collections, loaded together; a failing source leaves its shelf out. */
    suspend fun sectionExtras(section: Section): SectionExtras {
        val h = home ?: return SectionExtras.Empty
        val extras = coroutineScope {
            val hubs = async { graph.library.sectionHubs(h.server, section.key) }
            val collections = async { graph.library.collections(h.server, section.key) }
            SectionExtras.of(hubs.await(), collections.await())
        }
        extras.failures.firstOrNull()?.let { notify("Some ${section.title} shelves are unavailable: ${it.message}") }
        return extras
    }

    // Deep links

    /** A room link parsed by [RoomDeepLink]: join now, or once signed in. */
    fun openRoomDeepLink(roomId: String) {
        pendingRoomId = roomId
        if (home != null) {
            joinPendingRoom()
        } else {
            if (_phase.value is Phase.SignIn) _notice.value = "Sign in with Plex to join the Watch Together room you opened."
        }
    }

    // Plex Home profiles

    fun loadProfiles() {
        val h = home ?: return
        _profiles.value = Remote.Loading
        viewModelScope.launch {
            _profiles.value = when (val users = graph.plexHome.users(h.session)) {
                is PlexResult.Ok -> Remote.Loaded(users.value)
                is PlexResult.Err -> Remote.Failed(users.error)
            }
        }
    }

    /**
     * Switches the whole app to another Plex Home profile. Protected profiles need their PIN; a
     * refused PIN keeps the current profile signed in and shows the error next to the PIN field.
     */
    fun switchProfile(user: HomeUser, rawPin: String?) {
        val h = home ?: return
        if (user.uuid == h.session.user.uuid) return
        val pin = rawPin?.let(HomePin::parse)
        if (user.pinProtected && pin == null) {
            _profilePinError.value = PlexError.ProfilePin(user.uuid, "Enter the 4-digit PIN for ${user.title}. You are still signed in as ${h.session.user.title}.")
            return
        }
        _profilePinError.value = null
        viewModelScope.launch {
            when (val switched = graph.plexHome.switch(h.session, user, pin)) {
                is PlexResult.Err -> when (val error = switched.error) {
                    is PlexError.ProfilePin -> _profilePinError.value = error
                    else -> _notice.value = error.message
                }
                is PlexResult.Ok -> {
                    if (home?.scope != h.scope) return@launch
                    leaveRoom()
                    stopPlayback()
                    clearSearch()
                    resetAccountLists()
                    graph.credentials.saveIdentity(switched.value.token, switched.value.user.uuid)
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
        viewModelScope.launch {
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

    /** Downloads the original file of a movie, episode or track into app storage. */
    fun download(item: MediaItem) {
        val h = home ?: return
        viewModelScope.launch {
            val full = if (item.firstPart == null) graph.library.metadata(h.server, item.ratingKey).valueOrNull() ?: item else item
            if (home?.scope != h.scope) return@launch
            when (val url = LibraryClient.downloadUrl(h.server, full)) {
                is PlexResult.Err -> _notice.value = url.error.message
                is PlexResult.Ok -> graph.downloads.start(h.scope.key(full.ratingKey), h.server.name, full, url.value)
            }
        }
    }

    fun deleteDownload(item: MediaItem) {
        val key = home?.scope?.key(item.ratingKey) ?: return
        viewModelScope.launch { graph.downloads.delete(key) }
    }

    /** Switches every screen to another verified server; playback and rooms on the old one end first. */
    fun switchServer(server: VerifiedServer) {
        val h = home ?: return
        if (server.machineIdentifier == h.server.machineIdentifier) return
        leaveRoom()
        stopPlayback()
        clearSearch()
        graph.credentials.preferredServer = server.machineIdentifier
        connectJob?.cancel()
        connectJob = viewModelScope.launch { loadServer(h.session, h.servers, server) }
    }

    /**
     * Pins or unpins [section] of the current server in Plex's synced sidebar. The tab moves at
     * once; if Plex refuses the save, it moves back and the reason is shown. Saves run one at a
     * time on top of the latest stored settings, so pins made in other Plex apps are kept.
     */
    fun togglePinnedLibrary(section: Section) {
        val h = home ?: return
        val change = _pinnedLibraries.value.toggle(PinnedSource.of(h.server, section)) ?: return
        _pinnedLibraries.value = _pinnedLibraries.value.request(change)
        viewModelScope.launch {
            val saved = pinWrites.withLock { graph.sidebarPins.setPinned(h.session, change.source, change.pinned) }
            // A profile switch or sign-out since the tap owns the pins now.
            if (home?.session?.user?.uuid != h.session.user.uuid) return@launch
            _pinnedLibraries.value = when (saved) {
                is PlexResult.Ok -> _pinnedLibraries.value.confirm(change, saved.value)
                is PlexResult.Err -> {
                    val verb = if (change.pinned) "pinned" else "unpinned"
                    notify("${section.title} was not $verb: ${saved.error.message} Your Plex pins are unchanged.")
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
                is PlexResult.Err -> _notice.value = "Continue Watching could not refresh: ${loaded.error.message}"
            }
        }
    }

    /** Live TV is optional: servers without a DVR simply have no guide. */
    private suspend fun loadLiveTv(server: VerifiedServer): LiveTv? {
        val dvr = (graph.library.dvrs(server) as? PlexResult.Ok)?.value?.firstOrNull() ?: return null
        val channels = (graph.library.channels(server, dvr) as? PlexResult.Ok)?.value.orEmpty()
        val start = EpgGrid.slotStart(System.currentTimeMillis(), MultiplexTokens.Primitive.EpgSlotMinutes)
        val end = start + GUIDE_HOURS * 3_600_000L
        val guide = when (val loaded = graph.library.guide(server, dvr, start, end)) {
            is PlexResult.Ok -> loaded.value
            is PlexResult.Err -> {
                _notice.value = loaded.error.message
                emptyList()
            }
        }
        return LiveTv(dvr, channels, guide, start, end)
    }

    private val home: Home? get() = (_phase.value as? Phase.Ready)?.home

    /** What a container holds: a show's seasons, an album's tracks, a collection's or a playlist's items. */
    suspend fun children(item: MediaItem): List<MediaItem> {
        val h = home ?: return emptyList()
        val loaded = when (item.type) {
            MediaCollection.TYPE -> graph.library.collectionItems(h.server, item.ratingKey)
            Playlist.TYPE -> graph.library.playlistItems(h.server, item.ratingKey)
            else -> graph.library.children(h.server, item.ratingKey)
        }
        return when (loaded) {
            is PlexResult.Ok -> loaded.value
            is PlexResult.Err -> {
                _notice.value = loaded.error.message
                emptyList()
            }
        }
    }

    /**
     * [item] as its server holds it now, so details opened from an older list show current watch
     * state. Null keeps the copy on screen: it is still valid, only possibly older.
     */
    suspend fun latest(item: MediaItem): MediaItem? = home?.let { graph.library.metadata(it.server, item.ratingKey).valueOrNull() }

    /**
     * Marks an item watched or unwatched on the server; returns whether the server accepted it.
     * Every open shelf updates at once, then Continue Watching reloads for what comes next.
     */
    suspend fun setWatched(item: MediaItem, watched: Boolean): Boolean {
        val h = home ?: return false
        val result = if (watched) graph.library.scrobble(h.server, item.ratingKey) else graph.library.unscrobble(h.server, item.ratingKey)
        return when (result) {
            is PlexResult.Ok -> {
                home?.takeIf { it.scope == h.scope }?.let { current ->
                    _phase.value = Phase.Ready(current.withWatched(item, watched))
                }
                resetLocalProgress(h.scope, item)
                refreshContinueWatching()
                true
            }
            is PlexResult.Err -> {
                _notice.value = result.error.message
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
    fun markWatched(item: MediaItem, watched: Boolean) {
        viewModelScope.launch { setWatched(item, watched) }
    }

    /**
     * Drops [item] from Continue Watching on the server. The shelf updates at once; if the server
     * refuses, the item returns to its place and the reason is shown.
     */
    fun removeFromContinueWatching(item: MediaItem) {
        val h = home ?: return
        val taken = Removal.take(h.continueWatching) { it.ratingKey == item.ratingKey }
        taken?.let { (remaining, _) -> _phase.value = Phase.Ready(h.copy(continueWatching = remaining)) }
        viewModelScope.launch {
            val removed = graph.library.removeFromContinueWatching(h.server, item.ratingKey)
            val current = home ?: return@launch
            if (current.scope != h.scope) return@launch
            when (removed) {
                is PlexResult.Ok -> refreshContinueWatching()
                is PlexResult.Err -> {
                    taken?.let { (_, removal) ->
                        _phase.value = Phase.Ready(current.copy(continueWatching = removal.restore(current.continueWatching) { a, b -> a.ratingKey == b.ratingKey }))
                    }
                    notify("${item.title} was not removed from Continue Watching: ${removed.error.message} Its resume point is kept.")
                }
            }
        }
    }

    // Search

    /** Debounced global search across every library on the current server. */
    fun search(query: String) {
        searchJob?.cancel()
        val trimmed = query.trim()
        val h = home
        if (trimmed.isEmpty() || h == null) {
            _search.value = SearchState.Idle
            return
        }
        _search.value = SearchState.Searching(trimmed)
        searchJob = viewModelScope.launch {
            delay(SEARCH_DEBOUNCE_MS)
            _search.value = when (val found = graph.library.search(h.server, trimmed)) {
                is PlexResult.Ok -> SearchState.Results(trimmed, found.value)
                is PlexResult.Err -> SearchState.Failed(trimmed, found.error)
            }
        }
    }

    fun clearSearch() {
        searchJob?.cancel()
        _search.value = SearchState.Idle
    }

    fun imageUrl(path: String, widthPx: Float, heightPx: Float): String? =
        home?.let { LibraryClient.imageUrl(it.server, path, widthPx, heightPx) }

    /** Opens an item: photos go to the lightbox, everything else is planned and played. */
    fun open(item: MediaItem, siblings: List<MediaItem> = listOf(item), autoPlay: Boolean = true, startMs: Long? = null) {
        if (item.type == "photo") {
            val photos = siblings.filter { it.type == "photo" && it.isPlayable }
            _lightbox.value = Lightbox(photos, maxOf(0, photos.indexOfFirst { it.ratingKey == item.ratingKey }))
            return
        }
        val scope = home?.scope ?: return playbackRequests.cancel()
        val key = scope.key(item.ratingKey)
        val resume = offlineProgress.value.of(key)?.positionMs
            ?: offlineProgress.value.resume(key)?.positionMs?.takeIf { graph.downloads.local(key)?.item == item }
        playbackRequests.open { play(item, siblings, autoPlay, startMs ?: resume ?: item.viewOffset ?: 0) }
    }

    /** Only a verified, persisted identity may play its own copies after a cold-start failure. */
    fun openOffline(key: DownloadKey) {
        if ((_phase.value as? Phase.Failed)?.offlineProfile != key.profileUuid) return
        val local = graph.downloads.local(key) ?: return
        val resume = offlineProgress.value.resume(key)?.positionMs ?: local.item.viewOffset ?: 0
        val entry = localEntry(local)
        startPlayback(key.scope, null, listOf(entry), 0, resume, true)
        if (entry.nowPlaying.track == MediaTrack.Video) switcher.track(VideoPlayback(null, local.item, entry, _quality.value))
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
    ) {
        detailsJob?.cancel()
        val signedIn = home ?: return
        // A Watch Together room may play from another discovered server than the selected one.
        val h = server?.let { signedIn.copy(server = it) } ?: signedIn
        val local = graph.downloads.local(h.scope.key(item.ratingKey))
        val full = resolved ?: local?.item ?: if (item.type == "movie" || item.type == "episode") {
            when (val loaded = graph.library.metadata(h.server, item.ratingKey)) {
                is PlexResult.Ok -> loaded.value
                is PlexResult.Err -> {
                    _notice.value = "Skip Intro, subtitles and track names are unavailable for \"${item.title}\": ${loaded.error.message}"
                    item
                }
            }
        } else {
            item
        }
        val queue = if (item.type == "track") siblings.filter { it.type == "track" } else listOf(full)
        val entries = queue.mapNotNull { entry(h, it) }
        val start = entries.indexOfFirst { it.nowPlaying.ratingKey == item.ratingKey }
        if (start < 0) return
        if (home?.scope != signedIn.scope) return
        startPlayback(h.scope, h.server, entries, start, startMs, autoPlay)
        val video = entries[start].takeIf { it.nowPlaying.track == MediaTrack.Video && !it.nowPlaying.live }
        if (video != null) switcher.track(VideoPlayback(h.server, full, video, _quality.value))
        _playing.value = PlayingDetails(full, next = null)
        if (full.type == "episode" && graph.network.online.value) {
            detailsJob = viewModelScope.launch {
                val next = nextEpisode(h, full)
                val current = _playing.value ?: return@launch
                if (current.item.ratingKey == full.ratingKey) _playing.value = current.copy(next = next)
            }
        }
    }

    private fun startPlayback(scope: OfflineScope, server: VerifiedServer?, entries: List<QueueEntry>, start: Int, startMs: Long, autoPlay: Boolean) {
        flushProgress()
        playbackScope = scope
        playbackServer = server
        switcher.track(null)
        graph.transcodes.replace(server, entries, start)
        engine.load(entries, start, startMs, autoPlay)
    }

    /** The next episode in the season, or the first episode of the next season. */
    private suspend fun nextEpisode(h: Home, episode: MediaItem): MediaItem? {
        fun List<MediaItem>.after(index: Int): MediaItem? = filter { (it.index ?: -1) > index }.minByOrNull { it.index ?: Int.MAX_VALUE }
        val season = episode.parentRatingKey ?: return null
        val index = episode.index ?: return null
        graph.library.children(h.server, season).valueOrNull().orEmpty().after(index)?.let { return it }
        val show = episode.grandparentRatingKey ?: return null
        val seasonIndex = episode.parentIndex ?: return null
        val nextSeason = graph.library.children(h.server, show).valueOrNull().orEmpty().after(seasonIndex) ?: return null
        return graph.library.children(h.server, nextSeason.ratingKey).valueOrNull().orEmpty().minByOrNull { it.index ?: Int.MAX_VALUE }
    }

    // Watch progress

    private fun progressSample(): ProgressSample? {
        val active = engine.status.value as? PlaybackStatus.Active ?: return null
        if (active.nowPlaying.live) return null
        val state = if (active.paused) TimelineState.Paused else TimelineState.Playing
        val now = SystemClock.elapsedRealtime()
        return ProgressSample(active.nowPlaying.ratingKey, state, active.positionAt(now), active.durationMs, now)
    }

    private fun stepProgress(sample: ProgressSample?) {
        val scope = playbackScope ?: return
        val step = progress.step(sample)
        progress = step.tracker
        if (step.actions.isEmpty()) return
        val server = playbackServer
        // Reports outlive the activity. Preserve order across seeks, stops and profile changes.
        graph.appScope.launch(Dispatchers.Main.immediate) {
            reporting.withLock {
                for (action in step.actions) {
                    val ratingKey = when (action) {
                        is ProgressAction.Timeline -> action.ratingKey
                        is ProgressAction.Scrobble -> action.ratingKey
                    }
                    send(scope.key(ratingKey), server, action)
                }
            }
        }
    }

    private fun flushProgress() {
        if (playbackScope == null) return
        stepProgress(progressSample())
        stepProgress(null)
        playbackScope = null
        playbackServer = null
    }

    private suspend fun send(key: DownloadKey, server: VerifiedServer?, action: ProgressAction) {
        val downloaded = graph.downloads.local(key) != null
        val offline = server == null || !graph.network.online.value
        if (downloaded || offline) saveProgress { it.record(key, action, downloaded) }
        if (server == null || offline) return
        val result = when (action) {
            is ProgressAction.Timeline -> graph.library.timeline(server, key.ratingKey, action.state, action.timeMs, action.durationMs)
            is ProgressAction.Scrobble -> graph.library.scrobble(server, key.ratingKey)
        }
        when (result) {
            // The report stays queued and [monitorProgressSync] retries it, so there is nothing for the viewer to do.
            is PlexResult.Err -> if (!downloaded) saveProgress { it.record(key, action) }
            is PlexResult.Ok -> {
                saveProgress { it.acknowledge(key, action) }
                val settled = action is ProgressAction.Scrobble || (action is ProgressAction.Timeline && action.state == TimelineState.Stopped)
                if (settled && home?.scope == key.scope) refreshContinueWatching()
            }
        }
    }

    private suspend fun saveProgress(transform: (ProgressQueue) -> ProgressQueue) {
        val saved = graph.progress.update(transform)
        if (saved is PlexResult.Err) notify(saved.error.message)
    }

    /** Reconnect in the background so a local player never needs to exit to sync. */
    private suspend fun monitorProgressSync() {
        combine(phase, graph.network.online) { current, online ->
            if (!online) null else when (current) {
                is Phase.Ready -> current.home.session.user.uuid
                is Phase.Failed -> current.offlineProfile
                else -> null
            }
        }.distinctUntilChanged().collectLatest { profile ->
            if (profile == null) return@collectLatest
            var servers = home?.servers.orEmpty()
            while (true) {
                val pending = offlineProgress.first { queue -> queue.entries.any { it.key.profileUuid == profile } }
                val missing = pending.entries.any { entry ->
                    entry.key.profileUuid == profile && servers.none { it.machineIdentifier == entry.key.serverMachineId }
                }
                if (missing) servers = recoverServers(profile)
                if (servers.isNotEmpty()) {
                    reporting.withLock {
                        val result = OfflineSync.flush(graph.library, offlineProgress.value, profile, servers)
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

    fun openLightboxUrl(photo: MediaItem, widthPx: Float, heightPx: Float): String? {
        val h = home ?: return null
        val planned = PlaybackPlanner.plan(graph.identity, h.server, photo, decoders, 0, Viewport(widthPx, heightPx))
        return ((planned as? PlexResult.Ok)?.value as? PlaybackIntent.Image)?.url
    }

    fun closeLightbox() {
        _lightbox.value = null
    }

    /**
     * Live Plex tunes the channel on the DVR first (`POST /livetv/dvrs/{dvr}/channels/{channel}/tune`)
     * and plays the session it returns; the emulator, which has no tuner, plays the guide's part.
     */
    fun tune(airing: EpgAiring, channel: Channel?) {
        val h = home ?: return
        val dvr = h.liveTv?.dvr
        if (graph.plex.endpoints is Endpoints.Emulator || dvr == null || airing.channelIdentifier.isBlank()) {
            airing.partKey?.let { playChannel(airing, channel, it) }
            return
        }
        viewModelScope.launch {
            val tuned = graph.library.tune(h.server, dvr, airing.channelIdentifier)
            if (home?.scope != h.scope) return@launch
            when (tuned) {
                is PlexResult.Ok -> playChannel(airing, channel, tuned.value)
                is PlexResult.Err -> _notice.value = tuned.error.message
            }
        }
    }

    private fun playChannel(airing: EpgAiring, channel: Channel?, part: String) {
        val item = MediaItem(
            ratingKey = airing.ratingKey,
            key = part,
            type = "channel",
            title = channel?.title ?: airing.title,
            media = listOf(MediaInfo(container = "m3u8", parts = listOf(Part(part, "m3u8")))),
        )
        open(item)
    }

    private fun entry(h: Home, item: MediaItem): QueueEntry? {
        val local = graph.downloads.local(h.scope.key(item.ratingKey))
        return if (local != null) localEntry(local) else plan(h, item)
    }

    private fun localEntry(local: DownloadState.Done): QueueEntry {
        val track = if (local.item.type == "track") MediaTrack.Audio else MediaTrack.Video
        return QueueEntry(
            PlaybackIntent.Direct(track, local.uri, local.container),
            nowPlaying(null, local.item, track, live = false).copy(local = true),
        )
    }

    private fun nowPlaying(h: Home?, item: MediaItem, track: MediaTrack, live: Boolean): NowPlaying {
        val art = h?.let { home -> (item.thumb ?: item.art)?.let { LibraryClient.imageUrl(home.server, it, ART_PX, ART_PX) } }
        return NowPlaying(item.ratingKey, item.title, item.grandparentTitle ?: item.parentTitle, art, track, live)
    }

    private fun plan(h: Home, item: MediaItem): QueueEntry? {
        // HLS starts at offset 0 so the player timeline is absolute; the engine seeks to the resume point.
        val planned = PlaybackPlanner.plan(graph.identity, h.server, item, decoders, 0, Viewport(1f, 1f), _quality.value)
        return when (planned) {
            is PlexResult.Err -> {
                _notice.value = planned.error.message
                null
            }
            is PlexResult.Ok -> {
                val intent = planned.value
                val track = if (item.type == "track") MediaTrack.Audio else MediaTrack.Video
                QueueEntry(intent, nowPlaying(h, item, track, live = intent is PlaybackIntent.Hls && intent.live))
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
        playbackRequests.open {
            play(details.item, listOf(details.item), autoPlay = !active.paused, startMs = position, resolved = details.item)
        }
    }

    /** The playback error's "pick a lower quality" action: one step down, or 480p at the floor. */
    fun lowerQuality() = setQuality(_quality.value.lower() ?: PlaybackQuality.P480)

    fun retryPlayback() = engine.retry()

    private fun isPlayingRoomMedia(room: TogetherState.InRoom): Boolean =
        WatchTogether.syncs(room, (engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.ratingKey)

    // Transport, routed through SyncPlay when playing the room's bound item so unrelated media never leaks.

    fun setPaused(paused: Boolean, positionMs: Long) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) {
            val sent = room.session.setPaused(paused, positionMs)
            if (sent is PlexResult.Err) _notice.value = sent.error.message
        }
        if (paused) engine.pause() else engine.play()
    }

    fun seek(positionMs: Long) {
        val room = _together.value as? TogetherState.InRoom
        if (room != null && isPlayingRoomMedia(room)) {
            val sent = room.session.seek(positionMs)
            if (sent is PlexResult.Err) _notice.value = sent.error.message
        }
        engine.seekTo(positionMs)
    }

    fun stopPlayback() {
        playbackRequests.cancel()
        detailsJob?.cancel()
        flushProgress()
        graph.transcodes.stop()
        switcher.track(null)
        engine.stop()
        _playing.value = null
    }

    /**
     * Applies an audio or subtitle pick: saved on the server, switched in the player when it can
     * be, otherwise re-planned at the current position (a new transcode, or direct play again
     * once burned-in subtitles are turned off).
     */
    fun selectTrack(request: TrackRequest) {
        viewModelScope.launch { switcher.select(request, graph.network.online.value)?.let(::notify) }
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
            if (_together.value is TogetherState.InRoom || home?.scope != h.scope) return@launch
            _together.value = TogetherState.Lobby(rooms)
            _roomMedia.value = _roomMedia.value.filterKeys { id -> rooms.any { it.id == id } }
            rooms.filterNot { it.id in _roomMedia.value }.forEach { room ->
                launch {
                    val media = resolveMedia(h, room) ?: return@launch
                    if (home?.scope == h.scope) _roomMedia.value += room.id to media
                }
            }
        }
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
    fun pickFriends(item: MediaItem) {
        loadFriends()
        _friendPicker.value = item
    }

    fun closeFriendPicker() {
        _friendPicker.value = null
    }

    /** Creates a room for [item] with [invited] friends. The picker stays open, picks intact, if Plex refuses. */
    fun startWatchTogether(item: MediaItem, invited: Set<Long>) {
        val h = home ?: return
        requestRoom(RoomRequest.Starting(item.ratingKey)) {
            val input = WatchTogether.creation(item.title, SourceUri(h.server.machineIdentifier, item.key), invited)
            when (val created = graph.together.create(h.session, input)) {
                is PlexResult.Err -> _notice.value = created.error.message
                is PlexResult.Ok -> {
                    _friendPicker.value = null
                    enter(h, created.value, RoomMedia(h.server, item), hostUsername = h.session.user.username)
                }
            }
        }
    }

    fun joinRoom(room: Room) {
        joinRoomById(room.id)
    }

    private fun joinPendingRoom() {
        val id = pendingRoomId ?: return
        if (home != null && joinRoomById(id)) pendingRoomId = null
    }

    /** False when another room is still opening. */
    private fun joinRoomById(roomId: String): Boolean {
        val h = home ?: return false
        if ((_together.value as? TogetherState.InRoom)?.room?.id == roomId) {
            // Rejoining would leave first, and a host leaving ends the room for everyone.
            _notice.value = "You are already in this Watch Together room. Open it from Home."
            return true
        }
        return requestRoom(RoomRequest.Joining(roomId)) {
            val joined = when (val result = graph.together.join(h.session, roomId)) {
                is PlexResult.Err -> {
                    _notice.value = result.error.message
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
                _notice.value = if (server == null) {
                    "This room plays from a server your Plex account cannot reach. Ask the host to share that server, then rejoin the room."
                } else {
                    "This room’s video is unavailable on ${server.name}. Check your server access and rejoin the room."
                }
            }
            enter(h, joined, media, hostUsername = null)
        }
    }

    /**
     * Brings the room's video back to the player. When other media has replaced it since, it is
     * loaded again and moved to where the room is now.
     */
    fun reopenRoomVideo() {
        val room = _together.value as? TogetherState.InRoom ?: return
        val media = _roomMedia.value[room.room.id] ?: return
        if (isPlayingRoomMedia(room)) return
        playbackRequests.open {
            val machine = room.session.state.value.machine
            val position = if (room.session.hasAuthoritativeState) machine.projectedPositionMs(System.currentTimeMillis()) else 0L
            play(media.item, listOf(media.item), autoPlay = false, startMs = position, server = media.server)
            // A paused room is already where it should be; a playing one moved on while this loaded.
            if (_together.value === room && !room.session.state.value.machine.paused) applyRoomSnapshot(room.session)
        }
    }

    private suspend fun enter(h: Home, room: Room, media: RoomMedia?, hostUsername: String?) {
        val item = media?.item
        if (home?.scope != h.scope) return
        roomsJob?.cancel()
        leaveRoom()
        val url = when (val resolved = graph.together.syncplayUrl(room)) {
            is PlexResult.Err -> return run { _notice.value = resolved.error.message }
            is PlexResult.Ok -> resolved.value
        }
        if (home?.scope != h.scope) return
        val session = SyncPlaySession(
            SyncPlayOptions(
                url = url,
                // Live SyncPlay never receives the Plex token; only the emulator checks membership.
                token = h.session.token.takeIf { graph.plex.endpoints is Endpoints.Emulator },
                room = room.id,
                username = h.session.user.username,
                sourceUri = room.sourceUri,
            ),
            graph.syncPlayTransport,
            // Statuses are sampled every 250ms; project to now so heartbeats see no sampling lag.
            localPositionMs = {
                val active = engine.status.value as? PlaybackStatus.Active
                if (item != null && active?.nowPlaying?.ratingKey == item.ratingKey) {
                    active.positionAt(SystemClock.elapsedRealtime())
                } else {
                    null
                }
            },
        )
        val inRoom = TogetherState.InRoom(room, session, item?.ratingKey, hostUsername)
        if (media != null) _roomMedia.value += room.id to media
        _together.value = inRoom
        roomJob = viewModelScope.launch {
            launch { WatchTogether.reportReadiness(session, engine.status, inRoom.itemRatingKey) }
            session.events.collect { event ->
                when (event) {
                    // Local commands arrive as Broadcast (ignored by apply); self-echoes are not accepted.
                    is SyncPlayEvent.Playback -> {
                        if (isPlayingRoomMedia(inRoom)) {
                            engine.apply(event.step)
                            resetNudge(event.step.action)
                        }
                    }
                    is SyncPlayEvent.ProtocolError -> _notice.value = event.message
                    is SyncPlayEvent.Closed -> if (event.code == LivenessWatchdog.HEARTBEAT_TIMEOUT_CODE) rejoin(inRoom, item)
                    else -> Unit
                }
            }
        }
        // Prepare the room's item paused at zero; the room, not personal resume state, decides where to play.
        if (media != null) {
            playbackRequests.cancel()
            play(media.item, listOf(media.item), autoPlay = false, startMs = 0, server = media.server)
        }
        // The room is open; connecting to SyncPlay shows in the room itself.
        _roomRequest.value = null
        when (val connected = session.connect()) {
            is PlexResult.Err -> _notice.value = connected.error.message
            is PlexResult.Ok -> if (item != null) applyRoomSnapshot(session)
        }
    }

    /**
     * The liveness watchdog dropped a silent socket and rolled back unacknowledged claims, so the
     * room's replayed state is accepted on reconnect. One attempt; a failure is shown, not retried.
     */
    private fun rejoin(inRoom: TogetherState.InRoom, item: MediaItem?) {
        viewModelScope.launch {
            if (_together.value !== inRoom) return@launch
            _notice.value = "Lost the Watch Together connection. Reconnecting to the room."
            when (val connected = inRoom.session.connect()) {
                is PlexResult.Err -> if (_together.value === inRoom) _notice.value = connected.error.message
                is PlexResult.Ok -> if (item != null && _together.value === inRoom) applyRoomSnapshot(inRoom.session)
            }
        }
    }

    /** Moves the player to the latest authoritative room state once connected. */
    private fun applyRoomSnapshot(session: SyncPlaySession) {
        // Live rooms send counter-only State frames, so `commandId` can be 0 for a room already playing.
        if (!session.hasAuthoritativeState) return
        val machine = session.state.value.machine
        engine.seekTo(machine.projectedPositionMs(System.currentTimeMillis()))
        if (machine.paused) engine.pause() else engine.play()
    }

    /** A soft nudge holds its rate for a bounded time, then playback returns to 1.0x. */
    private fun resetNudge(action: SyncplayAction) {
        nudgeReset?.cancel()
        if (action !is SyncplayAction.SoftNudge) return
        nudgeReset = viewModelScope.launch {
            delay(action.holdMs)
            engine.setRate(1.0)
        }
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
                _notice.value = invited.error.message
                false
            }
            is PlexResult.Ok -> {
                val names = (_friends.value as? Remote.Loaded)?.value.orEmpty().filter { it.id in users }.map { it.displayName }
                _notice.value = if (names.isEmpty()) "Invites sent." else "Invited ${names.joinToString()}."
                true
            }
        }
    }

    /** The host's Start: plays the room's item for everyone once everyone present is ready. */
    fun startRoom() {
        val room = _together.value as? TogetherState.InRoom ?: return
        val snapshot = room.session.state.value
        if (WatchTogether.start(snapshot, room.hostUsername) != RoomStart.Ready) return
        val playingRoomMedia = isPlayingRoomMedia(room)
        val position = (engine.status.value as? PlaybackStatus.Active)?.takeIf { playingRoomMedia }?.positionAt(SystemClock.elapsedRealtime())
            ?: snapshot.machine.projectedPositionMs(System.currentTimeMillis())
        when (val sent = room.session.setPaused(false, position)) {
            is PlexResult.Err -> _notice.value = sent.error.message
            is PlexResult.Ok -> if (playingRoomMedia) engine.play()
        }
    }

    /**
     * Leaves the room. A host leaving live Plex ends the room for everyone (`DELETE /rooms/{id}`);
     * the emulator only tracks membership. Runs on the app scope so leaving on exit still reaches Plex.
     */
    fun leaveRoom() {
        val current = _together.value as? TogetherState.InRoom ?: return
        roomJob?.cancel()
        nudgeReset?.cancel()
        current.session.close()
        if (isPlayingRoomMedia(current)) stopPlayback()
        _together.value = TogetherState.Lobby(emptyList())
        val h = home ?: return
        val hosting = current.hostUsername != null && current.hostUsername == h.session.user.username
        val live = graph.plex.endpoints !is Endpoints.Emulator
        graph.appScope.launch(Dispatchers.Main.immediate) {
            val left = if (live && hosting) graph.together.remove(h.session, current.room.id) else graph.together.leave(h.session, current.room.id)
            if (home?.scope == h.scope) {
                if (left is PlexResult.Err) _notice.value = left.error.message
                refreshRooms()
            }
        }
    }

    private companion object {
        const val SYNC_RETRY_MS = 30_000L
        const val PIN_POLL_MS = 2_000L
        const val PIN_TIMEOUT_MS = 15 * 60_000L
        const val GUIDE_HOURS = 4
        const val ART_PX = 512f
        const val PROGRESS_TICK_MS = 1_000L
        const val SEARCH_DEBOUNCE_MS = 300L
    }
}

/** Local watched-state projection so open shelves reflect a confirmed scrobble or unscrobble at once. */
internal fun MediaItem.withWatched(watched: Boolean): MediaItem = if (watched) {
    copy(
        viewCount = maxOf(viewCount ?: 0, 1),
        viewOffset = null,
        viewedLeafCount = leafCount ?: viewedLeafCount,
    )
} else {
    copy(
        viewCount = 0,
        viewOffset = null,
        viewedLeafCount = if (leafCount != null) 0 else null,
    )
}

/** Whether this item is [ratingKey] itself, or an episode, season or track somewhere under it. */
internal fun MediaItem.isWithin(ratingKey: String): Boolean =
    this.ratingKey == ratingKey || parentRatingKey == ratingKey || grandparentRatingKey == ratingKey

/** How many watched leaves marking this item adds to (or, when negative, takes from) what contains it. */
private fun MediaItem.leafChange(watched: Boolean): Int {
    val leaves = leafCount ?: 1
    val seen = if (leafCount != null) viewedLeafCount ?: 0 else if (isWatched) 1 else 0
    return (if (watched) leaves else 0) - seen
}

/**
 * Home once [marked] is watched or unwatched: the item and everything under it take the new state,
 * the show, artist or album containing it recounts its leaves, and nothing marked stays on Continue
 * Watching, since neither state has a resume point.
 */
internal fun Home.withWatched(marked: MediaItem, watched: Boolean): Home {
    fun update(item: MediaItem): MediaItem {
        val leaves = item.leafCount
        return when {
            item.isWithin(marked.ratingKey) -> item.withWatched(watched)
            leaves != null && marked.isWithin(item.ratingKey) ->
                item.copy(viewedLeafCount = ((item.viewedLeafCount ?: 0) + marked.leafChange(watched)).coerceIn(0, leaves))
            else -> item
        }
    }
    return copy(
        libraries = libraries.map { library -> library.copy(items = library.items.map(::update)) },
        continueWatching = continueWatching.filterNot { it.isWithin(marked.ratingKey) },
    )
}

/**
 * Takes a fresh Continue Watching list, and its resume points into the same titles on library
 * shelves. A title that just left the list no longer has one.
 */
internal fun Home.withContinueWatching(items: List<MediaItem>): Home {
    val resuming = items.associateBy { it.ratingKey }
    val left = continueWatching.map { it.ratingKey }.toSet() - resuming.keys
    fun update(item: MediaItem): MediaItem {
        val fresh = resuming[item.ratingKey]
        return when {
            fresh != null -> item.copy(viewOffset = fresh.viewOffset, viewCount = fresh.viewCount)
            item.ratingKey in left -> item.copy(viewOffset = null)
            else -> item
        }
    }
    return copy(
        continueWatching = items,
        libraries = libraries.map { library -> library.copy(items = library.items.map(::update)) },
    )
}
