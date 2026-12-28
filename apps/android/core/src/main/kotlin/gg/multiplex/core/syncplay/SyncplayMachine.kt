package gg.multiplex.core.syncplay

import kotlin.math.abs

/** Drift reconciliation parameters shared with `spec/conformance/syncplay.vectors.json`. */
data class DriftConfig(
    val softThresholdMs: Long = 40,
    val hardSeekThresholdMs: Long = 400,
    val minRate: Double = 0.97,
    val maxRate: Double = 1.03,
    val pausedSeekThresholdMs: Long = 0,
) {
    /** Longest a soft nudge may hold a non-1.0x rate before the player returns to 1.0x. */
    val maxNudgeMs: Long get() = (hardSeekThresholdMs / (maxRate - 1.0)).toLong()
}

enum class RejectReason { StaleCommand, SelfEcho }

/** `Confirmed`: server-acknowledged state. `Claimed`: optimistic local command awaiting the server. */
enum class Authority { Confirmed, Claimed }

sealed interface SyncplayEvent {
    val nowMs: Long

    data class RemoteState(
        override val nowMs: Long,
        val fromDeviceId: String?,
        val commandId: Long,
        val paused: Boolean,
        val positionMs: Long,
        /** Measured player position. When null, drift is measured against the projected timeline. */
        val localPositionMs: Long? = null,
    ) : SyncplayEvent

    data class LocalSeek(override val nowMs: Long, val positionMs: Long) : SyncplayEvent
    data class LocalPause(override val nowMs: Long, val positionMs: Long) : SyncplayEvent
    data class LocalPlay(override val nowMs: Long, val positionMs: Long) : SyncplayEvent
}

/** Corrective or outbound action. [tag] matches the conformance vector `action` strings. */
sealed interface SyncplayAction {
    val tag: String

    data object None : SyncplayAction {
        override val tag = "none"
    }

    /** Hold [playbackRate] for at most [holdMs], then return to 1.0x. */
    data class SoftNudge(val playbackRate: Double, val driftMs: Long, val holdMs: Long) : SyncplayAction {
        override val tag = "soft_nudge"
    }

    data class HardSeek(val targetPositionMs: Long, val paused: Boolean) : SyncplayAction {
        override val tag = "hard_seek"
    }

    data class Broadcast(val commandId: Long, val paused: Boolean, val positionMs: Long) : SyncplayAction {
        override val tag = "broadcast"
    }
}

data class SyncplayStep(
    val machine: SyncplayMachine,
    val accepted: Boolean,
    val rejectReason: RejectReason?,
    val action: SyncplayAction,
)

/**
 * Deterministic SyncPlay command arbiter and drift reconciler (conformance v2.1.0). Immutable:
 * every event returns a new machine.
 *
 * Lower ids are stale. An equal id while [Authority.Claimed] is either our own echo (confirm,
 * no seek) or a peer winning the claim race (adopt theirs). An equal id while
 * [Authority.Confirmed] is a heartbeat: re-anchor and correct measured drift.
 */
data class SyncplayMachine(
    val localDeviceId: String,
    val commandId: Long,
    val paused: Boolean,
    val positionMs: Long,
    val lastUpdateMs: Long,
    val playbackRate: Double = 1.0,
    val authority: Authority = Authority.Confirmed,
    val drift: DriftConfig = DriftConfig(),
) {
    /** Shared timeline position at [nowMs] without mutating state. */
    fun projectedPositionMs(nowMs: Long): Long =
        if (paused) positionMs else positionMs + maxOf(0, nowMs - lastUpdateMs)

    /**
     * The position to answer a server tick with. The server adds network delay to whatever it is told,
     * so echoing its own number back would run the room a little fast forever: a player following the
     * room answers with where it really is. One still loading or far off echoes instead, so it catches
     * up without dragging everyone else to it.
     */
    fun reportedPositionMs(roomMs: Long, paused: Boolean, measuredMs: Long?): Long =
        if (paused || measuredMs == null || abs(measuredMs - roomMs) > drift.hardSeekThresholdMs) roomMs else measuredMs

    /** The claim as it goes out once more: from where the timeline is by now, and waiting anew. */
    fun sentAgain(nowMs: Long): SyncplayMachine = copy(positionMs = projectedPositionMs(nowMs), lastUpdateMs = nowMs)

    /**
     * Whether a claim has waited [CLAIM_WAIT_MS] for its receipt. The real server answers within its
     * round trip; one that never will has dropped the claim, and the room is where the ticks say.
     */
    fun isUnanswered(nowMs: Long): Boolean = authority == Authority.Claimed && nowMs - lastUpdateMs >= CLAIM_WAIT_MS

    fun step(event: SyncplayEvent): SyncplayStep = when (event) {
        is SyncplayEvent.RemoteState -> remote(event)
        is SyncplayEvent.LocalSeek -> local(event.nowMs, paused, event.positionMs)
        is SyncplayEvent.LocalPause -> local(event.nowMs, true, event.positionMs)
        is SyncplayEvent.LocalPlay -> local(event.nowMs, false, event.positionMs)
    }

    private fun remote(event: SyncplayEvent.RemoteState): SyncplayStep {
        if (event.commandId < commandId) return rejected(this, RejectReason.StaleCommand)
        if (event.commandId == commandId && authority == Authority.Claimed && event.fromDeviceId == localDeviceId) {
            return rejected(copy(authority = Authority.Confirmed), RejectReason.SelfEcho)
        }
        val localMs = event.localPositionMs ?: projectedPositionMs(event.nowMs)
        val action = correct(event.positionMs, localMs, event.paused)
        val next = copy(
            commandId = event.commandId,
            paused = event.paused,
            positionMs = event.positionMs,
            lastUpdateMs = event.nowMs,
            playbackRate = (action as? SyncplayAction.SoftNudge)?.playbackRate ?: 1.0,
            authority = Authority.Confirmed,
        )
        return SyncplayStep(next, accepted = true, rejectReason = null, action = action)
    }

    private fun correct(targetMs: Long, localMs: Long, nextPaused: Boolean): SyncplayAction {
        val driftMs = targetMs - localMs
        val absDrift = abs(driftMs)
        return when {
            paused != nextPaused ||
                (nextPaused && absDrift > drift.pausedSeekThresholdMs) ||
                absDrift > drift.hardSeekThresholdMs -> SyncplayAction.HardSeek(targetMs, nextPaused)
            nextPaused || absDrift <= drift.softThresholdMs -> SyncplayAction.None
            else -> {
                val rate = (1.0 + (driftMs.toDouble() / drift.hardSeekThresholdMs) * (drift.maxRate - 1.0))
                    .coerceIn(drift.minRate, drift.maxRate)
                val hold = if (rate == 1.0) 0 else minOf(drift.maxNudgeMs, (absDrift / abs(rate - 1.0)).toLong())
                SyncplayAction.SoftNudge(rate, driftMs, hold)
            }
        }
    }

    private fun local(nowMs: Long, paused: Boolean, positionMs: Long): SyncplayStep {
        val next = copy(
            commandId = commandId + 1,
            paused = paused,
            positionMs = positionMs,
            lastUpdateMs = nowMs,
            playbackRate = 1.0,
            authority = Authority.Claimed,
        )
        return SyncplayStep(next, true, null, SyncplayAction.Broadcast(next.commandId, paused, positionMs))
    }

    private fun rejected(machine: SyncplayMachine, reason: RejectReason) =
        SyncplayStep(machine, accepted = false, rejectReason = reason, action = SyncplayAction.None)

    companion object {
        /** How long a claim waits for its receipt before a tick wins. */
        const val CLAIM_WAIT_MS = 2_000L
    }
}
