package gg.multiplex.core.together

import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexJson
import kotlinx.serialization.SerializationException
import kotlinx.serialization.json.JsonObject
import kotlinx.serialization.json.JsonPrimitive
import kotlinx.serialization.json.buildJsonObject
import kotlinx.serialization.json.put

/**
 * The name a seat joins SyncPlay with: `{"userID":"81","deviceIdentifier":...}`, as in Plex's own
 * apps, which show nobody who joined under another kind of name. Older versions of Multiplex joined
 * with the account's username. Never text for a viewer: [LobbyRoster] says what people are called.
 */
object SeatName {
    /** The name this device joins with. */
    fun of(userId: Long, identity: ClientIdentity): String = buildJsonObject {
        put("userID", userId.toString())
        put("deviceIdentifier", identity.clientIdentifier)
        put("deviceName", "${identity.product} ${identity.platform}")
    }.toString()

    /** Whether [name] is of that kind, even if it cannot be read. */
    fun isStructured(name: String): Boolean = name.startsWith("{")

    /** The Plex account in [name], if it says. */
    fun account(name: String): Long? {
        if (!isStructured(name)) return null
        val identity = try {
            // SyncPlay appends underscores to a name already taken.
            PlexJson.parseToJsonElement(name.trimEnd('_'))
        } catch (_: SerializationException) {
            return null
        }
        return ((identity as? JsonObject)?.get("userID") as? JsonPrimitive)?.content?.toLongOrNull()
    }
}
