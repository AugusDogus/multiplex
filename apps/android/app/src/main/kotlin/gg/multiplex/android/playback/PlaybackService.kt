package gg.multiplex.android.playback

import android.content.Intent
import androidx.annotation.OptIn
import androidx.media3.common.AudioAttributes
import androidx.media3.common.C
import androidx.media3.common.Player
import androidx.media3.common.VideoSize
import androidx.media3.common.text.CueGroup
import androidx.media3.common.util.UnstableApi
import androidx.media3.exoplayer.DefaultRenderersFactory
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.session.MediaSession
import androidx.media3.session.MediaSessionService
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow

/**
 * In-process bridge for ExoPlayer signals that Media3's MediaController IPC does not relay
 * (subtitle cue text and native video aspect ratio).
 */
internal object PlaybackCueBridge {
    private val _cues = MutableStateFlow<List<String>>(emptyList())
    val cues: StateFlow<List<String>> = _cues.asStateFlow()

    private val _videoAspectRatio = MutableStateFlow<Float?>(null)
    val videoAspectRatio: StateFlow<Float?> = _videoAspectRatio.asStateFlow()

    fun publishCues(lines: List<String>) {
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
    private var session: MediaSession? = null

    override fun onCreate() {
        super.onCreate()
        // FFmpeg audio hook: with EXTENSION_RENDERER_MODE_PREFER, Media3 reflectively loads
        // FfmpegAudioRenderer (TrueHD, DTS, ...) ahead of platform decoders whenever the locally
        // built `media3-decoder-ffmpeg` module is on the classpath. Without it this is a no-op.
        val renderers = DefaultRenderersFactory(this)
            .setExtensionRendererMode(DefaultRenderersFactory.EXTENSION_RENDERER_MODE_PREFER)
            .setEnableDecoderFallback(true)
        val player = ExoPlayer.Builder(this, renderers)
            .setAudioAttributes(AudioAttributes.Builder().setUsage(C.USAGE_MEDIA).setContentType(C.AUDIO_CONTENT_TYPE_MOVIE).build(), true)
            .setHandleAudioBecomingNoisy(true)
            .setWakeMode(C.WAKE_MODE_NETWORK)
            .build()
        player.addListener(object : Player.Listener {
            override fun onCues(cueGroup: CueGroup) {
                PlaybackCueBridge.publishCues(
                    cueGroup.cues.mapNotNull { cue -> cue.text?.toString()?.trim()?.takeIf(String::isNotEmpty) },
                )
            }

            override fun onVideoSizeChanged(videoSize: VideoSize) {
                PlaybackCueBridge.publishVideoSize(videoSize)
            }
        })
        session = MediaSession.Builder(this, player).build()
    }

    override fun onGetSession(controllerInfo: MediaSession.ControllerInfo): MediaSession? = session

    override fun onTaskRemoved(rootIntent: Intent?) {
        val player = session?.player
        if (player == null || !player.playWhenReady || player.mediaItemCount == 0) stopSelf()
    }

    override fun onDestroy() {
        PlaybackCueBridge.clear()
        session?.let {
            it.player.release()
            it.release()
        }
        session = null
        super.onDestroy()
    }
}
