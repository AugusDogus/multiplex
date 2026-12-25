package gg.multiplex.core

import gg.multiplex.core.account.FriendsClient
import gg.multiplex.core.account.FriendsXml
import gg.multiplex.core.account.HomePin
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.account.PlexHomeClient
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Session
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.Conversion
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.test.runTest
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class AccountQualityTest {
    private val identity = ClientIdentity("client-1")
    private val server = VerifiedServer("Den", "machine-1", "https://lan.plex.direct:32400", "secret", local = true, relay = false)
    private val canDirectPlay = DecoderSupport { _, _, _ -> true }
    private val aacOnly = object : DecoderSupport {
        override fun supportsAudio(codec: String) = codec == "aac"
        override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = media.audioCodec == "aac"
    }
    private val session = Session(PlexUser(1, "uuid-1", "owner", "Owner"), "owner-token")

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun error(result: PlexResult<*>): PlexError = when (result) {
        is PlexResult.Ok -> throw AssertionError("expected Err, got ${result.value}")
        is PlexResult.Err -> result.error
    }

    private fun movie(streams: List<Stream> = emptyList(), type: String = "movie", container: String = "mkv") = MediaItem(
        ratingKey = "1",
        key = "/library/metadata/1",
        type = type,
        title = "Heat",
        duration = 6_000_000,
        media = listOf(MediaInfo(container = container, parts = listOf(Part("/library/parts/1/file.$container", container, streams = streams)))),
    )

    private fun json(body: String) = MockResponse.Builder().body(body).build()

    // Quality

    @Test
    fun `original quality uses the selected or default audio codec instead of the media summary`() {
        val english = Stream(id = 5, streamType = 2, codec = "aac", languageCode = "eng")
        val french = Stream(id = 7, streamType = 2, codec = "dts", languageCode = "fra", default = true)
        fun item(vararg audio: Stream): MediaItem {
            val source = movie(audio.toList())
            return source.copy(media = listOf(source.media.single().copy(audioCodec = "aac")))
        }
        fun plan(source: MediaItem, decoders: DecoderSupport = canDirectPlay) =
            ok(PlaybackPlanner.plan(identity, server, source, decoders, 0, Viewport(1f, 1f)))

        for (codec in listOf("dts", "dca", "truehd", "unknown", null)) {
            val source = item(english, french.copy(codec = codec))
            for (choice in listOf(source, source.withSelection(StreamSelection(7, null)))) {
                val hls = plan(choice) as? PlaybackIntent.Hls ?: throw AssertionError("Expected HLS for $codec")
                val query = hls.url.toHttpUrl()
                assertEquals("0", query.queryParameter("directPlay"))
                assertEquals("1", query.queryParameter("directStream"))
                assertEquals("0", query.queryParameter("directStreamAudio"))
                assertNull(query.queryParameter("maxVideoBitrate"))
            }
            assertTrue(plan(source.withSelection(StreamSelection(5, null))) is PlaybackIntent.Direct)
        }
        assertTrue(plan(item(english, french.copy(codec = "eac3")), aacOnly) is PlaybackIntent.Hls)
        assertTrue(plan(item(), aacOnly) is PlaybackIntent.Direct)
    }

    @Test
    fun `Original asks PMS to copy the video when only the container or audio needs converting`() {
        fun profile(videoCodec: String, audioCodec: String, decoders: DecoderSupport, quality: PlaybackQuality = PlaybackQuality.Original, dolbyVision: Int? = null, vararg subtitles: Stream): Pair<String?, String?> {
            val source = movie(listOf(Stream(id = 1, streamType = 1, codec = videoCodec, dolbyVisionProfile = dolbyVision), Stream(id = 5, streamType = 2, codec = audioCodec)) + subtitles)
            val item = source.copy(media = listOf(source.media.single().copy(videoCodec = videoCodec, audioCodec = audioCodec)))
            val hls = ok(PlaybackPlanner.plan(identity, server, item, decoders, 0, Viewport(1f, 1f), quality)) as? PlaybackIntent.Hls
                ?: throw AssertionError("Expected HLS for $videoCodec and $audioCodec")
            // The decision has to describe the same stream as the playlist.
            val query = (PlaybackPlanner.decisionUrl(hls.url) ?: throw AssertionError("Expected a decision")).toHttpUrl()
            return query.queryParameter("X-Plex-Client-Profile-Name") to query.queryParameter("X-Plex-Client-Profile-Extra")
        }
        fun target(video: String, audio: String) =
            "add-transcode-target(type=videoProfile&context=streaming&protocol=hls&container=mpegts&videoCodec=$video&audioCodec=$audio&replace=true)"
        val noContainer = DecoderSupport { _, _, _ -> false }

        assertEquals("Generic" to target("h264,hevc", "aac"), profile("hevc", "truehd", canDirectPlay))
        assertEquals("Generic" to target("h264", "aac"), profile("h264", "dca", canDirectPlay))
        assertEquals("Generic" to target("h264,hevc", "aac,eac3"), profile("hevc", "eac3", noContainer))
        // A device without the codec must never be sent it.
        assertEquals("Generic" to target("h264,hevc", "aac"), profile("hevc", "eac3", aacOnly))

        val noVideo = object : DecoderSupport {
            override fun supportsVideo(media: MediaInfo) = false
            override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = false
        }
        val none = null to null
        assertEquals(none, profile("hevc", "aac", noVideo))
        assertEquals(none, profile("av1", "truehd", canDirectPlay))
        assertEquals(none, profile("hevc", "truehd", canDirectPlay, dolbyVision = 5))
        assertEquals("Generic" to target("h264,hevc", "aac"), profile("hevc", "truehd", canDirectPlay, dolbyVision = 8))
        assertEquals(none, profile("hevc", "aac", canDirectPlay, PlaybackQuality.P720))
        assertEquals(none, profile("hevc", "truehd", canDirectPlay, subtitles = arrayOf(Stream(id = 9, streamType = 3, codec = "pgs", selected = true))))
    }

    @Test
    fun `video no decoder takes is encoded again instead of copied, and playable audio is kept`() {
        val noTenBit = object : DecoderSupport {
            override fun supportsVideo(media: MediaInfo) = media.bitDepth != 10
            override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = supportsVideo(media)
        }
        fun plan(bitDepth: Int): PlaybackIntent {
            val source = movie(listOf(Stream(id = 1, streamType = 1, codec = "h264", bitDepth = bitDepth), Stream(id = 5, streamType = 2, codec = "aac")))
            return ok(PlaybackPlanner.plan(identity, server, source, noTenBit, 0, Viewport(1f, 1f)))
        }

        val query = (plan(10) as? PlaybackIntent.Hls ?: throw AssertionError("Expected HLS for 10-bit video")).url.toHttpUrl()
        assertEquals("0", query.queryParameter("directStream"))
        assertEquals("1", query.queryParameter("directStreamAudio"))
        assertTrue(plan(8) is PlaybackIntent.Direct)
    }

    @Test
    fun `a file the player failed on converts only what failed, and is never sent as it is again`() {
        val source = movie(listOf(Stream(id = 1, streamType = 1, codec = "hevc"), Stream(id = 5, streamType = 2, codec = "aac")))
        val item = source.copy(media = listOf(source.media.single().copy(videoCodec = "hevc", audioCodec = "aac")))
        fun query(vararg convert: Conversion) =
            (ok(PlaybackPlanner.plan(identity, server, item, canDirectPlay, 0, Viewport(1f, 1f), convert = convert.toSet())) as? PlaybackIntent.Hls
                ?: throw AssertionError("Expected HLS")).url.toHttpUrl()

        val container = query(Conversion.Container)
        assertEquals("1", container.queryParameter("directStream"))
        assertNull(container.queryParameter("directStreamAudio"))
        assertEquals("Generic", container.queryParameter("X-Plex-Client-Profile-Name"))

        val audio = query(Conversion.Audio)
        assertEquals("1", audio.queryParameter("directStream"))
        assertEquals("0", audio.queryParameter("directStreamAudio"))
        assertEquals("Generic", audio.queryParameter("X-Plex-Client-Profile-Name"))

        val video = query(Conversion.Video)
        assertEquals("0", video.queryParameter("directStream"))
        assertEquals("1", video.queryParameter("directStreamAudio"))
        assertNull(video.queryParameter("X-Plex-Client-Profile-Name"))
        assertNull(video.queryParameter("X-Plex-Client-Profile-Extra"))
        assertEquals("0", query(Conversion.Video, Conversion.Audio).queryParameter("directStreamAudio"))
    }

    @Test
    fun `an AAC-only device transcodes selected EAC3 and passes through AAC at every quality`() {
        val aac = Stream(id = 5, streamType = 2, codec = "aac")
        val eac3 = Stream(id = 7, streamType = 2, codec = "eac3")
        val source = movie(listOf(aac, eac3))
        val item = source.copy(media = listOf(source.media.single().copy(audioCodec = "aac")))
        fun plan(audio: Stream, quality: PlaybackQuality): PlaybackIntent {
            val selected = item.withSelection(StreamSelection(audio.id, null))
            return ok(PlaybackPlanner.plan(identity, server, selected, aacOnly, 0, Viewport(1f, 1f), quality))
        }

        for (quality in PlaybackQuality.entries) {
            val hls = plan(eac3, quality) as? PlaybackIntent.Hls ?: throw AssertionError("Expected EAC3 transcode at $quality")
            val query = hls.url.toHttpUrl()
            assertEquals("0", query.queryParameter("directPlay"))
            assertEquals(if (quality == PlaybackQuality.Original) "1" else "0", query.queryParameter("directStream"))
            assertEquals(listOf("0"), query.queryParameterValues("directStreamAudio"))

            val supported = plan(aac, quality)
            if (quality == PlaybackQuality.Original) {
                assertTrue(supported is PlaybackIntent.Direct)
            } else {
                val capped = supported as? PlaybackIntent.Hls ?: throw AssertionError("Expected capped HLS at $quality")
                assertEquals(listOf("1"), capped.url.toHttpUrl().queryParameterValues("directStreamAudio"))
            }
        }
    }

    @Test
    fun `capped quality forces a universal transcode at that bitrate and resolution even when direct play works`() {
        val plan = ok(PlaybackPlanner.plan(identity, server, movie(), canDirectPlay, 0, Viewport(1f, 1f), PlaybackQuality.P720)) as PlaybackIntent.Hls
        val url = plan.url.toHttpUrl()
        assertEquals("/video/:/transcode/universal/start.m3u8", url.encodedPath)
        assertEquals("4000", url.queryParameter("maxVideoBitrate"))
        assertEquals("1280x720", url.queryParameter("videoResolution"))
        assertEquals("0", url.queryParameter("directPlay"))
        assertEquals("0", url.queryParameter("directStream"))
        assertEquals("1", url.queryParameter("waitForSegments"))
        assertEquals("/library/metadata/1", url.queryParameter("path"))
    }

    @Test
    fun `original quality direct plays and music ignores the video cap`() {
        assertTrue(ok(PlaybackPlanner.plan(identity, server, movie(), canDirectPlay, 0, Viewport(1f, 1f))) is PlaybackIntent.Direct)
        val track = ok(PlaybackPlanner.plan(identity, server, movie(type = "track", container = "flac"), canDirectPlay, 0, Viewport(1f, 1f), PlaybackQuality.P480))
        assertEquals(MediaTrack.Audio, (track as PlaybackIntent.Direct).media)
        val uncapped = ok(PlaybackPlanner.plan(identity, server, movie(), { _, _, _ -> false }, 0, Viewport(1f, 1f))) as PlaybackIntent.Hls
        assertEquals("1", uncapped.url.toHttpUrl().queryParameter("directStream"))
        assertNull(uncapped.url.toHttpUrl().queryParameter("maxVideoBitrate"))
    }

    @Test
    fun `quality steps down to 480p and stops there`() {
        assertEquals(listOf(PlaybackQuality.P1080, PlaybackQuality.P720, PlaybackQuality.P480, null), PlaybackQuality.entries.map { it.lower() })
        assertEquals(listOf(12_000, 4_000, 1_500), PlaybackQuality.entries.mapNotNull { it.cap?.maxVideoBitrateKbps })
    }

    // External subtitles

    @Test
    fun `sidecar subtitle streams become authenticated same-origin side-loaded tracks`() {
        val streams = listOf(
            Stream(id = 10, streamType = 3, codec = "srt", displayTitle = "English (SRT)"),
            Stream(id = 11, streamType = 3, codec = "srt", language = "English", languageCode = "eng", displayTitle = "English (SRT External)", key = "/library/streams/11", format = "srt", selected = true),
            Stream(id = 12, streamType = 3, codec = "ass", languageCode = "jpn", key = "/library/streams/12", forced = true),
            Stream(id = 13, streamType = 3, codec = "pgs", key = "/library/streams/13"),
            Stream(id = 14, streamType = 3, codec = "srt", key = "//evil.example/steal.srt"),
        )
        val direct = ok(PlaybackPlanner.plan(identity, server, movie(streams), canDirectPlay, 0, Viewport(1f, 1f))) as PlaybackIntent.Direct
        assertEquals(listOf(11L, 12L), direct.subtitles.map { it.streamId })
        val english = direct.subtitles.first()
        val url = english.url.toHttpUrl()
        assertEquals("lan.plex.direct", url.host)
        assertEquals("/library/streams/11", url.encodedPath)
        assertEquals("secret", url.queryParameter("X-Plex-Token"))
        assertEquals("application/x-subrip", english.mimeType)
        assertEquals("eng", english.language)
        assertEquals("English (SRT External)", english.label)
        assertTrue(english.selected)
        assertEquals("text/x-ssa", direct.subtitles[1].mimeType)
        assertTrue(direct.subtitles[1].forced)

        val transcoded = ok(PlaybackPlanner.plan(identity, server, movie(streams), canDirectPlay, 0, Viewport(1f, 1f), PlaybackQuality.P1080)) as PlaybackIntent.Hls
        assertEquals(direct.subtitles, transcoded.subtitles)
    }

    // Downloads

    @Test
    fun `download urls point at the original part with download and the server token`() {
        val url = ok(LibraryClient.downloadUrl(server, movie())).toHttpUrl()
        assertEquals("/library/parts/1/file.mkv", url.encodedPath)
        assertEquals("1", url.queryParameter("download"))
        assertEquals("secret", url.queryParameter("X-Plex-Token"))
        assertTrue(error(LibraryClient.downloadUrl(server, movie().copy(media = emptyList()))) is PlexError.PlaybackUnsupported)
    }

    // Live TV

    @Test
    fun `epg grid paths keep the provider colon literal`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(json("""{"MediaContainer":{"Metadata":[]}}"""))
            // An empty grid falls back to the provider's on-now hub.
            pms.enqueue(json("""{"MediaContainer":{"Metadata":[]}}"""))
            val verified = VerifiedServer("Den", "machine-1", pms.url("/").toString().trimEnd('/'), "secret", local = true, relay = false)
            ok(LibraryClient(PlexHttp(OkHttpClient(), identity)).guide(verified, Dvr("7", "tv.plex.providers.epg.xmltv:73", "lineup://x"), 0, 3_600_000))
            val path = pms.takeRequest().url.encodedPath
            assertEquals("/tv.plex.providers.epg.xmltv:73/grid", path)
            assertFalse(path.contains("%3A"))
        }
    }

    // Plex Home

    @Test
    fun `plex home lists profiles from either response shape`() = runTest {
        MockWebServer().use { plexTv ->
            plexTv.start()
            val users = """[{"id":1,"uuid":"uuid-1","title":"Owner","admin":true},{"id":2,"uuid":"uuid-2","title":"Kid","restricted":true,"protected":true,"thumb":"https://plex.tv/users/2/avatar"}]"""
            plexTv.enqueue(json("""{"id":9,"name":"Home","users":$users}"""))
            plexTv.enqueue(json(users))
            val client = PlexHomeClient(PlexContext(Endpoints.Emulator(plexTv.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))
            val wrapped = ok(client.users(session))
            assertEquals(listOf("Owner", "Kid"), wrapped.map { it.title })
            assertTrue(wrapped[1].pinProtected)
            assertTrue(wrapped[0].admin)
            assertEquals(wrapped, ok(client.users(session)))
            val request = plexTv.takeRequest()
            assertEquals("/api/v2/home/users", request.url.encodedPath)
            assertEquals("owner-token", request.headers["X-Plex-Token"])
        }
    }

    @Test
    fun `switching a profile posts the pin and returns that profile's own token`() = runTest {
        MockWebServer().use { plexTv ->
            plexTv.start()
            plexTv.enqueue(json("""{"id":2,"uuid":"uuid-2","title":"Kid","username":"","authToken":"kid-token"}"""))
            val client = PlexHomeClient(PlexContext(Endpoints.Emulator(plexTv.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))
            val kid = HomeUser(2, "uuid-2", "Kid", pinProtected = true)
            val switched = ok(client.switch(session, kid, HomePin.parse("1234")))
            assertEquals("kid-token", switched.token)
            assertEquals("Kid", switched.user.username)
            val request = plexTv.takeRequest()
            assertEquals("POST", request.method)
            assertEquals("/api/v2/home/users/uuid-2/switch", request.url.encodedPath)
            assertEquals("1234", request.url.queryParameter("pin"))
            assertEquals("owner-token", request.headers["X-Plex-Token"])
        }
    }

    @Test
    fun `a refused pin is a typed profile pin error that keeps the current profile`() = runTest {
        MockWebServer().use { plexTv ->
            plexTv.start()
            plexTv.enqueue(MockResponse.Builder().code(403).build())
            val client = PlexHomeClient(PlexContext(Endpoints.Emulator(plexTv.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))
            val failure = error(client.switch(session, HomeUser(2, "uuid-2", "Kid", pinProtected = true), HomePin.parse("0000")))
            assertTrue(failure is PlexError.ProfilePin)
            assertEquals("uuid-2", (failure as PlexError.ProfilePin).userUuid)
            assertTrue(failure.message.contains("still signed in as Owner"))
        }
    }

    @Test
    fun `home pins are exactly four digits`() {
        assertEquals("0420", HomePin.parse(" 0420 ")?.digits)
        listOf("", "123", "12345", "12a4", "١٢٣٤").forEach { assertNull(it, HomePin.parse(it)) }
    }

    // Friends

    private val friendsXml = """
        <?xml version="1.0" encoding="UTF-8"?>
        <MediaContainer friendlyName="myPlex" identifier="com.plexapp.plugins.myplex" totalSize="3" size="3">
          <User id="101" title="Bob &amp; Co" username="bob" email="bob@example.com" thumb="https://plex.tv/users/b/avatar?c=1" protected="0" home="0">
            <Server id="1" serverId="9" machineIdentifier="m" name="Den" owned="1" />
          </User>
          <User id="102" title="" username="alice" thumb="" />
          <User title="No id" />
        </MediaContainer>
    """.trimIndent()

    @Test
    fun `friends xml yields named friends and skips users without an id`() {
        val friends = ok(FriendsXml.parse(friendsXml, "plex.tv/api/users"))
        assertEquals(listOf(101L, 102L), friends.map { it.id })
        assertEquals("Bob & Co", friends[0].displayName)
        assertEquals("https://plex.tv/users/b/avatar?c=1", friends[0].thumb)
        assertEquals("alice", friends[1].displayName)
        assertNull(friends[1].thumb)
    }

    @Test
    fun `malformed or doctype friends xml is a decode error, never an entity fetch`() {
        assertTrue(error(FriendsXml.parse("<MediaContainer><User id=", "plex.tv/api/users")) is PlexError.Decode)
        val xxe = """<?xml version="1.0"?><!DOCTYPE m [<!ENTITY x SYSTEM "file:///etc/passwd">]><MediaContainer><User id="1" title="&x;"/></MediaContainer>"""
        assertTrue(error(FriendsXml.parse(xxe, "plex.tv/api/users")) is PlexError.Decode)
    }

    @Test
    fun `friends are fetched as xml with the account token`() = runTest {
        MockWebServer().use { plexTv ->
            plexTv.start()
            // Community friends are queried alongside; this test only covers the shared-users XML.
            plexTv.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse = when (request.url.encodedPath) {
                    "/api/users" -> MockResponse.Builder().body(friendsXml).addHeader("Content-Type", "application/xml").build()
                    else -> MockResponse.Builder().code(404).build()
                }
            }
            val client = FriendsClient(PlexContext(Endpoints.Emulator(plexTv.url("/").toString()), identity), PlexHttp(OkHttpClient(), identity))
            assertEquals(2, ok(client.friends(session)).size)
            val request = listOf(plexTv.takeRequest(), plexTv.takeRequest()).single { it.url.encodedPath == "/api/users" }
            assertEquals("application/xml", request.headers["Accept"])
            assertEquals("owner-token", request.headers["X-Plex-Token"])
        }
    }
}
