package gg.multiplex.core

import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.LibrarySort
import gg.multiplex.core.media.Marker
import gg.multiplex.core.media.MarkerKind
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Page
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.playback.ProgressAction
import gg.multiplex.core.playback.ProgressSample
import gg.multiplex.core.playback.ProgressTracker
import gg.multiplex.core.playback.Skip
import kotlinx.coroutines.test.runTest
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class DailyDriverTest {
    private val identity = ClientIdentity("client-1")
    private val http = PlexHttp(OkHttpClient(), identity)
    private val library = LibraryClient(http)

    private fun MockWebServer.verified(owned: Boolean = true) =
        VerifiedServer("Den", "machine-1", url("/").toString().trimEnd('/'), "secret", local = true, relay = false, owned = owned)

    private fun json(body: String) = MockResponse.Builder().body(body).build()

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun RecordedRequest.path(): String = url.encodedPath

    @Test
    fun `timeline reports state, time and duration with the server token`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().code(200).build())
            ok(library.timeline(server.verified(), "42", TimelineState.Paused, 61_000, 3_600_000))
            val request = server.takeRequest()
            assertEquals("GET", request.method)
            assertEquals("/:/timeline", request.path())
            assertEquals("42", request.url.queryParameter("ratingKey"))
            assertEquals("/library/metadata/42", request.url.queryParameter("key"))
            assertEquals("paused", request.url.queryParameter("state"))
            assertEquals("61000", request.url.queryParameter("time"))
            assertEquals("3600000", request.url.queryParameter("duration"))
            assertEquals("secret", request.headers["X-Plex-Token"])
            assertEquals("client-1", request.headers["X-Plex-Client-Identifier"])
        }
    }

    @Test
    fun `scrobble and unscrobble target the library identifier and rating key`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().code(200).build())
            server.enqueue(MockResponse.Builder().code(200).build())
            ok(library.scrobble(server.verified(), "7"))
            ok(library.unscrobble(server.verified(), "7"))
            val scrobble = server.takeRequest()
            val unscrobble = server.takeRequest()
            assertEquals("/:/scrobble", scrobble.path())
            assertEquals("/:/unscrobble", unscrobble.path())
            listOf(scrobble, unscrobble).forEach {
                assertEquals("com.plexapp.plugins.library", it.url.queryParameter("identifier"))
                assertEquals("7", it.url.queryParameter("key"))
            }
        }
    }

    @Test
    fun `failed progress writes are typed http errors with recovery advice`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().code(401).build())
            val error = (library.scrobble(server.verified(), "7") as PlexResult.Err).error
            assertTrue(error is PlexError.Http)
            assertEquals(401, (error as PlexError.Http).status)
            assertTrue(error.message.contains("sign in again"))
            assertFalse(error.url.contains("secret"))
        }
    }

    @Test
    fun `continue watching flattens hubs and search keeps only non-empty hubs`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(
                json(
                    """{"MediaContainer":{"Hub":[{"hubIdentifier":"continueWatching","title":"Continue Watching","Metadata":[
                    {"ratingKey":"1","key":"/library/metadata/1","type":"episode","title":"Pilot","grandparentTitle":"Show","viewOffset":5000,"duration":10000}]}]}}""",
                ),
            )
            server.enqueue(
                json(
                    """{"MediaContainer":{"Hub":[
                    {"hubIdentifier":"movie","title":"Movies","type":"movie","Metadata":[{"ratingKey":"2","key":"/library/metadata/2","type":"movie","title":"Heat"}]},
                    {"hubIdentifier":"photo","title":"Photos","type":"photo"}]}}""",
                ),
            )
            val resume = ok(library.continueWatching(server.verified()))
            assertEquals(listOf("1"), resume.map { it.ratingKey })
            assertEquals(0.5f, resume.single().progress)
            val hubs = ok(library.search(server.verified(), "heat & dust"))
            assertEquals(listOf("Movies"), hubs.map { it.title })
            assertEquals("/hubs/continueWatching", server.takeRequest().path())
            val search = server.takeRequest()
            assertEquals("/hubs/search", search.path())
            assertEquals("heat & dust", search.url.queryParameter("query"))
        }
    }

    @Test
    fun `paged section listings send container window and sort and report the total`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(json("""{"MediaContainer":{"totalSize":120,"offset":50,"Metadata":[{"ratingKey":"9","key":"/library/metadata/9","type":"movie","title":"Alien"}]}}"""))
            val page = ok(library.items(server.verified(), "3", Page(50, 50), LibrarySort("addedAt", descending = true)))
            assertEquals(120, page.totalSize)
            assertTrue(page.hasMore)
            val request = server.takeRequest()
            assertEquals("/library/sections/3/all", request.path())
            assertEquals("50", request.url.queryParameter("X-Plex-Container-Start"))
            assertEquals("50", request.url.queryParameter("X-Plex-Container-Size"))
            assertEquals("addedAt:desc", request.url.queryParameter("sort"))
        }
    }

    @Test
    fun `metadata parses part streams and intro and credits markers`() = runTest {
        MockWebServer().use { server ->
            server.start()
            server.enqueue(
                json(
                    """{"MediaContainer":{"Metadata":[{"ratingKey":"5","key":"/library/metadata/5","type":"episode","title":"Ep","duration":1200000,
                    "Media":[{"Part":[{"id":11,"key":"/library/parts/11/file.mkv","container":"mkv","Stream":[
                      {"id":1,"streamType":1,"codec":"hevc","displayTitle":"4K HEVC"},
                      {"id":2,"streamType":2,"codec":"eac3","language":"English","displayTitle":"English (EAC3 5.1)","selected":true},
                      {"id":3,"streamType":2,"codec":"aac","languageCode":"jpn"},
                      {"id":4,"streamType":3,"codec":"srt","displayTitle":"English (SRT)","forced":true}]}]}],
                    "Marker":[{"type":"intro","startTimeOffset":30000,"endTimeOffset":90000},
                              {"type":"credits","startTimeOffset":1140000,"endTimeOffset":1200000},
                              {"type":"commercial","startTimeOffset":500000,"endTimeOffset":510000}]}]}}""",
                ),
            )
            val item = ok(library.metadata(server.verified(), "5"))
            assertEquals("1", server.takeRequest().url.queryParameter("includeMarkers"))
            val part = item.firstPart ?: throw AssertionError("no part")
            assertEquals(listOf("English (EAC3 5.1)", "jpn"), part.streams(StreamKind.Audio).map { it.label })
            assertEquals(listOf(4L), part.streams(StreamKind.Subtitle).map { it.id })
            assertEquals(MarkerKind.Intro, item.activeMarker(45_000)?.kind)
            assertEquals(null, item.activeMarker(505_000))
            assertEquals(MarkerKind.Credits, item.activeMarker(1_150_000)?.kind)
        }
    }

    @Test
    fun `all servers returns every verified server with owned servers first`() = runTest {
        MockWebServer().use { shared ->
            MockWebServer().use { owned ->
                owned.start()
                owned.enqueue(json("""{"MediaContainer":{"machineIdentifier":"owned-1"}}"""))
                shared.start()
                val sharedBase = shared.url("/").toString().trimEnd('/')
                val ownedBase = owned.url("/").toString().trimEnd('/')
                fun resource(name: String, id: String, owned: Boolean, base: String, port: Int) =
                    """{"name":"$name","product":"Plex Media Server","provides":"server","clientIdentifier":"$id","owned":$owned,
                    "connections":[{"protocol":"http","address":"127.0.0.1","port":$port,"uri":"$base","local":true,"relay":false}]}"""
                val resources = listOf(
                    resource("Jon", "shared-1", false, sharedBase, shared.port),
                    resource("Offline", "gone-1", false, "http://127.0.0.1:1", 1),
                    resource("Haus", "owned-1", true, ownedBase, owned.port),
                ).joinToString(prefix = "[", postfix = "]")
                shared.dispatcher = object : Dispatcher() {
                    override fun dispatch(request: RecordedRequest): MockResponse = when (request.url.encodedPath) {
                        "/api/v2/resources" -> json(resources)
                        "/identity" -> json("""{"MediaContainer":{"machineIdentifier":"shared-1"}}""")
                        else -> MockResponse.Builder().code(404).build()
                    }
                }
                val ctx = PlexContext(Endpoints.Emulator(sharedBase), identity)
                val servers = ok(Discovery(ctx, PlexHttp(OkHttpClient(), identity)).allServers("token"))
                assertEquals(listOf("Haus", "Jon"), servers.map { it.name })
                assertEquals(listOf(true, false), servers.map { it.owned })
            }
        }
    }

    @Test
    fun `all servers fails with every attempt when nothing verifies`() = runTest {
        MockWebServer().use { plexTv ->
            plexTv.start()
            plexTv.enqueue(
                json(
                    """[{"name":"Offline","product":"Plex Media Server","provides":"server","clientIdentifier":"gone-1",
                    "connections":[{"protocol":"http","address":"127.0.0.1","port":1,"uri":"http://127.0.0.1:1","local":true,"relay":false}]}]""",
                ),
            )
            val base = plexTv.url("/").toString().trimEnd('/')
            val ctx = PlexContext(Endpoints.Emulator(base), identity)
            val error = (Discovery(ctx, PlexHttp(OkHttpClient(), identity)).allServers("token") as PlexResult.Err).error
            assertTrue(error is PlexError.ServerUnreachable)
            assertEquals(1, (error as PlexError.ServerUnreachable).attempts.size)
        }
    }

    private fun sample(state: TimelineState, positionMs: Long, nowMs: Long, key: String = "1") =
        ProgressSample(key, state, positionMs, 100_000, nowMs)

    @Test
    fun `progress reports on load, every interval, on pause and seek, then stops`() {
        var tracker: ProgressTracker = ProgressTracker.Idle
        fun feed(sample: ProgressSample?): List<ProgressAction> = tracker.step(sample).also { tracker = it.tracker }.actions

        assertEquals(listOf(ProgressAction.Timeline("1", TimelineState.Playing, 0, 100_000)), feed(sample(TimelineState.Playing, 0, 0)))
        assertTrue(feed(sample(TimelineState.Playing, 1_000, 1_000)).isEmpty())
        assertEquals(TimelineState.Playing, (feed(sample(TimelineState.Playing, 10_000, 10_000)).single() as ProgressAction.Timeline).state)
        assertEquals(TimelineState.Paused, (feed(sample(TimelineState.Paused, 11_000, 11_000)).single() as ProgressAction.Timeline).state)
        assertEquals(40_000L, (feed(sample(TimelineState.Paused, 40_000, 12_000)).single() as ProgressAction.Timeline).timeMs)
        assertEquals(listOf(ProgressAction.Timeline("1", TimelineState.Stopped, 40_000, 100_000)), feed(null))
        assertTrue(feed(null).isEmpty())
    }

    @Test
    fun `nothing is reported until the player knows a positive duration`() {
        var tracker: ProgressTracker = ProgressTracker.Idle
        fun feed(durationMs: Long?, nowMs: Long): List<ProgressAction> =
            tracker.step(ProgressSample("1", TimelineState.Playing, 5_000, durationMs, nowMs)).also { tracker = it.tracker }.actions

        assertTrue(feed(null, 0).isEmpty())
        assertTrue(feed(0, 1_000).isEmpty())
        assertTrue("unloading an unprepared item has nothing to stop", tracker.step(null).actions.isEmpty())
        assertEquals(listOf(ProgressAction.Timeline("1", TimelineState.Playing, 5_000, 100_000)), feed(100_000, 2_000))
        assertTrue("a later gap keeps the known duration", feed(null, 3_000).isEmpty())
        assertEquals(listOf(ProgressAction.Timeline("1", TimelineState.Stopped, 5_000, 100_000)), tracker.step(null).actions)
    }

    @Test
    fun `timeline only names states PMS accepts and never sends an empty duration`() = runTest {
        assertEquals(listOf("playing", "paused", "stopped"), TimelineState.entries.map { it.wire })
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().code(200).build())
            ok(library.timeline(server.verified(), "42", TimelineState.Playing, 0, 0))
            assertEquals(null, server.takeRequest().url.queryParameter("duration"))
        }
    }

    @Test
    fun `auto scrobble fires once at ninety percent and switching items stops the previous one`() {
        var tracker: ProgressTracker = ProgressTracker.Idle
        fun feed(sample: ProgressSample?): List<ProgressAction> = tracker.step(sample).also { tracker = it.tracker }.actions

        feed(sample(TimelineState.Playing, 89_000, 0))
        assertEquals(listOf(ProgressAction.Scrobble("1")), feed(sample(TimelineState.Playing, 90_000, 1_000)))
        assertTrue(feed(sample(TimelineState.Playing, 91_000, 2_000)).none { it is ProgressAction.Scrobble })
        val switched = feed(sample(TimelineState.Playing, 0, 3_000, key = "2"))
        assertEquals(
            listOf(ProgressAction.Timeline("1", TimelineState.Stopped, 91_000, 100_000), ProgressAction.Timeline("2", TimelineState.Playing, 0, 100_000)),
            switched,
        )
    }

    private val episode = MediaItem(
        ratingKey = "5",
        key = "/library/metadata/5",
        type = "episode",
        title = "Ep",
        duration = 1_200_000,
        markers = listOf(Marker("intro", 30_000, 90_000), Marker("credits", 1_140_000, 1_200_000)),
    )
    private val next = MediaItem(ratingKey = "6", key = "/library/metadata/6", type = "episode", title = "Next")

    @Test
    fun `player prompts skip intros, offer up next in credits, and fall back to skip credits`() {
        assertTrue(PlayerPrompt.at(episode, 45_000, 1_200_000, next) is PlayerPrompt.SkipIntro)
        assertEquals(PlayerPrompt.None, PlayerPrompt.at(episode, 600_000, 1_200_000, next))
        assertEquals(PlayerPrompt.UpNext(next), PlayerPrompt.at(episode, 1_150_000, 1_200_000, next))
        assertTrue(PlayerPrompt.at(episode, 1_150_000, 1_200_000, null) is PlayerPrompt.SkipCredits)
        val noMarkers = episode.copy(markers = emptyList())
        assertEquals(PlayerPrompt.UpNext(next), PlayerPrompt.at(noMarkers, 1_175_000, 1_200_000, next))
        assertEquals(PlayerPrompt.None, PlayerPrompt.at(noMarkers, 1_100_000, 1_200_000, next))
    }

    @Test
    fun `skips move ten seconds, clamp to the start and end, and double taps pick a side`() {
        assertEquals(590_000L, Skip.Back.from(600_000, 1_200_000))
        assertEquals(610_000L, Skip.Forward.from(600_000, 1_200_000))
        assertEquals(0L, Skip.Back.from(4_000, 1_200_000))
        assertEquals(0L, Skip.Back.from(0, 1_200_000))
        assertEquals(1_200_000L, Skip.Forward.from(1_195_000, 1_200_000))
        assertEquals(1_200_000L, Skip.Forward.from(1_200_000, 1_200_000))
        // A playhead sampled past the end (or a zero duration) still lands inside [0, duration].
        assertEquals(1_200_000L, Skip.Back.from(1_300_000, 1_200_000))
        assertEquals(0L, Skip.Forward.from(0, 0))
        assertEquals(Skip.Back, Skip.forTap(100f, 1_080f))
        assertEquals(Skip.Forward, Skip.forTap(540f, 1_080f))
        assertEquals(Skip.Forward, Skip.forTap(1_000f, 1_080f))
    }

    @Test
    fun `watched state covers leaves and containers`() {
        assertTrue(next.copy(viewCount = 1).isWatched)
        assertFalse(next.isWatched)
        assertTrue(next.copy(type = "season", leafCount = 10, viewedLeafCount = 10).isWatched)
        assertFalse(next.copy(type = "season", leafCount = 10, viewedLeafCount = 9, viewCount = 3).isWatched)
    }

    @Test
    fun `hasWatchProgress is true for watched or partially watched leaves and containers`() {
        assertFalse(next.hasWatchProgress)
        assertFalse(next.copy(viewOffset = 0, viewCount = 0).hasWatchProgress)
        assertTrue(next.copy(viewOffset = 5_000, duration = 60_000).hasWatchProgress)
        assertFalse(next.copy(viewOffset = 5_000, duration = 60_000).isWatched)
        assertTrue(next.copy(viewCount = 1).hasWatchProgress)
        assertFalse(next.copy(type = "show", leafCount = 10, viewedLeafCount = 0).hasWatchProgress)
        assertTrue(next.copy(type = "show", leafCount = 10, viewedLeafCount = 3).hasWatchProgress)
        assertFalse(next.copy(type = "show", leafCount = 10, viewedLeafCount = 3).isWatched)
        assertTrue(next.copy(type = "show", leafCount = 10, viewedLeafCount = 10).hasWatchProgress)
    }
}
