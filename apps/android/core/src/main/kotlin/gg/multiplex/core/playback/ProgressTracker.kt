package gg.multiplex.core.playback

import gg.multiplex.core.media.TimelineState
import kotlin.math.abs

/** One observation of the player, on a monotonic clock. `null` samples mean nothing reportable is loaded. */
data class ProgressSample(
    val ratingKey: String,
    val state: TimelineState,
    val positionMs: Long,
    val durationMs: Long?,
    val nowMs: Long,
    val track: MediaTrack = MediaTrack.Video,
    /** How fast the playhead moves while playing. */
    val rate: Float = 1f,
)

/** One `/:/timeline` report to send to PMS. */
data class ProgressReport(
    val ratingKey: String,
    val state: TimelineState,
    val timeMs: Long,
    val durationMs: Long,
    /** Whether PMS counts this viewing by now. */
    val watched: Boolean = false,
    /** Whether this is the report that made it [watched]. */
    val finishes: Boolean = false,
    /** For a [watched] one, the last place before the end and past the start; null when there was none. */
    val placeMs: Long? = null,
)

data class ProgressStep(val tracker: ProgressTracker, val reports: List<ProgressReport>)

/** Where PMS counts a view and drops the place, unless the server's owner moved the point. */
object WatchRule {
    private const val VIDEO = 0.9

    /** Audio keeps its place almost to the end. */
    private const val AUDIO = 0.991

    fun isWatched(track: MediaTrack, positionMs: Long, durationMs: Long?): Boolean =
        durationMs != null && durationMs > 0 && positionMs >= durationMs * (if (track == MediaTrack.Audio) AUDIO else VIDEO)
}

/**
 * Pure `/:/timeline` policy. Reports on load, on every state change (pause, resume), on seeks, as the
 * item becomes watched, every [ProgressTracker.REPORT_INTERVAL_MS] while loaded, and a final `stopped`
 * when the item is replaced or unloaded. PMS refuses a report without a positive duration, so the
 * load report waits until the player knows it.
 *
 * PMS counts the view from these reports, so marking the item watched as well would count a second
 * one. It counts a report from the end only after one from somewhere past the start, so the first of
 * those goes out early.
 */
sealed interface ProgressTracker {
    data object Idle : ProgressTracker

    data class Tracking(
        /** What the player last said. */
        val sample: ProgressSample,
        /** Always positive; null until the player knows it, and nothing is reported before then. */
        val durationMs: Long?,
        val reportedAtMs: Long,
        /** Whether it has been reported from past its start and short of its end. */
        val underway: Boolean = false,
        /** The last place it was at past its start and short of its end. */
        val placeMs: Long? = null,
        /** Whether it has been reported as watched. */
        val watched: Boolean = false,
    ) : ProgressTracker

    fun step(sample: ProgressSample?): ProgressStep {
        val current = this as? Tracking
        val duration = sample?.durationMs?.takeIf { it > 0 }
        if (sample == null) {
            return ProgressStep(Idle, listOfNotNull(current?.report(TimelineState.Stopped)))
        }
        if (current == null || current.sample.ratingKey != sample.ratingKey) {
            val started = Tracking(sample, duration, sample.nowMs).placed()
            return ProgressStep(started.noted(), listOfNotNull(current?.ran(sample.nowMs)?.report(TimelineState.Stopped), started.report()))
        }
        val next = current.copy(sample = sample, durationMs = duration ?: current.durationMs).placed()
        val seeked = abs(sample.positionMs - current.playheadAt(sample.nowMs)) > SEEK_TOLERANCE_MS
        val due = sample.nowMs - current.reportedAtMs >= REPORT_INTERVAL_MS
        val finishes = !current.watched && next.isWatched
        val begins = !current.underway && next.isUnderway && sample.positionMs >= next.beginsMs
        val reports = current.durationMs == null || sample.state != current.sample.state || seeked || due || finishes || begins
        return if (reports) ProgressStep(next.copy(reportedAtMs = sample.nowMs).noted(), listOfNotNull(next.report())) else ProgressStep(next, emptyList())
    }

    companion object {
        const val REPORT_INTERVAL_MS = 10_000L
        const val SEEK_TOLERANCE_MS = 3_000L

        /** How far in the first report from past the start is due; half of anything shorter than twice this. */
        const val BEGINS_MS = 5_000L
    }
}

private val ProgressTracker.Tracking.isWatched: Boolean get() = WatchRule.isWatched(sample.track, sample.positionMs, durationMs)

private val ProgressTracker.Tracking.isUnderway: Boolean get() = durationMs != null && sample.positionMs > 0 && !isWatched

private val ProgressTracker.Tracking.beginsMs: Long get() = minOf(ProgressTracker.BEGINS_MS, (durationMs ?: 0) / 2)

private fun ProgressTracker.Tracking.placed() = if (isUnderway) copy(placeMs = sample.positionMs) else this

private fun ProgressTracker.Tracking.noted() = copy(underway = underway || isUnderway, watched = watched || isWatched)

private fun ProgressTracker.Tracking.playheadAt(nowMs: Long): Long =
    if (sample.state == TimelineState.Playing) sample.positionMs + ((nowMs - sample.nowMs) * sample.rate).toLong() else sample.positionMs

/** As the item was when the next one took its place at [nowMs]: at its end, if it had time to get there. */
private fun ProgressTracker.Tracking.ran(nowMs: Long): ProgressTracker.Tracking {
    val end = durationMs ?: return this
    return if (playheadAt(nowMs) >= end) copy(sample = sample.copy(positionMs = end)) else this
}

private fun ProgressTracker.Tracking.report(state: TimelineState = sample.state): ProgressReport? =
    durationMs?.let { ProgressReport(sample.ratingKey, state, sample.positionMs.coerceIn(0, it), it, isWatched, finishes = isWatched && !watched, placeMs = placeMs.takeIf { isWatched }) }
