package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.FilterValue
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.LibrarySort
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Page
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.PlayTarget
import gg.multiplex.core.media.SearchResults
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
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** Library tabs, home hubs, next-episode choice and search across servers, on payloads shaped like PMS. */
class BrowseTest {
    private val library = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("client-1")))

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    /** Runs [block] against a server answering [routes] by path and recording every request it gets. */
    private suspend fun serve(routes: Map<String, String>, block: suspend (VerifiedServer, List<RecordedRequest>) -> Unit) {
        val seen = mutableListOf<RecordedRequest>()
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    synchronized(seen) { seen += request }
                    val body = routes[request.url.encodedPath] ?: return MockResponse.Builder().code(500).build()
                    return MockResponse.Builder().body("""{"MediaContainer":$body}""").build()
                }
            }
            server.start()
            block(VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false), seen)
        }
    }

    private fun row(key: String, type: String, title: String, extra: String = "") =
        """{"ratingKey":"$key","key":"/library/metadata/$key","type":"$type","title":"$title"$extra}"""

    private val meta = """{"totalSize":2,"Metadata":[],"Meta":{"Type":[
        {"key":"/library/sections/2/all?type=2","type":"show","title":"TV Shows","active":true,
         "Filter":[{"filter":"genre","filterType":"string","key":"/library/sections/2/genre?type=2","title":"Genre","type":"filter"},
                   {"filter":"unwatchedLeaves","filterType":"boolean","key":"/library/sections/2/unwatchedLeaves?type=2","title":"Unwatched","type":"filter"}],
         "Sort":[{"key":"titleSort","title":"Title","defaultDirection":"asc","descKey":"titleSort:desc"},{"key":"addedAt","title":"Date Added","defaultDirection":"desc"}]},
        {"key":"/library/sections/2/all?type=4","type":"episode","title":"Episodes"}]}}"""

    @Test
    fun `types, filters and sorts come from the server, flags apart from choices`() = runTest {
        serve(mapOf("/library/sections/2/all" to meta)) { server, seen ->
            val types = ok(library.browseTypes(server, "2"))
            assertEquals("1", seen.single().url.queryParameter("includeMeta"))
            assertEquals(listOf("TV Shows" to "2", "Episodes" to "4"), types.map { it.title to it.number })
            assertEquals(listOf("Unwatched"), types[0].flags.map { it.title })
            assertEquals(listOf("Genre"), types[0].choices.map { it.title })
        }
    }

    @Test
    fun `a query flips the active sort, starts others in their default direction, and toggles filters`() = runTest {
        serve(mapOf("/library/sections/2/all" to meta)) { server, _ ->
            val shows = ok(library.browseTypes(server, "2")).first()
            val (title, added) = shows.sorts
            val start = LibraryQuery().withType(shows)
            assertEquals("titleSort", start.sort.wire)
            assertEquals("titleSort:desc", start.sortBy(title).sort.wire)
            assertEquals("titleSort", start.sortBy(title).sortBy(title).sort.wire)
            assertEquals("addedAt:desc", start.sortBy(added).sort.wire)

            val genre = shows.choices.single()
            val drama = FilterValue("4", "Drama")
            val filtered = start.toggle(shows.flags.single()).select(genre, drama)
            assertEquals(mapOf("unwatchedLeaves" to "1", "genre" to "4"), filtered.filters)
            assertEquals(mapOf("unwatchedLeaves" to "1", "genre" to "5"), filtered.select(genre, FilterValue("5", "Mystery")).filters)
            assertEquals(mapOf("unwatchedLeaves" to "1"), filtered.select(genre, drama).filters)
            assertFalse(filtered.cleared().filtered)
            // Another type offers other filters and sorts.
            assertEquals(LibraryQuery(type = "2"), filtered.sortBy(added).withType(shows))
        }
    }

    @Test
    fun `browsing sends the query and reports whether there is more`() = runTest {
        serve(mapOf("/library/sections/1/all" to """{"totalSize":3,"offset":0,"Metadata":[${row("1", "movie", "A")},${row("2", "movie", "B")}]}""")) { server, seen ->
            val page = ok(library.browse(server, "1", LibraryQuery("1", mapOf("contentRating" to "PG-13 & up"), LibrarySort("year", true)), Page(0, 2)))
            assertTrue(page.hasMore)
            val url = seen.single().url
            assertEquals(listOf("1", "PG-13 & up", "year:desc", "2"), listOf("type", "contentRating", "sort", "X-Plex-Container-Size").map(url::queryParameter))
        }
    }

    @Test
    fun `categories are listed as a server sends them, whatever it calls their type`() = runTest {
        val picture = "/photo/:/transcode?blendColor=2B717E&width=2560&height=1440&url=%2Flibrary%2Fmetadata%2F41%2Fart%2F1700000000"
        val body = """{"size":2,"Directory":[
            {"key":"/library/sections/1/all?genre=6","title":"Action","type":"directory","thumb":"$picture"},
            {"key":"/library/sections/1/all?genre=7","title":"Drama","type":"genre"}]}"""
        serve(mapOf("/library/sections/1/categories" to body)) { server, _ ->
            val categories = ok(library.categories(server, "1"))
            assertEquals(listOf("Action" to picture, "Drama" to null), categories.map { it.title to it.thumb })
            assertEquals(mapOf("genre" to "6"), categories.first().query.filters)
        }
    }

    @Test
    fun `a category opens the listing its key names`() {
        assertEquals(LibraryQuery(filters = mapOf("genre" to "6")), LibraryQuery.of("/library/sections/1/all?genre=6"))
        assertEquals(LibraryQuery("2", mapOf("genre" to "6"), LibrarySort("addedAt", true)), LibraryQuery.of("/library/sections/2/all?type=2&genre=6&sort=addedAt:desc"))
        assertEquals(LibraryQuery(), LibraryQuery.of("/library/sections/1/all"))
    }

    @Test
    fun `home hubs keep Plex's titles, drop Continue Watching and empty rows, and know when there is more`() = runTest {
        val body = """{"Hub":[
            {"hubIdentifier":"home.continue","title":"Continue Watching","size":1,"Metadata":[${row("1", "movie", "A")}]},
            {"hubIdentifier":"home.movies.recent","title":"Recently Added Movies","key":"/library/sections/1/all?sort=addedAt:desc","more":true,"size":1,"Metadata":[${row("1", "movie", "A")}]},
            {"hubIdentifier":"home.television.recent","title":"Recently Added TV","key":"/tv","more":false,"size":1,"Metadata":[${row("2", "show", "B")}]},
            {"hubIdentifier":"home.music.recent","title":"Recently Added Music","size":0}]}"""
        serve(mapOf("/hubs" to body, "/library/sections/1/all" to """{"totalSize":1,"Metadata":[${row("1", "movie", "A")}]}""")) { server, seen ->
            val hubs = ok(library.homeHubs(server))
            assertEquals(listOf("Recently Added Movies", "Recently Added TV"), hubs.map { it.title })
            assertNull(hubs[1].fullKey)
            val key = hubs[0].fullKey ?: throw AssertionError("there is more")
            assertEquals(1, ok(library.hubItems(server, key, Page(0, 50))).items.size)
            assertEquals("addedAt:desc", seen.last().url.queryParameter("sort"))
            assertEquals("50", seen.last().url.queryParameter("X-Plex-Container-Size"))
        }
    }

    // Next episode

    private fun episode(key: String, extra: String = "") = row(key, "episode", "E$key", ""","Media":[{"Part":[{"key":"/p/$key"}]}]$extra""")

    private suspend fun target(seasons: String, episodes: Map<String, String>): Pair<String?, List<String>> {
        var result: Pair<String?, List<String>>? = null
        val routes = mapOf("/show" to """{"Metadata":[$seasons]}""") + episodes.map { (season, rows) -> "/library/metadata/$season/children" to """{"Metadata":[$rows]}""" }
        serve(routes) { server, seen ->
            val children = ok(library.hubItems(server, "/show", Page(0, 50))).items
            val found = ok(PlayTarget.ofShow(library, server, children))
            result = found?.ratingKey to seen.drop(1).map { it.url.encodedPath }
        }
        return result ?: throw AssertionError("not served")
    }

    @Test
    fun `a show goes on with the episode in progress, else the first unwatched one`() = runTest {
        val seasons = listOf(row("s1", "season", "Season 1", ""","index":1,"leafCount":2,"viewedLeafCount":2"""), row("s2", "season", "Season 2", ""","index":2,"leafCount":3,"viewedLeafCount":1""")).joinToString(",")
        val watched = ""","viewCount":1"""
        val (next, loaded) = target(seasons, mapOf("s2" to listOf(episode("1", watched), episode("2"), episode("3")).joinToString(",")))
        assertEquals("2", next)
        assertEquals("a finished season is not loaded", listOf("/library/metadata/s2/children"), loaded)
        assertEquals("3", target(seasons, mapOf("s2" to listOf(episode("1", watched), episode("2"), episode("3", ""","viewOffset":5""")).joinToString(","))).first)
    }

    @Test
    fun `a finished show starts over at season 1, never at its specials`() = runTest {
        val done = ""","leafCount":1,"viewedLeafCount":1"""
        val seasons = listOf(row("s0", "season", "Specials", ""","index":0$done"""), row("s1", "season", "Season 1", ""","index":1$done""")).joinToString(",")
        val watched = ""","viewCount":1"""
        assertEquals("1", target(seasons, mapOf("s0" to episode("9", watched), "s1" to episode("1", watched))).first)
    }

    @Test
    fun `a season with no files has nothing to play`() = runTest {
        assertNull(target(row("s1", "season", "Season 1", ""","index":1"""), mapOf("s1" to row("1", "episode", "Missing"))).first)
    }

    // Where Play goes on from

    private fun track(minutes: Int, at: Long?) = MediaItem("1", "/library/metadata/1", "track", "One", duration = minutes * 60_000L, viewOffset = at)

    @Test
    fun `a song starts over, and a spoken book or a film goes on where it was left`() {
        assertEquals(0L, track(4, 90_000).resumeMs)
        assertEquals(0L, track(19, 90_000).resumeMs)
        assertEquals(90_000L, track(20, 90_000).resumeMs)
        assertEquals(0L, track(20, null).resumeMs)
        assertEquals("one of unknown length is a song", 0L, track(4, 90_000).copy(duration = null).resumeMs)
        assertEquals(90_000L, track(4, 90_000).copy(type = "movie").resumeMs)
        assertNull("no bar under a song's cover", track(4, 90_000).progress)
        assertEquals(0.5f, track(20, 600_000).progress)
    }

    @Test
    fun `a place kept on this device counts for a book and not for a song`() {
        assertEquals(0L, track(4, null).placeOf(90_000))
        assertEquals(90_000L, track(20, null).placeOf(90_000))
    }

    @Test
    fun `an album plays from its first song, or from the chapter a book is at`() {
        fun album(vararg at: Long?, minutes: Int) = at.mapIndexed { index, place -> track(minutes, place).copy(ratingKey = "$index", media = listOf(MediaInfo(parts = listOf(Part(key = "/p"))))) }
        assertEquals("0", PlayTarget.ofList(album(null, 60_000, minutes = 4))?.ratingKey)
        assertEquals("1", PlayTarget.ofList(album(null, 60_000, minutes = 40))?.ratingKey)
        assertEquals("0", PlayTarget.ofList(album(null, null, minutes = 40))?.ratingKey)
        assertNull(PlayTarget.ofList(emptyList()))
        val photo = album(null, minutes = 1).first().copy(ratingKey = "p", type = "photo")
        assertEquals("0", PlayTarget.ofList(listOf(photo) + album(null, minutes = 4))?.ratingKey)
    }

    // Search across servers

    @Test
    fun `search asks every server, groups by kind, and one server being down hides nothing`() = runTest {
        fun hubs(vararg rows: String) = """{"Hub":[{"title":"All","Metadata":[${rows.joinToString(",")}]}]}"""
        serve(mapOf("/hubs/search" to hubs(row("1", "movie", "Light"), row("2", "episode", "Lights Out"), row("3", "person", "Lightman")))) { den, _ ->
            serve(mapOf("/hubs/search" to hubs(row("1", "movie", "Light"), row("9", "show", "Lightyear")))) { cabinBase, _ ->
                val cabin = cabinBase.copy(name = "Cabin", machineIdentifier = "cabin")
                val down = den.copy(name = "Attic", machineIdentifier = "attic", uri = "http://127.0.0.1:1")
                val results = ok(SearchResults.search(library, listOf(den, cabin, down), "light"))
                assertEquals(listOf("Movies", "TV Shows", "Episodes"), results.groups.map { it.title })
                assertEquals(listOf("Den", "Cabin"), results.groups[0].hits.map { it.server.name })
                assertEquals(listOf("Lightyear", "Lights Out"), results.groups.drop(1).flatMap { it.hits }.map { it.item.title })
                assertEquals(1, results.failures.size)
                assertTrue(SearchResults.search(library, listOf(down), "light") is PlexResult.Err)
            }
        }
    }

    @Test
    fun `search finds people, each once with the libraries they are in`() = runTest {
        fun person(name: String, path: String, library: String) = """{"tag":"$name","key":"$path","librarySectionTitle":"$library"}"""
        val people = listOf(person("Ana Reyes", "/library/sections/1/all?actor=5", "Movies"), person("Ana Reyes", "/library/sections/2/all?actor=5", "TV Shows"), """{"tag":"No Page"}""")
        val body = """{"Hub":[{"title":"Actors","type":"actor","Directory":[${people.joinToString(",")}]},
            {"title":"Directors","type":"director","Directory":[${person("Ana Reyes", "/library/sections/1/all?director=5", "Movies")}]},
            {"title":"Genres","type":"genre","Directory":[${person("Anarchy", "/library/sections/1/all?genre=9", "Movies")}]}]}"""
        serve(mapOf("/hubs/search" to body)) { den, _ ->
            val results = ok(SearchResults.search(library, listOf(den), "ana"))
            assertFalse(results.isEmpty)
            assertEquals(listOf("5" to listOf("Movies", "TV Shows"), null to listOf("Movies")), results.people.map { it.id to it.libraries })
        }
    }

    @Test
    fun `search asks for collections, and each keeps the server it is on`() = runTest {
        fun hubs(vararg rows: String) = """{"Hub":[{"title":"Collections","type":"collection","size":${rows.size},"Metadata":[${rows.joinToString(",")}]}]}"""
        val collection = """{"ratingKey":"901","key":"/library/collections/901/children","type":"collection","title":"Heists","thumb":"/c/901","childCount":"4"}"""
        serve(mapOf("/hubs/search" to hubs())) { den, _ ->
            serve(mapOf("/hubs/search" to hubs(collection), "/library/collections/901/children" to """{"Metadata":[${row("1", "movie", "Heat")}]}""")) { cabinBase, seen ->
                val cabin = cabinBase.copy(name = "Cabin", machineIdentifier = "cabin")
                val group = ok(SearchResults.search(library, listOf(den, cabin), "heists")).groups.single()
                assertEquals("1", seen.first { it.url.encodedPath == "/hubs/search" }.url.queryParameter("includeCollections"))
                assertEquals("Collections", group.title)
                val hit = group.hits.single()
                assertEquals("Cabin", hit.server.name)
                assertEquals("/c/901", hit.item.thumb)
                assertEquals("4 items · Collection", MediaFacts.searchLine(hit.item))
                assertEquals(listOf("Heat"), ok(library.collectionItems(hit.server, hit.item.ratingKey)).map { it.title })
            }
        }
    }
}
