package gg.multiplex.core.playback

/**
 * Whether a stream the server dropped is opened again. PMS ends a transcode that sat paused for a
 * few minutes and answers its segments with 404. One dropped again straight away is not coming
 * back, so its error shows instead.
 */
class StreamRecovery(private val nowMs: () -> Long) {
    private var reopenedAtMs: Long? = null

    fun reopens(httpStatus: Int): Boolean {
        val now = nowMs()
        val last = reopenedAtMs
        if (httpStatus != NOT_FOUND || (last != null && now - last < INTERVAL_MS)) return false
        reopenedAtMs = now
        return true
    }

    private companion object {
        const val NOT_FOUND = 404
        const val INTERVAL_MS = 30_000L
    }
}
