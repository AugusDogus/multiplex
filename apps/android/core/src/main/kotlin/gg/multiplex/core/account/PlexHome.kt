package gg.multiplex.core.account

import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import kotlinx.serialization.json.JsonArray
import kotlinx.serialization.json.JsonElement
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonTransformingSerializer
import java.net.URLEncoder

/** One Plex Home profile from `GET /api/v2/home/users`. */
@Serializable
data class HomeUser(
    val id: Long,
    val uuid: String,
    val title: String,
    val username: String? = null,
    val thumb: String? = null,
    val admin: Boolean = false,
    val guest: Boolean = false,
    val restricted: Boolean = false,
    /** Switching into this profile needs its 4-digit Plex Home PIN. */
    @SerialName("protected") val pinProtected: Boolean = false,
)

@Serializable
private data class HomeUsersBody(val users: List<HomeUser> = emptyList())

/** plex.tv answers either `{"users":[...]}` or a bare array depending on the API revision. */
private object HomeUsersSerializer : JsonTransformingSerializer<HomeUsersBody>(HomeUsersBody.serializer()) {
    override fun transformDeserialize(element: JsonElement): JsonElement =
        if (element is JsonArray) JsonObject(mapOf("users" to element)) else element
}

@Serializable
private data class SwitchedUser(
    val id: Long,
    val uuid: String,
    val title: String,
    val username: String? = null,
    val thumb: String? = null,
    val authToken: String,
)

/** A Plex Home PIN: exactly four digits, validated before anything is sent. */
@JvmInline
value class HomePin private constructor(val digits: String) {
    companion object {
        fun parse(raw: String): HomePin? = raw.trim().takeIf { it.length == 4 && it.all { c -> c in '0'..'9' } }?.let(::HomePin)
    }
}

/** Client-direct Plex Home profiles: list them and switch the signed-in token to one. */
class PlexHomeClient(private val context: PlexContext, private val http: PlexHttp) {
    suspend fun users(session: Session): PlexResult<List<HomeUser>> =
        resolveUrl("List Plex Home profiles", context.endpoints.plexTv, "/api/v2/home/users").flatMap { url ->
            http.json("List Plex Home profiles", url, HomeUsersSerializer, token = session.token)
        }.map { it.users }

    /**
     * Switches to [user], returning a session carrying that profile's own token. A refused PIN is
     * a [PlexError.ProfilePin]; the current session stays valid either way.
     */
    suspend fun switch(session: Session, user: HomeUser, pin: HomePin?): PlexResult<Session> {
        val operation = "Switch to ${user.title}"
        val query = pin?.let { "?pin=${it.digits}" } ?: ""
        val path = "/api/v2/home/users/${URLEncoder.encode(user.uuid, Charsets.UTF_8)}/switch$query"
        val switched = resolveUrl(operation, context.endpoints.plexTv, path).flatMap { url ->
            http.json(operation, url, SwitchedUser.serializer(), token = session.token, method = HttpMethod.POST)
        }
        return when (switched) {
            is PlexResult.Ok -> {
                val u = switched.value
                PlexResult.ok(Session(PlexUser(u.id, u.uuid, u.username?.takeIf(String::isNotBlank) ?: u.title, u.title, u.thumb), u.authToken))
            }
            is PlexResult.Err -> {
                val error = switched.error
                val refused = error is PlexError.Http && error.status in PIN_REFUSED
                if (refused && user.pinProtected) {
                    PlexResult.err(
                        PlexError.ProfilePin(
                            user.uuid,
                            "The PIN for ${user.title} was not accepted. You are still signed in as ${session.user.title}; re-enter the 4-digit PIN to switch.",
                        ),
                    )
                } else {
                    switched
                }
            }
        }
    }

    private companion object {
        val PIN_REFUSED = setOf(400, 401, 403, 422)
    }
}
