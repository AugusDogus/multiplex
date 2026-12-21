package gg.multiplex.core.syncplay

import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit

/**
 * Silence budget for one SyncPlay socket. After [idlePingMs] without an inbound frame the client
 * probes with `Ping`; when [pongTimeoutMs] more pass without any frame, the link is a silent
 * blackhole (no FIN or RST ever arrives) and is torn down.
 */
data class LivenessConfig(val idlePingMs: Long = 15_000, val pongTimeoutMs: Long = 10_000) {
    init {
        require(idlePingMs > 0 && pongTimeoutMs > 0) {
            "LivenessConfig needs positive timeouts, got idlePingMs=$idlePingMs pongTimeoutMs=$pongTimeoutMs"
        }
    }
}

/** What the session must do after a [LivenessWatchdog.poll]. */
sealed interface LivenessVerdict {
    /** Frames are flowing; poll again at [LivenessWatchdog.deadlineMs]. */
    data object Alive : LivenessVerdict

    /** The link went quiet: send one `Ping` probe. */
    data object Probe : LivenessVerdict

    /** The probe went unanswered: the socket is dead even though it never closed. */
    data class Expired(val silentMs: Long) : LivenessVerdict
}

data class LivenessStep(val watchdog: LivenessWatchdog, val verdict: LivenessVerdict)

/**
 * Immutable silent-blackhole detector. Every inbound frame resets it; [poll] at or after
 * [deadlineMs] escalates from quiet to probe to expiry. Time comes only from the caller, so tests
 * and Tear drive it with a virtual clock and no real sleeps.
 */
data class LivenessWatchdog(
    val config: LivenessConfig,
    val lastInboundMs: Long,
    /** When the unanswered probe was sent; null while no probe is outstanding. */
    val probeSentAtMs: Long? = null,
) {
    /** The earliest time [poll] can return something other than [LivenessVerdict.Alive]. */
    val deadlineMs: Long
        get() = probeSentAtMs?.let { it + config.pongTimeoutMs } ?: (lastInboundMs + config.idlePingMs)

    /** Any inbound frame (such as a State tick or Pong) proves the link is alive. */
    fun onInbound(nowMs: Long): LivenessWatchdog = copy(lastInboundMs = maxOf(lastInboundMs, nowMs), probeSentAtMs = null)

    fun poll(nowMs: Long): LivenessStep = when {
        nowMs < deadlineMs -> LivenessStep(this, LivenessVerdict.Alive)
        probeSentAtMs == null -> LivenessStep(copy(probeSentAtMs = nowMs), LivenessVerdict.Probe)
        else -> LivenessStep(this, LivenessVerdict.Expired(nowMs - lastInboundMs))
    }

    companion object {
        /** WebSocket close code reported when the watchdog tears a silent socket down. */
        const val HEARTBEAT_TIMEOUT_CODE = 4_000

        fun start(config: LivenessConfig, nowMs: Long): LivenessWatchdog = LivenessWatchdog(config, nowMs)
    }
}

/** A pending wake-up that can be withdrawn. */
fun interface LivenessWakeup {
    fun cancel()
}

/** Runs the watchdog's wake-ups; tests and Tear swap in a virtual-time scheduler. */
fun interface LivenessScheduler {
    fun schedule(delayMs: Long, task: () -> Unit): LivenessWakeup

    companion object {
        private val shared: ScheduledExecutorService by lazy {
            Executors.newSingleThreadScheduledExecutor { runnable ->
                Thread(runnable, "syncplay-liveness").apply { isDaemon = true }
            }
        }

        /** One daemon thread shared by every session; wake-ups are cheap and short. */
        val Daemon: LivenessScheduler = LivenessScheduler { delayMs, task ->
            val future = shared.schedule(task, maxOf(0, delayMs), TimeUnit.MILLISECONDS)
            LivenessWakeup { future.cancel(false) }
        }
    }
}
