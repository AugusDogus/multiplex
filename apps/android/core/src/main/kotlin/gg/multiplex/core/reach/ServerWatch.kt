package gg.multiplex.core.reach

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/**
 * Notices that a server has gone, and that it is back. One that answers is not asked: a request that
 * failed or takes long has it looked at once, and only a server that does not answer that either is
 * gone. One lost request is not worth a word.
 *
 * To be used from one thread. The rules are the web app's.
 */
class ServerWatch<T>(
    private val scope: CoroutineScope,
    private val nowMs: () -> Long,
    /** Whether anybody would see that it is gone. */
    private val isWatched: (machineIdentifier: String) -> Boolean,
    /** One light request: null when it is answered. */
    private val look: suspend (machineIdentifier: String) -> Unreached?,
    private val reopen: suspend (machineIdentifier: String, tries: Int) -> Attempt<T>,
    private val first: (machineIdentifier: String, why: Unreached) -> Reaching,
    private val onEnd: (machineIdentifier: String, end: Attempt<T>) -> Unit,
    /** It answers, and what failed meanwhile can be read again. */
    private val onBack: (machineIdentifier: String) -> Unit,
) {
    private class Entry(var missed: Boolean) {
        var link: Reconnect<*>? = null
        var hurriedAtMs: Long? = null
        var job: Job? = null
    }

    private val entries = mutableMapOf<String, Entry>()
    private val readAgainAtMs = mutableMapOf<String, Long>()
    private val _gone = MutableStateFlow<Map<String, Reaching>>(emptyMap())

    /** The servers there is something to say of. */
    val gone: StateFlow<Map<String, Reaching>> = _gone.asStateFlow()

    private val _doubted = MutableStateFlow<Set<String>>(emptySet())

    /** The servers that something failed on just now, until it is known whether they are there. */
    val doubted: StateFlow<Set<String>> = _doubted.asStateFlow()

    /** [missed] is whether something failed, rather than that it takes long. */
    fun doubt(id: String, missed: Boolean) {
        val known = entries[id]
        if (known != null) {
            if (missed) known.missed = true
            return
        }
        if (!isWatched(id)) return
        val entry = Entry(missed)
        entries[id] = entry
        _doubted.update { it + id }
        entry.job = scope.launch {
            // One dropped connection, or a restart that is over already.
            delay(SETTLE_MS)
            val why = look(id)
            if (why == null) {
                settled(id)
                val due = entry.missed && readAgainAtMs[id].let { it == null || nowMs() - it > AGAIN_MS }
                if (due) {
                    readAgainAtMs[id] = nowMs()
                    onBack(id)
                }
                return@launch
            }
            show(id, first(id, why))
            val link = Reconnect(first(id, why), nowMs) { tries -> reopen(id, tries) }
            entry.link = link
            val shown = launch { link.state.collect { show(id, it) } }
            val end = link.run()
            shown.cancel()
            settled(id)
            onEnd(id, end)
            if (end is Attempt.Opened) onBack(id)
        }
    }

    /** A page wants something of it, which is a good time for a try, but not for one after the other. */
    fun wanted(id: String) {
        val entry = entries[id] ?: return
        entry.missed = true
        val now = nowMs()
        if (entry.hurriedAtMs.let { it != null && now - it < HURRY_MS }) return
        entry.hurriedAtMs = now
        entry.link?.again()
    }

    /** The app opens on what was here last time, and [link] is how it tries to reach the server. */
    fun starting(id: String, link: Reconnect<*>) {
        leave(id)
        entries[id] = Entry(missed = false).also { it.link = link }
        _doubted.update { it + id }
    }

    fun show(id: String, reaching: Reaching) {
        if (id !in entries || !reaching.hasCard) return
        _gone.update { it + (id to reaching) }
        _doubted.update { it - id }
    }

    /** Nothing more is tried for [id]. */
    fun settled(id: String) {
        entries.remove(id)
        _gone.update { it - id }
        _doubted.update { it - id }
    }

    fun again(id: String) = entries[id]?.link?.again()

    /** The network is back, or the viewer is: now is a good time for all of them. */
    fun againAll(restart: Boolean = false) = entries.values.forEach { it.link?.again(restart) }

    fun hold(on: Boolean) = entries.values.forEach { it.link?.hold(on) }

    /** Lets go of the servers that no page is on any more. */
    fun leaveUnwatched() = entries.keys.filterNot(isWatched).forEach(::leave)

    fun leaveAll() = entries.keys.toList().forEach(::leave)

    private fun leave(id: String) {
        entries[id]?.job?.cancel()
        settled(id)
    }

    companion object {
        /** A request that takes this long has the server looked at, long before it gives up. */
        const val SLOW_MS = 5_000L
        private const val SETTLE_MS = 1_000L

        /** How often pages can bring a try forward. */
        private const val HURRY_MS = 5_000L

        /** One thing that fails over and over is read again by itself this often at most. */
        private const val AGAIN_MS = 60_000L
    }
}
