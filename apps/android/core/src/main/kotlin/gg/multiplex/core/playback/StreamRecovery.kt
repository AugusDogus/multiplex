package gg.multiplex.core.playback

import gg.multiplex.core.reach.ServerLoss

/**
 * Whether a stream the server dropped goes on.
 *
 * PMS ends a transcode that sat paused for a few minutes and answers its segments with 404. Such a
 * stream is opened again, unless it was just now.
 *
 * A server that does not answer is asked again every few seconds: as long as there is something left
 * to play, and [PATIENCE_MS] after that. One that was away has forgotten its streams, and when it
 * answers again it still needs some seconds until it can make one. So then the stream is opened up to
 * [REOPENINGS] times, further apart each time.
 *
 * Loads fail on the player's own thread, and the rest comes from the main one.
 */
class StreamRecovery(private val nowMs: () -> Long) {
    private var reopenedAtMs: Long? = null
    private var loss: ServerLoss? = null
    private var lostAtMs: Long? = null
    private var tries = 0
    private var isTold = false
    private var ranOutAtMs: Long? = null

    /** When the server was last away; null once it sends its stream. */
    private var awayAtMs: Long? = null

    /** How often a stream was opened since then that came to nothing: because it was refused, or because the server failed to make it. */
    private var refusals = 0
    private var failures = 0
    private var isFailing = false
    private var opensAtMs = 0L

    /** What the viewer is told once nothing is left to play. One lost request is not worth a word. */
    @get:Synchronized
    val waitsFor: ServerLoss? get() = loss.takeIf { isTold && ranOutAtMs != null }

    /** How long the next stream has to wait before it is asked for. */
    @get:Synchronized
    val opensInMs: Long get() = maxOf(0, opensAtMs - nowMs())

    /** Whether to open the stream again after an error stopped the player: a refusal with [httpStatus], or a server that is away by [loss]. See [opensInMs] for when. */
    @Synchronized
    fun reopens(httpStatus: Int?, loss: ServerLoss? = null): Boolean {
        if (loss == null && awayAtMs == null) return httpStatus == NOT_FOUND && reopensDropped()
        val now = nowMs()
        val isRefused = loss == null
        if (isRefused && httpStatus !in FORGOTTEN) return false
        if (isRefused && reopenings > 0 && now - opensAtMs >= INTERVAL_MS) {
            // It played since, so this is another matter.
            settle()
            return httpStatus == NOT_FOUND && reopensDropped()
        }
        // The tries can have ended while a paused film still had some to play.
        val since = ranOutAtMs ?: now.also { ranOutAtMs = it }
        if (now - since >= PATIENCE_MS) return false
        lostAtMs = now
        if (!isRefused && !isFailing) return true
        isFailing = false
        val before = if (isRefused) refusals++ else failures++
        if (before >= REOPENINGS) return false
        this.loss = ServerLoss.Failing
        isTold = true
        opensAtMs = now + before * PAUSE_MS
        reopenedAtMs = now
        return true
    }

    /** For a stream that ended well before its film did, see [FilmLength]. */
    @Synchronized
    fun reopensDropped(): Boolean {
        val now = nowMs()
        val last = reopenedAtMs
        if (last != null && now - last < INTERVAL_MS) return false
        reopenedAtMs = now
        return true
    }

    /**
     * A load failed after [tookMs]. How long to wait before the next try, or null to give up. A part of a
     * stream that is open, which a server can fail to make for good, has failed [partTries] times now. It
     * is null for what opens a stream, which is the way to find out that the server is back.
     */
    @Synchronized
    fun retryDelayMs(why: ServerLoss, tookMs: Long = 0, partTries: Int? = null): Long? {
        val now = nowMs()
        loss = why
        val since = ranOutAtMs ?: lostAtMs ?: now.also { lostAtMs = it }
        tries++
        if (tries > 1 || tookMs >= SLOW_MS) isTold = true
        // One that went away and came back may have forgotten the stream once more.
        reopenedAtMs = null
        awayAtMs = now
        if (partTries == null || why == ServerLoss.Silent) forgetReopenings()
        if (now - since >= PATIENCE_MS) return null
        // Not by [tries]: that the server sent something in between is heard on another thread, and can be late.
        isFailing = partTries != null && partTries >= FAILED_TRIES && why == ServerLoss.Failing && ranOutAtMs != null && failures < REOPENINGS
        return if (isFailing) null else minOf(partTries ?: tries, 3) * 1_000L
    }

    /** Somebody else noticed that the server is away, or back, which a film with enough loaded does not. What is being tried already goes on. */
    @Synchronized
    fun serverAway() {
        val now = nowMs()
        awayAtMs = now
        if (now - opensAtMs >= INTERVAL_MS) forgetReopenings()
    }

    /** The server sent something: a playlist, which it can have without anything to play, or a [piece] of the film. */
    @Synchronized
    fun flows(piece: Boolean) {
        lostAtMs = null
        tries = 0
        if (!piece) return
        loss = null
        isTold = false
        if (reopenings == 0 || nowMs() - opensAtMs >= INTERVAL_MS) settle()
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

    /** The player went on. A file that plays as it is comes in one piece, so nothing else tells that a loss is over. */
    @Synchronized
    fun goesOn() {
        plays()
        loss = null
        isTold = false
    }

    /** Something else plays, or the viewer tries again. A server that was away a moment ago needs its time for that too. */
    @Synchronized
    fun reset() {
        flows(piece = false)
        plays()
        loss = null
        isTold = false
        opensAtMs = 0
        forgetReopenings()
        awayAtMs = awayAtMs?.takeIf { nowMs() - it < JUST_BACK_MS }
    }

    private val reopenings: Int get() = refusals + failures

    private fun forgetReopenings() {
        refusals = 0
        failures = 0
        isFailing = false
    }

    private fun settle() {
        awayAtMs = null
        forgetReopenings()
    }

    companion object {
        /** How long the server is waited for once there is nothing left to play. */
        const val PATIENCE_MS = 10 * 60_000L

        /** How often a stream is opened anew on a server that was away. */
        const val REOPENINGS = 4
        private const val PAUSE_MS = 3_000L
        private const val NOT_FOUND = 404

        /** What a server says of a stream it has forgotten, or cannot make yet. */
        private val FORGOTTEN = setOf(400, NOT_FOUND)

        /** A stream that lasts this long after it was opened again is a new one. */
        private const val INTERVAL_MS = 30_000L
        private const val JUST_BACK_MS = 60_000L

        /** Tries for a part of a stream until the whole of it is opened anew. */
        private const val FAILED_TRIES = 3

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
