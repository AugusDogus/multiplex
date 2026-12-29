package gg.multiplex.core

import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.MediaInfo
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.media.StreamSelection
import gg.multiplex.core.media.withSelection
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.playback.DecoderSupport
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class SubtitleDeliveryTest {
    private val identity = ClientIdentity("client-1")
    private val server = VerifiedServer("Den", "machine-1", "https://lan.plex.direct:32400", "secret", local = true, relay = false)
    private val canDirectPlay = DecoderSupport { _, _, _ -> true }
    private val cannotDirectPlay = DecoderSupport { _, _, _ -> false }

    private val english = Stream(id = 11, streamType = 2, codec = "eac3", languageCode = "eng", selected = true)
    private val commentary = Stream(id = 12, streamType = 2, codec = "aac", languageCode = "eng")
    private val embeddedText = Stream(id = 21, streamType = 3, codec = "srt", languageCode = "eng")
    private val embeddedPgs = Stream(id = 22, streamType = 3, codec = "pgs", languageCode = "eng")
    private val externalSrt = Stream(id = 23, streamType = 3, codec = "srt", format = "srt", key = "/library/streams/23", languageCode = "eng")
    private val externalSup = Stream(id = 24, streamType = 3, codec = "pgs", format = "pgs", key = "/library/streams/24", languageCode = "eng")
    private val externalVobSub = Stream(id = 25, streamType = 3, codec = "vobsub", format = "sub", key = "/library/streams/25", languageCode = "eng")

    private fun movie(subtitle: Long? = null, type: String = "movie") = MediaItem(
        ratingKey = "1",
        key = "/library/metadata/1",
        type = type,
        title = "Heat",
        duration = 6_000_000,
        media = listOf(
            MediaInfo(
                container = "mkv",
                parts = listOf(Part("/library/parts/77/file.mkv", "mkv", id = 77, streams = listOf(english, commentary, embeddedText, embeddedPgs, externalSrt, externalSup, externalVobSub))),
            ),
        ),
    ).withSelection(StreamSelection(english.id, subtitle))

    private fun <T> ok(result: PlexResult<T>): T = when (result) {
        is PlexResult.Ok -> result.value
        is PlexResult.Err -> throw AssertionError("expected Ok, got ${result.error}")
    }

    private fun PlaybackIntent.hls(): PlaybackIntent.Hls = this as? PlaybackIntent.Hls ?: throw AssertionError("Expected an HLS plan, got $this")

    private fun plan(item: MediaItem, quality: PlaybackQuality = PlaybackQuality.P720, decoders: DecoderSupport = canDirectPlay, burn: Boolean = false) =
        ok(PlaybackPlanner.plan(identity, server, item, decoders, 0, Viewport(1f, 1f), quality, burnSubtitles = burn, newSession = { "s-1" }))

    private val PlaybackIntent.Hls.query: HttpUrl get() = url.toHttpUrl()

    @Test
    fun `a capped transcode burns a selected embedded text subtitle with the video encoded`() {
        val hls = plan(movie(subtitle = embeddedText.id)).hls()
        assertEquals("burn", hls.query.queryParameter("subtitles"))
        assertEquals("100", hls.query.queryParameter("subtitleSize"))
        assertEquals("0", hls.query.queryParameter("directPlay"))
        assertEquals("0", hls.query.queryParameter("directStream"))
        assertEquals("1", hls.query.queryParameter("directStreamAudio"))
        assertEquals(embeddedText.id, hls.burnedSubtitleStreamId)
    }

    @Test
    fun `a capped transcode burns image subtitles, embedded or as a file the player cannot parse`() {
        assertEquals(embeddedPgs.id, plan(movie(subtitle = embeddedPgs.id)).hls().burnedSubtitleStreamId)
        val sup = plan(movie(subtitle = externalSup.id)).hls()
        assertEquals("burn", sup.query.queryParameter("subtitles"))
        assertEquals(externalSup.id, sup.burnedSubtitleStreamId)
    }

    @Test
    fun `a capped transcode asks for no subtitles when they are off or side-loaded by the player`() {
        for (item in listOf(movie(subtitle = null), movie(subtitle = externalSrt.id))) {
            val hls = plan(item).hls()
            assertEquals("none", hls.query.queryParameter("subtitles"))
            assertNull(hls.query.queryParameter("subtitleSize"))
            assertNull(hls.burnedSubtitleStreamId)
            assertEquals("0", hls.query.queryParameter("directStream"))
            assertEquals("720", hls.query.queryParameter("videoResolution")?.substringAfter('x'))
        }
        val sidecar = plan(movie(subtitle = externalSrt.id)).hls().subtitles.single()
        assertEquals(externalSrt.id, sidecar.streamId)
        assertTrue(sidecar.selected)
    }

    @Test
    fun `an original-quality fallback transcode is explicit about subtitles too`() {
        val off = plan(movie(subtitle = null), PlaybackQuality.Original, cannotDirectPlay).hls()
        assertEquals("none", off.query.queryParameter("subtitles"))
        assertEquals("1", off.query.queryParameter("directStream"))
        val burned = plan(movie(subtitle = embeddedText.id), PlaybackQuality.Original, cannotDirectPlay).hls()
        assertEquals("burn", burned.query.queryParameter("subtitles"))
        assertEquals("0", burned.query.queryParameter("directStream"))
    }

    @Test
    fun `burning on request transcodes at original quality only when a burnable subtitle is selected`() {
        val forced = plan(movie(subtitle = embeddedPgs.id), PlaybackQuality.Original, burn = true).hls()
        assertEquals("burn", forced.query.queryParameter("subtitles"))
        assertNull(forced.query.queryParameter("maxVideoBitrate"))
        assertEquals("s-1", forced.transcodeSession)
        assertTrue(plan(movie(subtitle = null), PlaybackQuality.Original, burn = true) is PlaybackIntent.Direct)
        assertTrue(plan(movie(subtitle = externalSrt.id), PlaybackQuality.Original, burn = true) is PlaybackIntent.Direct)
        assertTrue(plan(movie(subtitle = embeddedPgs.id), PlaybackQuality.Original) is PlaybackIntent.Direct)
    }

    @Test
    fun `only subtitle files the player cannot side-load require a burn on direct play`() {
        assertTrue(PlaybackPlanner.requiresBurnOnDirectPlay(externalSup))
        assertTrue(PlaybackPlanner.requiresBurnOnDirectPlay(externalVobSub))
        assertFalse(PlaybackPlanner.requiresBurnOnDirectPlay(externalSrt))
        // Embedded tracks are demuxed by the player; whether it decodes them is known only after loading.
        assertFalse(PlaybackPlanner.requiresBurnOnDirectPlay(embeddedPgs))
        assertFalse(PlaybackPlanner.requiresBurnOnDirectPlay(embeddedText))
    }

    @Test
    fun `an image subtitle file picked at 720p stays burned when quality returns to Original`() {
        for (file in listOf(externalSup, externalVobSub)) {
            val item = movie(subtitle = file.id)
            assertEquals(file.id, plan(item, PlaybackQuality.P720).hls().burnedSubtitleStreamId)
            // No burn was requested: the planner knows direct play would drop the file.
            val original = plan(item, PlaybackQuality.Original).hls()
            assertEquals(file.id, original.burnedSubtitleStreamId)
            assertEquals("burn", original.query.queryParameter("subtitles"))
            assertEquals("100", original.query.queryParameter("subtitleSize"))
            assertEquals("0", original.query.queryParameter("directPlay"))
            assertEquals("0", original.query.queryParameter("directStream"))
            assertNull(original.query.queryParameter("maxVideoBitrate"))
            assertNull(original.query.queryParameter("videoResolution"))
        }
    }

    @Test
    fun `music transcodes name their format and never carry subtitle parameters`() {
        val track = movie(type = "track")
        val hls = plan(track, PlaybackQuality.Original, cannotDirectPlay).hls()
        assertTrue(hls.query.queryParameter("X-Plex-Client-Profile-Extra").orEmpty().contains("type=musicProfile&context=streaming&protocol=hls"))
        assertNull(plan(movie(), PlaybackQuality.Original, cannotDirectPlay).hls().query.queryParameter("X-Plex-Client-Profile-Extra"))
        assertNull(hls.query.queryParameter("subtitles"))
        assertNull(hls.burnedSubtitleStreamId)
    }

    @Test
    fun `a selection marks only the first part's chosen streams as selected`() {
        val item = movie(subtitle = embeddedText.id).withSelection(StreamSelection(commentary.id, null))
        assertEquals(StreamSelection(commentary.id, null), StreamSelection.of(item.firstPart))
        val keepsAudio = item.withSelection(StreamSelection(null, externalSrt.id))
        assertEquals(StreamSelection(commentary.id, externalSrt.id), StreamSelection.of(keepsAudio.firstPart))
    }

    @Test
    fun `selecting streams puts the choice on the part, with subtitles off as stream 0`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            repeat(2) { pms.enqueue(MockResponse.Builder().code(200).build()) }
            val verified = server.copy(uri = pms.url("/").toString().trimEnd('/'))
            val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
            ok(library.selectStreams(verified, 77, StreamSelection(commentary.id, null)))
            ok(library.selectStreams(verified, 77, StreamSelection(null, embeddedPgs.id)))
            val off = pms.takeRequest()
            assertEquals("PUT", off.method)
            assertEquals("/library/parts/77", off.url.encodedPath)
            assertEquals("12", off.url.queryParameter("audioStreamID"))
            assertEquals("0", off.url.queryParameter("subtitleStreamID"))
            assertEquals("1", off.url.queryParameter("allParts"))
            assertEquals("secret", off.headers["X-Plex-Token"])
            val on = pms.takeRequest()
            assertNull(on.url.queryParameter("audioStreamID"))
            assertEquals("22", on.url.queryParameter("subtitleStreamID"))
        }
    }
}
