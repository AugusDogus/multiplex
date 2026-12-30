package gg.multiplex.core.discover

import gg.multiplex.core.auth.Session
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.net.HttpMethod
import gg.multiplex.core.net.Listing
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.flatMap
import gg.multiplex.core.net.map
import gg.multiplex.core.net.resolveUrl
import kotlinx.serialization.SerialName
import kotlinx.serialization.Serializable
import java.net.URLEncoder

/** One title on the account's Discover Watchlist. It may not be in any library the user can reach. */
@Serializable
data class WatchlistItem(
    /** Discover's id for the title, the last segment of its `plex://` guid. */
    val ratingKey: String,
    val type: String,
    val title: String,
    val guid: String? = null,
    val year: Int? = null,
    /** Absolute Discover artwork on plex.tv, or an emulator-relative path. */
    val thumb: String? = null,
    val art: String? = null,
) {
    /** The key to add or remove this entry with; null for an id Discover would not route. */
    val discoverKey: DiscoverKey? get() = DiscoverKey.parse(ratingKey)

    companion object {
        /** [item] as a watchlist entry, or null when Discover does not know it (no `plex://` guid, or not a movie or show). */
        fun of(item: MediaItem): WatchlistItem? = DiscoverKey.of(item)?.let { key ->
            WatchlistItem(key.value, item.type, item.title, item.guid, item.year, item.thumb, item.art)
        }
    }
}

/** A Discover rating key: the id in a `plex://movie/<id>` or `plex://show/<id>` guid. */
@JvmInline
value class DiscoverKey private constructor(val value: String) {
    companion object {
        private val ID = Regex("""^[A-Za-z0-9]+$""")
        private val GUID = Regex("""^plex://(movie|show)/([A-Za-z0-9]+)$""")

        fun parse(raw: String): DiscoverKey? = raw.takeIf(ID::matches)?.let(::DiscoverKey)

        fun parseGuid(guid: String?): DiscoverKey? = guid?.let(GUID::matchEntire)?.let { DiscoverKey(it.groupValues[2]) }

        /** Only movies and shows can be watchlisted; episodes and seasons point at their show elsewhere. */
        fun of(item: MediaItem): DiscoverKey? = if (item.type in WATCHLISTABLE) parseGuid(item.guid) else null

        private val WATCHLISTABLE = setOf("movie", "show")
    }
}

@Serializable
private data class WatchlistBody(@SerialName("MediaContainer") val container: WatchlistContainer)

@Serializable
private data class WatchlistContainer(
    val totalSize: Int? = null,
    /** Null for each entry that cannot be read. */
    @Listing @SerialName("Metadata") val metadata: List<WatchlistItem?> = emptyList(),
)

/** One page of the watchlist and the total Discover reported. [received] also counts the entries that could not be read. */
data class WatchlistPage(val items: List<WatchlistItem>, val totalSize: Int?, val received: Int = items.size)

/** Client-direct Discover Watchlist on `discover.provider.plex.tv`, with the account token. */
class WatchlistClient(private val context: PlexContext, private val http: PlexHttp) {
    suspend fun watchlist(session: Session, start: Int = 0, size: Int = PAGE_SIZE): PlexResult<WatchlistPage> {
        val operation = "Load your Watchlist"
        val path = "/library/sections/watchlist/all?X-Plex-Container-Start=${start.coerceAtLeast(0)}&X-Plex-Container-Size=${size.coerceAtLeast(1)}"
        return resolveUrl(operation, context.endpoints.discover, path).flatMap { url ->
            http.json(operation, url, WatchlistBody.serializer(), token = session.token)
        }.map { WatchlistPage(it.container.metadata.filterNotNull(), it.container.totalSize, it.container.metadata.size) }
    }

    /**
     * The whole Watchlist, [PAGE_SIZE] entries per request, until Discover's `totalSize` is reached.
     * Stops after [MAX_PAGES] pages ([PAGE_SIZE] x [MAX_PAGES] entries) so a misreported total can
     * never loop; an entry that shifts between pages while loading appears once.
     */
    suspend fun all(session: Session): PlexResult<List<WatchlistItem>> {
        val items = mutableListOf<WatchlistItem>()
        var start = 0
        repeat(MAX_PAGES) {
            val page = when (val loaded = watchlist(session, start, PAGE_SIZE)) {
                is PlexResult.Ok -> loaded.value
                is PlexResult.Err -> return loaded
            }
            items += page.items
            start += page.received
            val total = page.totalSize
            if (page.received == 0 || total == null || start >= total) return PlexResult.ok(items.distinctBy { it.ratingKey })
        }
        return PlexResult.ok(items.distinctBy { it.ratingKey })
    }

    suspend fun add(session: Session, key: DiscoverKey): PlexResult<Unit> = action(session, "Add to your Watchlist", "/actions/addToWatchlist", key)

    suspend fun remove(session: Session, key: DiscoverKey): PlexResult<Unit> = action(session, "Remove from your Watchlist", "/actions/removeFromWatchlist", key)

    private suspend fun action(session: Session, operation: String, path: String, key: DiscoverKey): PlexResult<Unit> =
        resolveUrl(operation, context.endpoints.discover, "$path?ratingKey=${URLEncoder.encode(key.value, "UTF-8")}").flatMap { url ->
            http.empty(operation, url, token = session.token, method = HttpMethod.PUT)
        }

    companion object {
        const val PAGE_SIZE = 50
        const val MAX_PAGES = 10
    }
}
