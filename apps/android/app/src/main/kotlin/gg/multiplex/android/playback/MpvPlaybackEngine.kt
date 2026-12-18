package gg.multiplex.android.playback

import android.os.SystemClock
import android.view.SurfaceHolder
import android.view.SurfaceView
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.viewinterop.AndroidView
import gg.multiplex.core.playback.PlaybackIntent
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import java.util.ServiceLoader

/**
 * Narrow libmpv surface. Multiplex does not bundle libmpv; an AAR that wraps it (for example an
 * mpv-android `MPVLib` build) registers a [Factory] through `META-INF/services`, and the
 * opt-in mpv backend becomes selectable. Nothing here links against libmpv directly.
 */
interface MpvBridge {
    fun command(vararg args: String)
    fun setProperty(name: String, value: String)
    fun doubleProperty(name: String): Double?
    fun attachSurface(holder: SurfaceHolder)
    fun detachSurface()
    fun destroy()

    fun interface Factory {
        fun create(): MpvBridge
    }

    companion object {
        fun discover(): Factory? = ServiceLoader.load(Factory::class.java).firstOrNull()
    }
}

/** libmpv backend (gpu-next + mediacodec hwdec + libass) over an [MpvBridge]. */
class MpvPlaybackEngine(private val mpv: MpvBridge) : PlaybackEngine {
    override val backend = PlaybackBackend.Mpv

    private val _status = MutableStateFlow<PlaybackStatus>(PlaybackStatus.Idle)
    override val status: StateFlow<PlaybackStatus> = _status.asStateFlow()
    private var queue: List<QueueEntry> = emptyList()
    private var index = 0

    init {
        mpv.setProperty("vo", "gpu-next")
        mpv.setProperty("hwdec", "mediacodec")
        mpv.setProperty("sub-ass", "yes")
    }

    override fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean) {
        this.queue = queue
        index = startIndex
        val entry = queue.getOrNull(startIndex) ?: return
        val url = when (val i = entry.intent) {
            is PlaybackIntent.Direct -> i.url
            is PlaybackIntent.Hls -> i.url
            is PlaybackIntent.Image -> return
        }
        mpv.command("loadfile", url, "replace", "-1", "start=${startMs / 1_000.0},pause=${if (autoPlay) "no" else "yes"}")
        refresh(paused = !autoPlay)
    }

    private fun refresh(paused: Boolean) {
        val entry = queue.getOrNull(index) ?: return
        _status.value = PlaybackStatus.Active(
            nowPlaying = entry.nowPlaying,
            positionMs = ((mpv.doubleProperty("time-pos") ?: 0.0) * 1_000).toLong(),
            durationMs = mpv.doubleProperty("duration")?.let { (it * 1_000).toLong() },
            paused = paused,
            buffering = false,
            rate = (mpv.doubleProperty("speed") ?: 1.0).toFloat(),
            hasNext = index + 1 < queue.size,
            sampledAtMs = SystemClock.elapsedRealtime(),
        )
    }

    override fun play() {
        mpv.setProperty("pause", "no")
        refresh(paused = false)
    }

    override fun pause() {
        mpv.setProperty("pause", "yes")
        refresh(paused = true)
    }

    override fun seekTo(positionMs: Long) = mpv.command("seek", (positionMs / 1_000.0).toString(), "absolute+exact")

    override fun setRate(rate: Double) = mpv.setProperty("speed", rate.toString())

    override fun skipNext() {
        if (index + 1 < queue.size) load(queue, index + 1, 0, autoPlay = true)
    }

    override fun skipPrevious() = load(queue, maxOf(0, index - 1), 0, autoPlay = true)

    override fun stop() {
        mpv.command("stop")
        queue = emptyList()
        _status.value = PlaybackStatus.Idle
    }

    @Composable
    override fun VideoSurface(modifier: Modifier) {
        AndroidView(
            modifier = modifier,
            factory = { context ->
                SurfaceView(context).apply {
                    holder.addCallback(object : SurfaceHolder.Callback {
                        override fun surfaceCreated(holder: SurfaceHolder) = mpv.attachSurface(holder)
                        override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit
                        override fun surfaceDestroyed(holder: SurfaceHolder) = mpv.detachSurface()
                    })
                }
            },
        )
    }
}
