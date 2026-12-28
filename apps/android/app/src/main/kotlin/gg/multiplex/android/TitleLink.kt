package gg.multiplex.android

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import java.net.URI
import java.net.URISyntaxException
import java.net.URLDecoder
import java.net.URLEncoder

/**
 * A shared link to a title, as `spec/links.md` has it for every Multiplex app:
 * `https://multiplex.gg/item/<ratingKey>?server=<machineIdentifier>`, `/watch/<ratingKey>` to play it
 * at once, and `/collection/<ratingKey>?title=<title>`. A rating key means nothing without its
 * server; older links have none, and open on the server being browsed.
 */
sealed interface TitleLink {
    val ratingKey: String
    val server: String?

    data class Item(override val ratingKey: String, override val server: String?) : TitleLink
    data class Watch(override val ratingKey: String, override val server: String) : TitleLink
    data class Collection(override val ratingKey: String, override val server: String?, val title: String) : TitleLink

    companion object {
        private const val ORIGIN = "https://multiplex.gg"
        private const val HOST = "multiplex.gg"
        private const val TITLE_CHARS = 120
        private val KEY = Regex("^[A-Za-z0-9_-]{1,128}$")

        fun of(server: VerifiedServer, item: MediaItem): String =
            if (item.type == MediaCollection.TYPE) {
                "$ORIGIN/collection/${encode(item.ratingKey)}?title=${encode(item.title)}&server=${encode(server.machineIdentifier)}"
            } else {
                "$ORIGIN/item/${encode(item.ratingKey)}?server=${encode(server.machineIdentifier)}"
            }

        /** Null for anything else, a link with a damaged server included: guessing one could open another title. */
        fun parse(uri: String?): TitleLink? {
            val parsed = try {
                URI(uri ?: return null)
            } catch (_: URISyntaxException) {
                return null
            }
            if (parsed.scheme?.lowercase() != "https" || parsed.host?.lowercase() != HOST || parsed.port != -1) return null
            val segments = parsed.rawPath.orEmpty().split('/').filter(String::isNotEmpty)
            val key = segments.getOrNull(1)?.takeIf { segments.size == 2 && KEY.matches(it) } ?: return null
            val query = parsed.rawQuery.orEmpty().split('&').filter(String::isNotEmpty).associate { it.substringBefore('=') to decode(it.substringAfter('=', "")) }
            val server = query["server"]
            if ("server" in query && (server == null || !KEY.matches(server))) return null
            return when (segments[0]) {
                "item" -> Item(key, server)
                // Without a server this address is a room's: see [RoomDeepLink].
                "watch" -> server?.let { Watch(key, it) }
                "collection" -> Collection(key, server, query["title"]?.take(TITLE_CHARS)?.takeIf(String::isNotBlank) ?: "Collection")
                else -> null
            }
        }

        private fun encode(text: String): String = URLEncoder.encode(text, "UTF-8").replace("+", "%20")

        private fun decode(text: String): String? = try {
            URLDecoder.decode(text, "UTF-8")
        } catch (_: IllegalArgumentException) {
            null
        }
    }
}

/** What a [TitleLink] led to, for the screens to open. */
data class LinkedTitle(val server: VerifiedServer, val item: MediaItem, val play: Boolean)
