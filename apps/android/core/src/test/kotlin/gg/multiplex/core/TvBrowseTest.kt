package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.LetterIndex
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.LibrarySort
import gg.multiplex.core.media.MediaFacts
import gg.multiplex.core.media.MediaItem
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
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

/** What the ten-foot screens read beyond the phone's: title art, chapters, cast pages, related titles, letters and people. */
class TvBrowseTest {
    private val library = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("client-1")))

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private suspend fun serve(path: String, body: String, block: suspend (VerifiedServer, List<RecordedRequest>) -> Unit) {
        val seen = mutableListOf<RecordedRequest>()
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    synchronized(seen) { seen += request }
                    if (request.url.encodedPath != path) return MockResponse.Builder().code(404).build()
                    return MockResponse.Builder().body("""{"MediaContainer":$body}""").build()
                }
            }
            server.start()
            block(VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false), seen)
        }
    }

    @Test
    fun `a full item brings its title art, chapters and the page of each cast member`() = runTest {
        val body = """{"Metadata":[{"ratingKey":"7","key":"/library/metadata/7","type":"movie","title":"Heat","librarySectionID":1,
            "Image":[{"alt":"Heat","type":"coverPoster","url":"/p"},{"alt":"Heat","type":"clearLogo","url":"/library/metadata/7/clearLogo/9"}],
            "Chapter":[{"id":1,"index":1,"startTimeOffset":0,"endTimeOffset":60000,"thumb":"/c/1"},{"id":2,"index":2,"tag":"The Bank","startTimeOffset":60000,"endTimeOffset":90000}],
            "Role":[{"id":5,"filter":"actor=5","tag":"Al Pacino","role":"Hanna"},{"tag":"Nobody"}]}]}"""
        serve("/library/metadata/7", body) { server, seen ->
            val item = ok(library.metadata(server, "7"))
            assertEquals("1", seen.single().url.queryParameter("includeChapters"))
            assertEquals("/library/metadata/7/clearLogo/9", MediaFacts.titleArt(item))
            assertEquals(listOf("Chapter 1" to 0L, "The Bank" to 60_000L), item.chapters.map { it.label to it.startTimeOffset })
            assertEquals("/library/sections/1/all?actor=5", MediaFacts.castPath(item, item.roles[0]))
            assertNull("a person without a filter has no page", MediaFacts.castPath(item, item.roles[1]))
        }
    }

    @Test
    fun `an item without title art falls back to its name`() {
        assertNull(MediaFacts.titleArt(MediaItem("1", "/library/metadata/1", "movie", "Heat")))
    }

    @Test
    fun `related rows keep their server titles and drop empty ones`() = runTest {
        val row = """{"ratingKey":"8","key":"/library/metadata/8","type":"movie","title":"Ronin"}"""
        serve("/library/metadata/7/related", """{"Hub":[{"title":"Related Movies","hubIdentifier":"movie.similar","Metadata":[$row]},{"title":"Extras","Metadata":[]}]}""") { server, _ ->
            assertEquals(listOf("Related Movies"), ok(library.related(server, "7")).map { it.title })
        }
    }

    @Test
    fun `letters say where in the listing each one starts, under the same filters`() = runTest {
        val body = """{"Directory":[{"size":9,"key":"%23","title":"#"},{"size":"63","key":"A","title":"A"},{"size":5,"key":"C","title":"C"}]}"""
        serve("/library/sections/1/firstCharacter", body) { server, seen ->
            val query = LibraryQuery(type = "1", filters = mapOf("genre" to "6"))
            val index = ok(library.letters(server, "1", query))
            assertEquals(listOf("#" to 0, "A" to 9, "C" to 72), index.starts.map { it.letter to it.start })
            assertEquals("6", seen.single().url.queryParameter("genre"))
            assertEquals("A", index.at(9)?.letter)
            assertEquals("A", index.at(71)?.letter)
            assertEquals("C", index.at(72)?.letter)
        }
    }

    @Test
    fun `letters only make sense under title order, first to last`() {
        assertTrue(LetterIndex.applies(LibraryQuery()))
        assertEquals(false, LetterIndex.applies(LibraryQuery(sort = LibrarySort("addedAt", descending = true))))
        assertEquals(false, LetterIndex.applies(LibraryQuery(sort = LibraryQuery.ByTitle.copy(descending = true))))
    }

    @Test
    fun `people found by search open what they are in`() = runTest {
        val body = """{"Hub":[{"title":"Actors","type":"actor","Directory":[{"key":"/library/sections/1/all?actor=9","librarySectionTitle":"Movies","tag":"Tom Hanks","thumb":"https://people/9.jpg","count":27}]},
            {"title":"Directors","type":"director","Directory":[{"tag":"No Page"}]}]}"""
        serve("/hubs/search", body) { server, _ ->
            val found = SearchResults.of(listOf(server to library.search(server, "tom")))
            val person = found.people.single()
            assertEquals("Tom Hanks" to "/library/sections/1/all?actor=9", person.name to person.path)
            assertEquals("Movies", person.library)
        }
    }

    @Test
    fun `an airing carries what its program is about`() {
        val item = MediaItem("1", "/library/metadata/1", "episode", "Pilot", summary = "It begins.", grandparentTitle = "Silo", art = "/art", contentRating = "TV-14")
        val media = gg.multiplex.core.media.MediaInfo(channelIdentifier = "ch", beginsAt = 10, endsAt = 20)
        val program = EpgAiring.fromGrid(listOf(item.copy(media = listOf(media)))).single().program
        assertEquals("Silo", program?.let(MediaFacts::title))
        assertEquals("Pilot", program?.let(MediaFacts::secondaryTitle))
        assertEquals("It begins.", program?.summary)
    }
}
