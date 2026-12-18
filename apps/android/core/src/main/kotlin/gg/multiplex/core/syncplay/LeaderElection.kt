package gg.multiplex.core.syncplay

/** Episode rotation and failover timings shared with `spec/conformance/syncplay.vectors.json`. */
data class RotationConfig(
    val advanceLeadSeconds: Long = 45,
    val minPlaybackSeconds: Long = 5,
    val endThresholdSeconds: Double = 0.5,
    val createStaggerMs: Long = 8_000,
    val everyoneJoinedGraceMs: Long = 10_000,
    val maxRoomAgeMs: Long = 1_800_000,
)

/** Capability projection of a participant, replacing v1 hardcoded device-name heuristics. */
data class LeaderCandidate(
    val plexUserId: Long,
    val deviceId: String,
    val canCreateRoom: Boolean,
    val isPresent: Boolean,
)

data class LeaderClaim(val deviceId: String, val rank: Int, val delayMs: Long)

object LeaderElection {
    /** Present participants: room creators first, then `plexUserId` ascending, then `deviceId`. */
    fun order(candidates: List<LeaderCandidate>): List<LeaderCandidate> =
        candidates
            .filter { it.isPresent }
            .sortedWith(compareBy<LeaderCandidate>({ !it.canCreateRoom }, { it.plexUserId }, { it.deviceId }))

    /** Rank-staggered failover delay: 0ms, 8000ms, 16000ms, ... */
    fun failoverDelayMs(rank: Int, config: RotationConfig): Long = rank * config.createStaggerMs

    /** Whether [localDeviceId] may create the next room [elapsedSinceTriggerMs] after the trigger. */
    fun claim(
        localDeviceId: String,
        candidates: List<LeaderCandidate>,
        elapsedSinceTriggerMs: Long,
        config: RotationConfig,
    ): LeaderClaim? {
        val ordered = order(candidates)
        val rank = ordered.indexOfFirst { it.deviceId == localDeviceId }
        val candidate = ordered.getOrNull(rank) ?: return null
        if (!candidate.canCreateRoom) return null
        val delay = failoverDelayMs(rank, config)
        return if (elapsedSinceTriggerMs < delay) null else LeaderClaim(candidate.deviceId, rank, delay)
    }
}
