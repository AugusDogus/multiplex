package gg.multiplex.android

import android.app.Application
import android.os.SystemClock
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import gg.multiplex.android.playback.AndroidDecoderSupport
import gg.multiplex.android.playback.ExoPlayerEngine
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.core.auth.PinStatus
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.Viewport
import gg.multiplex.core.syncplay.SyncPlayEvent
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncPlayOptions
import gg.multiplex.core.syncplay.SyncPlaySession
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomInput
import gg.multiplex.core.together.SourceUri
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch

data class LiveTv(val dvr: Dvr, val channels: List<Channel>, val guide: List<EpgAiring>, val windowStartMs: Long, val windowEndMs: Long)

data class Home(val session: Session, val server: VerifiedServer, val libraries: List<Library>, val liveTv: LiveTv?)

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
    data class Failed(val error: PlexError, val retry: Retry) : Phase
}

sealed interface TogetherState {
    data class Lobby(val rooms: List<Room>, val loading: Boolean) : TogetherState
    data class InRoom(val room: Room, val session: SyncPlaySession, val itemRatingKey: String? = null) : TogetherState
}

data class Lightbox(val photos: List<MediaItem>, val index: Int)

class AppViewModel(application: Application) : AndroidViewModel(application) {
    private val graph = (application as MultiplexApplication).graph
    private val exo = ExoPlayerEngine(application)
    val engine: PlaybackEngine = exo
    private val decoders by lazy { AndroidDecoderSupport() }

    private val _phase = MutableStateFlow<Phase>(Phase.Starting)
    val phase: StateFlow<Phase> = _phase.asStateFlow()

    private val _together = MutableStateFlow<TogetherState>(TogetherState.Lobby(emptyList(), loading = false))
    val together: StateFlow<TogetherState> = _together.asStateFlow()

    private val _lightbox = MutableStateFlow<Lightbox?>(null)
    val lightbox: StateFlow<Lightbox?> = _lightbox.asStateFlow()

    private val _notice = MutableStateFlow<String?>(null)
    val notice: StateFlow<String?> = _notice.asStateFlow()

    private var roomJob: Job? = null
    private var nudgeReset: Job? = null

    init {
        exo.connect()
        viewModelScope.launch { exo.samplePositions() }
        val token = graph.credentials.token
        if (token == null) _phase.value = Phase.SignIn(SignInStep.Idle) else connect(token)
    }

    override fun onCleared() {
        leaveRoom()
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
        _phase.value = Phase.SignIn(SignInStep.Requesting)
        viewModelScope.launch {
            val pin = when (val created = graph.auth.createPin()) {
                is PlexResult.Err -> return@launch fail(created.error, Retry.SignIn)
                is PlexResult.Ok -> created.value
            }
            val code = (pin.status(System.currentTimeMillis()) as? PinStatus.Pending)?.code ?: pin.code
            _phase.value = Phase.SignIn(SignInStep.Code(code, Endpoints.Live.LINK_URL))
            when (val token = graph.auth.waitForToken(pin.id, intervalMs = PIN_POLL_MS, timeoutMs = PIN_TIMEOUT_MS)) {
                is PlexResult.Err -> fail(token.error, Retry.SignIn)
                is PlexResult.Ok -> {
                    graph.credentials.token = token.value
                    connect(token.value)
                }
            }
        }
    }

    fun signOut() {
        leaveRoom()
        engine.stop()
        graph.credentials.token = null
        _phase.value = Phase.SignIn(SignInStep.Idle)
    }

    private fun fail(error: PlexError, retry: Retry) {
        _phase.value = Phase.Failed(error, retry)
    }

    private fun connect(token: String) {
        viewModelScope.launch {
            _phase.value = Phase.Connecting("Signing in to Plex")
            val session = when (val signedIn = graph.auth.signIn(token)) {
                is PlexResult.Err -> return@launch fail(signedIn.error, if (signedIn.error is PlexError.Http) Retry.SignIn else Retry.Connect)
                is PlexResult.Ok -> signedIn.value
            }
            _phase.value = Phase.Connecting("Finding your Plex Media Server")
            val server = when (val found = graph.discovery.firstServer(token)) {
                is PlexResult.Err -> return@launch fail(found.error, Retry.Connect)
                is PlexResult.Ok -> found.value
            }
            _phase.value = Phase.Connecting("Loading ${server.name}")
            val libraries = when (val loaded = graph.library.all(server)) {
                is PlexResult.Err -> return@launch fail(loaded.error, Retry.Connect)
                is PlexResult.Ok -> loaded.value
            }
            _phase.value = Phase.Ready(Home(session, server, libraries, loadLiveTv(server)))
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

    suspend fun children(item: MediaItem): List<MediaItem> {
        val h = home ?: return emptyList()
        return when (val loaded = graph.library.children(h.server, item.ratingKey)) {
            is PlexResult.Ok -> loaded.value
            is PlexResult.Err -> {
                _notice.value = loaded.error.message
                emptyList()
            }
        }
    }

    fun imageUrl(path: String, widthPx: Float, heightPx: Float): String? =
        home?.let { LibraryClient.imageUrl(it.server, path, widthPx, heightPx) }

    /** Opens an item: photos go to the lightbox, everything else is planned and played. */
    fun open(item: MediaItem, siblings: List<MediaItem> = listOf(item), autoPlay: Boolean = true, startMs: Long = item.viewOffset ?: 0) {
        if (item.type == "photo") {
            val photos = siblings.filter { it.type == "photo" && it.isPlayable }
            _lightbox.value = Lightbox(photos, maxOf(0, photos.indexOfFirst { it.ratingKey == item.ratingKey }))
            return
        }
        val h = home ?: return
        val queue = if (item.type == "track") siblings.filter { it.type == "track" } else listOf(item)
        val entries = queue.mapNotNull { entry -> plan(h, entry) }
        val start = entries.indexOfFirst { it.nowPlaying.ratingKey == item.ratingKey }
        if (start < 0) return
        engine.load(entries, start, startMs, autoPlay)
    }

    fun openLightboxUrl(photo: MediaItem, widthPx: Float, heightPx: Float): String? {
        val h = home ?: return null
        val planned = PlaybackPlanner.plan(graph.identity, h.server, photo, decoders, 0, Viewport(widthPx, heightPx))
        return ((planned as? PlexResult.Ok)?.value as? PlaybackIntent.Image)?.url
    }

    fun closeLightbox() {
        _lightbox.value = null
    }

    fun tune(airing: EpgAiring, channel: Channel?) {
        val part = airing.partKey ?: return
        val item = MediaItem(
            ratingKey = airing.ratingKey,
            key = part,
            type = "channel",
            title = channel?.title ?: airing.title,
            media = listOf(MediaInfo(container = "m3u8", parts = listOf(Part(part, "m3u8")))),
        )
        open(item)
    }

    private fun plan(h: Home, item: MediaItem): QueueEntry? {
        // HLS starts at offset 0 so the player timeline is absolute; the engine seeks to the resume point.
        val planned = PlaybackPlanner.plan(graph.identity, h.server, item, decoders, 0, Viewport(1f, 1f))
        return when (planned) {
            is PlexResult.Err -> {
                _notice.value = planned.error.message
                null
            }
            is PlexResult.Ok -> {
                val intent = planned.value
                val track = if (item.type == "track") MediaTrack.Audio else MediaTrack.Video
                val art = (item.thumb ?: item.art)?.let { LibraryClient.imageUrl(h.server, it, ART_PX, ART_PX) }
                val subtitle = item.grandparentTitle ?: item.parentTitle
                QueueEntry(intent, NowPlaying(item.ratingKey, item.title, subtitle, art, track, live = intent is PlaybackIntent.Hls && intent.live))
            }
        }
    }

    private fun isPlayingRoomMedia(room: TogetherState.InRoom): Boolean {
        val key = room.itemRatingKey ?: return false
        return (engine.status.value as? PlaybackStatus.Active)?.nowPlaying?.ratingKey == key
    }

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

    fun stopPlayback() = engine.stop()

    // Watch Together

    fun refreshRooms() {
        val h = home ?: return
        _together.value = TogetherState.Lobby((_together.value as? TogetherState.Lobby)?.rooms.orEmpty(), loading = true)
        viewModelScope.launch {
            when (val rooms = graph.together.list(h.session)) {
                is PlexResult.Ok -> _together.value = TogetherState.Lobby(rooms.value, loading = false)
                is PlexResult.Err -> {
                    _notice.value = rooms.error.message
                    _together.value = TogetherState.Lobby(emptyList(), loading = false)
                }
            }
        }
    }

    fun startWatchTogether(item: MediaItem) {
        val h = home ?: return
        viewModelScope.launch {
            val input = RoomInput(item.title, SourceUri(h.server.machineIdentifier, item.key).toString())
            when (val created = graph.together.create(h.session, input)) {
                is PlexResult.Err -> _notice.value = created.error.message
                is PlexResult.Ok -> enter(h, created.value, item)
            }
        }
    }

    fun joinRoom(room: Room) {
        val h = home ?: return
        viewModelScope.launch {
            val joined = when (val result = graph.together.join(h.session, room.id)) {
                is PlexResult.Err -> return@launch run { _notice.value = result.error.message }
                is PlexResult.Ok -> result.value
            }
            val source = joined.sourceUri?.let(SourceUri::parse)
            val item = if (source != null && source.machineIdentifier == h.server.machineIdentifier) {
                (graph.library.item(h.server, source.key) as? PlexResult.Ok)?.value
            } else {
                null
            }
            if (item == null && source != null) _notice.value = "This room plays from a server you are not connected to; you can chat, but playback will not start here."
            enter(h, joined, item)
        }
    }

    private suspend fun enter(h: Home, room: Room, item: MediaItem?) {
        leaveRoom()
        val url = when (val resolved = graph.together.syncplayUrl(room)) {
            is PlexResult.Err -> return run { _notice.value = resolved.error.message }
            is PlexResult.Ok -> resolved.value
        }
        val session = SyncPlaySession(
            SyncPlayOptions(
                url = url,
                // Live SyncPlay never receives the Plex token; only the emulator checks membership.
                token = h.session.token.takeIf { graph.plex.endpoints is Endpoints.Emulator },
                room = room.id,
                username = h.session.user.username,
                chatMax = MultiplexTokens.Primitive.ChatMaxMessages,
                reactionMax = MultiplexTokens.Primitive.ReactionMaxConcurrent,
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
        val inRoom = TogetherState.InRoom(room, session, item?.ratingKey)
        _together.value = inRoom
        roomJob = viewModelScope.launch {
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
                    else -> Unit
                }
            }
        }
        // Prepare the room's item paused at zero; the room, not personal resume state, decides where to play.
        item?.let { open(it, autoPlay = false, startMs = 0) }
        when (val connected = session.connect()) {
            is PlexResult.Err -> _notice.value = connected.error.message
            is PlexResult.Ok -> if (item != null) applyRoomSnapshot(session)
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

    fun leaveRoom() {
        val current = _together.value as? TogetherState.InRoom ?: return
        roomJob?.cancel()
        nudgeReset?.cancel()
        current.session.close()
        if (isPlayingRoomMedia(current)) engine.stop()
        _together.value = TogetherState.Lobby(emptyList(), loading = false)
        home?.let { h -> viewModelScope.launch { graph.together.leave(h.session, current.room.id) } }
    }

    private companion object {
        const val PIN_POLL_MS = 2_000L
        const val PIN_TIMEOUT_MS = 15 * 60_000L
        const val GUIDE_HOURS = 4
        const val ART_PX = 512f
    }
}
