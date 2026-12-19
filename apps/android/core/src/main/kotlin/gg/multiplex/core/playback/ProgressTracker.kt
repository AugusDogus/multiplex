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
)

/** What the client should send to PMS after a sample. */
sealed interface ProgressAction {
    data class Timeline(val ratingKey: String, val state: TimelineState, val timeMs: Long, val durationMs: Long?) : ProgressAction
    data class Scrobble(val ratingKey: String) : ProgressAction
}

data class ProgressStep(val tracker: ProgressTracker, val actions: List<ProgressAction>)

/**
 * Pure `/:/timeline` + auto-scrobble policy. Reports on load, on every state change (pause,
 * resume, buffering), on seeks, every [ProgressTracker.REPORT_INTERVAL_MS] while loaded, and a
 * final `stopped` when the item is replaced or unloaded. Scrobbles once at [SCROBBLE_FRACTION].
 */
sealed interface ProgressTracker {
    data object Idle : ProgressTracker

    data class Tracking(
        val ratingKey: String,
        val state: TimelineState,
        val positionMs: Long,
        val durationMs: Long?,
        val sampledAtMs: Long,
        val reportedAtMs: Long,
        val scrobbled: Boolean,
    ) : ProgressTracker

    fun step(sample: ProgressSample?): ProgressStep {
        val current = this as? Tracking
        if (sample == null) {
            return ProgressStep(Idle, listOfNotNull(current?.stopped()))
        }
        if (current == null || current.ratingKey != sample.ratingKey) {
            val started = Tracking(sample.ratingKey, sample.state, sample.positionMs, sample.durationMs, sample.nowMs, sample.nowMs, scrobbled = false)
            val scrobble = started.scrobbleIfDue()
            return ProgressStep(started.copy(scrobbled = scrobble.isNotEmpty()), listOfNotNull(current?.stopped(), started.report()) + scrobble)
        }
        val expected = if (current.state == TimelineState.Playing) current.positionMs + (sample.nowMs - current.sampledAtMs) else current.positionMs
        val seeked = abs(sample.positionMs - expected) > SEEK_TOLERANCE_MS
        val due = sample.nowMs - current.reportedAtMs >= REPORT_INTERVAL_MS
        val next = current.copy(state = sample.state, positionMs = sample.positionMs, durationMs = sample.durationMs ?: current.durationMs, sampledAtMs = sample.nowMs)
        val shouldReport = sample.state != current.state || seeked || due
        val reported = if (shouldReport) next.copy(reportedAtMs = sample.nowMs) else next
        val scrobble = reported.scrobbleIfDue()
        return ProgressStep(
            reported.copy(scrobbled = reported.scrobbled || scrobble.isNotEmpty()),
            listOfNotNull(if (shouldReport) reported.report() else null) + scrobble,
        )
    }

    companion object {
        const val REPORT_INTERVAL_MS = 10_000L
        const val SEEK_TOLERANCE_MS = 3_000L
        const val SCROBBLE_FRACTION = 0.9
    }
}

private fun ProgressTracker.Tracking.report() = ProgressAction.Timeline(ratingKey, state, positionMs, durationMs)

private fun ProgressTracker.Tracking.stopped() = ProgressAction.Timeline(ratingKey, TimelineState.Stopped, positionMs, durationMs)

private fun ProgressTracker.Tracking.scrobbleIfDue(): List<ProgressAction> {
    val duration = durationMs ?: return emptyList()
    val due = !scrobbled && duration > 0 && positionMs >= duration * ProgressTracker.SCROBBLE_FRACTION
    return if (due) listOf(ProgressAction.Scrobble(ratingKey)) else emptyList()
}
