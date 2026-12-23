package gg.multiplex.core.playback

import gg.multiplex.core.media.MediaItem
import kotlin.math.ceil

/** What Auto Play does as an episode ends. */
sealed interface AutoPlay {
    data object Idle : AutoPlay

    /** Up Next is counting down to [next]. */
    data class Countdown(val next: MediaItem, val seconds: Int) : AutoPlay
    data class PlayNow(val next: MediaItem) : AutoPlay

    companion object {
        const val COUNTDOWN_MS = 5_000L

        /** This close to the end counts as over: players stop a little short of the stated duration. */
        private const val END_SLACK_MS = 500L

        /** Nothing starts by itself this early, whatever a server claims the duration is. */
        private const val MIN_POSITION_MS = 5_000L

        /** [enabled] is false when the viewer turned Auto Play off, cancelled this one, or is in a room. */
        fun at(next: MediaItem?, positionMs: Long, durationMs: Long?, enabled: Boolean): AutoPlay {
            if (!enabled || next == null || durationMs == null || positionMs < MIN_POSITION_MS) return Idle
            val remaining = durationMs - positionMs
            return when {
                remaining <= END_SLACK_MS -> PlayNow(next)
                remaining <= COUNTDOWN_MS -> Countdown(next, ceil(remaining / 1_000.0).toInt())
                else -> Idle
            }
        }
    }
}
