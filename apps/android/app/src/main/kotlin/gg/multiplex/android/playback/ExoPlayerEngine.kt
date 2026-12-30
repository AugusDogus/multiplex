package gg.multiplex.android.playback

import android.content.ComponentName
import android.content.Context
import android.os.Bundle
import android.os.SystemClock
import androidx.annotation.OptIn
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.core.content.ContextCompat
import androidx.core.net.toUri
import androidx.core.os.bundleOf
import androidx.media3.common.C
import androidx.media3.common.Format
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.MimeTypes
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.TrackSelectionOverride
import androidx.media3.common.Tracks
import androidx.media3.common.util.UnstableApi
import androidx.media3.session.MediaController
import androidx.media3.session.SessionToken
import androidx.media3.ui.compose.PlayerSurface
import androidx.media3.ui.compose.SURFACE_TYPE_SURFACE_VIEW
import gg.multiplex.core.playback.FilmLength
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.SubtitleSidecar
import com.google.common.util.concurrent.ListenableFuture
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.combine
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.Locale
import java.util.concurrent.CancellationException
import java.util.concurrent.ExecutionException

/**
 * Media3 ExoPlayer through a `MediaController` bound to [PlaybackService]. HLS items are tagged
 * `application/x-mpegURL` so the HLS source is used even with `?waitForSegments=1` query strings.
 * Plans start HLS at offset 0 and the player starts at the resume point, so positions are always absolute
 * media-timeline positions and backward seeks before the resume point stay inside the playlist. The
 * server is told of that point when the stream opens, see [Openings].
 */
class ExoPlayerEngine(private val context: Context) : PlaybackEngine {
    private val _status = MutableStateFlow<PlaybackStatus>(PlaybackStatus.Idle)
    override val status: StateFlow<PlaybackStatus> = _status.asStateFlow()

    private val _tracks = MutableStateFlow(PlayerTracks.None)
    override val tracks: StateFlow<PlayerTracks> = _tracks.asStateFlow()

    private val _upNext = MutableStateFlow<List<NowPlaying>>(emptyList())
    override val upNext: StateFlow<List<NowPlaying>> = _upNext.asStateFlow()

    override val cues: StateFlow<List<SubtitleCue>> = PlaybackCueBridge.cues

    override val videoAspectRatio: StateFlow<Float?> = PlaybackCueBridge.videoAspectRatio

    override val failures: Flow<StreamFailure> = PlaybackCueBridge.failures

    private val controller = MutableStateFlow<Player?>(null)
    private val pending = ArrayDeque<(Player) -> Unit>()
    private var queue: List<QueueEntry> = emptyList()

    /** The nearest to live the loaded channel has played. */
    private var nearestLiveMs = Long.MAX_VALUE
    private var future: ListenableFuture<MediaController>? = null

    /** Whether the playhead is moving; position sampling runs while it is. */
    private val playing = MutableStateFlow(false)

    /** Whether the player is filling its buffer; sampled too, so a paused room seat sees its buffer grow. */
    private val loading = MutableStateFlow(false)

    private val listener = object : Player.Listener {
        override fun onEvents(player: Player, events: Player.Events) = publish(player)

        override fun onIsPlayingChanged(isPlaying: Boolean) {
            playing.value = isPlaying
        }

        override fun onIsLoadingChanged(isLoading: Boolean) {
            loading.value = isLoading
        }

        override fun onTracksChanged(tracks: Tracks) {
            _tracks.value = tracks.toPlayerTracks()
        }
    }

    fun connect() {
        if (future != null) return
        val building = MediaController.Builder(context, SessionToken(context, ComponentName(context, PlaybackService::class.java))).buildAsync()
        future = building
        building.addListener(
            {
                if (building.isCancelled) return@addListener
                try {
                    val player = building.get()
                    player.addListener(listener)
                    controller.value = player
                    while (pending.isNotEmpty()) pending.removeFirst().invoke(player)
                } catch (e: ExecutionException) {
                    _status.value = PlaybackStatus.Failed("The player could not start. Close and reopen Multiplex to try again.")
                } catch (_: CancellationException) {
                    // Released while still connecting; there is no controller to keep.
                }
            },
            ContextCompat.getMainExecutor(context),
        )
    }

    /** Releases the controller, or cancels it if it is still connecting. */
    fun release() {
        controller.value?.removeListener(listener)
        controller.value = null
        pending.clear()
        playing.value = false
        loading.value = false
        future?.let(MediaController::releaseFuture)
        future = null
    }

    private fun withPlayer(block: (Player) -> Unit) {
        val player = controller.value
        if (player != null) block(player) else pending.addLast(block)
    }

    private fun publish(player: Player) {
        val entry = queue.getOrNull(player.currentMediaItemIndex)
        _upNext.value = queue.drop(player.currentMediaItemIndex + 1).map { it.nowPlaying }
        if (entry == null) {
            if (_status.value !is PlaybackStatus.Failed) _status.value = PlaybackStatus.Idle
            return
        }
        // The player forgets the length for a moment after a seek, and with it would go the bar and the skip buttons.
        val known = (_status.value as? PlaybackStatus.Active)?.takeIf { it.nowPlaying.ratingKey == entry.nowPlaying.ratingKey }?.durationMs
        // A stream cut short would pass for the whole film, and its end for the end.
        val length = player.duration.takeIf { it > 0 }?.let { if (FilmLength.isCut(it, entry.filmMs)) entry.filmMs else it }
        val duration = (length ?: known).takeIf { !entry.nowPlaying.live }
        val isCut = player.playbackState == Player.STATE_ENDED && FilmLength.isCut(player.currentPosition, entry.filmMs)
        val behindLive = if (entry.nowPlaying.live) player.behindLiveMs() else 0
        if (player.isPlaying) nearestLiveMs = minOf(nearestLiveMs, maxOf(LIVE_SLACK_MS, behindLive))
        _status.value = PlaybackStatus.Active(
            nowPlaying = entry.nowPlaying,
            positionMs = player.currentPosition,
            durationMs = duration,
            paused = !player.playWhenReady || player.playbackState == Player.STATE_ENDED,
            buffering = player.playbackState == Player.STATE_BUFFERING,
            rate = player.playbackParameters.speed,
            hasNext = player.hasNextMediaItem(),
            sampledAtMs = SystemClock.elapsedRealtime(),
            error = player.playerError?.let(::describe) ?: PlaybackProblem.LostConnection.takeIf { isCut },
            errorDetails = player.playerError?.let { "${it.errorCodeName}: ${it.cause?.message ?: it.message}" },
            // Only a prepared player (`STATE_READY` / `STATE_ENDED`) can play what it buffered.
            bufferedPositionMs = when (player.playbackState) {
                Player.STATE_READY, Player.STATE_ENDED -> PlaybackCueBridge.bufferedPositionMs?.invoke() ?: player.bufferedPosition
                else -> player.currentPosition
            },
            loading = player.isLoading,
            held = player.playbackSuppressionReason == Player.PLAYBACK_SUPPRESSION_REASON_SCRUBBING,
            behindLiveMs = behindLive,
            waitsFor = PlaybackCueBridge.waitsFor.value,
            // Until it plays it has nowhere to go but back.
            nearestLiveMs = if (nearestLiveMs == Long.MAX_VALUE) behindLive else nearestLiveMs,
        )
    }

    /** By the stream's own clock, or from its newest video when it carries none. */
    private fun Player.behindLiveMs(): Long {
        val offset = currentLiveOffset.takeIf { it != C.TIME_UNSET }
            ?: duration.takeIf { it != C.TIME_UNSET }?.minus(currentPosition)
        return offset?.coerceAtLeast(0) ?: 0
    }

    override fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean) {
        PlaybackCueBridge.clear()
        // The old item's tracks must never be mistaken for the new one's while it prepares.
        _tracks.value = PlayerTracks.None
        val first = queue.getOrNull(startIndex)?.intent
        val seekMs = if (first is PlaybackIntent.Hls && first.live) 0 else startMs
        val items = queue.map { it.toMediaItem() }
        withPlayer { player ->
            // Track choices belong to one item; never carry an override into the next.
            player.trackSelectionParameters = player.trackSelectionParameters.buildUpon()
                .clearOverrides()
                .setTrackTypeDisabled(C.TRACK_TYPE_TEXT, false)
                .build()
            this.queue = queue
            nearestLiveMs = Long.MAX_VALUE
            player.setMediaItems(items, startIndex, seekMs)
            player.prepare()
            player.playWhenReady = autoPlay
            publish(player)
        }
    }

    override fun enqueue(entry: QueueEntry, next: Boolean) = withPlayer { player ->
        if (queue.isEmpty()) return@withPlayer
        val index = if (next) (player.currentMediaItemIndex + 1).coerceAtMost(queue.size) else queue.size
        queue = queue.toMutableList().apply { add(index, entry) }
        player.addMediaItem(index, entry.toMediaItem())
        publish(player)
    }

    override fun skipTo(offset: Int) = withPlayer { player ->
        val index = player.currentMediaItemIndex + 1 + offset
        if (index in queue.indices) player.seekToDefaultPosition(index)
    }

    override fun removeNext(offset: Int) = withPlayer { player ->
        val index = player.currentMediaItemIndex + 1 + offset
        if (index !in queue.indices) return@withPlayer
        queue = queue.toMutableList().apply { removeAt(index) }
        player.removeMediaItem(index)
        publish(player)
    }

    override fun play() = withPlayer { it.play() }

    override fun pause() = withPlayer { it.pause() }

    /** By index, because a plain seek is dropped while a stream still opens and nothing says yet that it can seek. */
    override fun seekTo(positionMs: Long) = withPlayer { it.seekTo(it.currentMediaItemIndex, maxOf(0, positionMs)) }

    override fun setRate(rate: Double) = withPlayer { it.setPlaybackSpeed(rate.toFloat()) }

    override fun hold(held: Boolean) = withPlayer { player ->
        (player as? MediaController)?.sendCustomCommand(PlaybackService.HOLD, bundleOf(PlaybackService.HELD to held))
    }

    override fun skipNext() = withPlayer { it.seekToNextMediaItem() }

    override fun skipPrevious() = withPlayer { it.seekToPrevious() }

    override fun stop() = withPlayer {
        it.stop()
        it.clearMediaItems()
        queue = emptyList()
        _upNext.value = emptyList()
        _status.value = PlaybackStatus.Idle
        _tracks.value = PlayerTracks.None
        PlaybackCueBridge.clear()
    }

    override fun retry() = withPlayer {
        (it as? MediaController)?.sendCustomCommand(PlaybackService.REOPEN, Bundle.EMPTY)
        it.play()
    }

    override fun selectTrack(option: TrackOption) = withPlayer { player ->
        val group = player.currentTracks.groups.getOrNull(option.groupIndex) ?: return@withPlayer
        if (option.trackIndex !in 0 until group.length) return@withPlayer
        player.trackSelectionParameters = player.trackSelectionParameters.buildUpon()
            .setTrackTypeDisabled(group.type, false)
            .setOverrideForType(TrackSelectionOverride(group.mediaTrackGroup, option.trackIndex))
            .build()
    }

    override fun disableSubtitles() = withPlayer { player ->
        PlaybackCueBridge.publishCues(emptyList())
        player.trackSelectionParameters = player.trackSelectionParameters.buildUpon()
            .setTrackTypeDisabled(C.TRACK_TYPE_TEXT, true)
            .build()
    }

    @OptIn(UnstableApi::class)
    @Composable
    override fun VideoSurface(modifier: Modifier) {
        val player by controller.collectAsState()
        val aspectRatio by PlaybackCueBridge.videoAspectRatio.collectAsState()
        BoxWithConstraints(modifier = modifier, contentAlignment = Alignment.Center) {
            val surfaceModifier = aspectRatio?.let { ratio ->
                if (maxWidth / maxHeight > ratio) Modifier.fillMaxHeight().aspectRatio(ratio)
                else Modifier.fillMaxWidth().aspectRatio(ratio)
            } ?: Modifier.fillMaxSize()
            PlayerSurface(player = player, modifier = surfaceModifier, surfaceType = SURFACE_TYPE_SURFACE_VIEW)
        }
    }

    /** Samples the playhead and buffer for transport, mini-player and room readiness while playing or buffering. */
    suspend fun samplePositions() {
        combine(playing, loading, PlaybackCueBridge.waitsFor) { isPlaying, isLoading, waitsFor -> (isPlaying || isLoading) to waitsFor }.collectLatest { (sampling, _) ->
            controller.value?.let(::publish)
            while (sampling) {
                delay(POSITION_SAMPLE_MS)
                controller.value?.let(::publish)
            }
        }
    }

    private fun QueueEntry.toMediaItem(): MediaItem {
        val metadata = MediaMetadata.Builder()
            .setTitle(nowPlaying.title)
            .setArtist(nowPlaying.subtitle)
            .setArtworkUri(nowPlaying.artworkUrl?.toUri())
            .setExtras(Bundle().apply { putLong(PlaybackService.PLACE, placeMs); putLong(PlaybackService.FILM_LENGTH, filmMs ?: 0) })
            .build()
        val builder = MediaItem.Builder().setMediaId(nowPlaying.ratingKey).setMediaMetadata(metadata)
        return when (val i = intent) {
            is PlaybackIntent.Direct -> builder.setUri(i.url).setSubtitleConfigurations(i.subtitles.map(::sidecar)).build()
            is PlaybackIntent.Hls -> builder.setMediaId(i.transcodeSession ?: nowPlaying.ratingKey).setUri(i.url).setMimeType(MimeTypes.APPLICATION_M3U8)
                .setSubtitleConfigurations(i.subtitles.map(::sidecar))
                .apply { if (i.live) setLiveConfiguration(MediaItem.LiveConfiguration.Builder().build()) }
                .build()
            is PlaybackIntent.Image -> builder.setUri(i.url).build()
        }
    }

    private companion object {
        const val POSITION_SAMPLE_MS = 250L

        /** Nearer than this to its end, a live stream would run dry. */
        const val LIVE_SLACK_MS = 1_000L

        /** A Plex sidecar subtitle as a side-loaded track, labeled and flagged the way Plex reports it. */
        fun sidecar(subtitle: SubtitleSidecar): MediaItem.SubtitleConfiguration {
            val flags = (if (subtitle.selected) C.SELECTION_FLAG_DEFAULT else 0) or (if (subtitle.forced) C.SELECTION_FLAG_FORCED else 0)
            return MediaItem.SubtitleConfiguration.Builder(subtitle.url.toUri())
                .setId("plex-subtitle-${subtitle.streamId}")
                .setMimeType(subtitle.mimeType)
                .setLanguage(subtitle.language)
                .setLabel(subtitle.label)
                .setSelectionFlags(flags)
                .build()
        }

        fun describe(error: PlaybackException): PlaybackProblem = when (error.errorCode) {
            PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_FAILED, PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_TIMEOUT -> PlaybackProblem.LostConnection
            PlaybackException.ERROR_CODE_IO_BAD_HTTP_STATUS, PlaybackException.ERROR_CODE_IO_FILE_NOT_FOUND -> PlaybackProblem.Refused
            else -> PlaybackProblem.CannotPlay
        }

        fun Tracks.toPlayerTracks(): PlayerTracks {
            fun options(type: TrackType, trackType: Int): List<TrackOption> {
                var embedded = 0
                return groups.withIndex().filter { it.value.type == trackType }.flatMap { (groupIndex, group) ->
                    (0 until group.length).map { trackIndex ->
                        val format = group.getTrackFormat(trackIndex)
                        val language = format.language?.takeIf { it != C.LANGUAGE_UNDETERMINED }
                        val sidecar = sidecarStreamId(format.id)
                        TrackOption(
                            type = type,
                            groupIndex = groupIndex,
                            trackIndex = trackIndex,
                            label = format.label ?: language?.let { Locale.forLanguageTag(it).displayLanguage.ifBlank { it } } ?: "Track ${trackIndex + 1}",
                            language = language,
                            selected = group.isTrackSelected(trackIndex),
                            codec = format.codecs ?: format.sampleMimeType?.substringAfter('/'),
                            supported = group.isTrackSupported(trackIndex),
                            sidecarStreamId = sidecar,
                            embeddedIndex = if (sidecar == null) embedded++ else null,
                            channels = format.channelCount.takeIf { it != Format.NO_VALUE },
                            forced = (format.selectionFlags and C.SELECTION_FLAG_FORCED) != 0,
                            hearingImpaired = (format.roleFlags and C.ROLE_FLAG_DESCRIBES_MUSIC_AND_SOUND) != 0,
                        )
                    }
                }
            }
            return PlayerTracks(options(TrackType.Audio, C.TRACK_TYPE_AUDIO), options(TrackType.Subtitle, C.TRACK_TYPE_TEXT))
        }

        private val SIDECAR_ID = Regex("""plex-subtitle-(\d+)$""")

        /** The Plex stream id in a side-loaded subtitle's id (`plex-subtitle-12`, or `1:plex-subtitle-12` once merged). */
        fun sidecarStreamId(id: String?): Long? = id?.let { SIDECAR_ID.find(it) }?.groupValues?.get(1)?.toLongOrNull()
    }
}
