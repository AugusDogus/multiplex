package gg.multiplex.android.playback

import android.os.SystemClock
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import java.util.UUID

/**
 * The on-demand video whose tracks the picker switches. [item] carries the current stream
 * selection in its first part's `selected` flags; [entry] is what the player has loaded.
 */
data class VideoPlayback(
    val server: VerifiedServer?,
    val item: MediaItem,
    val entry: QueueEntry,
    val quality: PlaybackQuality,
) {
    val transport: Transport get() = Transport.of(entry.intent)
    val selection: StreamSelection
        get() {
            val part = item.firstPart
            val selected = StreamSelection.of(part)
            if (selected.audioStreamId != null || part == null) return selected
            // PMS may omit the selected flag. Keep the default audio in subtitle-only writes.
            val audio = part.streams(StreamKind.Audio)
            return selected.copy(audioStreamId = (audio.firstOrNull { it.default } ?: audio.firstOrNull())?.id)
        }
}

/**
 * Applies audio, subtitle and quality changes to the playing video. Choices are saved on the
 * server (`PUT /library/parts/{id}`); the player switches in place when it can, otherwise the
 * stream is re-planned at the current position with a fresh transcode session. Saves and the
 * re-plans that follow them run one at a time under [saving], so a transcode never starts before
 * the selection it reads is persisted. A monotonic ticket lets only the newest pick re-plan.
 * Main-thread confined, like [TranscodeSessions].
 */
class TrackSwitcher(
    private val identity: ClientIdentity,
    private val library: LibraryClient,
    private val transcodes: TranscodeSessions,
    private val engine: PlaybackEngine,
    private val decoders: DecoderSupport,
    private val scope: CoroutineScope,
    private val newSession: () -> String = { UUID.randomUUID().toString() },
    private val clock: () -> Long = SystemClock::elapsedRealtime,
    private val planDispatcher: CoroutineDispatcher = Dispatchers.Default,
) {
    private val _video = MutableStateFlow<VideoPlayback?>(null)
    val video: StateFlow<VideoPlayback?> = _video.asStateFlow()

    private var ticket = 0L
    private var latestPick = 0L
    private var sessionId = 0L
    // Last successful PUT in this session, including stale picks. StreamSelection encodes off as 0 on the wire.
    private var persisted: StreamSelection? = null
    private var applyJob: Job? = null
    private val saving = Mutex()

    /**
     * Embedded subtitle streams of the tracked item this device could not render on direct play,
     * so a re-plan at Original keeps burning them instead of silently dropping them. Learned when
     * a pick on direct play finds no decodable track, when one opens burned at Original, or when
     * direct play loads with one selected (see [applyOnLoad]). Subtitle files the player cannot
     * side-load need no entry: the planner always burns them.
     */
    private var burnRequired: Set<Long> = emptySet()

    /** Tracks [playback], which was just loaded (null when no on-demand video plays). Picks in flight go stale. */
    fun track(playback: VideoPlayback?) {
        sessionId++
        latestPick = ++ticket
        persisted = null
        burnRequired = emptySet()
        loaded(playback)
    }

    /** Only publish a selection once both PMS and the player have accepted it. */
    suspend fun select(request: TrackRequest, online: Boolean): String? {
        if (_video.value == null || request is TrackRequest.Player) {
            playerOnly(request)
            return null
        }
        val mine = ++ticket
        latestPick = mine
        return saving.withLock {
            if (mine != ticket) return@withLock null
            val current = _video.value ?: return@withLock null
            val part = current.item.firstPart
            val canSave = online && current.server != null && part?.id != null && !current.entry.nowPlaying.local
            fun decide() = TrackSwitching.decide(request, current.transport, part, engine.tracks.value, canSave)
            val decision = decide()
            val next = TrackSwitching.selection(request, current.selection) ?: return@withLock null
            // A quality barrier waits for an in-place pick already saving. A newer track pick
            // always replaces it, and only the newest operation may start a new stream.
            fun stale() = mine != latestPick || (mine != ticket && decision !is TrackSwitch.Native)
            val saveError = if (canSave && decision !is TrackSwitch.Unavailable) persist(current, next) else null
            if (stale()) return@withLock null
            val failure = if (saveError != null) {
                "Could not switch tracks: $saveError The current track keeps playing."
            } else {
                // Media3 may have refreshed the track groups while PMS was saving.
                val latest = if (decision is TrackSwitch.Native) decide() else decision
                applySelection(current.copy(item = current.item.withSelection(next)), latest, mine)
            }
            if (failure == null || stale()) return@withLock null
            val warning = if (canSave) reconcile(current) else null
            when {
                stale() -> null
                warning != null -> "$failure $warning"
                else -> failure
            }
        }
    }

    private suspend fun applySelection(proposed: VideoPlayback, decision: TrackSwitch, mine: Long): String? =
        when (decision) {
            is TrackSwitch.Native -> {
                val failure = applyToPlayer { perform(decision.action) }
                if (failure == null) _video.value = proposed
                failure
            }
            is TrackSwitch.Replan -> reload(proposed, decision.burnSubtitles, mine)
            is TrackSwitch.Unavailable -> decision.message
        }

    /** The same FIFO mutex orders picks, restores and quality changes, even across item resets. */
    suspend fun changeQuality(quality: PlaybackQuality, online: Boolean): String? {
        val current = _video.value ?: return null
        if (current.entry.nowPlaying.local) return null
        if (!online || current.server == null) return TrackSwitching.NEEDS_SERVER
        val mine = ++ticket
        return saving.withLock {
            if (mine != ticket) return@withLock null
            val now = _video.value ?: return@withLock null
            val warning = reconcile(now)
            if (mine != ticket) return@withLock null
            if (warning != null) return@withLock "Quality is unchanged. $warning"
            // At Original a transcode only burns a subtitle the player could not render itself.
            val subtitle = now.selection.subtitleStreamId
            reload(now.copy(quality = quality), subtitle != null && subtitle in burnRequired, mine)
        }
    }

    /** Plan off the player thread. Only a current plan can replace the playing session. */
    private suspend fun reload(playback: VideoPlayback, burnSubtitles: Boolean, mine: Long): String? {
        val server = playback.server ?: return TrackSwitching.NEEDS_SERVER
        val planned = withContext(planDispatcher) {
            PlaybackPlanner.plan(identity, server, playback.item, decoders, 0, Viewport(1f, 1f), playback.quality, burnSubtitles, newSession)
        }
        if (mine != ticket) return null
        val intent = when (planned) {
            is PlexResult.Err -> return "${planned.error.message} The current stream keeps playing."
            is PlexResult.Ok -> planned.value
        }
        val active = engine.status.value as? PlaybackStatus.Active
        val positionMs = active?.takeIf { it.nowPlaying.ratingKey == playback.item.ratingKey }?.positionAt(clock()) ?: 0
        val entry = playback.entry.copy(intent = intent)
        val queue = listOf(entry)
        val failure = applyToPlayer { engine.load(queue, 0, positionMs, autoPlay = active?.paused == false) }
        if (failure != null) return failure
        transcodes.replace(server, queue, 0)
        loaded(playback.copy(entry = entry))
        return null
    }

    private fun applyToPlayer(action: () -> Unit): String? = try {
        action()
        when (val status = engine.status.value) {
            is PlaybackStatus.Failed -> status.message
            is PlaybackStatus.Active -> status.error
            PlaybackStatus.Idle -> null
        }
    } catch (cancelled: CancellationException) {
        throw cancelled
    } catch (_: IllegalStateException) {
        "The player is unavailable. Try again."
    } catch (_: IllegalArgumentException) {
        "The player rejected the stream. Check the selected tracks and try again."
    }

    private fun loaded(playback: VideoPlayback?) {
        _video.value = playback
        val burned = (playback?.transport as? Transport.Transcode)?.burnedSubtitleStreamId
        if (burned != null && playback.quality == PlaybackQuality.Original) burnRequired = burnRequired + burned
        applyOnLoad()
    }

    /** Drain an issued PUT even when its caller is cancelled, before releasing the FIFO mutex. */
    private suspend fun persist(current: VideoPlayback, selection: StreamSelection): String? {
        val server = current.server ?: return TrackSwitching.NEEDS_SERVER
        val partId = current.item.firstPart?.id ?: return TrackSwitching.NEEDS_SERVER
        val session = sessionId
        val saved = withContext(NonCancellable) { library.selectStreams(server, partId, selection) }
        if (saved is PlexResult.Ok && session == sessionId) persisted = selection
        currentCoroutineContext().ensureActive()
        return (saved as? PlexResult.Err)?.error?.message
    }

    private suspend fun reconcile(current: VideoPlayback): String? {
        val committed = current.selection
        if (persisted == null || persisted == committed) return null
        val failure = persist(current, committed) ?: return null
        return "Could not sync the playing tracks with Plex. $failure Please try again."
    }

    /**
     * Re-applies the selection once the player lists the new stream's tracks. When direct play
     * lists no decodable track for the selected embedded subtitle, the stream is re-planned once
     * with it burned; [burnRequired] keeps that from repeating for the same subtitle.
     */
    private fun applyOnLoad() {
        applyJob?.cancel()
        val loaded = _video.value ?: return
        applyJob = scope.launch {
            val tracks = engine.tracks.first { it.audio.isNotEmpty() || it.subtitles.isNotEmpty() }
            val now = _video.value?.takeIf { it.entry == loaded.entry } ?: return@launch
            val undecodable = TrackSwitching.undecodableSubtitle(now.transport, now.item.firstPart, tracks)
            if (undecodable != null && undecodable !in burnRequired && now.server != null && !now.entry.nowPlaying.local) {
                val mine = ticket
                val replanned = saving.withLock {
                    // A pick or quality change may have replaced the stream while the lock was held.
                    val current = _video.value?.takeIf { it.entry == loaded.entry } ?: return@withLock true
                    if (mine != ticket || current.selection != now.selection) return@withLock true
                    if (persisted != null && persisted != current.selection) return@withLock false
                    reload(current, burnSubtitles = true, mine) == null
                }
                if (replanned) return@launch
            }
            // Without a burned stream, direct play keeps the rest of the selection.
            TrackSwitching.onLoad(now.transport, now.item.firstPart, tracks).forEach(::perform)
        }
    }

    private fun playerOnly(request: TrackRequest) = when (request) {
        is TrackRequest.Player -> engine.selectTrack(request.option)
        TrackRequest.SubtitlesOff -> engine.disableSubtitles()
        is TrackRequest.Audio, is TrackRequest.Subtitle -> Unit
    }

    private fun perform(action: PlayerTrackAction) = when (action) {
        is PlayerTrackAction.Select -> engine.selectTrack(action.option)
        PlayerTrackAction.DisableSubtitles -> engine.disableSubtitles()
    }
}
