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
    fun account(name: String): Long? = text(name, "userID")?.toLongOrNull()

    /**
     * Whether the seat goes on to the next episode by itself, as every app of ours does. They join as
     * "Multiplex Android", "Multiplex Web" and so on, and consoles as "Multiplex".
     */
    fun goesOn(name: String): Boolean = text(name, "deviceName")?.let { it == "Multiplex" || it.startsWith("Multiplex ") } == true

    /** [name] without the underscores SyncPlay appends to one already taken. */
    fun bare(name: String): String = name.trimEnd('_')

    private fun text(name: String, key: String): String? {
        if (!isStructured(name)) return null
        val identity = try {
            PlexJson.parseToJsonElement(bare(name))
        } catch (_: SerializationException) {
            return null
        }
        return ((identity as? JsonObject)?.get(key) as? JsonPrimitive)?.content
    }
}
