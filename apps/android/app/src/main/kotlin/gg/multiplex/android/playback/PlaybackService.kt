package gg.multiplex.android.playback

import android.app.PendingIntent
import android.content.Intent
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import androidx.annotation.OptIn
import androidx.core.net.toUri
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.MediaItem
import androidx.media3.common.PlaybackException
import androidx.media3.common.Player
import androidx.media3.common.VideoSize
import androidx.media3.common.text.Cue
import androidx.media3.common.text.CueGroup
import androidx.media3.common.util.UnstableApi
import androidx.media3.datasource.DataSpec
import androidx.media3.datasource.DefaultDataSource
import androidx.media3.datasource.DefaultHttpDataSource
import androidx.media3.datasource.HttpDataSource
import androidx.media3.datasource.ResolvingDataSource
import androidx.media3.exoplayer.DefaultLoadControl
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlaybackException
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.ScrubbingModeParameters
import androidx.media3.exoplayer.analytics.AnalyticsListener
import androidx.media3.exoplayer.source.LoadEventInfo
import androidx.media3.exoplayer.source.MediaLoadData
import androidx.media3.session.MediaSession
import androidx.media3.session.MediaSessionService
import androidx.media3.session.SessionCommand
import androidx.media3.session.SessionError
import androidx.media3.session.SessionResult
import com.google.common.util.concurrent.Futures
import com.google.common.util.concurrent.ListenableFuture
import gg.multiplex.android.MainActivity
import gg.multiplex.android.MultiplexApplication
import gg.multiplex.core.playback.FilmLength
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.StreamRecovery
import gg.multiplex.core.reach.ServerLoss
import kotlinx.coroutines.MainScope
import kotlinx.coroutines.cancel
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.map
import kotlinx.coroutines.launch

/**
 * In-process bridge for ExoPlayer signals that Media3's MediaController IPC does not relay
 * (text and bitmap cues, native video aspect ratio and which renderer failed), or only every few
 * seconds (how far it has buffered). Main thread only, like the player.
 */
internal object PlaybackCueBridge {
    private val _cues = MutableStateFlow<List<SubtitleCue>>(emptyList())
    val cues: StateFlow<List<SubtitleCue>> = _cues.asStateFlow()

    private val _videoAspectRatio = MutableStateFlow<Float?>(null)
    val videoAspectRatio: StateFlow<Float?> = _videoAspectRatio.asStateFlow()

    var bufferedPositionMs: (() -> Long)? = null

    /** Set while the player has nothing left to play and its server does not send more. */
    private val _waitsFor = MutableStateFlow<ServerLoss?>(null)
    val waitsFor: StateFlow<ServerLoss?> = _waitsFor.asStateFlow()

    fun publishWait(loss: ServerLoss?) {
        _waitsFor.value = loss
    }

    private val _failures = MutableSharedFlow<StreamFailure>(extraBufferCapacity = 1, onBufferOverflow = BufferOverflow.DROP_OLDEST)
    val failures: SharedFlow<StreamFailure> = _failures.asSharedFlow()

    fun publishFailure(failure: StreamFailure) {
        _failures.tryEmit(failure)
    }

    fun publishCues(lines: List<SubtitleCue>) {
        _cues.value = lines
    }

    fun publishVideoSize(size: VideoSize) {
        if (size.width > 0 && size.height > 0) {
            val ratio = (size.width * size.pixelWidthHeightRatio) / size.height
            if (ratio.isFinite() && ratio > 0f) _videoAspectRatio.value = ratio
        }
    }

    fun clear() {
        _cues.value = emptyList()
        _videoAspectRatio.value = null
        _waitsFor.value = null
    }
}

/**
 * Owns the one ExoPlayer and its MediaSession, so Music keeps playing in the background with
 * system media controls while the UI talks to it through a `MediaController`.
 */
@OptIn(UnstableApi::class)
class PlaybackService : MediaSessionService() {
    private val transcodes get() = (application as MultiplexApplication).graph.transcodes
    private var session: MediaSession? = null
    private val scope = MainScope()

    override fun onCreate() {
        super.onCreate()
        // FFmpeg audio hook: with EXTENSION_RENDERER_MODE_PREFER, Media3 reflectively loads
        // FfmpegAudioRenderer (TrueHD, DTS, ...) ahead of platform decoders whenever the locally
        // built `media3-decoder-ffmpeg` module is on the classpath. Without it this is a no-op.
        val renderers = DefaultRenderersFactory(this)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_PREFER)
            .setEnableDecoderFallback(true)
        val http = DefaultHttpDataSource.Factory()
        val places = QueuedPlaces()
        val openings = Openings(places)
        val recovery = StreamRecovery(SystemClock::elapsedRealtime)
        val sources = ResolvingDataSource.Factory(DefaultDataSource.Factory(this, http)) { spec ->
            recovery.opensInMs.let { if (it > 0) throw TooSoon(it) }
            spec.withUri(openings.of(spec.uri)).also { decide(http, it) }
        }
        val main = Handler(Looper.getMainLooper())
        var onLoss = {}
        val player = ExoPlayer.Builder(this, renderers)
            .setMediaSourceFactory(
                StreamSources(sources) { item ->
                    PatientLoads(recovery, item.localConfiguration?.uri, item.localConfiguration?.subtitleConfigurations.orEmpty().map { it.uri }.toSet()) { main.post { onLoss() } }
                },
            )
            // [recovery] gives up before this does.
            .setStuckBufferingDetectionTimeoutMs((StreamRecovery.PATIENCE_MS + 60_000).toInt())
            // Without the keyframe before the playhead, a skip to a place before the next one can decode
            // nothing, and the player would throw its buffer away and load it again.
            .setLoadControl(DefaultLoadControl.Builder().setBackBuffer(0, true).build())
            .setAudioAttributes(AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build(), true)
            .setHandleAudioBecomingNoisy(true)
            .setWakeMode(C.WAKE_MODE_NETWORK)
            .build()
        // A hold keeps every track, and goes on from the very picture it stood at.
        player.scrubbingModeParameters = ScrubbingModeParameters.Builder().setDisabledTrackTypes(emptySet()).build()
        val foreseen = ForeseenPlayer(player, openings)
        fun tellWait() {
            when (player.playbackState) {
                Player.STATE_BUFFERING -> if (player.totalBufferedDuration < NOTHING_LEFT_MS) recovery.ranOut()
                Player.STATE_READY -> recovery.plays()
            }
            PlaybackCueBridge.publishWait(recovery.waitsFor.takeIf { player.playbackState == Player.STATE_BUFFERING })
        }
        onLoss = ::tellWait
        openings.follow(player)
        // Also when it is back: only now does it begin to need its time.
        scope.launch { (application as MultiplexApplication).graph.servers.known.map { it.gone.isNotEmpty() }.distinctUntilChanged().drop(1).collect { recovery.serverAway() } }
        player.addAnalyticsListener(object : AnalyticsListener {
            override fun onLoadCompleted(eventTime: AnalyticsListener.EventTime, loadEventInfo: LoadEventInfo, mediaLoadData: MediaLoadData) {
                recovery.flows(piece = mediaLoadData.dataType == C.DATA_TYPE_MEDIA)
                tellWait()
            }
        })
        player.addListener(object : Player.Listener {
            override fun onCues(cueGroup: CueGroup) {
                PlaybackCueBridge.publishCues(
                    cueGroup.cues.mapNotNull { cue ->
                        val bitmap = cue.bitmap
                        if (bitmap != null) {
                            SubtitleCue.Image(bitmap, geometry(cue))
                        } else {
                            cue.text?.toString()?.trim()?.takeIf(String::isNotEmpty)?.let(SubtitleCue::Text)
                        }
                    },
                )
            }

            override fun onMediaItemTransition(mediaItem: MediaItem?, reason: Int) {
                transcodes.transition(mediaItem?.mediaId)
                recovery.reset()
                tellWait()
                if (mediaItem == null) return
                places.enter(mediaItem.mediaId, mediaItem.placeMs, loaded = reason == Player.MEDIA_ITEM_TRANSITION_REASON_PLAYLIST_CHANGED)?.let(player::seekTo)
            }

            override fun onPlayerError(error: PlaybackException) {
                val refused = generateSequence<Throwable>(error) { it.cause }
                    .filterIsInstance<HttpDataSource.InvalidResponseCodeException>().firstOrNull()
                if (recovery.reopens(refused?.responseCode, serverLoss(error))) {
                    // The player keeps its position and whether it was paused.
                    player.prepare()
                    return
                }
                val stream = player.currentMediaItem?.localConfiguration ?: return
                val renderer = (error as? ExoPlaybackException)?.takeIf { it.type == ExoPlaybackException.TYPE_RENDERER }
                val fault = StreamFailure.fault(error.errorCode, renderer?.let { player.getRendererType(it.rendererIndex) })
                PlaybackCueBridge.publishFailure(StreamFailure(stream.uri.toString(), fault))
            }

            override fun onPlaybackStateChanged(playbackState: Int) {
                if (playbackState == Player.STATE_ENDED && FilmLength.isCut(player.currentPosition, player.currentMediaItem?.filmMs) && recovery.reopensDropped()) foreseen.reopen()
                // Read from the player: a stream reopened in `onPlayerError` is no longer idle, and
                // stopping its session here would end the one just started under the same ID.
                when (player.playbackState) {
                    Player.STATE_ENDED, Player.STATE_IDLE -> transcodes.stop()
                    Player.STATE_BUFFERING -> transcodes.transition(player.currentMediaItem?.mediaId)
                }
                if (playbackState == Player.STATE_READY) recovery.goesOn()
                tellWait()
            }

            override fun onVideoSizeChanged(videoSize: VideoSize) {
                PlaybackCueBridge.publishVideoSize(videoSize)
            }
        })
        PlaybackCueBridge.bufferedPositionMs = player::getBufferedPosition
        // Tapping the media notification brings back the one activity, wherever it was left.
        val app = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        session = MediaSession.Builder(this, foreseen).setSessionActivity(app).setCallback(Commands(player) { recovery.reset(); foreseen.reopen() }).build()
    }

    /**
     * What our own controller asks beyond the usual. [HOLD] stands the picture still by the player's
     * scrubbing mode, in which it still counts as playing, here and in the system's media controls.
     * [REOPEN] asks the server for the stream now.
     */
    private inner class Commands(private val player: ExoPlayer, private val onReopen: () -> Unit) : MediaSession.Callback {
        override fun onConnect(session: MediaSession, controller: MediaSession.ControllerInfo): MediaSession.ConnectionResult {
            val commands = MediaSession.ConnectionResult.DEFAULT_SESSION_COMMANDS
            return MediaSession.ConnectionResult.AcceptedResultBuilder(session)
                .setAvailableSessionCommands(if (controller.packageName == packageName) commands.buildUpon().add(HOLD).add(REOPEN).build() else commands)
                .build()
        }

        override fun onCustomCommand(
            session: MediaSession,
            controller: MediaSession.ControllerInfo,
            customCommand: SessionCommand,
            args: Bundle,
        ): ListenableFuture<SessionResult> {
            when (customCommand) {
                HOLD -> player.isScrubbingModeEnabled = args.getBoolean(HELD)
                REOPEN -> onReopen()
                else -> return Futures.immediateFuture(SessionResult(SessionError.ERROR_NOT_SUPPORTED))
            }
            return Futures.immediateFuture(SessionResult(SessionResult.RESULT_SUCCESS))
        }
    }

    /** Runs on the loader thread before every stream opens, so retries and queued songs are covered too. */
    private fun decide(http: DefaultHttpDataSource.Factory, spec: DataSpec) {
        val url = PlaybackPlanner.decisionUrl(spec.uri.toString()) ?: return
        val request = http.createDataSource()
        try {
            request.open(DataSpec(url.toUri()))
        } finally {
            request.close()
        }
    }

    override fun onGetSession(controllerInfo: MediaSession.ControllerInfo): MediaSession? = session

    /** Image cue placement as Media3 decoded it, in fractions of the video frame. */
    private fun geometry(cue: Cue): CueGeometry {
        fun anchor(type: Int): CueAnchor? = when (type) {
            Cue.ANCHOR_TYPE_START -> CueAnchor.Start
            Cue.ANCHOR_TYPE_MIDDLE -> CueAnchor.Middle
            Cue.ANCHOR_TYPE_END -> CueAnchor.End
            else -> null
        }
        return CueGeometry(
            position = cue.position.takeIf { it != Cue.DIMEN_UNSET },
            positionAnchor = anchor(cue.positionAnchor) ?: CueAnchor.Middle,
            line = cue.line.takeIf { it != Cue.DIMEN_UNSET && cue.lineType == Cue.LINE_TYPE_FRACTION },
            lineAnchor = anchor(cue.lineAnchor) ?: CueAnchor.Start,
            width = cue.size.takeIf { it != Cue.DIMEN_UNSET },
            height = cue.bitmapHeight.takeIf { it != Cue.DIMEN_UNSET },
        )
    }

    override fun onTaskRemoved(rootIntent: Intent?) {
        val player = session?.player
        if (player == null || !player.playWhenReady || player.mediaItemCount == 0) stopSelf()
    }

    override fun onDestroy() {
        scope.cancel()
        transcodes.stop()
        PlaybackCueBridge.clear()
        PlaybackCueBridge.bufferedPositionMs = null
        session?.let {
            it.player.release()
            it.release()
        }
        session = null
        super.onDestroy()
    }

    internal companion object {
        val HOLD = SessionCommand("gg.multiplex.android.HOLD", Bundle.EMPTY)

        val REOPEN = SessionCommand("gg.multiplex.android.REOPEN", Bundle.EMPTY)

        /** Whether [HOLD] begins or ends one. */
        const val HELD = "held"

        /** Where a title goes on from, in its metadata's extras. */
        const val PLACE = "place"

        /** How long the film is, where a stream of it could be cut short. */
        const val FILM_LENGTH = "filmLength"

        /** With less than this ahead, a player that ran dry does not go on, so it waits for the server and not for its decoder. */
        const val NOTHING_LEFT_MS = DefaultLoadControl.DEFAULT_BUFFER_FOR_PLAYBACK_AFTER_REBUFFER_MS.toLong()
    }
}

/** Where the title goes on from once the queue gets to it. */
internal val MediaItem.placeMs: Long get() = mediaMetadata.extras?.getLong(PlaybackService.PLACE) ?: 0

internal val MediaItem.filmMs: Long? get() = mediaMetadata.extras?.getLong(PlaybackService.FILM_LENGTH)?.takeIf { it > 0 }
