package gg.multiplex.core

import gg.multiplex.core.discovery.Discovery
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.Marker
import gg.multiplex.core.media.MarkerKind
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.StreamKind
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.PlayerPrompt
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.ProgressReport
import gg.multiplex.core.playback.ProgressSample
import gg.multiplex.core.playback.ProgressTracker
import gg.multiplex.core.playback.ViewingReporter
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
            assertTrue(error.message.contains("reopen Multiplex"))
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
        fun feed(sample: ProgressSample?): List<ProgressReport> = tracker.step(sample).also { tracker = it.tracker }.reports

        assertEquals(listOf(ProgressReport("1", TimelineState.Playing, 0, 100_000)), feed(sample(TimelineState.Playing, 0, 0)))
        assertTrue(feed(sample(TimelineState.Playing, 1_000, 1_000)).isEmpty())
        assertEquals(TimelineState.Playing, feed(sample(TimelineState.Playing, 10_000, 10_000)).single().state)
        assertEquals(TimelineState.Paused, feed(sample(TimelineState.Paused, 11_000, 11_000)).single().state)
        assertEquals(40_000L, feed(sample(TimelineState.Paused, 40_000, 12_000)).single().timeMs)
        assertEquals(listOf(ProgressReport("1", TimelineState.Stopped, 40_000, 100_000)), feed(null))
        assertTrue(feed(null).isEmpty())
    }

    @Test
    fun `nothing is reported until the player knows a positive duration`() {
        var tracker: ProgressTracker = ProgressTracker.Idle
        fun feed(durationMs: Long?, nowMs: Long): List<ProgressReport> =
            tracker.step(ProgressSample("1", TimelineState.Playing, 5_000, durationMs, nowMs)).also { tracker = it.tracker }.reports

        assertTrue(feed(null, 0).isEmpty())
        assertTrue(feed(0, 1_000).isEmpty())
        assertTrue("unloading an unprepared item has nothing to stop", tracker.step(null).reports.isEmpty())
        assertEquals(listOf(ProgressReport("1", TimelineState.Playing, 5_000, 100_000)), feed(100_000, 2_000))
        assertTrue("a later gap keeps the known duration", feed(null, 3_000).isEmpty())
        assertEquals(listOf(ProgressReport("1", TimelineState.Stopped, 5_000, 100_000)), tracker.step(null).reports)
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
    fun `reaching the end is reported at once, and a song that ran out stopped at its end`() {
        var tracker: ProgressTracker = ProgressTracker.Idle
        fun feed(sample: ProgressSample?): List<ProgressReport> = tracker.step(sample).also { tracker = it.tracker }.reports

        feed(sample(TimelineState.Playing, 89_000, 0))
        assertEquals(listOf(ProgressReport("1", TimelineState.Playing, 90_000, 100_000, watched = true, finishes = true, placeMs = 89_000)), feed(sample(TimelineState.Playing, 90_000, 1_000)))
        assertTrue(feed(sample(TimelineState.Playing, 91_000, 2_000)).isEmpty())
        // Skipped early, the last one stopped where it was.
        assertEquals(ProgressReport("1", TimelineState.Stopped, 91_000, 100_000, watched = true, placeMs = 89_000), feed(sample(TimelineState.Playing, 0, 3_000, key = "2")).first())

        // Audio keeps its place almost to the end, and the player moves on by itself.
        fun song(key: String, positionMs: Long, nowMs: Long) = sample(TimelineState.Playing, positionMs, nowMs, key).copy(track = MediaTrack.Audio)
        feed(song("3", 97_000, 10_000))
        assertTrue(feed(song("3", 98_500, 11_500)).isEmpty())
        assertEquals(ProgressReport("3", TimelineState.Stopped, 100_000, 100_000, watched = true, finishes = true, placeMs = 98_500), feed(song("4", 200, 13_200)).first())
    }

    private val filmKey = DownloadKey("uuid", "server", "1")

    /**
     * Counts views as a real server was measured to: one for a scrobble, and one for a report past the
     * threshold when the one before it was past the start and short of it.
     */
    private class CountingServer(private val threshold: Double) : Dispatcher() {
        var views = 0

        /** How many of the next requests get lost. */
        var losing = 0
        private var underway = false

        override fun dispatch(request: RecordedRequest): MockResponse = synchronized(this) {
            if (losing-- > 0) return MockResponse.Builder().code(503).build()
            fun number(name: String) = request.url.queryParameter(name)?.toDouble() ?: 0.0
            when (request.url.encodedPath) {
                "/:/scrobble" -> views++
                "/:/timeline" -> {
                    val reached = number("time") >= number("duration") * threshold
                    if (reached && underway) views++
                    underway = !reached && number("time") > 0
                }
            }
            MockResponse.Builder().code(200).build()
        }
    }

    @Test
    fun `a film and a song played to the end count one view each, however short or hurried`() = runTest {
        val whole = (0..100).map { it * 1_000L }
        val seconds = (0..6).map { it * 1_000L }
        val jumped = listOf(0L, 1_000L, 97_000L, 100_000L)
        for ((track, threshold) in listOf(MediaTrack.Video to 0.9, MediaTrack.Audio to 0.991)) {
            for (positions in listOf(whole, seconds, jumped)) {
                MockWebServer().use { server ->
                    val counting = CountingServer(threshold)
                    server.dispatcher = counting
                    server.start()
                    var tracker: ProgressTracker = ProgressTracker.Idle
                    val viewings = ViewingReporter(library)
                    val played = positions.mapIndexed { i, at -> ProgressSample("1", TimelineState.Playing, at, positions.last(), i * 1_000L, track) }
                    for (moment in played + null) {
                        val step = tracker.step(moment)
                        tracker = step.tracker
                        for (report in step.reports) ok(viewings.send(server.verified(), filmKey, report))
                    }
                    assertEquals("$track to ${positions.last()}", 1, counting.views)
                }
            }
        }
    }

    @Test
    fun `reports lost on the way cost no view, and none is owed once one is counted`() = runTest {
        MockWebServer().use { server ->
            val counting = CountingServer(0.9)
            server.dispatcher = counting
            server.start()
            val viewings = ViewingReporter(library)
            suspend fun send(timeMs: Long) = ProgressReport("1", TimelineState.Playing, timeMs, 100_000, watched = timeMs >= 90_000, placeMs = 85_000)
                .let { viewings.owes(filmKey, it) to viewings.send(server.verified(), filmKey, it) }
            counting.losing = 1
            assertTrue(send(50_000).second is PlexResult.Err)
            // The server never heard of the middle, so the end is told with a place before it.
            assertEquals(true, send(92_000).first)
            assertEquals(1, counting.views)
            assertEquals(false, send(95_000).first)
            assertEquals(1, counting.views)
        }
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
