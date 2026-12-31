package gg.multiplex.core

import gg.multiplex.core.account.Friend
import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.account.FriendsMerge
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.DiscoverKey
import gg.multiplex.core.discover.WatchlistClient
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistTitle
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import java.util.Collections
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.json.Json
import kotlinx.serialization.json.jsonObject
import kotlinx.serialization.json.jsonPrimitive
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

/**
 * Round trips for Continue Watching removal, section hubs, collections, playlists, the Discover
 * Watchlist and community friends against a stateful fake shaped like `@multiplex/emulate`.
 */
class CurationApiTest {
    private val identity = ClientIdentity("client-1")
    private val http = PlexHttp(OkHttpClient(), identity)
    private val library = LibraryClient(http)
    private val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "account-token")

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun <T> err(result: PlexResult<T>): PlexError = when (result) {
        is PlexResult.Ok -> throw AssertionError("expected Err, got ${result.value}")
        is PlexResult.Err -> result.error
    }

    private fun item(key: String, title: String, type: String = "movie") =
        """{"ratingKey":"$key","key":"/library/metadata/$key","guid":"plex://$type/$key","type":"$type","title":"$title","thumb":"/t/$key"}"""

    /** In-memory PMS + Discover + plex.tv + community, answering like the emulator does. */
    private class FakePlex : Dispatcher() {
        val requests: MutableList<RecordedRequest> = Collections.synchronizedList(mutableListOf())
        val resuming = mutableListOf("101", "102")
        val watchlist = mutableListOf("102")
        val playlists = linkedMapOf("801" to ("Friday Night" to mutableListOf("101", "102")))
        var nextPlaylist = 802
        var communityStatus = 200
        var communityErrors = false
        var usersStatus = 200

        private val titles = mapOf("101" to "First Light", "102" to "Afterglow", "103" to "Static")

        private fun meta(key: String) = """{"ratingKey":"$key","key":"/library/metadata/$key","guid":"plex://movie/$key","type":"movie","title":"${titles[key] ?: "Title $key"}","viewOffset":1000,"duration":60000}"""

        private fun json(body: String) = MockResponse.Builder().body(body).addHeader("Content-Type", "application/json").build()

        private fun status(code: Int) = MockResponse.Builder().code(code).build()

        private fun playlistJson(id: String) = playlists.getValue(id).let { (title, keys) ->
            """{"ratingKey":"$id","key":"/playlists/$id/items","type":"playlist","title":"$title","playlistType":"video","smart":false,"leafCount":${keys.size},"duration":${keys.size * 60000},"composite":"/c/$id"}"""
        }

        private fun keysOf(uri: String?): List<String> =
            uri?.let { Regex("""/library/metadata/([0-9,]+)""").find(it)?.groupValues?.get(1)?.split(",") }.orEmpty().filter { it in titles }

        override fun dispatch(request: RecordedRequest): MockResponse = synchronized(this) {
            requests += request
            val url = request.url
            val path = url.encodedPath
            when (request.method to path) {
                "GET" to "/hubs/continueWatching" -> json("""{"MediaContainer":{"Metadata":[${resuming.joinToString(",") { meta(it) }}]}}""")
                "PUT" to "/actions/removeFromContinueWatching" -> {
                    val key = url.queryParameter("ratingKey")
                    if (key == null || key !in titles) status(404) else status(200).also { resuming.remove(key) }
                }
                "GET" to "/hubs/sections/1" -> json(
                    """{"MediaContainer":{"size":2,"Hub":[
                    {"hubIdentifier":"movie.inprogress.1","type":"movie","title":"Continue Watching","size":0,"Metadata":[]},
                    {"hubIdentifier":"movie.recentlyadded.1","type":"movie","title":"Recently Added in Movies","size":2,"Metadata":[${meta("102")},${meta("101")}]}]}}""",
                )
                "GET" to "/library/sections/1/collections" -> json(
                    """{"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"901","key":"/library/collections/901/children","type":"collection","title":"Sci-Fi Classics","thumb":"/c/901","childCount":2}]}}""",
                )
                "GET" to "/library/collections/901/children" -> json("""{"MediaContainer":{"Metadata":[${meta("101")},${meta("102")}]}}""")
                "GET" to "/playlists" -> {
                    val weird = """{"ratingKey":"700","key":"/playlists/700/items","type":"playlist","title":"Odd","playlistType":"hologram"}"""
                    val shown = if (url.queryParameter("sectionID") == "4") emptyList() else playlists.keys.map(::playlistJson)
                    json("""{"MediaContainer":{"Metadata":[${(shown + weird).joinToString(",")}]}}""")
                }
                "POST" to "/playlists" -> {
                    val title = url.queryParameter("title")
                    if (title.isNullOrBlank() || url.queryParameter("type") != "video") {
                        status(400)
                    } else {
                        val id = (nextPlaylist++).toString()
                        playlists[id] = title to keysOf(url.queryParameter("uri")).toMutableList()
                        json("""{"MediaContainer":{"Metadata":[${playlistJson(id)}]}}""")
                    }
                }
                "GET" to "/library/sections/watchlist/all" -> json(
                    """{"MediaContainer":{"librarySectionID":"watchlist","totalSize":${watchlist.size},"Metadata":[${
                        watchlist.joinToString(",") { """{"ratingKey":"$it","guid":"plex://movie/$it","type":"movie","title":"${titles[it] ?: "Title $it"}","year":2025,"thumb":"/fixtures/still.png"}""" }
                    }]}}""",
                )
                "PUT" to "/actions/addToWatchlist" -> url.queryParameter("ratingKey")?.let { key ->
                    if (key !in watchlist) watchlist.add(0, key)
                    status(200)
                } ?: status(400)
                "PUT" to "/actions/removeFromWatchlist" -> url.queryParameter("ratingKey")?.let { key ->
                    watchlist.remove(key)
                    status(200)
                } ?: status(400)
                "GET" to "/api/users" -> if (usersStatus != 200) {
                    status(usersStatus)
                } else {
                    MockResponse.Builder().addHeader("Content-Type", "application/xml").body(
                        """<MediaContainer size="3"><User id="81" title="Sam &amp; Jo" username="samjo" thumb="/a/81" /><User id="82" title="Alex" username="alex" /><User id="99" title="Guest" username="" guest="1" /></MediaContainer>""",
                    ).build()
                }
                "POST" to "/community/api" -> when {
                    communityStatus != 200 -> status(communityStatus)
                    communityErrors -> json("""{"errors":[{"message":"Not authorized"}]}""")
                    else -> json(
                        """{"data":{"allFriendsV2":[
                        {"user":{"id":"friend-81","idRaw":81,"username":"samjo","displayName":"Sam and Jo","avatar":"/fixtures/still.png"},"createdAt":"2024-01-01T00:00:00Z"},
                        {"user":{"id":"friend-83","idRaw":83,"username":"jordan","displayName":"Jordan","avatar":"/fixtures/still.png"},"createdAt":"2024-01-02T00:00:00Z"},
                        {"user":{"id":"friend-99","idRaw":99,"username":"guest","displayName":"Guest"},"createdAt":"2024-01-03T00:00:00Z"},
                        {"user":{"id":"no-raw","username":"ghost"},"createdAt":"2024-01-04T00:00:00Z"}]}}""",
                    )
                }
                else -> playlistRoute(request.method, path, url.queryParameter("uri"))
            }
        }

        private fun playlistRoute(method: String?, path: String, uri: String?): MockResponse {
            val entry = Regex("""^/playlists/801/items/(\d+)(/move)?$""").matchEntire(path)?.groupValues
            if (entry != null && entry[1] in titles && method == if (entry[2].isEmpty()) "DELETE" else "PUT") return status(200)
            val itemsOf = Regex("""^/playlists/(\d+)/items$""").matchEntire(path)?.groupValues?.get(1)
            val one = Regex("""^/playlists/(\d+)$""").matchEntire(path)?.groupValues?.get(1)
            return when {
                itemsOf != null && itemsOf !in playlists -> status(404)
                itemsOf != null && method == "GET" ->
                    json("""{"MediaContainer":{"Metadata":[${playlists.getValue(itemsOf).second.joinToString(",") { meta(it) }}]}}""")
                itemsOf != null && method == "PUT" -> {
                    val keys = keysOf(uri)
                    if (keys.isEmpty()) {
                        status(400)
                    } else {
                        playlists.getValue(itemsOf).second.addAll(keys.filterNot { it in playlists.getValue(itemsOf).second })
                        json("""{"MediaContainer":{"Metadata":[${playlistJson(itemsOf)}]}}""")
                    }
                }
                one != null && method == "DELETE" -> if (playlists.remove(one) == null) status(404) else status(200)
                else -> status(404)
            }
        }
    }

    private fun withFake(block: suspend (FakePlex, VerifiedServer, PlexContext) -> Unit) = runTest {
        MockWebServer().use { server ->
            val fake = FakePlex()
            server.dispatcher = fake
            server.start()
            val base = server.url("/").toString().trimEnd('/')
            val pms = VerifiedServer("Den", "multiplex-local-pms", base, "server-token", local = true, relay = false, owned = true)
            block(fake, pms, PlexContext(Endpoints.Emulator(base), identity))
        }
    }

    private val first = Json.decodeFromString(MediaItem.serializer(), item("101", "First Light"))
    private val track = MediaItem(ratingKey = "401", key = "/library/metadata/401", type = "track", title = "Tone")
    private val show = MediaItem(ratingKey = "201", key = "/library/metadata/201", type = "show", title = "Orbital", guid = "plex://show/201")

    // 1. Remove from Continue Watching

    @Test
    fun `removing from Continue Watching PUTs the rating key with the server token and drops it from the hub`() = withFake { fake, pms, _ ->
        assertEquals(listOf("101", "102"), ok(library.continueWatching(pms)).map { it.ratingKey })
        ok(library.removeFromContinueWatching(pms, "101"))
        val put = fake.requests.single { it.method == "PUT" }
        assertEquals("/actions/removeFromContinueWatching", put.url.encodedPath)
        assertEquals("101", put.url.queryParameter("ratingKey"))
        assertEquals("server-token", put.headers["X-Plex-Token"])
        assertEquals(listOf("102"), ok(library.continueWatching(pms)).map { it.ratingKey })
    }

    @Test
    fun `removing an unknown item is an HTTP error value and changes nothing`() = withFake { _, pms, _ ->
        val error = err(library.removeFromContinueWatching(pms, "999"))
        assertEquals(404, (error as PlexError.Http).status)
        assertEquals(listOf("101", "102"), ok(library.continueWatching(pms)).map { it.ratingKey })
    }

    // 2. Section hubs

    @Test
    fun `section hubs decode Hub rows, send the count and drop empty hubs`() = withFake { fake, pms, _ ->
        val hubs = ok(library.sectionHubs(pms, "1", count = 5))
        assertEquals(listOf("movie.recentlyadded.1"), hubs.map { it.hubIdentifier })
        assertEquals(listOf("102", "101"), hubs.single().items.map { it.ratingKey })
        val request = fake.requests.single()
        assertEquals("/hubs/sections/1", request.url.encodedPath)
        assertEquals("5", request.url.queryParameter("count"))
    }

    @Test
    fun `an unknown section's hubs are an error value`() = withFake { _, pms, _ ->
        assertEquals(404, (err(library.sectionHubs(pms, "77")) as PlexError.Http).status)
    }

    // 3. Collections

    @Test
    fun `collections list per section and drill into their children`() = withFake { _, pms, _ ->
        val collections = ok(library.collections(pms, "1"))
        assertEquals(listOf(MediaCollection("901", "/library/collections/901/children", "Sci-Fi Classics", "/c/901", childCount = 2)), collections)
        val asItem = collections.single().asItem()
        assertEquals(MediaCollection.TYPE, asItem.type)
        assertEquals(2, asItem.leafCount)
        assertEquals(listOf("101", "102"), ok(library.collectionItems(pms, "901")).map { it.ratingKey })
        assertEquals(404, (err(library.collectionItems(pms, "000")) as PlexError.Http).status)
    }

    // 4. Playlists

    @Test
    fun `playlists decode typed entries and drop unknown types`() = withFake { fake, pms, _ ->
        val all = ok(library.playlists(pms))
        assertEquals(listOf(Playlist("801", "/playlists/801/items", "Friday Night", PlaylistType.Video, false, 2, 120_000, "/c/801", null)), all)
        assertEquals(listOf("101", "102"), ok(library.playlistItems(pms, "801")).map { it.ratingKey })
        assertEquals("/c/801", all.single().asItem().thumb)
    }

    @Test
    fun `create, add to and delete a playlist round trip through the server`() = withFake { fake, pms, _ ->
        val title = PlaylistTitle.parse("  Weekend  ") ?: throw AssertionError("valid title")
        val created = ok(library.createPlaylist(pms, title, first))
        assertEquals("Weekend", created.title)
        assertEquals(1, created.leafCount)
        val post = fake.requests.single { it.method == "POST" }
        assertEquals("video", post.url.queryParameter("type"))
        assertEquals("Weekend", post.url.queryParameter("title"))
        assertEquals("0", post.url.queryParameter("smart"))
        assertEquals("server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/101", post.url.queryParameter("uri"))

        val second = MediaItem(ratingKey = "102", key = "/library/metadata/102", type = "movie", title = "Afterglow")
        val grown = ok(library.addToPlaylist(pms, created, second))
        assertEquals(2, grown.leafCount)
        val put = fake.requests.single { it.method == "PUT" }
        assertEquals("/playlists/${created.ratingKey}/items", put.url.encodedPath)
        assertEquals("server://multiplex-local-pms/com.plexapp.plugins.library/library/metadata/102", put.url.queryParameter("uri"))
        assertEquals(listOf("101", "102"), ok(library.playlistItems(pms, created.ratingKey)).map { it.ratingKey })

        ok(library.deletePlaylist(pms, created))
        assertEquals("DELETE", fake.requests.last().method)
        assertEquals(listOf("801"), ok(library.playlists(pms)).map { it.ratingKey })
        assertEquals(404, (err(library.deletePlaylist(pms, created)) as PlexError.Http).status)
    }

    @Test
    fun `an entry of a playlist is moved behind another or to the top, and taken out, by its own number`() = withFake { fake, pms, _ ->
        ok(library.movePlaylistItem(pms, "801", id = 102, after = null))
        ok(library.movePlaylistItem(pms, "801", id = 102, after = 101))
        ok(library.removePlaylistItem(pms, "801", id = 101))
        assertEquals(
            listOf("PUT /playlists/801/items/102/move null", "PUT /playlists/801/items/102/move 101", "DELETE /playlists/801/items/101 null"),
            fake.requests.map { "${it.method} ${it.url.encodedPath} ${it.url.queryParameter("after")}" },
        )
        assertEquals(404, (err(library.removePlaylistItem(pms, "801", id = 7)) as PlexError.Http).status)
    }

    @Test
    fun `a playlist says whether it fills itself, and only when the server does`() = withFake { _, pms, _ ->
        assertEquals(false, ok(library.playlists(pms)).single().asItem().smart)
        assertNull(first.smart)
        assertEquals(12L, PlexJson.decodeFromString(MediaItem.serializer(), """{"ratingKey":"1","key":"/k","type":"movie","title":"T","playlistItemID":12}""").playlistItemID)
    }

    @Test
    fun `a library is known by its own picture, never by the stock one all of its type have`() {
        val movies = Section("1", "movie", "Movies", art = "/:/resources/movie-fanart.jpg", composite = "/library/sections/1/composite/9")
        assertEquals("/library/sections/1/composite/9", movies.picture)
        assertEquals("/library/sections/1/art/9", movies.copy(art = "/library/sections/1/art/9").picture)
        assertEquals("/:/resources/movie-fanart.jpg", movies.copy(composite = null).picture)
        assertNull(Section("1", "movie", "Movies").picture)
        val bare = PlexJson.decodeFromString(Section.serializer(), """{"key":"4","type":"artist","title":"Audiobooks","updatedAt":1767139200}""")
        assertEquals("most servers name neither", "/library/sections/4/composite/1767139200", bare.picture)
        assertEquals("before a stock one", "/library/sections/4/composite/1767139200", bare.copy(art = "/:/resources/artist-fanart.jpg").picture)
    }

    @Test
    fun `items a playlist cannot hold are refused before any request`() = withFake { fake, pms, _ ->
        val title = PlaylistTitle.parse("Shows") ?: throw AssertionError("valid title")
        assertTrue(err(library.createPlaylist(pms, title, show)) is PlexError.NotPlaylistable)
        val videos = ok(library.playlists(pms)).single()
        val before = fake.requests.size
        assertTrue(err(library.addToPlaylist(pms, videos, track)) is PlexError.NotPlaylistable)
        assertEquals(before, fake.requests.size)
    }

    @Test
    fun `playlist titles are trimmed and must not be blank, and types follow items and libraries`() {
        assertNull(PlaylistTitle.parse("   "))
        assertNull(PlaylistTitle.parse("x".repeat(201)))
        assertEquals("Mix", PlaylistTitle.parse(" Mix ")?.value)
        assertEquals(PlaylistType.Video, PlaylistType.forItem(first))
        assertEquals(PlaylistType.Audio, PlaylistType.forItem(track))
        assertNull(PlaylistType.forItem(show))
        assertEquals(PlaylistType.Photo, PlaylistType.forKind(MediaKind.Photos))
        assertNull(PlaylistType.forKind(MediaKind.LiveTv))
    }

    // 5. Discover Watchlist

    @Test
    fun `watchlist loads from the discover origin with the account token, then adds and removes`() = withFake { fake, _, context ->
        val client = WatchlistClient(context, http)
        val page = ok(client.watchlist(session))
        assertEquals(listOf("102"), page.items.map { it.ratingKey })
        assertEquals(1, page.totalSize)
        val list = fake.requests.single()
        assertEquals("/library/sections/watchlist/all", list.url.encodedPath)
        assertEquals("0", list.url.queryParameter("X-Plex-Container-Start"))
        assertEquals("50", list.url.queryParameter("X-Plex-Container-Size"))
        assertEquals("account-token", list.headers["X-Plex-Token"])

        val key = DiscoverKey.of(first) ?: throw AssertionError("movie with a plex guid has a Discover key")
        ok(client.add(session, key))
        assertEquals(listOf("101", "102"), ok(client.watchlist(session)).items.map { it.ratingKey })
        ok(client.remove(session, key))
        assertEquals(listOf("102"), ok(client.watchlist(session)).items.map { it.ratingKey })
        val puts = fake.requests.filter { it.method == "PUT" }
        assertEquals(listOf("/actions/addToWatchlist", "/actions/removeFromWatchlist"), puts.map { it.url.encodedPath })
        assertTrue(puts.all { it.url.queryParameter("ratingKey") == "101" && it.headers["X-Plex-Token"] == "account-token" })
    }

    /** Pages of a [total]-entry Discover Watchlist, honoring the container window, and the starts asked for. */
    private fun pagedWatchlist(total: Int, block: suspend (WatchlistClient, List<Int>) -> Unit) = runTest {
        val starts = Collections.synchronizedList(mutableListOf<Int>())
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    val start = request.url.queryParameter("X-Plex-Container-Start")?.toIntOrNull() ?: return MockResponse.Builder().code(400).build()
                    val size = request.url.queryParameter("X-Plex-Container-Size")?.toIntOrNull() ?: return MockResponse.Builder().code(400).build()
                    starts += start
                    val page = (start until minOf(start + size, total)).joinToString(",") { """{"ratingKey":"w$it","type":"movie","title":"Title $it"}""" }
                    return MockResponse.Builder().body("""{"MediaContainer":{"totalSize":$total,"Metadata":[$page]}}""").build()
                }
            }
            server.start()
            block(WatchlistClient(PlexContext(Endpoints.Emulator(server.url("/").toString()), identity), http), starts)
        }
    }

    @Test
    fun `the whole watchlist loads page by page until the reported total`() = pagedWatchlist(total = 120) { client, starts ->
        val all = ok(client.all(session))
        assertEquals((0 until 120).map { "w$it" }, all.map { it.ratingKey })
        assertEquals(listOf(0, 50, 100), starts)
    }

    @Test
    fun `a watchlist that fits one page takes one request, and an empty one too`() {
        pagedWatchlist(total = 50) { client, starts ->
            assertEquals(50, ok(client.all(session)).size)
            assertEquals(listOf(0), starts)
        }
        pagedWatchlist(total = 0) { client, starts ->
            assertEquals(emptyList<WatchlistItem>(), ok(client.all(session)))
            assertEquals(listOf(0), starts)
        }
    }

    @Test
    fun `watchlist paging stops at ten pages however large the reported total`() = pagedWatchlist(total = 10_000) { client, starts ->
        assertEquals(WatchlistClient.PAGE_SIZE * WatchlistClient.MAX_PAGES, ok(client.all(session)).size)
        assertEquals((0 until WatchlistClient.MAX_PAGES).map { it * WatchlistClient.PAGE_SIZE }, starts)
    }

    @Test
    fun `an unreachable discover origin is a network error value`() = runTest {
        val context = PlexContext(Endpoints.Emulator("http://127.0.0.1:1"), identity)
        assertTrue(err(WatchlistClient(context, http).watchlist(session)) is PlexError.Network)
    }

    @Test
    fun `discover endpoints are live discover and community, or the emulator origin`() {
        assertEquals("https://discover.provider.plex.tv", Endpoints.Live.discover)
        assertEquals("https://community.plex.tv/api", Endpoints.Live.communityApi)
        assertEquals("http://127.0.0.1:32401", Endpoints.Emulator("http://127.0.0.1:32401/").discover)
        assertEquals("http://127.0.0.1:32401/community/api", Endpoints.Emulator("http://127.0.0.1:32401/").communityApi)
    }

    @Test
    fun `only movies and shows with plex guids have Discover keys`() {
        assertEquals("101", DiscoverKey.of(first)?.value)
        assertEquals("201", DiscoverKey.of(show)?.value)
        assertNull(DiscoverKey.of(first.copy(guid = "com.plexapp.agents.imdb://tt1")))
        assertNull(DiscoverKey.of(first.copy(type = "episode", guid = "plex://episode/5")))
        assertNull(DiscoverKey.of(first.copy(guid = null)))
        assertNull(DiscoverKey.parse("../x"))
        assertEquals(WatchlistItem("101", "movie", "First Light", "plex://movie/101", thumb = "/t/101"), WatchlistItem.of(first))
        assertEquals("5d776b59ad5437001f79c6f8", WatchlistItem("5d776b59ad5437001f79c6f8", "movie", "x").discoverKey?.value)
    }

    // 6. Community friends merge

    @Test
    fun `friends merge shared users and community friends by id, without the Plex Home Guest`() = withFake { fake, _, context ->
        val friends = ok(FriendsClient(context, http).friends(session))
        assertEquals(listOf(82L, 83L, 81L), friends.map { it.id })
        assertEquals(listOf("Alex", "Jordan", "Sam and Jo"), friends.map { it.displayName })
        assertEquals("/fixtures/still.png", friends.single { it.id == 81L }.thumb)
        val community = fake.requests.single { it.url.encodedPath == "/community/api" }
        assertEquals("POST", community.method)
        assertEquals("account-token", community.headers["X-Plex-Token"])
        val body = Json.parseToJsonElement(community.body?.utf8().orEmpty()).jsonObject
        assertEquals("GetAllFriends", body.getValue("operationName").jsonPrimitive.content)
        assertEquals(
            "query GetAllFriends { allFriendsV2 { user { avatar displayName id username idRaw } createdAt } }",
            body.getValue("query").jsonPrimitive.content,
        )
    }

    @Test
    fun `a failing community source falls back to shared users`() = withFake { fake, _, context ->
        fake.communityStatus = 500
        assertEquals(listOf(82L, 81L), ok(FriendsClient(context, http).friends(session)).map { it.id })
        fake.communityStatus = 200
        fake.communityErrors = true
        assertEquals(listOf(82L, 81L), ok(FriendsClient(context, http).friends(session)).map { it.id })
    }

    @Test
    fun `a failing shared users source falls back to community friends, and both failing is an error`() = withFake { fake, _, context ->
        fake.usersStatus = 503
        // The guest is only known as a guest from /api/users; community alone lists it as a friend.
        assertEquals(listOf(99L, 83L, 81L), ok(FriendsClient(context, http).friends(session)).map { it.id })
        fake.communityStatus = 500
        val error = err(FriendsClient(context, http).friends(session))
        assertEquals(503, (error as PlexError.Http).status)
    }

    @Test
    fun `merge keeps shared fields the community entry lacks and drops guests from both sides`() {
        val shared = listOf(Friend(1, "Sam", "sam", "/s"), Friend(2, "Guest", null, null, guest = true))
        val community = listOf(Friend(1, "", null, null), Friend(2, "Guest", "guest", null), Friend(3, "Ana", "ana", null))
        val merged = FriendsMerge.merge(shared, community)
        assertEquals(listOf(Friend(3, "Ana", "ana", null), Friend(1, "Sam", "sam", "/s")), merged)
        assertFalse(merged.any { it.guest })
    }
}
