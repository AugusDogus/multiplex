package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.TunedSession
import gg.multiplex.core.media.EpgGrid
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.TimelineState
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Lenient
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexJson
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.offline.DownloadKey
import gg.multiplex.core.offline.OfflineConversions
import gg.multiplex.core.offline.OfflineScope
import gg.multiplex.core.offline.OfflineSync
import gg.multiplex.core.offline.PendingProgress
import gg.multiplex.core.offline.ProgressQueue
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.ProgressReport
import gg.multiplex.core.playback.Viewport
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomUser
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class OfflineTranscodeGuideTest {
    private val identity = ClientIdentity("client-1")
    private val server = VerifiedServer("Den", "machine-1", "https://lan.plex.direct:32400", "secret", local = true, relay = false)
    private val canDirectPlay = DecoderSupport { _, _, _ -> true }
    private val cannotDirectPlay = DecoderSupport { _, _, _ -> false }

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun PlaybackIntent.hls(): PlaybackIntent.Hls =
        this as? PlaybackIntent.Hls ?: throw AssertionError("Expected an HLS playback plan")

    private fun movie(streams: List<Stream> = emptyList()) = MediaItem(
        ratingKey = "1",
        key = "/library/metadata/1",
        type = "movie",
        title = "Heat",
        duration = 6_000_000,
        media = listOf(MediaInfo(container = "mkv", parts = listOf(Part("/library/parts/1/file.mkv", "mkv", streams = streams)))),
    )

    private fun json(body: String) = MockResponse.Builder().body(body).build()

    private fun MockWebServer.verified() = VerifiedServer("Den", "machine-1", url("/").toString().trimEnd('/'), "secret", local = true, relay = false)

    // Transcode sessions and burned-in image subtitles

    @Test
    fun `every universal transcode gets a fresh session id that the plan exposes for stopping`() {
        val ids = ArrayDeque(listOf("s-1", "s-2"))
        val first = ok(PlaybackPlanner.plan(identity, server, movie(), cannotDirectPlay, 0, Viewport(1f, 1f), newSession = { ids.removeFirst() })).hls()
        val second = ok(PlaybackPlanner.plan(identity, server, movie(), canDirectPlay, 0, Viewport(1f, 1f), PlaybackQuality.P720, newSession = { ids.removeFirst() })).hls()
        assertEquals("s-1", first.transcodeSession)
        assertEquals("s-1", first.url.toHttpUrl().queryParameter("session"))
        assertNull("progress reports have no such name either", first.url.toHttpUrl().queryParameter("X-Plex-Session-Identifier"))
        assertEquals("s-2", second.transcodeSession)
        val live = MediaItem(ratingKey = "9", key = "/livetv/9", type = "channel", title = "News", media = listOf(MediaInfo(container = "m3u8", parts = listOf(Part("/livetv/9/live.m3u8", "m3u8")))))
        assertNull((ok(PlaybackPlanner.plan(identity, server, live, canDirectPlay, 0, Viewport(1f, 1f))).hls()).transcodeSession)
    }

    @Test
    fun `a track Plex has not numbered yet never costs the item, and a room everyone else left is abandoned`() {
        val part = Lenient.decode(Part.serializer(), """{"key":"/p","Stream":[{"streamType":3,"codec":"eia_608"},{"id":7,"streamType":2,"codec":"aac"}]}""")
        assertEquals(listOf(7L), part.streams.map { it.id })
        val me = RoomUser(2, "me")
        assertTrue(Room("r", "t", users = listOf(me), createdBy = 1).isAbandoned(2))
        assertFalse(Room("r", "t", users = listOf(RoomUser(1, "host"), me), createdBy = 1).isAbandoned(2))
        assertFalse(Room("r", "t", users = listOf(me), createdBy = 2).isAbandoned(2))
        assertFalse(Room("r", "t", users = listOf(me)).isAbandoned(2))
    }

    @Test
    fun `a file this device cannot play is converted on the server, then dropped from its queue`() = runTest {
        assertTrue(OfflineConversions.isNeeded(movie(), cannotDirectPlay))
        assertFalse(OfflineConversions.isNeeded(movie(), canDirectPlay))
        MockWebServer().use { pms ->
            pms.start()
            val conversions = OfflineConversions(PlexHttp(OkHttpClient(), identity))
            val server = pms.verified()
            pms.enqueue(json("""{"MediaContainer":{"DownloadQueue":[{"id":2,"status":"done"}]}}"""))
            pms.enqueue(json("""{"MediaContainer":{"AddedQueueItems":[{"key":"/library/metadata/1","id":20}]}}"""))
            val copy = ok(conversions.start(server, movie(), cannotDirectPlay))
            assertEquals("mkv", copy.item.firstPart?.container)
            assertEquals("aac", copy.item.media.first().audioCodec)
            pms.enqueue(json("""{"MediaContainer":{"DownloadQueueItem":[{"id":20,"status":"processing","TranscodeSession":{"progress":40.0}}]}}"""))
            pms.enqueue(json("""{"MediaContainer":{"DownloadQueueItem":[{"id":20,"status":"available"}]}}"""))
            val progress = mutableListOf<Float>()
            ok(conversions.await(server, copy, progress::add))
            assertEquals(listOf(0.4f), progress)
            assertEquals("/downloadQueue/2/item/20/media", ok(conversions.fileUrl(server, copy)).toHttpUrl().encodedPath)
            pms.enqueue(MockResponse.Builder().code(204).build())
            ok(conversions.discard(server, copy))
            val sent = List(5) { pms.takeRequest().let { "${it.method} ${it.url.encodedPath}" } }
            assertEquals(listOf("POST /downloadQueue", "POST /downloadQueue/2/add", "GET /downloadQueue/2/items/20", "GET /downloadQueue/2/items/20", "DELETE /downloadQueue/2/items/20"), sent)
        }
    }

    @Test
    fun `an offline copy keeps the video unless no decoder takes it`() = runTest {
        val noTenBit = object : DecoderSupport {
            override fun supportsVideo(media: MediaInfo) = media.bitDepth != 10
            override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = false
        }
        val tenBit = Stream(id = 1, streamType = 1, codec = "hevc", bitDepth = 10)
        val file = MediaInfo(container = "mkv", videoCodec = "hevc", parts = listOf(Part("/library/parts/1/file.mkv", "mkv", streams = listOf(tenBit))))
        val item = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "movie", title = "Heat", media = listOf(file))
        MockWebServer().use { pms ->
            pms.start()
            val conversions = OfflineConversions(PlexHttp(OkHttpClient(), identity))
            suspend fun start(decoders: DecoderSupport): Pair<MediaInfo, String> {
                pms.enqueue(json("""{"MediaContainer":{"DownloadQueue":[{"id":2}]}}"""))
                pms.enqueue(json("""{"MediaContainer":{"AddedQueueItems":[{"id":20}]}}"""))
                val copy = ok(conversions.start(pms.verified(), item, decoders)).item.media.single()
                pms.takeRequest()
                val query = pms.takeRequest().url
                val codecs = Regex("videoCodec=([^&]*)").find(query.queryParameter("X-Plex-Client-Profile-Extra").orEmpty())?.groupValues?.get(1)
                return copy to "${query.queryParameter("directStream")} $codecs"
            }

            val (encoded, encode) = start(noTenBit)
            assertEquals("0 h264", encode)
            assertEquals("h264" to 8, encoded.videoCodec to encoded.bitDepth)
            val (copied, copy) = start(cannotDirectPlay)
            assertEquals("1 h264,hevc,av1,vp9", copy)
            assertEquals("hevc" to 10, copied.videoCodec to copied.bitDepth)
        }
    }

    @Test
    fun `a tuned channel plays its live session through the transcoder`() {
        val part = Part("/livetv/sessions/5d57/abc/index.m3u8", "m3u8")
        val tuned = MediaItem(ratingKey = "9", key = "/livetv/sessions/5d57", type = "channel", title = "News", media = listOf(MediaInfo(container = "m3u8", parts = listOf(part))))
        val plan = ok(PlaybackPlanner.plan(identity, server, tuned, canDirectPlay, 5_000, Viewport(1f, 1f), newSession = { "s-9" })).hls()
        val url = plan.url.toHttpUrl()
        assertTrue(plan.live)
        assertEquals("s-9", plan.transcodeSession)
        assertEquals("/video/:/transcode/universal/start.m3u8", url.encodedPath)
        assertEquals("/livetv/sessions/5d57", url.queryParameter("path"))
        assertEquals("0", url.queryParameter("directStreamAudio"))
        assertNull(url.queryParameter("offset"))
        assertNull(url.queryParameter("X-Plex-Session-Identifier"))
    }

    @Test
    fun `a transcode stream names the decision PMS needs first, for the same session, and nothing else does`() {
        val stream = ok(PlaybackPlanner.plan(identity, server, movie(), cannotDirectPlay, 0, Viewport(1f, 1f), newSession = { "s-1" })).hls().url
        val decision = PlaybackPlanner.decisionUrl(stream)?.toHttpUrl()
        assertEquals("/video/:/transcode/universal/decision", decision?.encodedPath)
        assertEquals(stream.toHttpUrl().query, decision?.query)
        assertNull(PlaybackPlanner.decisionUrl("https://pms.example/library/parts/9/file.mp4"))
        assertNull(PlaybackPlanner.decisionUrl("https://pms.example/video/:/transcode/universal/session/s-1/base/index.m3u8"))
        assertNull(PlaybackPlanner.decisionUrl("content://media/1"))
    }

    @Test
    fun `a stream the server makes is prepared from where it will play, and a file or a channel is left as it is`() {
        val stream = ok(PlaybackPlanner.plan(identity, server, movie(), cannotDirectPlay, 0, Viewport(1f, 1f), newSession = { "s-1" })).hls().url
        val prepared = PlaybackPlanner.preparedFrom(stream, 314_900).toHttpUrl()
        assertEquals(listOf("314"), prepared.queryParameterValues("offset"))
        assertEquals("s-1", prepared.queryParameter("session"))
        assertEquals(listOf("20"), PlaybackPlanner.preparedFrom(prepared.toString(), 20_000).toHttpUrl().queryParameterValues("offset"))
        val song = "https://pms.example/music/:/transcode/universal/start.m3u8?path=%2Flibrary%2Fmetadata%2F2&session=s-2"
        assertEquals("90", PlaybackPlanner.preparedFrom(song, 90_000).toHttpUrl().queryParameter("offset"))
        listOf(
            "https://pms.example/library/parts/9/file.mp4",
            "https://pms.example/video/:/transcode/universal/session/s-1/base/index.m3u8",
            "https://pms.example/video/:/transcode/universal/start.m3u8?path=%2Flivetv%2Fsessions%2F5d57&session=s-9",
            "content://media/1",
        ).forEach { assertEquals(it, PlaybackPlanner.preparedFrom(it, 90_000)) }
    }

    @Test
    fun `the pieces of every video the server makes tell their place in the film, not those of a song or a channel`() {
        val query = "start.m3u8?path=%2Flibrary%2Fmetadata%2F1&session=s-1"
        assertTrue(PlaybackPlanner.tellsFilmTime("https://pms.example/video/:/transcode/universal/$query"))
        assertFalse(PlaybackPlanner.tellsFilmTime("https://pms.example/music/:/transcode/universal/$query"))
        assertFalse(PlaybackPlanner.tellsFilmTime("https://pms.example/video/:/transcode/universal/start.m3u8?path=%2Flivetv%2Fsessions%2F5d57&session=s-9"))
        assertFalse(PlaybackPlanner.tellsFilmTime("https://pms.example/library/parts/9/file.mp4"))
    }

    @Test
    fun `a selected embedded subtitle is burned in when transcoding, side-loaded files and off are not`() {
        val pgs = Stream(id = 3, streamType = 3, codec = "pgs", language = "English", selected = true)
        val vobsub = Stream(id = 4, streamType = 3, codec = "vobsub", language = "English", selected = true)
        val srt = Stream(id = 5, streamType = 3, codec = "srt", language = "English", selected = true)
        val externalSrt = srt.copy(id = 6, key = "/library/streams/6", format = "srt")
        val unselectedPgs = pgs.copy(selected = false)
        fun burn(vararg streams: Stream): String? =
            (ok(PlaybackPlanner.plan(identity, server, movie(streams.toList()), canDirectPlay, 0, Viewport(1f, 1f), PlaybackQuality.P1080)).hls())
                .url.toHttpUrl().queryParameter("subtitles")
        assertEquals("burn", burn(pgs))
        assertEquals("burn", burn(vobsub))
        // Transcoded HLS carries no text rendition, so an embedded text track is burned too.
        assertEquals("burn", burn(srt))
        assertEquals("none", burn(externalSrt))
        assertEquals("none", burn(unselectedPgs))
        assertEquals(3L, PlaybackPlanner.burnedSubtitle(movie(listOf(pgs)))?.id)
        val fallback = ok(PlaybackPlanner.plan(identity, server, movie(listOf(pgs)), cannotDirectPlay, 0, Viewport(1f, 1f))).hls()
        assertEquals("burn", fallback.url.toHttpUrl().queryParameter("subtitles"))
        assertEquals("0", fallback.url.toHttpUrl().queryParameter("directStream"))
        // Direct play keeps the image track for the player to render; nothing is burned.
        assertTrue(ok(PlaybackPlanner.plan(identity, server, movie(listOf(pgs)), canDirectPlay, 0, Viewport(1f, 1f))) is PlaybackIntent.Direct)
    }

    @Test
    fun `stopping a transcode calls the universal stop endpoint with the session id`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().code(200).build())
            ok(LibraryClient(PlexHttp(OkHttpClient(), identity)).stopTranscode(pms.verified(), "s-1"))
            val request = pms.takeRequest()
            assertEquals("GET", request.method)
            assertEquals("/video/:/transcode/universal/stop", request.url.encodedPath)
            assertEquals("s-1", request.url.queryParameter("session"))
            assertEquals("secret", request.headers["X-Plex-Token"])
        }
    }

    // Live TV guide

    private val dvr = Dvr("7", "tv.plex.providers.epg.xmltv:73", "lineup://x")
    private val program = """{"ratingKey":"301","key":"/k","type":"clip","title":"On Air","Media":[{"channelIdentifier":"c1","beginsAt":1000,"endsAt":2800,"onAir":true,"Part":[{"key":"/livetv/301/live.m3u8"}]}]}"""
    private val airing = """{"MediaContainer":{"Metadata":[$program]}}"""

    @Test
    fun `the guide asks for airings overlapping the window with plex range operators`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(json(airing))
            val guide = ok(LibraryClient(PlexHttp(OkHttpClient(), identity)).guide(pms.verified(), dvr, 1_800_000, 16_200_000))
            assertEquals(listOf("301"), guide.map { it.ratingKey })
            val url = pms.takeRequest().url
            assertEquals("/tv.plex.providers.epg.xmltv:73/grid", url.encodedPath)
            // Episodes as well as movies: `1` alone leaves every TV channel blank.
            assertEquals("1,4", url.queryParameter("type"))
            assertEquals("16200", url.queryParameter("beginsAt<"))
            assertEquals("1800", url.queryParameter("endsAt>"))
            assertNull(url.queryParameter("beginsAt"))
            assertEquals(1, pms.requestCount)
        }
    }

    @Test
    fun `a tuned channel's stream is read from its subscription, and a refusal says why`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
            val part = "/livetv/sessions/5d57/abc/index.m3u8?offset=-1.000000"
            pms.enqueue(json("""{"MediaContainer":{"size":1,"MediaSubscription":[{"key":"1172","MediaGrabOperation":[{"status":"inprogress","Metadata":{"ratingKey":"419989","key":"/livetv/sessions/5d57","type":"episode","title":"The Oddfather","Media":[{"container":"mpegts","protocol":"hls","Part":[{"key":"$part","container":"mpegts"}]}]}}]}]}}"""))
            val tuned = ok(library.tune(pms.verified(), dvr, "C2.50.tunarr.com", "mine"))
            assertEquals("mine", pms.takeRequest().headers["X-Plex-Session-Identifier"])
            assertEquals("/livetv/sessions/5d57", tuned.key)
            assertEquals(part, tuned.firstPart?.key)
            pms.enqueue(json("""{"MediaContainer":{"size":0,"message":"Could not tune channel.","status":-1}}"""))
            val refused = library.tune(pms.verified(), dvr, "2", "mine") as PlexResult.Err
            assertTrue(refused.error.message.contains("Could not tune channel."))
        }
    }

    @Test
    fun `a slow tune is asked for once more, and a channel that stops hands its tuner back`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
            repeat(2) { pms.enqueue(MockResponse.Builder().code(503).build()) }
            assertTrue(library.tune(pms.verified(), dvr, "2", "mine") is PlexResult.Err)
            assertEquals(2, pms.requestCount)
            repeat(2) { pms.takeRequest() }

            pms.enqueue(MockResponse.Builder().code(200).build())
            ok(library.timeline(pms.verified(), TunedSession("mine", "/livetv/sessions/abc", "42"), TimelineState.Stopped, 0, 0))
            val report = pms.takeRequest()
            assertEquals("/livetv/sessions/abc", report.url.queryParameter("key"))
            assertEquals("stopped", report.url.queryParameter("state"))
            // Plex takes no report without a duration.
            assertEquals("1", report.url.queryParameter("duration"))
            assertEquals("mine", report.headers["X-Plex-Session-Identifier"])
        }
    }

    @Test
    fun `a tuned stream answers to the name the channel was tuned with`() {
        val part = Part("/livetv/sessions/5d57/abc/index.m3u8", "m3u8")
        val tuned = MediaItem(ratingKey = "9", key = "/livetv/sessions/5d57", type = "channel", title = "News", media = listOf(MediaInfo(container = "m3u8", parts = listOf(part))))
        val url = ok(PlaybackPlanner.plan(identity, server, tuned, canDirectPlay, 0, Viewport(1f, 1f), tunedId = "mine", newSession = { "s-9" })).hls().url.toHttpUrl()
        assertEquals("mine", url.queryParameter("X-Plex-Session-Identifier"))
        assertEquals("s-9", url.queryParameter("session"))
    }

    private fun program(title: String, from: Long, to: Long, channel: String = "c1") = EpgAiring(title, channel, title, from, to, onAir = false, partKey = null)

    @Test
    fun `a refresh keeps programs that just ended, and takes corrections`() {
        val known = listOf(program("old", 0, 1_000), program("a", 1_000, 2_700), program("b", 2_700, 4_000), program("x", 1_800, 2_600, "c2"))
        val guide = EpgGrid.refreshed(known, listOf(program("b2", 2_700, 4_100)), startMs = 1_800, nowMs = 2_800)
        assertEquals(setOf("a", "x", "b2"), guide.map { it.title }.toSet())
        assertEquals(2_700, guide.first { it.title == "a" }.endsAtMs)
        assertEquals(setOf("a2", "x"), EpgGrid.refreshed(known, listOf(program("a2", 1_000, 2_700)), 1_800, 2_800).map { it.title }.toSet())
    }

    @Test
    fun `what is on ends on the dot, and a filler listing tells no time left`() {
        val guide = listOf(program("a", 0, 1_000), program("b", 1_000, 2_000))
        assertEquals("a", EpgGrid.airing(guide, "c1", 999)?.title)
        assertEquals("b", EpgGrid.airing(guide, "c1", 1_000)?.title)
        assertNull(EpgGrid.airing(guide, "c1", 2_000))
        assertTrue(program("a", 0, 1_000).isTimed)
        // A channel without a guide can be one listing that lasts two years.
        assertFalse(program("Channel", 0, 62_000_000_000).isTimed)
        assertFalse(program("a", 0, 1_000).copy(exact = false).isTimed)
    }

    @Test
    fun `an empty or missing grid falls back to the on-now hub`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
            pms.enqueue(json("""{"MediaContainer":{"Metadata":[]}}"""))
            pms.enqueue(json(airing))
            assertEquals(listOf("301"), ok(library.guide(pms.verified(), dvr, 0, 3_600_000)).map { it.ratingKey })
            pms.takeRequest()
            assertEquals("/tv.plex.providers.epg.xmltv:73/hubs/onnow/all", pms.takeRequest().url.encodedPath)

            pms.enqueue(MockResponse.Builder().code(404).build())
            pms.enqueue(json("""{"MediaContainer":{"Hub":[{"title":"On Now","Metadata":[$program]}]}}"""))
            assertEquals(listOf("301"), ok(library.guide(pms.verified(), dvr, 0, 3_600_000)).map { it.ratingKey })
            pms.takeRequest()
            assertEquals("/tv.plex.providers.epg.xmltv:73/hubs/onnow/all", pms.takeRequest().url.encodedPath)
        }
    }

    @Test
    fun `on-now without broadcast times still provides a tunable cell and permission errors propagate`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
            pms.enqueue(json("""{"MediaContainer":{}}"""))
            pms.enqueue(json(airing.replace(""""beginsAt":1000,"endsAt":2800,""", "")))
            val cell = ok(library.guide(pms.verified(), dvr, 10_000, 20_000)).single()
            assertEquals(10_000L, cell.startsAtMs)
            assertEquals(20_000L, cell.endsAtMs)
            assertEquals("/livetv/301/live.m3u8", cell.partKey)
            pms.enqueue(MockResponse.Builder().code(403).build())
            assertTrue(library.guide(pms.verified(), dvr, 10_000, 20_000) is PlexResult.Err)
            assertEquals(3, pms.requestCount)
        }
    }

    // Offline progress queue

    private val kid = OfflineScope("kid-uuid", "machine-1")
    private val owner = OfflineScope("owner-uuid", "machine-1")

    private fun report(state: TimelineState, timeMs: Long, watched: Boolean = false) = ProgressReport("42", state, timeMs, 100_000, watched)

    @Test
    fun `the queue keeps the newest position per item and never drops a finished viewing`() {
        val key = kid.key("42")
        val queue = ProgressQueue.Empty
            .record(key, report(TimelineState.Playing, 10_000))
            .record(key, report(TimelineState.Playing, 92_000, watched = true))
            .record(key, report(TimelineState.Stopped, 5_000))
        assertEquals(listOf(PendingProgress(key, 5_000, 100_000, finished = true, atEnd = false)), queue.entries)
        // Same rating key on another server or profile is a different entry.
        val other = queue.record(DownloadKey("kid-uuid", "machine-2", "42"), report(TimelineState.Paused, 1_000))
        assertEquals(2, other.entries.size)
        // A delivered place keeps the viewing queued; a report the server counts settles both.
        val placed = queue.acknowledge(key, report(TimelineState.Playing, 6_000))
        assertEquals(PendingProgress(key, 6_000, 100_000, finished = true, atEnd = false), placed.of(key))
        assertNull(placed.acknowledge(key, report(TimelineState.Playing, 96_000, watched = true)).of(key))
        // Round-trips through JSON for airplane-mode cold starts.
        assertEquals(other, PlexJson.decodeFromString(ProgressQueue.serializer(), PlexJson.encodeToString(ProgressQueue.serializer(), other)))
    }

    @Test
    fun `a stop that is lost after the server counted the viewing is not owed another view`() {
        val key = kid.key("42")
        val lost = ProgressQueue.Empty.record(key, report(TimelineState.Stopped, 95_000, watched = true), downloaded = true, owed = false)
        assertNull(lost.of(key))
        assertEquals(0L, lost.resume(key)?.startMs)
    }

    @Test
    fun `a download watched to the end starts over, and a half-watched one goes on`() {
        val key = kid.key("42")
        fun start(positionMs: Long, watched: Boolean) =
            ProgressQueue.Empty.record(key, report(TimelineState.Stopped, positionMs, watched), downloaded = true)
                .let { it.without(it.entries) }.resume(key)?.startMs
        assertEquals("the end", 0L, start(100_000, watched = true))
        assertEquals("a song goes on from its last seconds", 97_000L, start(97_000, watched = false))
        // Saved by a version that only kept the position.
        fun old(positionMs: Long, durationMs: Long?) = PendingProgress(key, positionMs, durationMs, finished = false).startMs
        assertEquals("the credits, where Plex counts it watched", 0L, old(90_000, 100_000))
        assertEquals(89_999L, old(89_999, 100_000))
        assertEquals("an unknown length keeps the place", 95_000L, old(95_000, null))
    }

    @Test
    fun `marking an item forgets its saved position, and a downloaded copy restarts from zero`() {
        val key = DownloadKey("uuid", "server", "1")
        val other = PendingProgress(DownloadKey("uuid", "server", "2"), 9_000, 60_000, finished = false)
        val saved = PendingProgress(key, 30_000, 60_000, finished = true)
        val queue = ProgressQueue(entries = listOf(saved, other), resumes = listOf(saved, other))
        val streamed = queue.reset(key, downloaded = false)
        assertEquals(ProgressQueue(listOf(other), listOf(other)), streamed)
        val downloaded = queue.reset(key, downloaded = true)
        assertEquals(listOf(other), downloaded.entries)
        assertEquals(0L, downloaded.resume(key)?.positionMs)
        assertEquals(9_000L, downloaded.resume(other.key)?.positionMs)
    }

    @Test
    fun `sync flushes only this profile's reachable entries as one request each`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            repeat(2) { pms.enqueue(MockResponse.Builder().code(200).build()) }
            val finished = PendingProgress(kid.key("42"), 95_000, 100_000, finished = true)
            val partial = PendingProgress(kid.key("7"), 30_000, 100_000, finished = false)
            val otherProfile = PendingProgress(owner.key("42"), 5_000, 100_000, finished = false)
            val otherServer = PendingProgress(DownloadKey("kid-uuid", "machine-offline", "8"), 5_000, null, finished = false)
            val queue = ProgressQueue(listOf(finished, partial, otherProfile, otherServer))

            val result = OfflineSync.flush(LibraryClient(PlexHttp(OkHttpClient(), identity)), queue, "kid-uuid", listOf(pms.verified()))

            assertEquals(listOf(finished, partial), result.synced)
            assertTrue(result.failures.isEmpty())
            assertEquals(listOf(otherProfile, otherServer), queue.without(result.synced).entries)
            // One view, and nothing from the end that would count a second one.
            val view = pms.takeRequest().url
            assertEquals("/:/scrobble", view.encodedPath)
            assertEquals("42", view.queryParameter("key"))
            val timeline = pms.takeRequest().url
            assertEquals("/:/timeline", timeline.encodedPath)
            assertEquals("stopped", timeline.queryParameter("state"))
            assertEquals("30000", timeline.queryParameter("time"))
            assertEquals("7", timeline.queryParameter("ratingKey"))
            assertEquals(2, pms.requestCount)
        }
    }

    @Test
    fun `a saved position without a duration takes it from the server before syncing`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().code(200).body("""{"MediaContainer":{"Metadata":[{"ratingKey":"42","key":"/library/metadata/42","type":"movie","title":"Heat","duration":100000}]}}""").build())
            pms.enqueue(MockResponse.Builder().code(200).build())
            val entry = PendingProgress(kid.key("42"), 5_000, null, finished = false)
            val result = OfflineSync.flush(LibraryClient(PlexHttp(OkHttpClient(), identity)), ProgressQueue(listOf(entry)), "kid-uuid", listOf(pms.verified()))
            assertEquals(listOf(entry), result.synced)
            assertEquals("/library/metadata/42", pms.takeRequest().url.encodedPath)
            val timeline = pms.takeRequest().url
            assertEquals("5000", timeline.queryParameter("time"))
            assertEquals("100000", timeline.queryParameter("duration"))
        }
    }

    @Test
    fun `a finished viewing started again sends its view before its new place, and waits while it plays`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().code(200).build())
            pms.enqueue(MockResponse.Builder().code(500).build())
            val entry = PendingProgress(kid.key("42"), 20_000, 100_000, finished = true, atEnd = false)
            val client = LibraryClient(PlexHttp(OkHttpClient(), identity))
            val waiting = OfflineSync.flush(client, ProgressQueue(listOf(entry)), "kid-uuid", listOf(pms.verified()), playing = entry.key)
            assertTrue(waiting.synced.isEmpty() && waiting.failures.isEmpty())
            assertEquals(0, pms.requestCount)
            val result = OfflineSync.flush(client, ProgressQueue(listOf(entry)), "kid-uuid", listOf(pms.verified()))
            assertEquals("/:/scrobble", pms.takeRequest().url.encodedPath)
            assertEquals("20000", pms.takeRequest().url.queryParameter("time"))
            // The view arrived, so it must not be sent again for the sake of the place.
            assertEquals(listOf(entry), result.synced)
            assertEquals(1, result.failures.size)
        }
    }

    private fun heat(rest: String) = MockResponse.Builder().code(200)
        .body("""{"MediaContainer":{"Metadata":[{"ratingKey":"42","key":"/library/metadata/42","type":"movie","title":"Heat","duration":100000,$rest}]}}""").build()

    @Test
    fun `a place saved while the server was gone never replaces that of a later viewing on another device`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val client = LibraryClient(PlexHttp(OkHttpClient(), identity))
            val entry = PendingProgress(kid.key("42"), 20_000, 100_000, finished = false, atEnd = false, savedAtMs = 1_700_000_000_000)
            suspend fun flush(entry: PendingProgress) = OfflineSync.flush(client, ProgressQueue(listOf(entry)), "kid-uuid", listOf(pms.verified()))
            fun asked() = pms.takeRequest().url.let { it.encodedPath to it.queryParameter("time") }

            pms.enqueue(heat(""""viewOffset":60000,"lastViewedAt":1700000500"""))
            assertEquals(listOf(entry), flush(entry).synced)
            assertEquals("/library/metadata/42" to null, asked())
            assertEquals("only looked at", 1, pms.requestCount)

            pms.enqueue(heat(""""viewOffset":5000,"lastViewedAt":1699999000"""))
            pms.enqueue(MockResponse.Builder().code(200).build())
            assertEquals(listOf(entry), flush(entry).synced)
            asked()
            assertEquals("the later one is here", "/:/timeline" to "20000", asked())

            // Seen to the end here, and begun again elsewhere since.
            pms.enqueue(heat(""""viewOffset":60000,"lastViewedAt":1700000500"""))
            repeat(2) { pms.enqueue(MockResponse.Builder().code(200).build()) }
            val finished = entry.copy(positionMs = 95_000, finished = true, atEnd = true)
            assertEquals(listOf(finished), flush(finished).synced)
            asked()
            assertEquals("/:/scrobble" to null, asked())
            assertEquals("/:/timeline" to "60000", asked())
        }
    }

    @Test
    fun `a failed sync keeps the entry queued and reports why`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().code(500).build())
            val entry = PendingProgress(kid.key("42"), 95_000, 100_000, finished = true)
            val queue = ProgressQueue(listOf(entry))
            val result = OfflineSync.flush(LibraryClient(PlexHttp(OkHttpClient(), identity)), queue, "kid-uuid", listOf(pms.verified()))
            assertTrue(result.synced.isEmpty())
            assertFalse(result.failures.single().message.isBlank())
            assertEquals(queue, queue.without(result.synced))
        }
    }
}
