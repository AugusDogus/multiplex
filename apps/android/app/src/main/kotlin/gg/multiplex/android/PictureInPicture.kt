package gg.multiplex.android

import android.util.Rational
import androidx.lifecycle.Lifecycle
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.core.playback.MediaTrack
import kotlin.math.roundToInt

/** What [MainActivity] decides about its picture-in-picture window. */
internal object PictureInPicture {
    /** The narrowest and widest windows Android accepts; it throws on anything outside them. */
    private val Narrowest = Rational(100, 239)
    private val Widest = Rational(239, 100)
    private const val PRECISION = 1_000

    /** The window's shape for a video of [ratio]; null, before the first frame, leaves it to Android. */
    fun aspect(ratio: Float?): Rational? =
        ratio?.let { Rational((it * PRECISION).roundToInt(), PRECISION).coerceIn(Narrowest, Widest) }

    /**
     * Whether leaving picture-in-picture left nobody watching. An expanded window is on screen, so its
     * activity is at least started; one that was closed is already stopped. Music plays on either way.
     */
    fun closedOnVideo(lifecycle: Lifecycle.State, status: PlaybackStatus): Boolean =
        lifecycle == Lifecycle.State.CREATED && (status as? PlaybackStatus.Active)?.nowPlaying?.track == MediaTrack.Video
}
