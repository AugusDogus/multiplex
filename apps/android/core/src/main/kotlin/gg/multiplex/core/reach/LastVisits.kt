package gg.multiplex.core.reach

import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.net.PlexJson
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonObject

/** A server as it is remembered, which leaves out its access token. */
@Serializable
private data class KnownServer(val name: String, val machineIdentifier: String, val uri: String, val local: Boolean, val relay: Boolean, val owned: Boolean) {
    /** Without a token nothing is asked of it. */
    fun remembered() = VerifiedServer(name, machineIdentifier, uri, accessToken = "", local, relay, owned)

    companion object {
        fun of(server: VerifiedServer) = KnownServer(server.name, server.machineIdentifier, server.uri, server.local, server.relay, server.owned)
    }
}

@Serializable
private data class SavedVisit(val user: PlexUser, val server: String, val servers: List<KnownServer>, val pins: JsonObject)

/** Who was here last, and on which servers. */
data class LastVisit(val user: PlexUser, val server: VerifiedServer, val servers: List<VerifiedServer>, val pins: SidebarPins)

/** Remembers for each profile what a start needs besides the library, to open before any server answers. */
class LastVisits(private val answers: KeptAnswers) {
    fun save(visit: LastVisit, token: String) {
        val saved = SavedVisit(visit.user.copy(email = null), visit.server.machineIdentifier, visit.servers.map(KnownServer::of), visit.pins.experience)
        answers.keep(visit.user.uuid, NO_SERVER, VISIT, PlexJson.encodeToString(SavedVisit.serializer(), saved), secret = token)
    }

    /** The visit of [profile], on [preferred] if that was among its servers. */
    suspend fun read(profile: String, preferred: String?): LastVisit? {
        val text = answers.read(profile, NO_SERVER, VISIT) ?: return null
        val saved = try {
            PlexJson.decodeFromString(SavedVisit.serializer(), text)
        } catch (_: IllegalArgumentException) {
            null
        }
        val servers = saved?.servers.orEmpty().map(KnownServer::remembered)
        val server = servers.firstOrNull { it.machineIdentifier == preferred } ?: servers.firstOrNull { it.machineIdentifier == saved?.server }
        if (saved == null || server == null || saved.user.uuid != profile) {
            answers.drop(profile, NO_SERVER, VISIT)
            return null
        }
        return LastVisit(saved.user, server, servers, SidebarPins.parse(saved.pins) ?: SidebarPins.Empty)
    }

    private companion object {
        const val NO_SERVER = ""
        const val VISIT = "last visit"
    }
}
