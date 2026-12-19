package gg.multiplex.android.playback

import android.os.SystemClock
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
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
    val selection: StreamSelection get() = StreamSelection.of(item.firstPart)
}

/**
 * Applies audio, subtitle and quality changes to the playing video. Choices are saved on the
 * server (`PUT /library/parts/{id}`); the player switches in place when it can, otherwise the
 * stream is re-planned at the current position with a fresh transcode session, after the save,
 * since the transcoder reads it. A monotonic ticket lets only the newest pick apply.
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
) {
    private val _video = MutableStateFlow<VideoPlayback?>(null)
    val video: StateFlow<VideoPlayback?> = _video.asStateFlow()

    private var ticket = 0L
    private var applyJob: Job? = null
    private val saving = Mutex()

    /** Tracks [playback], which was just loaded (null when no on-demand video plays). Picks in flight go stale. */
    fun track(playback: VideoPlayback?) {
        ticket++
        _video.value = playback
        applyOnLoad()
    }

    /** Applies [request]. Returns a user-facing problem, or null when applied or superseded by a newer pick. */
    suspend fun select(request: TrackRequest, online: Boolean): String? {
        val current = _video.value ?: return run {
            playerOnly(request)
            null
        }
        val mine = ++ticket
        val part = current.item.firstPart
        val canReplan = online && current.server != null && part?.id != null && !current.entry.nowPlaying.local
        val next = TrackSwitching.selection(request, current.selection)
        return when (val decision = TrackSwitching.decide(request, current.transport, part, engine.tracks.value, canReplan)) {
            is TrackSwitch.Unavailable -> decision.message
            is TrackSwitch.Native -> {
                perform(decision.action)
                if (next == null) return null
                _video.value = current.copy(item = current.item.withSelection(next))
                save(mine, current, next, online)?.let { "Switched on this device, but the choice was not saved: $it" }
            }
            is TrackSwitch.Replan -> {
                val failure = next?.let { save(mine, current, it, online) }
                when {
                    mine != ticket -> null
                    failure != null -> "Could not switch tracks: $failure The current track keeps playing."
                    else -> reload(current.copy(item = next?.let(current.item::withSelection) ?: current.item), decision.burnSubtitles)
                }
            }
        }
    }

    /**
     * Re-plans the playing video at [quality] from the current position, keeping its selected
     * tracks: a transcode burns an embedded subtitle, direct play re-selects tracks in the player.
     */
    fun changeQuality(quality: PlaybackQuality, online: Boolean): String? {
        val current = _video.value ?: return null
        if (current.entry.nowPlaying.local) return null
        if (!online || current.server == null) return TrackSwitching.NEEDS_SERVER
        ticket++
        return reload(current.copy(quality = quality), burnSubtitles = false)
    }

    private fun reload(playback: VideoPlayback, burnSubtitles: Boolean): String? {
        val server = playback.server ?: return TrackSwitching.NEEDS_SERVER
        val planned = PlaybackPlanner.plan(identity, server, playback.item, decoders, 0, Viewport(1f, 1f), playback.quality, burnSubtitles, newSession)
        val intent = when (planned) {
            is PlexResult.Err -> return "${planned.error.message} The current stream keeps playing."
            is PlexResult.Ok -> planned.value
        }
        val active = engine.status.value as? PlaybackStatus.Active
        val positionMs = active?.takeIf { it.nowPlaying.ratingKey == playback.item.ratingKey }?.positionAt(clock()) ?: 0
        val entry = playback.entry.copy(intent = intent)
        // Replacing stops the old transcode session, so PMS frees it right away.
        transcodes.replace(server, listOf(entry), 0)
        engine.load(listOf(entry), 0, positionMs, autoPlay = active?.paused == false)
        track(playback.copy(entry = entry))
        return null
    }

    /** Saves [selection] unless a newer pick superseded it; returns the server's error message on failure. */
    private suspend fun save(mine: Long, current: VideoPlayback, selection: StreamSelection, online: Boolean): String? {
        val server = current.server ?: return null
        val partId = current.item.firstPart?.id ?: return null
        if (!online) return null
        return saving.withLock {
            if (mine != ticket) return@withLock null
            when (val saved = library.selectStreams(server, partId, selection)) {
                is PlexResult.Ok -> null
                is PlexResult.Err -> saved.error.message.takeIf { mine == ticket }
            }
        }
    }

    /** Re-applies the selection once the player lists the new stream's tracks. */
    private fun applyOnLoad() {
        applyJob?.cancel()
        val loaded = _video.value ?: return
        applyJob = scope.launch {
            val tracks = engine.tracks.first { it.audio.isNotEmpty() || it.subtitles.isNotEmpty() }
            val now = _video.value?.takeIf { it.entry == loaded.entry } ?: return@launch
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
