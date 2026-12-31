package gg.multiplex.core.syncplay

import kotlin.math.abs

/**
 * Whether anybody in a room has a picture. The room's clock runs on also when the server that all of
 * them watch from is gone, and nobody should miss what it passes then (`standstill` in `spec/conformance`).
 */
sealed interface Standstill {
    /** Somebody may be watching. */
    data object Someone : Standstill

    data class Nobody(
        val sinceMs: Long,
        /** Where the room was when the last of them lost the picture. */
        val positionMs: Long,
        /** The last look at the room, to notice when somebody moves it. */
        val seen: Seen,
    ) : Standstill

    data class Seen(val atMs: Long, val positionMs: Long)

    /** For every change of the room or its seats. [ready] is what each seat has said, this one included, with null for nothing. */
    fun next(ready: Collection<Boolean?>, room: SyncplayMachine, nowMs: Long): Standstill {
        // A paused room waits by itself, and is left where it is.
        if (ready.isEmpty() || ready.any { it != false } || room.paused) return Someone
        val seen = Seen(nowMs, room.projectedPositionMs(nowMs))
        val hasMoved = this !is Nobody || abs(seen.positionMs - this.seen.positionMs - (nowMs - this.seen.atMs)) > MOVED_MS
        return if (hasMoved) Nobody(nowMs, seen.positionMs, seen) else copy(seen = seen)
    }

    /**
     * Where the first one takes the room whose picture is there again after its server was gone. Null when
     * somebody may have watched on, and it joins them where the room is.
     */
    fun goesBackTo(nowMs: Long): Long? = (this as? Nobody)?.takeIf { nowMs - it.sinceMs >= STANDS_MS }?.positionMs

    companion object {
        /** After a jump everybody loads for a moment. That is no standstill. */
        const val STANDS_MS = 5_000L

        /** A room that is this far from where its clock would have it has been moved. */
        const val MOVED_MS = 2_000L
    }
}
