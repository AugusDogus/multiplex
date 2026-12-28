package gg.multiplex.android.playback

import android.graphics.Bitmap
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.Skip
import gg.multiplex.core.syncplay.SyncplayAction
import gg.multiplex.core.syncplay.SyncplayStep
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow

/** What is loaded, for the transport, mini-player and media notification. */
data class NowPlaying(
    val ratingKey: String,
    val title: String,
    val subtitle: String?,
    val artworkUrl: String?,
    val track: MediaTrack,
    val live: Boolean,
    val local: Boolean = false,
)

data class QueueEntry(val intent: PlaybackIntent, val nowPlaying: NowPlaying)

sealed interface PlaybackStatus {
    data object Idle : PlaybackStatus
    data class Active(
        val nowPlaying: NowPlaying,
        val positionMs: Long,
        val durationMs: Long?,
        val paused: Boolean,
        val buffering: Boolean,
        val rate: Float,
        val hasNext: Boolean,
        /** `SystemClock.elapsedRealtime()` when [positionMs] was read from the player. */
        val sampledAtMs: Long,
        /** Why the player stopped, with recovery advice; null while playback is healthy. */
        val error: String? = null,
        /** The technical side of [error], shown only when asked for. */
        val errorDetails: String? = null,
        /** How far the player has buffered, on the same timeline as [positionMs]; defaults to nothing ahead. */
        val bufferedPositionMs: Long = positionMs,
        /** Whether the player still loads ahead. [bufferedPositionMs] is only told now and then, and no more once this ends. */
        val loading: Boolean = true,
        /** How far a live stream plays behind its broadcast. */
        val behindLiveMs: Long = 0,
        /** The nearest to live this stream has played, which is as near as a skip goes. */
        val nearestLiveMs: Long = behindLiveMs,
    ) : PlaybackStatus {
        /** The moment of the broadcast on screen at wall time [nowMs], which is [elapsedMs] on the clock of [sampledAtMs]. */
        fun broadcastAt(nowMs: Long, elapsedMs: Long): Long =
            nowMs - behindLiveAt(elapsedMs)

        /** [behindLiveMs] at [elapsedMs]: the broadcast goes on while the player is stopped. */
        private fun behindLiveAt(elapsedMs: Long): Long =
            behindLiveMs + if (paused || error != null) maxOf(0, elapsedMs - sampledAtMs) else 0

        /** [positionMs] projected to [nowMs] (same clock as [sampledAtMs]) while the playhead moves. */
        fun positionAt(nowMs: Long): Long =
            if (paused || buffering || error != null) positionMs else positionMs + (maxOf(0, nowMs - sampledAtMs) * rate).toLong()

        /**
         * Where [skip] lands from the playhead at [nowMs]; null for streams of unknown length. A live one
         * goes back to the oldest moment the server has, its position 0, and forward to as near live as it
         * has played; null when there is nowhere to go that way.
         */
        fun skipTarget(skip: Skip, nowMs: Long): Long? {
            val position = positionAt(nowMs)
            if (!nowPlaying.live) return durationMs?.let { skip.from(position, it) }
            val ahead = maxOf(0, behindLiveAt(nowMs) - nearestLiveMs)
            val room = if (skip == Skip.Back) position else ahead
            return if (room < LEAST_LIVE_SKIP_MS) null else skip.from(position, position + ahead)
        }
    }
    data class Failed(val message: String) : PlaybackStatus
}

/** Less than this on one side is nowhere to skip to: a live stream's end moves in steps. */
private const val LEAST_LIVE_SKIP_MS = 3_000L

enum class TrackType { Audio, Subtitle }

/** One track as the player sees it; [groupIndex]/[trackIndex] address it in the player. */
data class TrackOption(
    val type: TrackType,
    val groupIndex: Int,
    val trackIndex: Int,
    val label: String,
    val language: String?,
    val selected: Boolean,
    /** Codec or MIME subtype (`eac3`, `x-subrip`), used to tell same-named tracks apart. */
    val codec: String? = null,
    /** Whether this device can decode it; unsupported tracks are kept so they line up with Plex streams. */
    val supported: Boolean = true,
    /** The Plex stream id of a side-loaded subtitle file; null for tracks inside the media. */
    val sidecarStreamId: Long? = null,
    /** Order among this type's tracks inside the media (supported or not); null for side-loaded files. */
    val embeddedIndex: Int? = null,
    /** Audio channel count; null when unknown or not audio. */
    val channels: Int? = null,
    /** Flagged forced in the container (signs and foreign dialogue only). */
    val forced: Boolean = false,
    /** Flagged as describing music and sound (SDH / CC). */
    val hearingImpaired: Boolean = false,
)

/** Audio and subtitle tracks of the current item, including ones this device cannot decode. */
data class PlayerTracks(val audio: List<TrackOption>, val subtitles: List<TrackOption>) {
    val subtitlesOff: Boolean get() = subtitles.none { it.selected }

    companion object {
        val None = PlayerTracks(emptyList(), emptyList())
    }
}

/** One subtitle cue showing right now. */
sealed interface SubtitleCue {
    data class Text(val text: String) : SubtitleCue

    /** An image cue (PGS, VobSub, DVB) placed by [geometry] inside the video frame. */
    data class Image(val bitmap: Bitmap, val geometry: CueGeometry) : SubtitleCue
}

private val NoTracks: StateFlow<PlayerTracks> = MutableStateFlow(PlayerTracks.None)
private val NoCues: StateFlow<List<SubtitleCue>> = MutableStateFlow(emptyList())
private val NothingNext: StateFlow<List<NowPlaying>> = MutableStateFlow(emptyList())
private val NoAspectRatio: StateFlow<Float?> = MutableStateFlow(null)

/** The playback backend the UI drives: Media3 ExoPlayer behind a `MediaSession`. */
interface PlaybackEngine {
    val status: StateFlow<PlaybackStatus>

    fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean)

    /** Adds [entry] to the loaded queue, right after the current item when [next], else at the end. */
    fun enqueue(entry: QueueEntry, next: Boolean) = Unit

    /** What the loaded queue plays after the current item, in order. */
    val upNext: StateFlow<List<NowPlaying>> get() = NothingNext

    /** Plays the item [offset] places into [upNext]. */
    fun skipTo(offset: Int) = Unit

    /** Takes the item [offset] places into [upNext] out of the queue. */
    fun removeNext(offset: Int) = Unit
    fun play()
    fun pause()
    fun seekTo(positionMs: Long)
    fun setRate(rate: Double)
    fun skipNext()
    fun skipPrevious()
    fun stop()

    /** Audio and subtitle tracks of the loaded item. Backends without track control report none. */
    val tracks: StateFlow<PlayerTracks> get() = NoTracks

    fun selectTrack(option: TrackOption) = Unit

    fun disableSubtitles() = Unit

    /** Text and bitmap subtitle cues showing right now, top to bottom; empty when none are. */
    val cues: StateFlow<List<SubtitleCue>> get() = NoCues

    /** Display aspect ratio of the decoded video; null until the first frame size is known. */
    val videoAspectRatio: StateFlow<Float?> get() = NoAspectRatio

    /** Re-prepares the current item after a playback error, keeping its position. */
    fun retry() = Unit

    /** Video output. ExoPlayer renders into a `SurfaceView` for HDR and secure-path playback. */
    @Composable
    fun VideoSurface(modifier: Modifier)

    /** Executes an accepted SyncPlay arbitration step against this player. */
    fun apply(step: SyncplayStep) {
        if (!step.accepted) return
        when (val action = step.action) {
            is SyncplayAction.HardSeek -> {
                // The room's clock runs on past the end. Following it would replay the last instant forever.
                val active = status.value as? PlaybackStatus.Active
                val end = active?.durationMs?.minus(END_SLACK_MS)
                if (end != null && !action.paused && action.targetPositionMs >= end && active.positionMs >= end) return
                seekTo(action.targetPositionMs)
                if (action.paused) pause() else play()
                setRate(1.0)
            }
            is SyncplayAction.SoftNudge -> setRate(action.playbackRate)
            SyncplayAction.None -> setRate(step.machine.playbackRate)
            is SyncplayAction.Broadcast -> Unit
        }
    }
}

/** How close to its end a video counts as finished. */
internal const val END_SLACK_MS = 500L
