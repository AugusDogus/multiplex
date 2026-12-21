package gg.multiplex.android

import java.net.URI
import java.net.URISyntaxException

/**
 * Incoming Watch Together links: `multiplex://room/<id>` and the App Link
 * `https://multiplex.gg/r/<id>` or `https://multiplex.gg/watch/<id>`. Anything else, including other hosts, ports or extra path
 * segments, is not a room link. Parsed with `java.net.URI` so it runs in plain JVM tests.
 */
object RoomDeepLink {
    private val ROOM_ID = Regex("^[A-Za-z0-9_-]{1,128}$")
    private const val WEB_HOST = "multiplex.gg"

    /** The shareable App Link for a room (`https://multiplex.gg/r/<id>`), or null when [roomId] could not round-trip through [parse]. */
    fun invite(roomId: String): String? = roomId.takeIf(ROOM_ID::matches)?.let { "https://$WEB_HOST/r/$it" }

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
