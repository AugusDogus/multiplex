package gg.multiplex.core.reach

import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.selects.select
import kotlinx.coroutines.withTimeoutOrNull

/** What one try to open the account came to. */
sealed interface Attempt<out T> {
    data class Opened<T>(val value: T) : Attempt<T>

    /** plex.tv refused the sign-in itself, so the viewer has to sign in again. */
    data object Refused : Attempt<Nothing>

    /** What it was for is not there any more, such as a Home that was left. It says nothing about the sign-in. */
    data object Over : Attempt<Nothing>
    data class Failed(val why: Unreached) : Attempt<Nothing>
}

/**
 * Tries until the account opens, the sign-in is refused or nobody needs it any more, further apart each time. [nowMs] is the
 * clock [NextTry.Waiting] is told in.
 */
class Reconnect<T>(first: Reaching, private val nowMs: () -> Long, private val attempt: suspend (tries: Int) -> Attempt<T>) {
    private val _state = MutableStateFlow(first)
    val state: StateFlow<Reaching> = _state.asStateFlow()

    private val held = MutableStateFlow(false)
    private val nudges = Channel<Unit>(Channel.CONFLATED)
    private val restarts = Channel<Unit>(Channel.CONFLATED)

    /** Tries now instead of sitting out the wait. [restart] also gives up on a try under way, such as one from before the network was back. */
    fun again(restart: Boolean = false) {
        (if (restart) restarts else nudges).trySend(Unit)
    }

    /**
     * While held no new try starts, and a server that answers waits: nothing may move away under a
     * viewer who is choosing a server or using a download.
     */
    fun hold(on: Boolean) {
        held.value = on
    }

    /** Ends with anything but [Attempt.Failed]. */
    suspend fun run(): Attempt<T> = coroutineScope {
        val patience = launch {
            delay(PATIENCE_MS)
            _state.update { if (it.failure == null) it.copy(slow = true) else it }
        }
        var tries = 0
        var end: Attempt<T>? = null
        while (end == null) {
            held.first { !it }
            _state.update { it.copy(next = NextTry.Trying) }
            val running = async { attempt(tries) }
            val outcome = select {
                running.onAwait { it }
                restarts.onReceive { null }
            }
            when (outcome) {
                null -> running.cancel()
                is Attempt.Failed -> {
                    val wait = delayMs(tries++)
                    _state.update { it.copy(failure = outcome.why, next = NextTry.Waiting(nowMs() + wait)) }
                    // One asked for while that try was still under way has had its answer.
                    nudges.tryReceive()
                    withTimeoutOrNull(wait) {
                        select {
                            nudges.onReceive {}
                            restarts.onReceive {}
                        }
                    }
                }
                is Attempt.Opened -> {
                    held.first { !it }
                    end = outcome
                }
                Attempt.Refused, Attempt.Over -> end = outcome
            }
        }
        patience.cancel()
        end
    }

    companion object {
        /** How long the first try may take before the viewer is told. */
        const val PATIENCE_MS = 6_000L

        /** 3 s after the first try, then twice as long each time, up to half a minute: whoever has the app open would wait that long at most. */
        fun delayMs(tries: Int): Long = minOf(3_000L shl minOf(tries, 10), 30_000L)

        /** How long a server may take to say who it is: longer each time, for one that is only slow. */
        fun identityTimeoutMs(tries: Int): Long = minOf(4_000L shl minOf(tries, 10), 20_000L)
    }
}
