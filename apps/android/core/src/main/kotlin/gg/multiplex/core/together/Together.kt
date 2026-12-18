package gg.multiplex.core.together

import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.Serializable
import java.net.URI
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

/** `server://<machineIdentifier>/com.plexapp.plugins.library<key>`, as Plex clients name what a room plays. */
data class SourceUri(val machineIdentifier: String, val key: String) {
    override fun toString(): String = "server://$machineIdentifier/$LIBRARY_PROVIDER$key"

    companion object {
        private const val LIBRARY_PROVIDER = "com.plexapp.plugins.library"

        /** The library provider segment is optional on input; the key must be server-relative. */
        private val PATTERN = Regex("""^server://([^/]+)(?:/com\.plexapp\.plugins\.library)?(/[^/\\].*)$""")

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

    suspend fun get(session: Session, id: String): PlexResult<Room> =
        resolveUrl("Load Watch Together room", context.endpoints.together, roomPath(id)).flatMap {
            http.json("Load Watch Together room", it, Room.serializer(), token = session.token)
        }

    /**
     * Live `together.plex.tv` has no join endpoint: joining is opening SyncPlay for the room.
     * Only the emulator tracks membership over `POST /rooms/:id/join`.
     */
    suspend fun join(session: Session, id: String): PlexResult<Room> =
        if (context.endpoints !is Endpoints.Emulator) {
            get(session, id)
        } else {
            resolveUrl("Join Watch Together room", context.endpoints.together, "${roomPath(id)}/join").flatMap {
                http.json("Join Watch Together room", it, Room.serializer(), token = session.token, method = HttpMethod.POST)
            }
        }

    suspend fun leave(session: Session, id: String): PlexResult<Unit> =
        if (context.endpoints !is Endpoints.Emulator) {
            PlexResult.ok(Unit)
        } else {
            resolveUrl("Leave Watch Together room", context.endpoints.together, "${roomPath(id)}/leave").flatMap {
                http.empty("Leave Watch Together room", it, token = session.token)
            }
        }

    /** SyncPlay endpoint for [room], honoring its advertised `syncplayHost` / `syncplayPort`. */
    fun syncplayUrl(room: Room): String {
        val base = URI(context.endpoints.syncplay)
        val host = room.syncplayHost?.takeIf { it.isNotBlank() } ?: base.host
        val port = room.syncplayPort ?: if (room.syncplayHost != null) -1 else base.port
        return URI(base.scheme, null, host, port, base.path, base.query, null).toString()
    }

    suspend fun remove(session: Session, id: String): PlexResult<Unit> =
        resolveUrl("Delete Watch Together room", context.endpoints.together, roomPath(id)).flatMap {
            http.empty("Delete Watch Together room", it, token = session.token, method = HttpMethod.DELETE)
        }
}
