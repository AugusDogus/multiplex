package gg.multiplex.core.playback

import gg.multiplex.core.reach.ServerLoss

/**
 * Whether a stream the server dropped goes on.
 *
 * PMS ends a transcode that sat paused for a few minutes and answers its segments with 404, and one
 * that restarted has forgotten them all. Such a stream is opened again, unless it was just now.
 *
 * A server that does not answer is asked again every few seconds: as long as there is something left
 * to play, and [PATIENCE_MS] after that. Loads fail on the player's own thread, and the rest comes from
 * the main one.
 */
class StreamRecovery(private val nowMs: () -> Long) {
    private var reopenedAtMs: Long? = null
    private var loss: ServerLoss? = null
    private var lostAtMs: Long? = null
    private var tries = 0
    private var isTold = false
    private var ranOutAtMs: Long? = null

    /** What the viewer is told once nothing is left to play. One lost request is not worth a word. */
    @get:Synchronized
    val waitsFor: ServerLoss? get() = loss.takeIf { isTold && ranOutAtMs != null }

    @Synchronized
    fun reopens(httpStatus: Int): Boolean = httpStatus == NOT_FOUND && reopensDropped()

    /** For a stream that ended well before its film did, see [FilmLength]. */
    @Synchronized
    fun reopensDropped(): Boolean {
        val now = nowMs()
        val last = reopenedAtMs
        if (last != null && now - last < INTERVAL_MS) return false
        reopenedAtMs = now
        return true
    }

    /** A load failed after [tookMs]. How long to wait before the next try, or null to give up. */
    @Synchronized
    fun retryDelayMs(why: ServerLoss, tookMs: Long = 0): Long? {
        val now = nowMs()
        loss = why
        val since = ranOutAtMs ?: lostAtMs ?: now.also { lostAtMs = it }
        tries++
        if (tries > 1 || tookMs >= SLOW_MS) isTold = true
        // One that went away and came back may have forgotten the stream once more.
        reopenedAtMs = null
        return if (now - since >= PATIENCE_MS) null else minOf(tries, 3) * 1_000L
    }

    /** The server sent something. */
    @Synchronized
    fun flows() {
        loss = null
        lostAtMs = null
        tries = 0
        isTold = false
    }

    /** The player has nothing left to play. */
    @Synchronized
    fun ranOut() {
        if (ranOutAtMs == null) ranOutAtMs = nowMs()
    }

    @Synchronized
    fun plays() {
        ranOutAtMs = null
    }

    /** Whether to open the stream again after a loss stopped the player. The tries can have ended while a paused film still had some to play. */
    @Synchronized
    fun goesOn(): Boolean {
        val now = nowMs()
        val since = ranOutAtMs ?: now
        ranOutAtMs = since
        lostAtMs = now
        return now - since < PATIENCE_MS
    }

    /** Something else plays, or the viewer tries again. */
    @Synchronized
    fun reset() {
        flows()
        plays()
    }

    companion object {
        /** How long the server is waited for once there is nothing left to play. */
        const val PATIENCE_MS = 10 * 60_000L
        private const val NOT_FOUND = 404
        private const val INTERVAL_MS = 30_000L

        /** A request that took this long to fail is no hiccup. */
        private const val SLOW_MS = 5_000L
    }
}

/** What the server says a film's length is, against a stream of it that can be cut short. */
object FilmLength {
    /** Whether a stream over at [endMs] leaves out the rest of a film of [filmMs]. The two always differ a little. */
    fun isCut(endMs: Long, filmMs: Long?): Boolean = filmMs != null && filmMs - endMs > maxOf(SLACK_MS, filmMs / 20)

    private const val SLACK_MS = 10_000L
}
