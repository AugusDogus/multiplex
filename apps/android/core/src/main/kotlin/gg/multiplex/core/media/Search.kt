package gg.multiplex.core.media

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.async
import kotlinx.coroutines.awaitAll
import kotlinx.coroutines.coroutineScope

/** One result and the server that has it. */
data class SearchHit(val server: VerifiedServer, val item: MediaItem)

data class SearchGroup(val title: String, val hits: List<SearchHit>)

/** What every connected server found. A server that could not answer is named in [failures] and hides nothing. */
data class SearchResults(val groups: List<SearchGroup>, val failures: List<PlexError>) {
    companion object {
        private const val PER_GROUP = 10

        private val GROUPS = listOf(
            "Movies" to setOf("movie"),
            "TV Shows & Episodes" to setOf("show", "season", "episode"),
            "Music" to setOf("artist", "album", "track"),
            "Collections" to setOf("collection"),
            "Photos" to setOf("photo", "photoalbum"),
        )

        /** Groups the answers by kind, best server first, the way each server ranked them. */
        fun of(answers: List<Pair<VerifiedServer, PlexResult<List<Hub>>>>): SearchResults {
            val hits = answers.flatMap { (server, answer) ->
                (answer as? PlexResult.Ok)?.value.orEmpty().flatMap { it.items }.map { SearchHit(server, it) }
            }.distinctBy { it.server.machineIdentifier to it.item.ratingKey }
            return SearchResults(
                groups = GROUPS.mapNotNull { (title, types) ->
                    hits.filter { it.item.type in types }.take(PER_GROUP).ifEmpty { null }?.let { SearchGroup(title, it) }
                },
                failures = answers.mapNotNull { (_, answer) -> (answer as? PlexResult.Err)?.error },
            )
        }

        /** Asks every server at once; an error only when none of them answered. */
        suspend fun search(client: LibraryClient, servers: List<VerifiedServer>, query: String): PlexResult<SearchResults> {
            val answers = coroutineScope { servers.map { async { it to client.search(it, query) } }.awaitAll() }
            val results = of(answers)
            val failure = results.failures.firstOrNull()
            return if (failure != null && results.failures.size == answers.size) PlexResult.err(failure) else PlexResult.ok(results)
        }
    }
}
