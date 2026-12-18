package gg.multiplex.core.together

import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.Serializable
import java.net.URLEncoder

@Serializable
data class RoomUser(val id: Long, val title: String)

@Serializable
data class Room(
    val id: String,
    val title: String,
    val type: String? = null,
    val sourceUri: String? = null,
    val syncplayHost: String? = null,
    val syncplayPort: Int? = null,
    val users: List<RoomUser> = emptyList(),
)

@Serializable
data class RoomInput(val title: String, val sourceUri: String, val users: List<Long> = emptyList())

@Serializable
private data class RoomList(val rooms: List<Room> = emptyList())

/** `server://<machineIdentifier>/<key>`: how a room names what it plays. */
data class SourceUri(val machineIdentifier: String, val key: String) {
    override fun toString(): String = "server://$machineIdentifier$key"

    companion object {
        private val PATTERN = Regex("^server://([^/]+)(/.+)$")

        fun parse(uri: String): SourceUri? = PATTERN.matchEntire(uri)?.let { match ->
            SourceUri(match.groupValues[1], match.groupValues[2])
        }
    }
}

/** Direct `together.plex.tv` room CRUD. No Multiplex service sits in between. */
class TogetherClient(private val context: PlexContext, private val http: PlexHttp) {
    private fun roomPath(id: String) = "/rooms/${URLEncoder.encode(id, Charsets.UTF_8)}"

    suspend fun create(session: Session, input: RoomInput): PlexResult<Room> =
        resolveUrl("Create Watch Together room", context.endpoints.together, "/rooms").flatMap {
            http.json(
                "Create Watch Together room",
                it,
                Room.serializer(),
                token = session.token,
                method = HttpMethod.POST,
                body = PlexJson.encodeToString(RoomInput.serializer(), input),
            )
        }

    suspend fun list(session: Session): PlexResult<List<Room>> =
        resolveUrl("List Watch Together rooms", context.endpoints.together, "/rooms").flatMap {
            http.json("List Watch Together rooms", it, RoomList.serializer(), token = session.token)
        }.map { it.rooms }

    suspend fun join(session: Session, id: String): PlexResult<Room> =
        resolveUrl("Join Watch Together room", context.endpoints.together, "${roomPath(id)}/join").flatMap {
            http.json("Join Watch Together room", it, Room.serializer(), token = session.token, method = HttpMethod.POST)
        }

    suspend fun leave(session: Session, id: String): PlexResult<Unit> =
        resolveUrl("Leave Watch Together room", context.endpoints.together, "${roomPath(id)}/leave").flatMap {
            http.empty("Leave Watch Together room", it, token = session.token)
        }

    suspend fun remove(session: Session, id: String): PlexResult<Unit> =
        resolveUrl("Delete Watch Together room", context.endpoints.together, roomPath(id)).flatMap {
            http.empty("Delete Watch Together room", it, token = session.token, method = HttpMethod.DELETE)
        }
}
