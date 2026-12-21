package gg.multiplex.core.testing

import gg.multiplex.core.syncplay.LivenessScheduler
import gg.multiplex.core.syncplay.LivenessWakeup

/**
 * A virtual clock and [LivenessScheduler] for deterministic tests: time moves only through
 * [advanceBy], which runs due wake-ups in deadline order (ties in scheduling order).
 */
class VirtualTime(start: Long = 0) : LivenessScheduler {
    private class Pending(val dueMs: Long, val seq: Long, val task: () -> Unit) {
        var cancelled = false
    }

    var nowMs: Long = start
        private set

    private var seq = 0L
    private val pending = mutableListOf<Pending>()

    val clock: () -> Long = { nowMs }

    /** Wake-ups still waiting to fire. */
    val scheduled: Int get() = pending.count { !it.cancelled }

    override fun schedule(delayMs: Long, task: () -> Unit): LivenessWakeup {
        val entry = Pending(nowMs + maxOf(0, delayMs), seq++, task)
        pending += entry
        return LivenessWakeup { entry.cancelled = true }
    }

    fun advanceBy(ms: Long) {
        require(ms >= 0) { "VirtualTime only moves forward, got $ms" }
        val target = nowMs + ms
        while (true) {
            pending.removeAll { it.cancelled }
            val next = pending.filter { it.dueMs <= target }.minWithOrNull(compareBy<Pending>({ it.dueMs }, { it.seq })) ?: break
            pending.remove(next)
            nowMs = maxOf(nowMs, next.dueMs)
            next.task()
        }
        nowMs = target
    }
}
