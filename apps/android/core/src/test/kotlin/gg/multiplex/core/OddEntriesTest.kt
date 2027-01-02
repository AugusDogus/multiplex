package gg.multiplex.core

import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.account.PlexHomeClient
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.WatchlistClient
import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.BrowseFilter
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Page
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.map
import gg.multiplex.core.together.RoomUser
import gg.multiplex.core.together.TogetherClient
import kotlinx.coroutines.test.runTest
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Request
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

/** One odd entry in what Plex sends never takes down a list, a page or the app, and an answer that is no list never looks like an empty one. */
class OddEntriesTest {
    private var answer: (Request) -> String = { "" }
    private val network = Interceptor { chain ->
        Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(200).message("OK")
            .body(answer(chain.request()).toResponseBody("application/json".toMediaType())).build()
    }
    private val context = PlexContext(Endpoints.Live, ClientIdentity("client-1"))
    private val http = PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity)
    private val library = LibraryClient(http)
    private val session = Session(PlexUser(1, "u", "me", "Me"), "token")
    private val server = VerifiedServer("Den", "den", "https://10-0-0-2.abc.plex.direct:32400", "t", local = true, relay = false)

    /** Rows "1", "2" and "3" of one kind, of which "2" has an odd detail; [around] is the whole answer, and [read] what is listed. */
    private class Listed(val rows: List<String>, val around: (String) -> String, val read: suspend () -> PlexResult<List<String>>)

    private fun inside(name: String): (String) -> String = { """{"MediaContainer":{"$name":$it}}""" }

    private fun title(key: String, extra: String = "") = """{"ratingKey":"$key","key":"/library/metadata/$key","type":"movie","title":"Title $key"$extra}"""

    private val titles = listOf(title("1"), title("2", ""","year":"soon","rating":null,"leafCount":"many","Genre":null,"Role":[{"role":"Nobody"}]"""), title("3"))

    /** `{"key","title"}` rows; [extra] is the odd detail of "2". */
    private fun named(extra: String = ""","thumb":{}""", common: String = "") = listOf("1", "2", "3").map { """{"key":"$it","title":"Name $it"$common${if (it == "2") extra else ""}}""" }

    private fun ofTitles(read: suspend () -> PlexResult<List<MediaItem>>) = Listed(titles, inside("Metadata")) { read().map(::keys) }

    private fun ofHub(read: suspend () -> PlexResult<List<MediaItem>>) = Listed(titles, { rows ->
        inside("Hub")("""[{"hubIdentifier":"h","type":{},"title":"Hub","key":7,"Metadata":$rows},{"title":{},"Metadata":"none"},7]""")
    }) { read().map(::keys) }

    private fun keys(items: List<MediaItem>) = items.map { it.ratingKey }
    private fun PlexResult<List<Hub>>.items() = map { hubs -> hubs.flatMap { it.items } }

    private val airing = { key: String, extra: String -> title(key, ""","Media":[{"channelIdentifier":"c$key","beginsAt":1,"endsAt":9$extra}]""") }

    private val lists: Map<String, Listed> = mapOf(
        "libraries" to Listed(named(common = ""","type":"movie""""), inside("Directory")) { library.libraries(server).map { all -> all.map { it.section.key } } },
        "seasons" to ofTitles { library.children(server, "9") },
        "songs" to ofTitles { library.leaves(server, "9") },
        "what somebody is in" to ofTitles { library.withPerson(server, "1", 1, "5") },
        "a collection" to ofTitles { library.collectionItems(server, "9") },
        "a playlist" to ofTitles { library.playlistItems(server, "9") },
        "Continue Watching, listed flat" to ofTitles { library.continueWatching(server) },
        "Continue Watching" to ofHub { library.continueWatching(server) },
        "the rows of Home" to ofHub { library.homeHubs(server).items() },
        "the rows of a library" to ofHub { library.sectionHubs(server, "1").items() },
        "related titles" to ofHub { library.related(server, "1").items() },
        "search" to ofHub { library.search(server, "x").items() },
        "a library" to ofTitles { library.browse(server, "1", LibraryQuery(), Page(0, 60)).map { it.items } },
        "a whole row" to ofTitles { library.hubItems(server, "/hubs/x", Page(0, 60)).map { it.items } },
        "the watchlist" to Listed(titles, inside("Metadata")) { WatchlistClient(context, http).all(session).map { all -> all.map { it.ratingKey } } },
        "collections" to Listed(titles, inside("Metadata")) { library.collections(server, "1").map { all -> all.map { it.ratingKey } } },
        "playlists" to Listed(listOf("1", "2", "3").map { title(it, ""","playlistType":"video","smart":${if (it == "2") "{}" else "0"}""") }, inside("Metadata")) {
            library.playlists(server).map { all -> all.map { it.ratingKey } }
        },
        "people that search finds" to Listed(
            listOf("1", "2", "3").map { """{"tag":"Name $it","key":"$it"${if (it == "2") ""","thumb":[]""" else ""}}""" },
            { rows -> inside("Hub")("""[{"type":"actor","title":"People","Directory":$rows}]""") },
        ) { library.search(server, "x").map { hubs -> hubs.flatMap { it.people }.mapNotNull { it.key } } },
        "values of a filter" to Listed(named(), inside("Directory")) { library.filterValues(server, BrowseFilter("genre", "string", "/g", "Genre")).map { all -> all.map { it.key } } },
        "categories" to Listed(named(), inside("Directory")) { library.categories(server, "1").map { all -> all.map { it.key } } },
        "types of a library" to Listed(named(extra = ""","Filter":[7],"Sort":1,"active":"x"""", common = ""","type":"movie""""), { inside("Meta")("""{"Type":$it}""") }) {
            library.browseTypes(server, "1").map { all -> all.map { it.key } }
        },
        "letters" to Listed(listOf("1", "2", "3").map { """{"title":"$it","size":${if (it == "2") "\"2\",\"key\":{}" else "1"}}""" }, inside("Directory")) {
            library.letters(server, "1", LibraryQuery()).map { index -> index.starts.map { it.letter } }
        },
        "recorders" to Listed(listOf("1", "2", "3").map { """{"key":"$it","lineup":"l"${if (it == "2") ""","epgIdentifier":7""" else ""}}""" }, inside("Dvr")) { library.dvrs(server).map { all -> all.map { it.key } } },
        "channels" to Listed(listOf("1", "2", "3").map { """{"id":"$it","title":"Name $it"${if (it == "2") ""","vcn":{}""" else ""}}""" }, inside("Channel")) {
            library.channels(server, Dvr("1", "epg", "l")).map { all -> all.map { it.id } }
        },
        "the guide" to Listed(listOf(airing("1", ""), airing("2", ""","onAir":"x""""), airing("3", "")), inside("Metadata")) {
            library.guide(server, Dvr("1", "epg", "l"), 0, 10_000).map { all -> all.map { it.ratingKey } }
        },
        "rooms" to Listed(
            listOf("1", "2", "3").map { """{"id":"$it","title":"Room $it","users":[{"id":1,"title":"Me"}]${if (it == "2") ""","startsAt":{},"syncplayPort":"x"""" else ""}}""" },
            { """{"rooms":$it}""" },
        ) { TogetherClient(context, http).list(session).map { all -> all.map { it.id } } },
        "profiles" to Listed(listOf("1", "2", "3").map { """{"id":$it,"uuid":"u$it","title":"Name $it"${if (it == "2") ""","thumb":{},"admin":7""" else ""}}""" }, { """{"users":$it}""" }) {
            PlexHomeClient(context, http).users(session).map { all -> all.map { it.id.toString() } }
        },
        "friends" to Listed(
            listOf("1", "2", "3").map { """{"user":{"idRaw":$it,"username":"n$it"${if (it == "2") ""","avatar":{}""" else ""}}}""" },
            { """{"data":{"allFriendsV2":$it}}""" },
        ) { FriendsClient(context, http).communityFriends(session).map { all -> all.map { it.id.toString() } } },
        "servers" to Listed(
            listOf("1", "2", "3").map { """{"name":"S$it","provides":"server","clientIdentifier":"$it"${if (it == "2") ""","product":null,"owned":"x","connections":null""" else ""}}""" },
            { it },
        ) { Discovery(context, http).resources("token").map { all -> all.map { it.clientIdentifier } } },
    )

    @Test
    fun `one odd row never hides the rest`() = runTest {
        for ((name, list) in lists) {
            val rows = list.rows.take(2) + listOf("""{"odd":true}""", "7", "null", "[]") + list.rows.drop(2)
            answer = { list.around(rows.toString()) }
            assertEquals(name, PlexResult.ok(listOf("1", "2", "3")), list.read())
        }
    }

    @Test
    fun `what is no such list at all is an error, not an empty one`() = runTest {
        for ((name, list) in lists) {
            // A hub is itself a row, which may hold nothing that can be shown.
            val inHub = "\"Hub\"" in list.around("[]")
            val bodies = if (inHub) listOf("[]", inside("Hub")("\"none\"")) else listOf("7", list.around("\"none\""), list.around("null"))
            for (body in bodies) {
                answer = { body }
                val result = list.read()
                assertTrue("$name from $body: $result", (result as? PlexResult.Err)?.error is PlexError.Decode)
            }
        }
    }

    @Test
    fun `a server with an odd address still has its others`() = runTest {
        answer = { """[{"name":"Den","provides":"server","clientIdentifier":"a","connections":[{"address":"x"},{"uri":"${server.uri}","local":true,"port":"many"}]}]""" }
        val found = Discovery(context, http).resources("token")
        assertEquals(listOf(server.uri to true), (found as PlexResult.Ok).value.single().connections.map { it.uri to it.local })
    }

    @Test
    fun `in a long list an odd row keeps its place, and the next page starts after it`() = runTest {
        answer = { """{"MediaContainer":{"totalSize":9,"Metadata":[${title("a")},{"odd":true},${title("c")}]}}""" }
        val page = (library.browse(server, "1", LibraryQuery(), Page(3, 3)) as PlexResult.Ok).value
        assertEquals(listOf("a", "c"), keys(page.items))
        assertEquals(listOf(4), page.missing)
        assertEquals(6, page.next)
        assertTrue(page.hasMore)
        // Without a total that makes sense, a full page may have another after it.
        answer = { """{"MediaContainer":{"totalSize":"lots","Metadata":[${title("a")}]}}""" }
        assertEquals(listOf(true, false), listOf(1, 2).map { size -> (library.browse(server, "1", LibraryQuery(), Page(0, size)) as PlexResult.Ok).value.hasMore })
    }

    @Test
    fun `the watchlist is read to its end past odd entries`() = runTest {
        val starts = mutableListOf<Int>()
        answer = { request ->
            val start = request.url.queryParameter("X-Plex-Container-Start")?.toInt() ?: 0
            starts += start
            val rows = (start until minOf(start + WatchlistClient.PAGE_SIZE, 60)).map { if (it % 7 == 0) "{}" else title("$it") }
            """{"MediaContainer":{"totalSize":60,"Metadata":$rows}}"""
        }
        val all = (WatchlistClient(context, http).all(session) as PlexResult.Ok).value
        assertEquals((0 until 60).filter { it % 7 != 0 }.map(Int::toString), all.map { it.ratingKey })
        assertEquals(listOf(0, 50), starts)
    }

    @Test
    fun `somebody without a name stays in the room, which others have not left`() = runTest {
        for (nameless in listOf("""{"id":2}""", """{"id":2,"title":null}""", """{"id":2,"title":7}""")) {
            answer = { """{"rooms":[{"id":"r","title":"Film","createdBy":2,"users":[{"id":1,"title":"Me"},$nameless]}]}""" }
            val rooms = (TogetherClient(context, http).list(session) as PlexResult.Ok).value
            assertEquals(listOf(RoomUser(1, "Me"), RoomUser(2, "Someone")), rooms.single().users)
        }
    }

    @Test
    fun `a title's page opens and plays without the details that make no sense`() = runTest {
        fun page(more: String, before: String, media: String, streams: String) = title(
            "1",
            ""","Role":[{"tag":"Ana Reyes","role":"Captain"}$more],"Marker":[{"type":"intro","startTimeOffset":0,"endTimeOffset":9}$more],
            "Media":[$before{"height":1080$media,"Part":[{"id":5,"key":"/p.mkv","Stream":[{"id":7,"streamType":2,"codec":"aac"$streams]}]}]""",
        )
        answer = { inside("Metadata")("[${page("", "", "", "}")}]") }
        val good = library.metadata(server, "1")
        assertEquals(true, (good as PlexResult.Ok).value.isPlayable)
        answer = { inside("Metadata")("[{},${page(""",{"role":"Nobody"}""", """{"odd":true},7,""", ""","width":"wide"""", ""","channels":"many"},{"streamType":3,"codec":"eia_608"}""")}]") }
        assertEquals(good, library.metadata(server, "1"))
    }

    @Test
    fun `a title that is gone is told apart from one that cannot be read`() = runTest {
        answer = { inside("Metadata")("[]") }
        assertTrue((library.metadata(server, "1") as? PlexResult.Err)?.error is PlexError.ItemNotFound)
        answer = { inside("Metadata")("""[{"title":"No number"}]""") }
        assertTrue((library.metadata(server, "1") as? PlexResult.Err)?.error is PlexError.Decode)
    }
}
