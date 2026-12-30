package gg.multiplex.core.together

import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.Listing
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.SyncPlayFailure
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.Serializable
import java.net.URI
import java.net.URISyntaxException
import java.net.URLEncoder

/** Whoever has no name that can be shown is in the room all the same, which others then have not left. */
@Serializable
data class RoomUser(val id: Long, val title: String = "Someone")

@Serializable
data class Room(
    val id: String,
    val title: String,
    val type: String? = null,
    val sourceUri: String? = null,
    val syncplayHost: String? = null,
    val syncplayPort: Int? = null,
    val users: List<RoomUser> = emptyList(),
    /** The account that made the room. */
    val createdBy: Long? = null,
    /** When it was made, in whole seconds. */
    val startsAt: Long? = null,
) {
    /** Who made the room. Where nothing says so, they are listed first. */
    val hostId: Long? get() = createdBy ?: users.firstOrNull()?.id

    /**
     * A room that everybody but the account [userId] has left. Plex keeps listing it to them until they leave
     * too, or it expires. In one that somebody else made there is nothing to join any more.
     */
    fun isAbandoned(userId: Long): Boolean = createdBy != null && createdBy != userId && users.all { it.id == userId }
}

@Serializable
data class RoomInput(val title: String, val sourceUri: String, val users: List<Long> = emptyList())

@Serializable
private data class InviteInput(val users: List<Long>)

@Serializable
private data class RoomList(@Listing val rooms: List<Room> = emptyList())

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

private val HOST = Regex("^[A-Za-z0-9.-]+$")

/** Direct `together.plex.tv` room CRUD. No Multiplex service sits in between. */
class TogetherClient(private val context: PlexContext, private val http: PlexHttp) {
    private fun roomPath(id: String) = "/rooms/${URLEncoder.encode(id, "UTF-8")}"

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
        }.map { list -> list.rooms.filterNot { it.isAbandoned(session.user.id) } }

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

    /**
     * Takes this account out of a room for good, whoever made it: `DELETE /rooms/{id}`. The others keep the
     * room, which ends with the last of them. Whoever is out already is told 403 or 404, and has what they wanted.
     */
    suspend fun leave(session: Session, id: String): PlexResult<Unit> =
        resolveUrl("Leave Watch Together room", context.endpoints.together, roomPath(id)).flatMap {
            val left = http.empty("Leave Watch Together room", it, token = session.token, method = HttpMethod.DELETE)
            val error = (left as? PlexResult.Err)?.error
            if (error is PlexError.Http && error.status in 403..404) PlexResult.ok(Unit) else left
        }

    /**
     * SyncPlay endpoint for [room], honoring its advertised `syncplayHost` / `syncplayPort` only
     * when they stay on `*.plex.tv` (live) or on the configured emulator origin.
     */
    fun syncplayUrl(room: Room): PlexResult<String> {
        val base = URI(context.endpoints.syncplay)
        val host = room.syncplayHost ?: base.host
        val port = room.syncplayPort ?: if (room.syncplayHost != null) -1 else base.port
        fun refuse(why: String) = PlexResult.err(
            PlexError.SyncPlay(
                SyncPlayFailure.UnsafeEndpoint,
                "This room asks to connect somewhere that is not Plex, so Multiplex stayed out of it. Ask the host to make a new room.",
                "Room ${room.id} advertised SyncPlay at $host:$port, which $why",
            ),
        )
        if (!HOST.matches(host) || (port != -1 && port !in 1..65_535)) return refuse("is not a valid host and port")
        val url = try {
            URI(base.scheme, null, host, port, base.path, base.query, null)
        } catch (e: URISyntaxException) {
            return refuse("is not a valid address (${e.reason})")
        }
        val resolved = url.host?.lowercase() ?: return refuse("is not a valid host")
        return when (val endpoints = context.endpoints) {
            Endpoints.Live ->
                if (resolved == "syncplay.plex.tv" || resolved.endsWith(".plex.tv") || resolved.endsWith(".syncplay.plex.services")) PlexResult.ok(url.toString())
                else refuse("is not a Plex SyncPlay host")
            is Endpoints.Emulator -> {
                val origin = try {
                    URI(endpoints.origin)
                } catch (e: URISyntaxException) {
                    return refuse("cannot be checked against the emulator origin ${endpoints.origin}")
                }
                if (resolved == origin.host?.lowercase() && url.port == origin.port) PlexResult.ok(url.toString())
                else refuse("is not the configured emulator (${origin.authority})")
            }
        }
    }

    /** Invites Plex friends (by plex.tv user id) to an existing room: `POST /rooms/{id}/invite`. */
    suspend fun invite(session: Session, id: String, users: List<Long>): PlexResult<Unit> =
        resolveUrl("Invite friends to Watch Together room", context.endpoints.together, "${roomPath(id)}/invite").flatMap {
            http.empty(
                "Invite friends to Watch Together room",
                it,
                token = session.token,
                method = HttpMethod.POST,
                body = PlexJson.encodeToString(InviteInput.serializer(), InviteInput(users)),
            )
        }
}
