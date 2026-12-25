package gg.multiplex.android.playback

import android.content.Intent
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
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlaybackException
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.exoplayer.source.DefaultMediaSourceFactory
import androidx.media3.session.MediaSession
import androidx.media3.session.MediaSessionService
import gg.multiplex.android.MultiplexApplication
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.StreamRecovery
import kotlinx.coroutines.channels.BufferOverflow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * In-process bridge for ExoPlayer signals that Media3's MediaController IPC does not relay
 * (text and bitmap cues, native video aspect ratio and which renderer failed).
 */
internal object PlaybackCueBridge {
    private val _cues = MutableStateFlow<List<SubtitleCue>>(emptyList())
    val cues: StateFlow<List<SubtitleCue>> = _cues.asStateFlow()

    private val _videoAspectRatio = MutableStateFlow<Float?>(null)
    val videoAspectRatio: StateFlow<Float?> = _videoAspectRatio.asStateFlow()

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

    override fun onCreate() {
        super.onCreate()
        // FFmpeg audio hook: with EXTENSION_RENDERER_MODE_PREFER, Media3 reflectively loads
        // FfmpegAudioRenderer (TrueHD, DTS, ...) ahead of platform decoders whenever the locally
        // built `media3-decoder-ffmpeg` module is on the classpath. Without it this is a no-op.
        val renderers = DefaultRenderersFactory(this)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_PREFER)
            .setEnableDecoderFallback(true)
        val http = DefaultHttpDataSource.Factory()
        val sources = ResolvingDataSource.Factory(DefaultDataSource.Factory(this, http)) { spec -> spec.also { decide(http, it) } }
        val player = ExoPlayer.Builder(this, renderers)
            .setMediaSourceFactory(DefaultMediaSourceFactory(sources))
            .setAudioAttributes(AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build(), true)
            .setHandleAudioBecomingNoisy(true)
            .setWakeMode(C.WAKE_MODE_NETWORK)
            .build()
        val recovery = StreamRecovery(SystemClock::elapsedRealtime)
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
            }

            override fun onPlayerError(error: PlaybackException) {
                val refused = generateSequence<Throwable>(error) { it.cause }
                    .filterIsInstance<HttpDataSource.InvalidResponseCodeException>().firstOrNull()
                if (refused != null && recovery.reopens(refused.responseCode)) {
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
                // Read from the player: a stream reopened in `onPlayerError` is no longer idle, and
                // stopping its session here would end the one just started under the same ID.
                when (player.playbackState) {
                    Player.STATE_ENDED, Player.STATE_IDLE -> transcodes.stop()
                    Player.STATE_BUFFERING -> transcodes.transition(player.currentMediaItem?.mediaId)
                }
            }

            override fun onVideoSizeChanged(videoSize: VideoSize) {
                PlaybackCueBridge.publishVideoSize(videoSize)
            }
        })
        session = MediaSession.Builder(this, player).build()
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
        transcodes.stop()
        PlaybackCueBridge.clear()
        session?.let {
            it.player.release()
            it.release()
        }
        session = null
        super.onDestroy()
    }
}
