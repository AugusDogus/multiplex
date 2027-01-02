package gg.multiplex.android

import gg.multiplex.android.downloads.DownloadState
import gg.multiplex.android.downloads.PartsKept
import gg.multiplex.android.ui.screens.ItemAction
import gg.multiplex.android.ui.screens.MARK_UNWATCHED
import gg.multiplex.android.ui.screens.MARK_WATCHED
import gg.multiplex.android.ui.screens.REMOVE_FROM_CONTINUE_WATCHING
import gg.multiplex.android.ui.screens.WatchlistToggle
import gg.multiplex.core.media.ItemsPage
import gg.multiplex.core.media.KeptAnswers
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.Page
import gg.multiplex.core.reach.Servers
import java.nio.file.Files
import java.util.concurrent.CompletableFuture
import java.util.concurrent.TimeUnit
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import gg.multiplex.android.ui.screens.canRemoveFromContinueWatching
import gg.multiplex.android.ui.screens.canWatchTogether
import gg.multiplex.android.ui.screens.deletePlaylistLabel
import gg.multiplex.android.ui.screens.itemMenu
import gg.multiplex.android.ui.screens.playlistTargets
import gg.multiplex.android.ui.screens.sectionPlaylists
import gg.multiplex.android.ui.screens.sortMark
import gg.multiplex.android.ui.screens.touchMenu
import gg.multiplex.android.ui.screens.watchlistMissing
import gg.multiplex.android.ui.screens.watchlistShelf
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discover.WatchlistClient
import gg.multiplex.core.discover.WatchlistItem
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.Library
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibraryQuery
import gg.multiplex.core.media.LibrarySort
import gg.multiplex.core.media.MediaCollection
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.MediaKind
import gg.multiplex.core.media.Playlist
import gg.multiplex.core.media.PlaylistType
import gg.multiplex.core.media.Section
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.advanceTimeBy
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeout
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertSame
import org.junit.Assert.assertTrue
import org.junit.Test

/** UI state for Continue Watching removal, section shelves, collections, playlists and the Watchlist. */
class CurationUiTest {
    private inline fun <reified T> expect(value: Any?): T = value as? T ?: throw AssertionError("expected ${T::class.simpleName}, got $value")

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private val movie = MediaItem(ratingKey = "101", key = "/library/metadata/101", type = "movie", title = "First Light", guid = "plex://movie/101", year = 2024)
    private val other = MediaItem(ratingKey = "102", key = "/library/metadata/102", type = "movie", title = "Afterglow", guid = "plex://movie/102")
    private val show = MediaItem(ratingKey = "201", key = "/library/metadata/201", type = "show", title = "Orbital", guid = "plex://show/201")
    private val episode = MediaItem(ratingKey = "211", key = "/library/metadata/211", type = "episode", title = "Orbit 1", guid = "plex://episode/211", viewOffset = 5_000, duration = 60_000)
    private val track = MediaItem(ratingKey = "401", key = "/library/metadata/401", type = "track", title = "Tone")
    private val entry = WatchlistItem("102", "movie", "Afterglow", guid = "plex://movie/102", year = 2025)
    private val movies = Library(MediaKind.Movies, Section("1", "movie", "Movies"), listOf(movie, other))

    private fun playlist(key: String, type: PlaylistType, smart: Boolean = false) =
        Playlist(key, "/playlists/$key/items", "List $key", type, smart, leafCount = 2, durationMs = null, composite = null, thumb = null)

    // Remove from Continue Watching

    @Test
    fun `a removal leaves the list at once and a refused one returns to its place`() {
        val list = listOf(movie, episode, other)
        val (remaining, removal) = Removal.take(list) { it.ratingKey == episode.ratingKey } ?: throw AssertionError("episode is listed")
        assertEquals(listOf(movie, other), remaining)
        assertEquals(list, removal.restore(remaining) { a, b -> a.ratingKey == b.ratingKey })
        // A refresh that already brought it back is not doubled; a shorter list clamps the index.
        assertEquals(list, removal.restore(list) { a, b -> a.ratingKey == b.ratingKey })
        assertEquals(listOf(episode), removal.restore(emptyList()) { a, b -> a.ratingKey == b.ratingKey })
        assertNull(Removal.take(list) { it.ratingKey == "nope" })
    }

    @Test
    fun `only items with a resume point offer Remove from Continue Watching`() {
        assertTrue(canRemoveFromContinueWatching(episode))
        assertFalse(canRemoveFromContinueWatching(movie))
        assertFalse(canRemoveFromContinueWatching(movie.copy(viewOffset = 0)))
        assertEquals("Remove from Continue Watching", REMOVE_FROM_CONTINUE_WATCHING)
    }

    private fun actions(item: MediaItem, watchlist: WatchlistToggle? = null, canQueue: Boolean = false, download: DownloadState? = null) =
        itemMenu(item, watchlist, canQueue, download).map { it.action }

    @Test
    fun `a movie's menu lists every action in order, with the queue only while it can join`() {
        val toggle = WatchlistToggle(entry, onList = false, saving = false)
        assertEquals(
            listOf("Watch Together", "Play Next", "Add to Queue", "Add to Playlist", "Add to Watchlist", "Mark Watched", "Download", "Get Info"),
            itemMenu(movie, toggle, canQueue = true, download = null).map { it.action.label },
        )
        assertTrue(itemMenu(movie, toggle, canQueue = false, download = null).none { it.action == ItemAction.PlayNext || it.action == ItemAction.AddToQueue })
        assertTrue(itemMenu(track, null, canQueue = true, download = null).all { it.enabled })
        assertTrue(ItemAction.RemoveFromWatchlist in actions(movie, toggle.copy(onList = true)))
        assertFalse(itemMenu(movie, toggle.copy(saving = true), canQueue = false, download = null).single { it.action == ItemAction.AddToWatchlist }.enabled)
    }

    @Test
    fun `a menu offers one mark, and Remove from Continue Watching only when it would do something`() {
        assertEquals("Mark Watched", MARK_WATCHED)
        assertEquals("Mark Unwatched", MARK_UNWATCHED)
        assertFalse(ItemAction.MarkUnwatched in actions(movie))
        // The page has its own buttons for these, so only cards and rows list them.
        assertTrue(ItemAction.MarkWatched in actions(movie))
        val onPage = itemMenu(movie, null, canQueue = false, download = null, onPage = true).map { it.action }
        assertFalse(ItemAction.MarkWatched in onPage)
        assertTrue(ItemAction.WatchTogether in actions(movie))
        assertFalse(ItemAction.WatchTogether in onPage)
        assertTrue(canWatchTogether(movie))
        assertFalse(canWatchTogether(track))
        assertEquals("a title begun is still to be watched", listOf(ItemAction.MarkWatched, ItemAction.Download, ItemAction.GetInfo, ItemAction.RemoveFromContinueWatching), actions(episode).takeLast(4))
        val begun = itemMenu(episode, null, canQueue = false, download = null, onPage = true).map { it.action }
        assertTrue("beside its check, the page's menu can still take it back", ItemAction.MarkUnwatched in begun && ItemAction.MarkWatched !in begun)
        val album = itemMenu(track.copy(type = "album"), null, canQueue = false, download = null, onPage = true).map { it.action }
        assertTrue("music has no check on its page, so its menu has the mark", ItemAction.MarkWatched in album)
        val watched = actions(movie.copy(viewCount = 1))
        assertTrue(ItemAction.MarkUnwatched in watched)
        assertFalse(ItemAction.MarkWatched in watched)
        assertFalse(ItemAction.RemoveFromContinueWatching in watched)
        listOf(movie, episode, show, show.copy(leafCount = 10, viewedLeafCount = 3), show.copy(leafCount = 10, viewedLeafCount = 10)).forEach { item ->
            assertEquals(item.toString(), 1, actions(item).count { it == ItemAction.MarkWatched || it == ItemAction.MarkUnwatched })
        }
    }

    @Test
    fun `shows can be watched together but have no file, and collections have no menu`() {
        assertEquals(listOf(ItemAction.WatchTogether, ItemAction.MarkWatched), actions(show))
        assertTrue(actions(movie.copy(type = MediaCollection.TYPE)).isEmpty())
        assertTrue(actions(movie.copy(type = Playlist.TYPE)).isEmpty())
        assertTrue(ItemAction.CancelDownload in actions(movie, download = DownloadState.Running(0, null)))
    }

    @Test
    fun `withWatched updates local leaf and container watch progress`() {
        val watchedEpisode = episode.withWatched(true)
        assertTrue(watchedEpisode.isWatched)
        assertTrue(watchedEpisode.hasWatchProgress)
        assertNull(watchedEpisode.viewOffset)

        val unwatchedEpisode = episode.withWatched(false)
        assertFalse(unwatchedEpisode.isWatched)
        assertFalse(unwatchedEpisode.hasWatchProgress)
        assertNull(unwatchedEpisode.viewOffset)

        val partialShow = show.copy(leafCount = 8, viewedLeafCount = 2)
        assertTrue(partialShow.withWatched(true).isWatched)
        val resetShow = partialShow.withWatched(false)
        assertFalse(resetShow.isWatched)
        assertFalse(resetShow.hasWatchProgress)
    }

    private val shelfShow = MediaItem("show", "/library/metadata/show", "show", "Silo", leafCount = 3, viewedLeafCount = 1)
    private val shelfMovie = MediaItem("film", "/library/metadata/film", "movie", "Heat", duration = 100, viewOffset = 40)
    private val resuming = MediaItem("ep", "/library/metadata/ep", "episode", "Pilot", duration = 100, viewOffset = 20, parentRatingKey = "season", grandparentRatingKey = "show")

    private fun homeWith(vararg resume: MediaItem): Home {
        val den = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "t", local = true, relay = false, owned = true)
        return Home(
            Session(PlexUser(1, "uuid-1", "augie", "Augie"), "token"),
            den,
            listOf(den),
            libraries = listOf(
                Library(MediaKind.Movies, Section("1", "movie", "Movies"), listOf(shelfMovie)),
                Library(MediaKind.Tv, Section("2", "show", "TV"), listOf(shelfShow)),
            ),
            continueWatching = resume.toList(),
            liveTv = null,
            hubs = listOf(Hub("home.television.recent", "Recently Added TV", items = listOf(shelfShow))),
        )
    }

    private fun Home.item(ratingKey: String): MediaItem = libraries.flatMap { it.items }.single { it.ratingKey == ratingKey }

    @Test
    fun `marking an episode clears Continue Watching and recounts its show`() {
        val home = homeWith(resuming, shelfMovie)
        val watched = home.withWatched(resuming, watched = true)
        assertEquals(listOf(shelfMovie), watched.continueWatching)
        assertEquals(2, watched.item("show").viewedLeafCount)
        assertEquals("Home's rows count it too", 2, watched.hubs.single().items.single().viewedLeafCount)
        assertEquals(shelfMovie, watched.item("film"))
        // It was not watched yet, so unwatching only drops its resume point.
        assertEquals(1, home.withWatched(resuming, watched = false).item("show").viewedLeafCount)
        assertEquals(0, home.withWatched(resuming.copy(viewCount = 1), watched = false).item("show").viewedLeafCount)
    }

    @Test
    fun `marking a show or season takes its episodes off Continue Watching`() {
        val home = homeWith(resuming, shelfMovie)
        val watched = home.withWatched(shelfShow, watched = true)
        assertEquals(listOf(shelfMovie), watched.continueWatching)
        assertTrue(watched.item("show").isWatched)
        assertFalse(home.withWatched(shelfShow, watched = false).item("show").hasWatchProgress)
        val season = MediaItem("season", "/library/metadata/season", "season", "Season 1", leafCount = 2, viewedLeafCount = 1, parentRatingKey = "show")
        val seasonWatched = home.withWatched(season, watched = true)
        assertEquals(listOf(shelfMovie), seasonWatched.continueWatching)
        assertEquals(2, seasonWatched.item("show").viewedLeafCount)
    }

    @Test
    fun `a Continue Watching reload brings its resume points to library shelves`() {
        val home = homeWith().withContinueWatching(listOf(shelfMovie.copy(viewOffset = 70)))
        assertEquals(70L, home.item("film").viewOffset)
        assertEquals(shelfShow, home.item("show"))
        assertEquals(1, home.continueWatching.size)
        assertNull(home.withContinueWatching(emptyList()).item("film").viewOffset)
    }

    // Collections and playlists

    private val collection = MediaCollection("901", "/library/collections/901/children", "Sci-Fi Classics", childCount = 2)

    @Test
    fun `collections and playlists open as pages of their own`() {
        assertEquals(MediaCollection.TYPE, collection.asItem().type)
        assertFalse(collection.asItem().isPlayable)
        assertEquals(Playlist.TYPE, playlist("801", PlaylistType.Video).asItem().type)
        assertFalse(playlist("801", PlaylistType.Video).asItem().isPlayable)
    }

    // Playlists

    @Test
    fun `libraries show the playlists of their media type`() {
        val loaded = Remote.Loaded(listOf(playlist("1", PlaylistType.Video), playlist("2", PlaylistType.Audio), playlist("3", PlaylistType.Photo)))
        fun keys(kind: MediaKind) = expect<Remote.Loaded<List<Playlist>>>(sectionPlaylists(kind, loaded)).value.map { it.ratingKey }
        assertEquals(listOf("1"), keys(MediaKind.Movies))
        assertEquals(listOf("1"), keys(MediaKind.Tv))
        assertEquals(listOf("2"), keys(MediaKind.Music))
        assertEquals(listOf("3"), keys(MediaKind.Photos))
        assertEquals(emptyList<String>(), keys(MediaKind.LiveTv))
        assertEquals(Remote.Loading, sectionPlaylists(MediaKind.Movies, Remote.Loading))
    }

    @Test
    fun `Add to playlist lists regular playlists of the item's type, and never shows for containers`() {
        val loaded = Remote.Loaded(listOf(playlist("1", PlaylistType.Video), playlist("2", PlaylistType.Video, smart = true), playlist("3", PlaylistType.Audio)))
        assertEquals(listOf("1"), playlistTargets(movie, loaded)?.map { it.ratingKey })
        assertEquals(listOf("3"), playlistTargets(track, loaded)?.map { it.ratingKey })
        assertNull(playlistTargets(show, loaded))
        // Before playlists load, New playlist still works.
        assertEquals(emptyList<Playlist>(), playlistTargets(movie, Remote.Failed(PlexError.NoServerFound("x"))))
        assertEquals("Delete Playlist", deletePlaylistLabel(false))
        assertEquals("Tap again to delete", deletePlaylistLabel(true))
    }

    // Watchlist

    @Test
    fun `watchlist toggles show at once, confirm into the saved list, and roll back when refused`() {
        val start = Watchlist(listOf(entry))
        val add = start.toggle(WatchlistItem.of(movie) ?: throw AssertionError("movie is watchlistable")) ?: throw AssertionError("not saving")
        assertTrue(add.add)
        val saving = start.request(add)
        assertEquals(listOf("101", "102"), saving.visible.map { it.ratingKey })
        assertTrue(saving.isSaving("101"))
        assertNull("a second tap while saving is ignored", saving.toggle(add.item))
        assertEquals(start, saving.fail(add))
        assertEquals(Watchlist(listOf(add.item, entry)), saving.confirm(add))

        val remove = start.toggle(entry) ?: throw AssertionError("not saving")
        assertFalse(remove.add)
        assertEquals(emptyList<WatchlistItem>(), start.request(remove).visible)
        assertEquals(listOf(entry), start.request(remove).fail(remove).visible)
    }

    @Test
    fun `the watchlist toggle needs a loaded list and a movie or show Discover knows`() {
        val loaded = Remote.Loaded(Watchlist(listOf(entry)))
        assertEquals(WatchlistToggle(WatchlistItem.of(other) ?: throw AssertionError(), onList = true, saving = false), WatchlistToggle.of(other, loaded))
        assertEquals(false, WatchlistToggle.of(movie, loaded)?.onList)
        assertEquals(false, WatchlistToggle.of(show, loaded)?.onList)
        assertNull(WatchlistToggle.of(episode, loaded))
        assertNull(WatchlistToggle.of(movie.copy(guid = null), loaded))
        assertNull(WatchlistToggle.of(movie, Remote.Loading))
        assertNull(WatchlistToggle.of(movie, Remote.Failed(PlexError.NoServerFound("x"))))
        val saving = Remote.Loaded(Watchlist(emptyList()).let { it.request(it.toggle(WatchlistItem.of(movie) ?: throw AssertionError()) ?: throw AssertionError()) })
        assertEquals(true, WatchlistToggle.of(movie, saving)?.saving)
    }

    @Test
    fun `the Home watchlist shelf shows only a loaded list, and entries open their library item by guid`() {
        assertEquals(emptyList<WatchlistItem>(), watchlistShelf(Remote.Idle))
        assertEquals(emptyList<WatchlistItem>(), watchlistShelf(Remote.Failed(PlexError.NoServerFound("x"))))
        assertEquals(listOf(entry), watchlistShelf(Remote.Loaded(Watchlist(listOf(entry)))))
        assertEquals(setOf(entry.guid), Watchlist.guids(Remote.Loaded(Watchlist(listOf(entry, entry.copy(ratingKey = "x", guid = null))))))
        assertEquals(emptySet<String>(), Watchlist.guids(Remote.Loading))
        assertEquals(other, Watchlist.match(entry, listOf(movies)))
        assertNull(Watchlist.match(entry.copy(guid = "plex://movie/999"), listOf(movies)))
        assertNull(Watchlist.match(entry.copy(guid = null), listOf(movies)))
        assertEquals("Afterglow is on your Watchlist but not in the libraries on Den.", watchlistMissing(entry, "Den"))
    }

    // Round trips through MockWebServer into the same state the screens read

    private val identity = ClientIdentity("client-1")
    private val http = PlexHttp(OkHttpClient(), identity)
    private val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "account-token")

    @Test
    fun `a watchlist add refused by Discover rolls back, and an accepted one matches the server`() = runTest {
        MockWebServer().use { server ->
            val stored = mutableListOf("102")
            var refuse = true
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse = synchronized(this) {
                    when (request.url.encodedPath) {
                        "/library/sections/watchlist/all" -> MockResponse.Builder().body(
                            """{"MediaContainer":{"Metadata":[${stored.joinToString(",") { """{"ratingKey":"$it","guid":"plex://movie/$it","type":"movie","title":"T$it"}""" }}]}}""",
                        ).build()
                        "/actions/addToWatchlist" -> if (refuse) {
                            MockResponse.Builder().code(500).build()
                        } else {
                            stored.add(0, request.url.queryParameter("ratingKey").orEmpty())
                            MockResponse.Builder().code(200).build()
                        }
                        else -> MockResponse.Builder().code(404).build()
                    }
                }
            }
            server.start()
            val client = WatchlistClient(PlexContext(Endpoints.Emulator(server.url("/").toString()), identity), http)
            var state = Watchlist(ok(client.watchlist(session)).items)
            val target = WatchlistItem.of(movie) ?: throw AssertionError()
            val key = target.discoverKey ?: throw AssertionError()

            val first = state.toggle(target) ?: throw AssertionError()
            state = state.request(first)
            assertTrue(state.contains("101"))
            val refused = client.add(session, key)
            assertEquals(500, expect<PlexError.Http>(expect<PlexResult.Err>(refused).error).status)
            state = state.fail(first)
            assertEquals(listOf("102"), state.visible.map { it.ratingKey })

            refuse = false
            val second = state.toggle(target) ?: throw AssertionError()
            state = state.request(second)
            ok(client.add(session, key))
            state = state.confirm(second)
            assertEquals(ok(client.watchlist(session)).items.map { it.ratingKey }, state.visible.map { it.ratingKey })
        }
    }

    @Test
    fun `a collection found by search opens as its titles, read from the server it was found on`() = runTest {
        MockWebServer().use { server ->
            val asked = mutableListOf<String>()
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse = synchronized(asked) {
                    asked += request.url.encodedPath
                    val rows = if (request.url.encodedPath == "/library/collections/901/children") {
                        """{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light"}"""
                    } else {
                        ""
                    }
                    MockResponse.Builder().body("""{"MediaContainer":{"Metadata":[$rows]}}""").build()
                }
            }
            server.start()
            val cabin = VerifiedServer("Cabin", "cabin", server.url("/").toString().trimEnd('/'), "t", local = false, relay = false)
            val found = MediaItem("901", "/library/collections/901/children", MediaCollection.TYPE, "Heists", childCount = 1)
            val catalog = Catalog(LibraryClient(http), backgroundScope)
            catalog.load(cabin, found)
            assertEquals(listOf("First Light"), catalog.details(cabin, found).value.children?.map { it.title })
            assertEquals(listOf("/library/collections/901/children"), asked)
        }
    }

    @Test
    fun `an artist plays every song, album after album, and an album its own`() = runTest {
        fun song(key: String, title: String) = """{"ratingKey":"$key","key":"/library/metadata/$key","type":"track","title":"$title","Media":[{"container":"mp3","Part":[{"key":"/p/$key","container":"mp3"}]}]}"""
        fun row(key: String, type: String) = """{"ratingKey":"$key","key":"/library/metadata/$key/children","type":"$type","title":"$type"}"""
        val bodies = mapOf(
            "/library/metadata/1" to row("1", "artist"),
            "/library/metadata/1/children" to row("2", "album"),
            "/library/metadata/1/allLeaves" to listOf(song("3", "Spit"), song("4", "Wool")).joinToString(),
            "/library/metadata/2" to row("2", "album"),
            "/library/metadata/2/children" to song("3", "Spit"),
        )
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse =
                    MockResponse.Builder().body("""{"MediaContainer":{"Metadata":[${bodies.getValue(request.url.encodedPath)}]}}""").build()
            }
            server.start()
            val den = VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false)
            val catalog = Catalog(LibraryClient(http), backgroundScope)
            fun row(key: String, type: String) = MediaItem(key, "/library/metadata/$key", type, type)
            catalog.load(den, row("1", "artist"))
            val artist = catalog.details(den, row("1", "artist")).value
            val first = (artist.target as? PlayState.Ready)?.item ?: throw AssertionError("nothing to play: ${artist.target}")
            assertEquals(listOf("Spit", "Wool"), artist.queueWith(first).map { it.title })
            assertEquals("the page lists its albums", listOf("album"), artist.children?.map { it.type })
            assertEquals(2, artist.shuffles.size)
            catalog.load(den, row("2", "album"))
            assertEquals("one song has no order to change", emptyList<MediaItem>(), catalog.details(den, row("2", "album")).value.shuffles)
        }
    }

    private fun touch(item: MediaItem, onPage: Boolean = false, openPage: String? = null, kept: PartsKept = PartsKept()) =
        touchMenu(item, null, canQueue = false, download = null, onPage, openPage, kept)

    @Test
    fun `a card's menu on a phone starts with playing, leads to the show and season, and marks once`() {
        val begun = episode.copy(viewOffset = 60_000, duration = 660_000, parentRatingKey = "s1", grandparentRatingKey = "sh", parentTitle = "Season 1", grandparentTitle = "Silo")
        assertEquals(
            listOf("Resume · 10m left", "Start Over", "Watch Together", "Go to Show", "Go to Season", "Mark Watched", "Add to Playlist", "Download", "Get Info", "Remove from Continue Watching"),
            touch(begun).map { it.label },
        )
        assertEquals("Play", touch(movie).first().label)
        assertFalse(ItemAction.StartOver in touch(movie).map { it.action })
        val onSeason = touch(begun, openPage = "s1").map { it.action }
        assertFalse("it would go where one is already", ItemAction.GoToSeason in onSeason)
        assertTrue(ItemAction.GoToShow in onSeason)
    }

    @Test
    fun `the page of a watched season still has something in its menu, or no button`() {
        val season = MediaItem("s1", "/library/metadata/s1", "season", "Season 1", parentRatingKey = "sh", leafCount = 10, viewedLeafCount = 10)
        assertTrue("what it used to offer", itemMenu(season, null, canQueue = false, download = null, onPage = true).isEmpty())
        assertEquals(listOf("Download 10 episodes"), touch(season, onPage = true).map { it.label })
        assertEquals(listOf("Download 7 episodes", "Delete Download"), touch(season, onPage = true, kept = PartsKept(done = 3)).map { it.label })
        assertEquals(listOf("Resume Download", "Cancel Download"), touch(season, onPage = true, kept = PartsKept(open = 4, failed = 1)).map { it.label })
        assertEquals(listOf("Delete Download"), touch(season, onPage = true, kept = PartsKept(done = 10)).map { it.label })
        assertEquals("a television lists what it did", emptyList<ItemAction>(), itemMenu(season, null, canQueue = false, download = null, onPage = true).map { it.action })
    }

    // The library a person has open, against a server

    @Test
    fun `a paged listing loads on, keeps what it has when a page fails, and retries`() = runTest {
        val pages = mutableListOf<Page>()
        var down = false
        val paged = PagedItems(backgroundScope) { page ->
            pages += page
            val items = (page.start until minOf(page.start + page.size, 70)).map { movie.copy(ratingKey = "$it") }
            if (down) PlexResult.err(PlexError.Http("List", "u", 500, "down")) else PlexResult.ok(ItemsPage(items, page.start, 70))
        }
        runCurrent()
        assertEquals(60, paged.state.value.items.size)
        assertFalse(paged.state.value.done)
        down = true
        paged.more()
        runCurrent()
        assertEquals(60, paged.state.value.items.size)
        assertEquals("down", paged.state.value.error?.message)
        paged.more()
        runCurrent()
        assertEquals("a failed page waits for Retry", 2, pages.size)
        down = false
        paged.retry()
        runCurrent()
        assertEquals(70, paged.state.value.items.size)
        assertTrue(paged.state.value.done)
        assertEquals(70, paged.state.value.total)
        paged.more()
        runCurrent()
        assertEquals(3, pages.size)
    }

    @Test
    fun `a library opened before shows from this device until its server answers, and is read again after`() = runTest {
        val pages = mutableListOf<Page>()
        var down = true
        fun rows(page: Page, title: String) = ItemsPage((page.start until minOf(page.start + page.size, 70)).map { movie.copy(ratingKey = "$it", title = title) }, page.start, 70)
        val paged = PagedItems(backgroundScope, kept = { page -> if (page.start == 0) PlexResult.ok(rows(page, "before")) else PlexResult.err(PlexError.ItemNotFound("k", "not kept")) }) { page ->
            pages += page
            if (down) PlexResult.err(PlexError.Network("List", "u", "refused", "down")) else PlexResult.ok(rows(page, "now"))
        }
        runCurrent()
        assertEquals(60, paged.state.value.items.size)
        assertTrue(paged.state.value.isKept)
        assertEquals("before", paged.state.value.items.first().title)
        down = false
        paged.refresh()
        runCurrent()
        assertEquals(setOf("now"), paged.state.value.items.map { it.title }.toSet())
        assertFalse(paged.state.value.isKept)
        assertNull(paged.state.value.error)
        paged.more()
        runCurrent()
        assertEquals(70, paged.state.value.items.size)
        // Everything that shows is read again, in the pages it was read in.
        down = true
        pages.clear()
        paged.refresh()
        runCurrent()
        assertEquals("nothing goes that was here", 70, paged.state.value.items.size)
        down = false
        paged.retry()
        runCurrent()
        assertTrue(paged.state.value.done)
        assertEquals(70, paged.state.value.items.size)
    }

    @Test
    fun `a new sort keeps the titles on screen until its own are here, and an old one is there at once`() = runTest {
        MockWebServer().use { server ->
            val sorted = CompletableFuture<Unit>()
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    if (request.url.encodedPath.endsWith("/firstCharacter")) return MockResponse.Builder().body("""{"MediaContainer":{"Directory":[{"title":"A","size":1},{"title":"Z","size":1}]}}""").build()
                    val turned = request.url.queryParameter("sort").orEmpty().endsWith("desc")
                    if (turned) sorted.get(5, TimeUnit.SECONDS)
                    val name = if (turned) "Zulu" else "Alien"
                    return MockResponse.Builder().body("""{"MediaContainer":{"totalSize":1,"Metadata":[{"ratingKey":"$name","key":"/library/metadata/$name","type":"movie","title":"$name"}]}}""").build()
                }
            }
            server.start()
            val den = VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false)
            withContext(Dispatchers.Default.limitedParallelism(1)) {
                val loads = CoroutineScope(coroutineContext + Job())
                val browser = LibraryBrowser(den, Section("1", "movie", "Movies"), LibraryClient(http), loads)
                fun shown() = browser.items.value.state.value.run { items.map { it.title } to total }
                suspend fun wait(title: String) = withTimeout(5_000) { while (shown().first != listOf(title)) delay(5) }
                wait("Alien")
                val first = browser.query.value
                browser.browse(first.copy(sort = first.sort.copy(descending = true)))
                browser.loadLetters(backwards = true)
                delay(200)
                assertEquals("the old titles and their count stay", listOf("Alien") to 1, shown())
                assertEquals("no letters of other titles", 0, browser.letters.value.starts.size)
                sorted.complete(Unit)
                wait("Zulu")
                withTimeout(5_000) { while (browser.letters.value.starts.size != 2) delay(5) }
                browser.browse(first)
                assertEquals("at once", listOf("Alien") to 1, shown())
                browser.open(LibraryCategory("/library/sections/1/all?genre=7", "Action"))
                assertEquals("a category never opens on what is not in it", emptyList<String>(), shown().first)
                loads.cancel()
            }
        }
    }

    @Test
    fun `a season opened before shows its episodes and what to play in one go, from this device`() = runBlocking {
        val folder = Files.createTempDirectory("answers").toFile()
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    val row = if (request.url.encodedPath.endsWith("/children")) """{"ratingKey":"3","key":"/library/metadata/3","type":"episode","title":"Freedom Day","Media":[{"container":"mkv","Part":[{"key":"/p/3","container":"mkv"}]}]}""" else """{"ratingKey":"2","key":"/library/metadata/2/children","type":"season","title":"Season 1","summary":"One."}"""
                    return MockResponse.Builder().body("""{"MediaContainer":{"Metadata":[$row]}}""").build()
                }
            }
            server.start()
            val den = VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "secret-1", local = true, relay = false)
            val season = MediaItem("2", "/library/metadata/2", "season", "Season 1")
            val loads = CoroutineScope(Dispatchers.Default)
            val client = LibraryClient(http, Servers().apply { open("anna", listOf(den)) }, KeptAnswers(folder, loads))
            Catalog(client, loads).load(den, season)
            withTimeout(5_000) { while (folder.walk().count { it.isFile && it.extension != "tmp" } < 2) delay(5) }

            // The next start, whose server takes its time.
            val catalog = Catalog(client, loads)
            val seen = mutableListOf<ItemDetails>()
            val watching = launch(Dispatchers.Unconfined) { catalog.details(den, season).collect { seen += it } }
            catalog.load(den, season)
            watching.cancel()
            loads.cancel()
            assertEquals("nothing comes piece by piece", listOf(null, listOf("Freedom Day")), seen.take(2).map { page -> page.children?.map { it.title } })
            assertEquals("One.", seen[1].item.summary)
            assertEquals("Freedom Day", (seen[1].target as? PlayState.Ready)?.item?.title)
        }
        folder.deleteRecursively()
        Unit
    }

    @Test
    fun `a title page keeps what it shows and what it plays when its server goes`() = runTest {
        MockWebServer().use { server ->
            var down = false
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    if (down) return MockResponse.Builder().code(503).build()
                    val row = if (request.url.encodedPath.endsWith("/children")) """{"ratingKey":"3","key":"/library/metadata/3","type":"track","title":"Spit","Media":[{"container":"mp3","Part":[{"key":"/p/3","container":"mp3"}]}]}""" else """{"ratingKey":"2","key":"/library/metadata/2/children","type":"album","title":"Album"}"""
                    return MockResponse.Builder().body("""{"MediaContainer":{"Metadata":[$row]}}""").build()
                }
            }
            server.start()
            val den = VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false)
            val catalog = Catalog(LibraryClient(http), backgroundScope)
            val album = MediaItem("2", "/library/metadata/2", "album", "Album")
            catalog.load(den, album)
            down = true
            catalog.load(den, album)
            val page = catalog.details(den, album).value
            assertEquals(listOf("Spit"), page.children?.map { it.title })
            assertTrue("still plays", page.target is PlayState.Ready)
            assertEquals("Cannot reach Den. It answers, but only with an error. It may still be starting. Try again in a moment.", page.error?.message)
            val film = MediaItem("9", "/library/metadata/9", "movie", "Heat")
            catalog.load(den, film)
            assertNull("a film that was not read is not complete, so its page says why", catalog.details(den, film).value.children)
        }
    }

    @Test
    fun `odd titles in a paged listing shift no place, and even a whole page of them ends nothing early`() = runTest {
        val pages = mutableListOf<Page>()
        // The second page, and every tenth title of the others, cannot be read.
        fun isOdd(place: Int) = place in 60 until 120 || place % 10 == 3
        val paged = PagedItems(backgroundScope) { page ->
            pages += page
            val rows = (page.start until minOf(page.start + page.size, 150)).map { place -> movie.copy(ratingKey = "$place").takeUnless { isOdd(place) } }
            PlexResult.ok(ItemsPage.of(rows, page, 150))
        }
        runCurrent()
        // Nothing on a page without titles can be scrolled to, so it leads on to the next by itself.
        paged.more()
        runCurrent()
        assertEquals(listOf(0, 60, 120), pages.map { it.start })
        val state = paged.state.value
        assertEquals((0 until 150).filterNot(::isOdd).map(Int::toString), state.items.map { it.ratingKey })
        state.items.forEachIndexed { index, item ->
            assertEquals(item.ratingKey, "${state.placeOf(index)}")
            assertEquals(index, state.indexAt(state.placeOf(index)))
        }
        assertEquals("the first after a gap", "124", state.items[state.indexAt(123)].ratingKey)
    }

    @Test
    fun `a listing taken far down loads only what is there, and has a slot for every title`() = runTest {
        val pages = mutableListOf<Int>()
        var down = false
        val paged = PagedItems(backgroundScope) { page ->
            pages += page.start
            if (down) PlexResult.err(PlexError.Http("List", "u", 500, "down"))
            else PlexResult.ok(ItemsPage((page.start until minOf(page.start + page.size, 3_000)).map { movie.copy(ratingKey = "$it") }, page.start, 3_000))
        }
        runCurrent()
        fun slots() = Slots(paged.state.value, paged.ahead.value)
        assertEquals(3_000, slots().size)
        assertNull(slots()[2_000])
        down = true
        val looking = backgroundScope.launch { paged.show(2_000..2_012) }
        advanceTimeBy(500)
        assertNull(slots()[2_005])
        assertNull("the page itself has nothing to say about it", paged.state.value.error)
        down = false
        advanceTimeBy(3_000)
        assertTrue(looking.isCompleted)
        assertEquals("2005", slots()[2_005]?.ratingKey)
        assertEquals("nothing in between", setOf(0, 1_980), pages.toSet())
        assertEquals("what a photo there goes on to", (1_980 until 2_040).map(Int::toString), slots().around(2_005).map { it.ratingKey })
        assertEquals(60, paged.state.value.items.size)
        // Scrolling back up loads on from the start.
        backgroundScope.launch { paged.show(50..62) }
        runCurrent()
        assertEquals("65", slots()[65]?.ratingKey)
        assertEquals((0 until 3_000).toList(), (0 until 3_000).map { slots().placeOf(it) })
        assertEquals("no title twice", slots().size, (0 until slots().size).map { slots().key(it) }.toSet().size)
        paged.change { it.copy(viewCount = 1) }
        assertTrue(slots()[2_005]?.isWatched == true)
    }

    @Test
    fun `a gap before titles that are here is asked for again after a pause, without an end to the listing`() = runTest {
        val pages = mutableListOf<Int>()
        var down = false
        val paged = PagedItems(backgroundScope) { page ->
            pages += page.start
            if (down) PlexResult.err(PlexError.Http("List", "u", 500, "down"))
            else PlexResult.ok(ItemsPage((page.start until page.start + page.size).map { movie.copy(ratingKey = "$it") }, page.start, 3_000))
        }
        runCurrent()
        backgroundScope.launch { paged.show(600..612) }
        advanceTimeBy(1_000)
        down = true
        pages.clear()
        paged.more()
        runCurrent()
        assertEquals("down", paged.state.value.error?.message)
        assertEquals("the titles behind it stay", 3_000, Slots(paged.state.value, paged.ahead.value).size)
        down = false
        backgroundScope.launch { paged.show(50..62) }
        advanceTimeBy(500)
        assertEquals("not at once", listOf(60), pages)
        advanceTimeBy(3_000)
        assertNull(paged.state.value.error)
        assertEquals(120, paged.state.value.items.size)
    }

    @Test
    fun `a list on its way past a place asks for nothing there`() = runTest {
        val pages = mutableListOf<Int>()
        val paged = PagedItems(backgroundScope) { page ->
            pages += page.start
            PlexResult.ok(ItemsPage((page.start until page.start + page.size).map { movie.copy(ratingKey = "$it") }, page.start, 3_000))
        }
        runCurrent()
        for (place in listOf(600, 1_200, 1_800)) backgroundScope.launch { paged.show(place..place + 12) }.also { advanceTimeBy(50) }.cancel()
        backgroundScope.launch { paged.show(2_400..2_412) }
        advanceTimeBy(1_000)
        assertEquals(listOf(0, 2_340, 2_400), pages)
    }

    @Test
    fun `the handle names the year or the month a listing goes by, when that is known`() {
        val film = movie.copy(year = 2024, addedAt = 1_710_000_000, originallyAvailableAt = "2023-12-01")
        assertEquals("2024", sortMark(film, LibrarySort("year")))
        assertEquals("2023", sortMark(film, LibrarySort("originallyAvailableAt", descending = true)))
        assertEquals("Mar 2024", sortMark(film, LibrarySort("addedAt")))
        assertNull(sortMark(film.copy(addedAt = null), LibrarySort("addedAt")))
        assertNull(sortMark(film, LibrarySort("random")))
    }

    @Test
    fun `a category has a page of its own, and leaves its library as it was`() = runTest {
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse = MockResponse.Builder().body("""{"MediaContainer":{"Metadata":[]}}""").build()
            }
            server.start()
            val den = VerifiedServer("Den", "den", server.url("/").toString().trimEnd('/'), "t", local = true, relay = false)
            val source = LibrarySource.OnServer(den, Section("1", "movie", "Movies"), MediaKind.Movies)
            val comedy = LibraryCategory("/library/sections/1/all?genre=6", "Comedy")
            val catalog = Catalog(LibraryClient(http), backgroundScope)
            val page = catalog.category(source, comedy)
            assertEquals(LibraryQuery("1", mapOf("genre" to "6")), page.query.value)
            assertEquals(LibraryTab.Library, page.tab.value)
            page.browse(page.query.value.copy(sort = LibrarySort("year")))
            val library = catalog.library(den, source.section)
            assertEquals(LibraryQuery("1"), library.query.value)
            assertEquals(LibraryTab.Recommended, library.tab.value)
            assertSame("as it was left", page, catalog.category(source, comedy))
        }
    }
}
