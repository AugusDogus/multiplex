package gg.multiplex.core.syncplay

import kotlin.math.abs

/** Drift reconciliation parameters shared with `spec/conformance/syncplay.vectors.json`. */
data class DriftConfig(
    val softThresholdMs: Long = 40,
    val hardSeekThresholdMs: Long = 400,
    val minRate: Double = 0.97,
    val maxRate: Double = 1.03,
)

enum class RejectReason { StaleCommand, SelfEcho }

sealed interface SyncplayEvent {
    val nowMs: Long

    data class RemoteState(
        override val nowMs: Long,
        val fromDeviceId: String?,
        val commandId: Long,
        val paused: Boolean,
        val positionMs: Long,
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

    data class SoftNudge(val playbackRate: Double, val driftMs: Long) : SyncplayAction {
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
 * Deterministic SyncPlay command arbiter and drift reconciler. Immutable: every event returns a
 * new machine. Semantics match `crates/mpx-core-rs/src/syncplay.rs` exactly.
 */
data class SyncplayMachine(
    val localDeviceId: String,
    val commandId: Long,
    val paused: Boolean,
    val positionMs: Long,
    val lastUpdateMs: Long,
    val playbackRate: Double = 1.0,
    val lastSenderDeviceId: String? = null,
    val drift: DriftConfig = DriftConfig(),
) {
    /** Local playback head at [nowMs] without mutating state. */
    fun projectedPositionMs(nowMs: Long): Long =
        if (paused) positionMs else positionMs + maxOf(0, nowMs - lastUpdateMs)

    fun step(event: SyncplayEvent): SyncplayStep = when (event) {
        is SyncplayEvent.RemoteState -> remote(event)
        is SyncplayEvent.LocalSeek -> local(event.nowMs, paused, event.positionMs)
        is SyncplayEvent.LocalPause -> local(event.nowMs, true, event.positionMs)
        is SyncplayEvent.LocalPlay -> local(event.nowMs, false, event.positionMs)
    }

    private fun remote(event: SyncplayEvent.RemoteState): SyncplayStep {
        if (event.fromDeviceId == localDeviceId && event.commandId <= commandId) return rejected(RejectReason.SelfEcho)
        if (event.commandId <= commandId) return rejected(RejectReason.StaleCommand)

        val driftMs = event.positionMs - projectedPositionMs(event.nowMs)
        val absDrift = abs(driftMs)
        val action: SyncplayAction = when {
            paused != event.paused -> SyncplayAction.HardSeek(event.positionMs, event.paused)
            event.paused -> if (absDrift > 0) SyncplayAction.HardSeek(event.positionMs, true) else SyncplayAction.None
            absDrift > drift.hardSeekThresholdMs -> SyncplayAction.HardSeek(event.positionMs, false)
            absDrift > drift.softThresholdMs -> SyncplayAction.SoftNudge(nudgeRate(driftMs, absDrift), driftMs)
            else -> SyncplayAction.None
        }
        val next = copy(
            commandId = event.commandId,
            paused = event.paused,
            positionMs = event.positionMs,
            lastUpdateMs = event.nowMs,
            playbackRate = (action as? SyncplayAction.SoftNudge)?.playbackRate ?: 1.0,
            lastSenderDeviceId = event.fromDeviceId,
        )
        return SyncplayStep(next, accepted = true, rejectReason = null, action = action)
    }

    private fun local(nowMs: Long, paused: Boolean, positionMs: Long): SyncplayStep {
        val next = copy(
            commandId = commandId + 1,
            paused = paused,
            positionMs = positionMs,
            lastUpdateMs = nowMs,
            playbackRate = 1.0,
            lastSenderDeviceId = localDeviceId,
        )
        return SyncplayStep(next, true, null, SyncplayAction.Broadcast(next.commandId, paused, positionMs))
    }

    private fun rejected(reason: RejectReason) = SyncplayStep(this, accepted = false, rejectReason = reason, action = SyncplayAction.None)

    private fun nudgeRate(driftMs: Long, absDrift: Long): Double {
        val ratio = (absDrift.toDouble() / maxOf(1, drift.hardSeekThresholdMs)).coerceIn(0.0, 1.0)
        val candidate = if (driftMs >= 0) 1.0 + (drift.maxRate - 1.0) * ratio else 1.0 - (1.0 - drift.minRate) * ratio
        return candidate.coerceIn(drift.minRate, drift.maxRate)
    }
}
