package gg.multiplex.core.media

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.map
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope

/** What a server has with one person in it. */
data class Appearances(
    val movies: List<MediaItem>,
    val shows: List<MediaItem>,
    /** Only for somebody who is in no movie or show as a whole, such as a guest in one episode. */
    val episodes: List<MediaItem>,
) {
    /** What there is, under the name of its kind. */
    val rows: List<Pair<String, List<MediaItem>>>
        get() = listOf("Movies" to movies, "TV Shows" to shows, "Episodes" to episodes).filter { (_, items) -> items.isNotEmpty() }

    fun map(change: (MediaItem) -> MediaItem) = Appearances(movies.map(change), shows.map(change), episodes.map(change))
}

/** The members of a cast. */
object Cast {
    /** Plex's numbers for the types of titles. */
    private const val MOVIE = 1
    private const val SHOW = 2
    private const val EPISODE = 4
    private val actorFilter = Regex("""(?:^|[?&])actor=(\d{1,20})(?:&|$)""")

    /** The server's number for [person], by which it lists what else they are in. */
    fun idOf(person: Tag): String? = person.filter?.let(::idIn) ?: person.id?.toString()

    /** The number of the person whose titles [listing] is the address of. */
    fun idIn(listing: String): String? = actorFilter.find(listing)?.groupValues?.get(1)

    /** Everything on [server] with [person] in it, in every library of movies and shows, newest first. */
    suspend fun appearances(client: LibraryClient, server: VerifiedServer, person: String): PlexResult<Appearances> {
        val sections = when (val loaded = client.sections(server)) {
            is PlexResult.Err -> return loaded
            is PlexResult.Ok -> loaded.value
        }

        suspend fun list(kind: String, type: Int): PlexResult<List<MediaItem>> = coroutineScope {
            val lists = sections.filter { it.type == kind }.map { async { client.withPerson(server, it.key, type, person) } }.awaitAll()
            lists.firstNotNullOfOrNull { it as? PlexResult.Err } ?: PlexResult.ok(lists.flatMap { (it as? PlexResult.Ok)?.value.orEmpty() })
        }
        return coroutineScope {
            val asked = listOf(async { list("movie", MOVIE) }, async { list("show", SHOW) }).awaitAll()
            asked.firstNotNullOfOrNull { it as? PlexResult.Err }?.let { return@coroutineScope it }
            val (movies, shows) = asked.map { (it as? PlexResult.Ok)?.value.orEmpty() }
            if (movies.isNotEmpty() || shows.isNotEmpty()) PlexResult.ok(Appearances(movies, shows, emptyList())) else list("show", EPISODE).map { Appearances(emptyList(), emptyList(), it) }
        }
    }
}
