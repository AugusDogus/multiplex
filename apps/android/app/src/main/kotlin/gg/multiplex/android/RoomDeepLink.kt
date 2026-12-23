package gg.multiplex.android

import java.net.URI
import java.net.URISyntaxException

/**
 * Incoming Watch Together links only: `multiplex://room/<id>`, and App Links on the `multiplex.gg`
 * host whose path is `/r/<id>` or `/watch/<id>`. Anything else, including other hosts, ports or
 * extra path segments, is not a room link. Multiplex never mints these links: Plex invites friends
 * itself (`POST /rooms/{id}/invite`). Parsed with `java.net.URI` so it runs in plain JVM tests.
 */
object RoomDeepLink {
    private val ROOM_ID = Regex("^[A-Za-z0-9_-]{1,128}$")
    private const val WEB_HOST = "multiplex.gg"

    /** The link Copy Room Link shares; [parse] reads it back. */
    fun of(roomId: String): String = "https://$WEB_HOST/watch/$roomId"

    fun parse(uri: String?): String? {
        if (uri == null) return null
        val parsed = try {
            URI(uri)
        } catch (_: URISyntaxException) {
            return null
        }
        val segments = parsed.rawPath.orEmpty().split('/').filter(String::isNotEmpty)
        val id = when (parsed.scheme?.lowercase()) {
            "multiplex" -> segments.singleOrNull().takeIf { parsed.host?.lowercase() == "room" }
            "https" -> segments.getOrNull(1).takeIf {
                parsed.host?.lowercase() == WEB_HOST && parsed.port == -1 && segments.size == 2 && segments[0] in setOf("r", "watch")
            }
            else -> null
        }
        return id?.takeIf(ROOM_ID::matches)
    }
}
