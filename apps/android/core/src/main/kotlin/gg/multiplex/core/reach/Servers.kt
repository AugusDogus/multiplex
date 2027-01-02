package gg.multiplex.core.reach

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update

/**
 * The servers of whoever is signed in, as they are reached right now. A page keeps the server it was
 * opened with, which can have another address since, or was only remembered from last time.
 */
class Servers {
    /** One without a token is remembered, and not reached yet. */
    data class Known(val profile: String? = null, val servers: Map<String, VerifiedServer> = emptyMap(), val gone: Map<String, ServerLoss> = emptyMap()) {
        fun of(server: VerifiedServer): VerifiedServer = servers[server.machineIdentifier] ?: server
    }

    /** Hears how requests go, which is how anybody notices that a server has gone. */
    interface Listener {
        fun onAnswer(machineIdentifier: String, loss: ServerLoss?)

        /** A request is taking long, and may yet be answered. */
        fun onSlow(machineIdentifier: String)

        /** A page wants something of a server that is gone, which is a good time to look again. */
        fun onWanted(machineIdentifier: String)
    }

    private val _known = MutableStateFlow(Known())
    val known: StateFlow<Known> = _known.asStateFlow()

    @Volatile
    var listener: Listener? = null

    /** The account of [profile] has [servers]. Another profile leaves nothing of the one before. */
    fun open(profile: String, servers: List<VerifiedServer>) {
        _known.value = Known(profile, servers.associateBy { it.machineIdentifier })
    }

    fun add(server: VerifiedServer) = _known.update { it.copy(servers = it.servers + (server.machineIdentifier to server), gone = it.gone - server.machineIdentifier) }

    fun close() {
        _known.value = Known()
    }

    fun setGone(machineIdentifier: String, loss: ServerLoss?) = _known.update {
        it.copy(gone = if (loss == null) it.gone - machineIdentifier else it.gone + (machineIdentifier to loss))
    }

    fun current(server: VerifiedServer): VerifiedServer = known.value.of(server)

    /** Null when the server is gone: nothing it is asked now would be answered. A server that is only remembered is waited for, but not past a change of profile. */
    suspend fun route(server: VerifiedServer): Known? {
        val id = server.machineIdentifier
        val asking = known.value.profile
        fun isOver(now: Known) = asking != null && now.profile != asking
        val now = known.first { isOver(it) || id in it.gone || id !in it.servers || it.of(server).accessToken.isNotEmpty() }
        return now.takeUnless { isOver(it) || id in it.gone || it.of(server).accessToken.isEmpty() }
    }

    companion object {
        /** What a request says that was not even sent. */
        fun notAsked(operation: String, server: VerifiedServer, loss: ServerLoss): PlexError =
            PlexError.Network(operation, server.uri, "the server is gone", loss.message(server.name))
    }
}
