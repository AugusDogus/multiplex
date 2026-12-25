package gg.multiplex.android.ui.tv

import gg.multiplex.core.playback.Skip
import kotlin.math.abs

/**
 * Moving through a video with the arrows, or a remote's Fast Forward and Rewind. Presses only move a
 * preview; the player follows once they stop, so holding a direction is one seek rather than fifty,
 * and a room hears it once. [atMs] is when the last press came, [heldFromMs] when it began to repeat,
 * and [sent] says the player has been told, so there is nothing left to cancel.
 */
internal data class Scrub(val targetMs: Long, val atMs: Long, val heldFromMs: Long? = null, val sent: Boolean = false) {
    companion object {
        /** How long after the last press the player goes there. */
        const val SETTLE_MS = 600L

        /** How long the preview waits for the player to get there before it lets go. */
        const val ARRIVE_MS = 3_000L

        /** This near the target, the player has arrived. */
        private const val NEAR_MS = 2_000L

        fun arrived(targetMs: Long, positionMs: Long): Boolean = abs(targetMs - positionMs) < NEAR_MS

        /** Video passed for each millisecond a key is held, and when it gathers speed. */
        private const val HELD_SPEED = Skip.STEP_MS / 50
        private const val FASTER_AFTER_MS = 400L
        private const val FASTEST_AFTER_MS = 1_200L

        /** How far a key held for [heldMs] has gone: once, then three times, then six times the speed. */
        private fun travelledMs(heldMs: Long): Long =
            HELD_SPEED * (heldMs + 2 * (heldMs - FASTER_AFTER_MS).coerceAtLeast(0) + 3 * (heldMs - FASTEST_AFTER_MS).coerceAtLeast(0))

        /**
         * One more press at [atMs] from [current], or from [positionMs] when nothing is being scrubbed.
         * Remotes repeat a held key at their own rates, so a repeat moves by the time held, not by a step.
         */
        fun step(current: Scrub?, positionMs: Long, durationMs: Long, forward: Boolean, atMs: Long, repeat: Boolean): Scrub {
            val heldFrom = if (repeat && current != null) current.heldFromMs ?: atMs else null
            val distance = if (current == null || heldFrom == null) Skip.STEP_MS else travelledMs(atMs - heldFrom) - travelledMs((current.atMs - heldFrom).coerceAtLeast(0))
            val from = current?.targetMs ?: positionMs
            return Scrub((from + if (forward) distance else -distance).coerceIn(0, durationMs), atMs, heldFrom)
        }
    }
}
