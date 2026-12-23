package gg.multiplex.android.ui.tv

import gg.multiplex.core.playback.Skip

/**
 * Moving through a video with the arrows. Presses only move a preview; the player follows once
 * they stop, so holding a direction is one seek rather than fifty, and a room hears it once.
 */
internal data class Scrub(val targetMs: Long) {
    companion object {
        /** How long after the last press the player goes there. */
        const val SETTLE_MS = 600L

        /** A held arrow gathers speed: after this many repeats it takes longer steps. */
        private const val FASTER_AFTER = 8
        private const val FASTEST_AFTER = 24

        fun stepMs(repeats: Int): Long = Skip.STEP_MS * when {
            repeats >= FASTEST_AFTER -> 6
            repeats >= FASTER_AFTER -> 3
            else -> 1
        }

        /** One more press from [current], or from [positionMs] when nothing is being scrubbed. */
        fun step(current: Scrub?, positionMs: Long, durationMs: Long, forward: Boolean, repeats: Int): Scrub {
            val from = current?.targetMs ?: positionMs
            return Scrub((from + if (forward) stepMs(repeats) else -stepMs(repeats)).coerceIn(0, durationMs))
        }
    }
}
