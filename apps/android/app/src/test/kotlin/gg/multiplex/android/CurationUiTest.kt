package gg.multiplex.android

import gg.multiplex.android.ui.screens.CurationShelves
import gg.multiplex.android.ui.screens.MARK_UNWATCHED
import gg.multiplex.android.ui.screens.MARK_WATCHED
import gg.multiplex.android.ui.screens.REMOVE_FROM_CONTINUE_WATCHING
import gg.multiplex.android.ui.screens.WatchedActions
import gg.multiplex.android.ui.screens.WatchlistToggle
import gg.multiplex.android.ui.screens.canRemoveFromContinueWatching
import gg.multiplex.android.ui.screens.deletePlaylistLabel
import gg.multiplex.android.ui.screens.playlistTargets
import gg.multiplex.android.ui.screens.sectionPlaylists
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

    @Test
    fun `partially watched items offer both Mark Watched and Mark Unwatched`() {
        assertEquals("Mark Watched", MARK_WATCHED)
        assertEquals("Mark Unwatched", MARK_UNWATCHED)
        // Unwatched leaf: only Mark Watched
        assertEquals(WatchedActions(markWatched = true, markUnwatched = false), WatchedActions.of(movie))
        // Partially watched leaf (viewOffset > 0): BOTH Mark Watched and Mark Unwatched
        assertEquals(WatchedActions(markWatched = true, markUnwatched = true), WatchedActions.of(episode))
        // Fully watched leaf: only Mark Unwatched
        assertEquals(WatchedActions(markWatched = false, markUnwatched = true), WatchedActions.of(movie.copy(viewCount = 1)))
        // Partially watched container (viewedLeafCount > 0 && < leafCount): BOTH
        val partialShow = show.copy(leafCount = 10, viewedLeafCount = 3)
        assertEquals(WatchedActions(markWatched = true, markUnwatched = true), WatchedActions.of(partialShow))
        // Fully watched container: only Mark Unwatched
        val watchedShow = show.copy(leafCount = 10, viewedLeafCount = 10)
        assertEquals(WatchedActions(markWatched = false, markUnwatched = true), WatchedActions.of(watchedShow))
        // Non-watchable items (photos, channels, playlists, collections): neither
        assertEquals(WatchedActions(markWatched = false, markUnwatched = false), WatchedActions.of(movie.copy(type = "photo")))
        assertEquals(WatchedActions(markWatched = false, markUnwatched = false), WatchedActions.of(movie.copy(type = "channel")))
        assertEquals(WatchedActions(markWatched = false, markUnwatched = false), WatchedActions.of(movie.copy(type = Playlist.TYPE)))
        assertEquals(WatchedActions(markWatched = false, markUnwatched = false), WatchedActions.of(movie.copy(type = MediaCollection.TYPE)))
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

    @Test
    fun `a show's actions follow its loaded seasons`() {
        val season = show.copy(ratingKey = "s1", type = "season", leafCount = 2, viewedLeafCount = 0)
        val done = season.copy(ratingKey = "s2", viewedLeafCount = 2)
        assertEquals(WatchedActions(markWatched = true, markUnwatched = false), WatchedActions.ofAll(listOf(season)))
        assertEquals(WatchedActions(markWatched = true, markUnwatched = true), WatchedActions.ofAll(listOf(season, done)))
        assertEquals(WatchedActions(markWatched = false, markUnwatched = true), WatchedActions.ofAll(listOf(done)))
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
        )
    }

    private fun Home.item(ratingKey: String): MediaItem = libraries.flatMap { it.items }.single { it.ratingKey == ratingKey }

    @Test
    fun `marking an episode clears Continue Watching and recounts its show`() {
        val home = homeWith(resuming, shelfMovie)
        val watched = home.withWatched(resuming, watched = true)
        assertEquals(listOf(shelfMovie), watched.continueWatching)
        assertEquals(2, watched.item("show").viewedLeafCount)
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

    // Section hubs and collections

    private val recent = Hub("movie.recentlyadded.1", "Recently Added in Movies", "movie", 1, listOf(other))
    private val inProgress = Hub("movie.inprogress.1", "Continue Watching", "movie", 1, listOf(movie))
    private val collection = MediaCollection("901", "/library/collections/901/children", "Sci-Fi Classics", childCount = 2)

    @Test
    fun `section extras keep content hubs and collections and drop in-progress and empty hubs`() {
        val extras = SectionExtras.of(PlexResult.ok(listOf(inProgress, recent, recent.copy(hubIdentifier = "x", items = emptyList()))), PlexResult.ok(listOf(collection)))
        assertEquals(listOf(recent), extras.hubs)
        assertEquals(listOf(collection), extras.collections)
        assertTrue(extras.failures.isEmpty())
    }

    @Test
    fun `one failing section source keeps the other shelves and reports why`() {
        val down = PlexError.Http("Load hubs", "u", 500, "down")
        val extras = SectionExtras.of(PlexResult.err(down), PlexResult.ok(listOf(collection)))
        assertEquals(emptyList<Hub>(), extras.hubs)
        assertEquals(listOf(collection), extras.collections)
        assertEquals(listOf<PlexError>(down), extras.failures)
    }

    @Test
    fun `curation shelves render hubs, then Collections, then Playlists, only when non-empty`() {
        val empty = CurationShelves(MediaKind.Movies, SectionExtras.Empty, emptyList())
        assertTrue(empty.isEmpty)
        assertEquals(emptyList<String>(), empty.titles)
        val full = CurationShelves(MediaKind.Movies, SectionExtras(listOf(recent), listOf(collection), emptyList()), listOf(playlist("801", PlaylistType.Video)))
        assertFalse(full.isEmpty)
        assertEquals(listOf("Recently Added in Movies", "Collections", "Playlists"), full.titles)
        assertEquals(listOf("Collections"), CurationShelves(MediaKind.Movies, SectionExtras(emptyList(), listOf(collection), emptyList()), emptyList()).titles)
    }

    @Test
    fun `collections and playlists open as containers the details sheet drills into`() {
        assertEquals(MediaCollection.TYPE, collection.asItem().type)
        assertFalse(collection.asItem().isPlayable)
        assertEquals(Playlist.TYPE, playlist("801", PlaylistType.Video).asItem().type)
        assertFalse(playlist("801", PlaylistType.Video).asItem().isPlayable)
    }

    // Playlists

    @Test
    fun `libraries show the playlists of their media type`() {
        val loaded = Remote.Loaded(listOf(playlist("1", PlaylistType.Video), playlist("2", PlaylistType.Audio), playlist("3", PlaylistType.Photo)))
        assertEquals(listOf("1"), sectionPlaylists(MediaKind.Movies, loaded).map { it.ratingKey })
        assertEquals(listOf("1"), sectionPlaylists(MediaKind.Tv, loaded).map { it.ratingKey })
        assertEquals(listOf("2"), sectionPlaylists(MediaKind.Music, loaded).map { it.ratingKey })
        assertEquals(listOf("3"), sectionPlaylists(MediaKind.Photos, loaded).map { it.ratingKey })
        assertEquals(emptyList<Playlist>(), sectionPlaylists(MediaKind.LiveTv, loaded))
        assertEquals(emptyList<Playlist>(), sectionPlaylists(MediaKind.Movies, Remote.Loading))
    }

    @Test
    fun `Add to playlist lists regular playlists of the item's type, and never shows for containers`() {
        val loaded = Remote.Loaded(listOf(playlist("1", PlaylistType.Video), playlist("2", PlaylistType.Video, smart = true), playlist("3", PlaylistType.Audio)))
        assertEquals(listOf("1"), playlistTargets(movie, loaded)?.map { it.ratingKey })
        assertEquals(listOf("3"), playlistTargets(track, loaded)?.map { it.ratingKey })
        assertNull(playlistTargets(show, loaded))
        // Before playlists load, New playlist still works.
        assertEquals(emptyList<Playlist>(), playlistTargets(movie, Remote.Failed(PlexError.NoServerFound("x"))))
        assertEquals("Delete playlist", deletePlaylistLabel(false))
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
        assertEquals("Remove from Watchlist", WatchlistToggle.of(other, loaded)?.label)
        assertEquals("Add to Watchlist", WatchlistToggle.of(movie, loaded)?.label)
        assertEquals("Add to Watchlist", WatchlistToggle.of(show, loaded)?.label)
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
    fun `section extras load from the server, and a failing collections call leaves the hubs`() = runTest {
        MockWebServer().use { server ->
            server.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse = when (request.url.encodedPath) {
                    "/hubs/sections/1" -> MockResponse.Builder().body(
                        """{"MediaContainer":{"Hub":[{"hubIdentifier":"movie.inprogress.1","title":"Continue Watching","Metadata":[{"ratingKey":"101","key":"/library/metadata/101","type":"movie","title":"First Light"}]},
                        {"hubIdentifier":"movie.recentlyadded.1","title":"Recently Added in Movies","Metadata":[{"ratingKey":"102","key":"/library/metadata/102","type":"movie","title":"Afterglow"}]}]}}""",
                    ).build()
                    else -> MockResponse.Builder().code(500).build()
                }
            }
            server.start()
            val pms = VerifiedServer("Den", "m", server.url("/").toString().trimEnd('/'), "server-token", local = true, relay = false)
            val library = LibraryClient(http)
            val extras = SectionExtras.of(library.sectionHubs(pms, "1"), library.collections(pms, "1"))
            assertEquals(listOf("Recently Added in Movies"), extras.hubs.map { it.title })
            assertEquals(emptyList<MediaCollection>(), extras.collections)
            assertEquals(500, expect<PlexError.Http>(extras.failures.single()).status)
            assertEquals(listOf("Recently Added in Movies"), CurationShelves(MediaKind.Movies, extras, emptyList()).titles)
        }
    }
}
