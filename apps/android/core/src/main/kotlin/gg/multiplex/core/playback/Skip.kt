package gg.multiplex.core.playback

/** The skip interval, shared with the Apple transport. */
private const val SKIP_STEP_MS = 10_000L

/** The player's ±10 s skip buttons and double-tap seeks, matching the Apple transport's interval. */
enum class Skip(private val deltaMs: Long) {
    Back(-SKIP_STEP_MS),
    Forward(SKIP_STEP_MS),
    ;

    /** Where this skip lands from [positionMs], clamped to `[0, durationMs]`. */
    fun from(positionMs: Long, durationMs: Long): Long = (positionMs + deltaMs).coerceIn(0, maxOf(0, durationMs))

    companion object {
        const val STEP_MS = SKIP_STEP_MS

        /** A double tap at [x] on a surface [width] wide: the left half skips back, the right half forward. */
        fun forTap(x: Float, width: Float): Skip = if (x < width / 2) Back else Forward
    }
}
