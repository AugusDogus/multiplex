package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.test.runTest
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.CopyOnWriteArrayList

/** Opening a server lists its libraries, never their items; Watchlist titles are looked up by guid. */
class WatchlistTitlesTest {
    /** Section 1 holds movies 0 to 199 and section 2 shows 0 to 9, each `plex://<type>/<id>`. */
    private class FakePms(private val filters: Boolean = true, private val failing: String? = null) : Dispatcher() {
        val requests = CopyOnWriteArrayList<RecordedRequest>()

        override fun dispatch(request: RecordedRequest): MockResponse {
            requests += request
            val body = when (val path = request.url.encodedPath) {
                failing -> return MockResponse.Builder().code(500).build()
                "/library/sections" -> """{"MediaContainer":{"Directory":[
                    {"key":"1","type":"movie","title":"Movies"},{"key":"2","type":"show","title":"TV Shows"},
                    {"key":"4","type":"artist","title":"Music"},{"key":"9","type":"unknown","title":"Other"}]}}"""
                "/library/sections/1/all" -> items("movie", 200, request)
                "/library/sections/2/all" -> items("show", 10, request)
                else -> throw AssertionError("unexpected request for $path")
            }
            return MockResponse.Builder().body(body).build()
        }

        private fun items(type: String, count: Int, request: RecordedRequest): String {
            val wanted = request.url.queryParameter("guid")?.split(",")?.takeIf { filters }
            val rows = (0 until count).filter { wanted == null || "plex://$type/$it" in wanted }
                .joinToString(",") { """{"ratingKey":"$type$it","key":"/library/metadata/$type$it","guid":"plex://$type/$it","type":"$type","title":"$type $it"}""" }
            return """{"MediaContainer":{"Metadata":[$rows]}}"""
        }
    }

    private fun with(pms: FakePms, block: suspend (LibraryClient, VerifiedServer) -> Unit) = runTest {
        MockWebServer().use { web ->
            web.dispatcher = pms
            web.start()
            val server = VerifiedServer("Den", "machine-1", web.url("/").toString().trimEnd('/'), "secret", local = true, relay = false)
            block(LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("c"))), server)
        }
    }

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun titles(libraries: List<Library>) = libraries.associate { library -> library.kind to library.items.map { it.ratingKey } }

    @Test
    fun `listing the libraries asks for no items`() {
        val pms = FakePms()
        with(pms) { client, server ->
            val libraries = ok(client.libraries(server))
            assertEquals(listOf(MediaKind.Movies, MediaKind.Tv, MediaKind.Music), libraries.map { it.kind })
            assertEquals(listOf("/library/sections"), pms.requests.map { it.url.encodedPath })
        }
    }

    @Test
    fun `titles are found by guid in the movie and show libraries only`() {
        val pms = FakePms()
        with(pms) { client, server ->
            val found = ok(client.withTitles(server, ok(client.libraries(server)), setOf("plex://movie/7", "plex://show/3", "plex://movie/999")))
            assertEquals(mapOf(MediaKind.Movies to listOf("movie7"), MediaKind.Tv to listOf("show3"), MediaKind.Music to emptyList()), titles(found))
            val lookups = pms.requests.drop(1)
            assertEquals(setOf("/library/sections/1/all", "/library/sections/2/all"), lookups.map { it.url.encodedPath }.toSet())
            assertTrue(lookups.all { it.url.queryParameter("guid")?.split(",")?.size == 3 && it.headers["X-Plex-Token"] == "secret" })
        }
    }

    @Test
    fun `a long Watchlist is looked up in batches that keep urls short`() {
        val pms = FakePms()
        with(pms) { client, server ->
            val movies = listOf(Library(MediaKind.Movies, Section("1", "movie", "Movies"), emptyList()))
            val found = ok(client.withTitles(server, movies, (0 until 120).map { "plex://movie/$it" }.toSet()))
            assertEquals(120, found.single().items.size)
            assertEquals(listOf(50, 50, 20), pms.requests.map { it.url.queryParameter("guid")?.split(",")?.size })
            assertTrue(pms.requests.all { it.url.toString().length < 4_000 })
        }
    }

    @Test
    fun `a server that ignores the filter still matches the right titles`() = with(FakePms(filters = false)) { client, server ->
        val found = ok(client.withTitles(server, ok(client.libraries(server)), setOf("plex://movie/7", "plex://show/3")))
        assertEquals(listOf("movie7", "show3"), found.flatMap { library -> library.items.map { it.ratingKey } })
    }

    @Test
    fun `a failed lookup is an error value`() = with(FakePms(failing = "/library/sections/2/all")) { client, server ->
        assertTrue(client.withTitles(server, ok(client.libraries(server)), setOf("plex://movie/7")) is PlexResult.Err)
    }
}
