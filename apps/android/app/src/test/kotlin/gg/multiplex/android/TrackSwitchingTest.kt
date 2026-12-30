package gg.multiplex.android

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.media3.common.C
import androidx.media3.common.PlaybackException
import gg.multiplex.android.playback.CueAnchor
import gg.multiplex.android.playback.CueGeometry
import gg.multiplex.android.playback.CueLayout
import gg.multiplex.android.playback.CueRect
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.PlayerTrackAction
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.StreamFailure
import gg.multiplex.android.playback.TrackMenu
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackRequest
import gg.multiplex.android.playback.TrackSwitch
import gg.multiplex.android.playback.TrackSwitcher
import gg.multiplex.android.playback.TrackSwitching
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.playback.TranscodeSessions
import gg.multiplex.android.playback.Transport
import gg.multiplex.android.playback.VideoPlayback
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.media.EpgAiring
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
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackFault
import gg.multiplex.core.playback.PlaybackIntent
import gg.multiplex.core.playback.PlaybackPlanner
import gg.multiplex.core.playback.PlaybackQuality
import gg.multiplex.core.playback.Skip
import gg.multiplex.core.playback.Viewport
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineDispatcher
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.async
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.TestScope
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import mockwebserver3.Dispatcher
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import mockwebserver3.RecordedRequest
import mockwebserver3.SocketEffect
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit

private val english = Stream(id = 11, streamType = 2, codec = "eac3", languageCode = "eng")
private val commentary = Stream(id = 12, streamType = 2, codec = "aac", languageCode = "eng", title = "Commentary")
private val embeddedText = Stream(id = 21, streamType = 3, codec = "srt", languageCode = "eng")
private val embeddedPgs = Stream(id = 22, streamType = 3, codec = "pgs", languageCode = "fra")
private val externalSrt = Stream(id = 23, streamType = 3, codec = "srt", format = "srt", key = "/library/streams/23", languageCode = "spa")
private val externalSup = Stream(id = 24, streamType = 3, codec = "pgs", format = "pgs", key = "/library/streams/24", languageCode = "eng")

private val part = Part("/library/parts/77/file.mkv", "mkv", id = 77, streams = listOf(english, commentary, embeddedText, embeddedPgs, externalSrt))

/** [part] plus a PGS `.sup` file next to it, which the player can neither side-load nor demux. */
private val partWithSup = part.copy(streams = part.streams + externalSup)

private fun movie(audio: Long? = english.id, subtitle: Long? = null, media: Part = part) = MediaItem(
    ratingKey = "1",
    key = "/library/metadata/1",
    type = "movie",
    title = "Heat",
    duration = 6_000_000,
    media = listOf(MediaInfo(container = "mkv", parts = listOf(media))),
).withSelection(StreamSelection(audio, subtitle))

private fun option(type: TrackType, group: Int, selected: Boolean = false, supported: Boolean = true, embedded: Int? = null, sidecar: Long? = null, language: String? = "en") =
    TrackOption(type, group, 0, "Track $group", language, selected, supported = supported, sidecarStreamId = sidecar, embeddedIndex = embedded)

/** What ExoPlayer lists for [part] on direct play: two audio tracks, two embedded subtitles and the SRT file. */
private val directTracks = PlayerTracks(
    audio = listOf(option(TrackType.Audio, 0, selected = true, embedded = 0), option(TrackType.Audio, 1, embedded = 1)),
    subtitles = listOf(
        option(TrackType.Subtitle, 2, embedded = 0),
        option(TrackType.Subtitle, 3, embedded = 1, language = "fr"),
        option(TrackType.Subtitle, 4, sidecar = externalSrt.id, language = "es"),
    ),
)

private val bilingual = part.copy(streams = listOf(
    english.copy(id = 5, codec = "aac"),
    Stream(id = 7, streamType = 2, codec = "aac", languageCode = "fra", default = true),
))
private val rejectedFrench = PlayerTracks(
    audio = listOf(directTracks.audio.first(), option(TrackType.Audio, 1, supported = false, embedded = 1, language = "fr")),
    subtitles = emptyList(),
)

class TrackSwitchingTest {
    @Test
    fun `turning burned subtitles off needs a new stream, other subtitles turn off in the player`() {
        val burned = Transport.Transcode(burnedSubtitleStreamId = embeddedPgs.id)
        assertEquals(TrackSwitch.Replan(burnSubtitles = false), TrackSwitching.decide(TrackRequest.SubtitlesOff, burned, part, PlayerTracks.None, canReplan = true))
        val native = TrackSwitch.Native(PlayerTrackAction.DisableSubtitles)
        assertEquals(native, TrackSwitching.decide(TrackRequest.SubtitlesOff, Transport.Direct, part, directTracks, canReplan = true))
        assertEquals(native, TrackSwitching.decide(TrackRequest.SubtitlesOff, Transport.Transcode(null), part, directTracks, canReplan = true))
        assertEquals(TrackSwitch.Unavailable(TrackSwitching.NEEDS_SERVER), TrackSwitching.decide(TrackRequest.SubtitlesOff, burned, part, PlayerTracks.None, canReplan = false))
    }

    @Test
    fun `on a transcode, audio and embedded subtitles re-plan while attached files switch in place`() {
        val plain = Transport.Transcode(null)
        assertEquals(TrackSwitch.Replan(false), TrackSwitching.decide(TrackRequest.Audio(commentary.id), plain, part, PlayerTracks.None, true))
        assertEquals(TrackSwitch.Replan(true), TrackSwitching.decide(TrackRequest.Audio(commentary.id), Transport.Transcode(embeddedPgs.id), part, PlayerTracks.None, true))
        assertEquals(TrackSwitch.Replan(true), TrackSwitching.decide(TrackRequest.Subtitle(embeddedText.id), plain, part, PlayerTracks.None, true))
        assertEquals(TrackSwitch.Replan(true), TrackSwitching.decide(TrackRequest.Subtitle(embeddedPgs.id), plain, part, PlayerTracks.None, true))
        val sidecarOnly = PlayerTracks(emptyList(), listOf(option(TrackType.Subtitle, 1, sidecar = externalSrt.id)))
        assertEquals(
            TrackSwitch.Native(PlayerTrackAction.Select(sidecarOnly.subtitles.single())),
            TrackSwitching.decide(TrackRequest.Subtitle(externalSrt.id), plain, part, sidecarOnly, true),
        )
        // A burned track must leave the picture before the file can show.
        assertEquals(TrackSwitch.Replan(false), TrackSwitching.decide(TrackRequest.Subtitle(externalSrt.id), Transport.Transcode(embeddedPgs.id), part, sidecarOnly, true))
    }

    @Test
    fun `on direct play, decodable embedded tracks switch in the player and undecodable subtitles are burned`() {
        assertEquals(
            TrackSwitch.Native(PlayerTrackAction.Select(directTracks.audio[1])),
            TrackSwitching.decide(TrackRequest.Audio(commentary.id), Transport.Direct, part, directTracks, true),
        )
        assertEquals(
            TrackSwitch.Native(PlayerTrackAction.Select(directTracks.subtitles[1])),
            TrackSwitching.decide(TrackRequest.Subtitle(embeddedPgs.id), Transport.Direct, part, directTracks, true),
        )
        assertEquals(
            TrackSwitch.Native(PlayerTrackAction.Select(directTracks.subtitles[2])),
            TrackSwitching.decide(TrackRequest.Subtitle(externalSrt.id), Transport.Direct, part, directTracks, true),
        )
        val noPgs = directTracks.copy(subtitles = directTracks.subtitles.mapIndexed { i, it -> if (i == 1) it.copy(supported = false) else it })
        assertEquals(TrackSwitch.Replan(true), TrackSwitching.decide(TrackRequest.Subtitle(embeddedPgs.id), Transport.Direct, part, noPgs, true))
        val noCommentary = directTracks.copy(audio = directTracks.audio.mapIndexed { i, it -> if (i == 1) it.copy(supported = false) else it })
        assertTrue(TrackSwitching.decide(TrackRequest.Audio(commentary.id), Transport.Direct, part, noCommentary, true) is TrackSwitch.Replan)
    }

    @Test
    fun `embedded tracks match by order, or by a unique language when the player skipped one`() {
        assertEquals(directTracks.subtitles[0], TrackSwitching.match(embeddedText, part, directTracks))
        val skipped = directTracks.copy(subtitles = listOf(directTracks.subtitles[1], directTracks.subtitles[2]).map { if (it.embeddedIndex != null) it.copy(embeddedIndex = 0) else it })
        assertEquals(skipped.subtitles[0], TrackSwitching.match(embeddedPgs, part, skipped))
        assertNull(TrackSwitching.match(embeddedText, part, skipped))
    }

    @Test
    fun `a fresh stream re-selects the part's tracks in the player, or hides files under burned subtitles`() {
        val item = movie(audio = commentary.id, subtitle = embeddedPgs.id)
        assertEquals(
            listOf(PlayerTrackAction.Select(directTracks.audio[1]), PlayerTrackAction.Select(directTracks.subtitles[1])),
            TrackSwitching.onLoad(Transport.Direct, item.firstPart, directTracks).overrides,
        )
        val files = PlayerTracks(listOf(option(TrackType.Audio, 0, selected = true)), listOf(option(TrackType.Subtitle, 1, selected = true, sidecar = externalSrt.id)))
        assertEquals(listOf(PlayerTrackAction.DisableSubtitles), TrackSwitching.onLoad(Transport.Transcode(embeddedPgs.id), item.firstPart, files).overrides)
        assertEquals(listOf(PlayerTrackAction.DisableSubtitles), TrackSwitching.onLoad(Transport.Transcode(null), movie().firstPart, files).overrides)
        val unselected = files.copy(subtitles = files.subtitles.map { it.copy(selected = false) })
        assertEquals(
            listOf(PlayerTrackAction.Select(unselected.subtitles.single())),
            TrackSwitching.onLoad(Transport.Transcode(null), movie(subtitle = externalSrt.id).firstPart, unselected).overrides,
        )
        assertEquals(emptyList<PlayerTrackAction>(), TrackSwitching.onLoad(Transport.Fixed, item.firstPart, directTracks).overrides)
    }

    @Test
    fun `a DTS pick on direct play uses the planner codec rule even if the player lists the track`() {
        val dts = bilingual.copy(streams = bilingual.streams.map { if (it.id == 7L) it.copy(codec = "dts") else it })
        assertEquals(
            TrackSwitch.Replan(burnSubtitles = false, transcodeAudioId = 7),
            TrackSwitching.decide(TrackRequest.Audio(7), Transport.Direct, dts, directTracks, canReplan = true),
        )
    }

    @Test
    fun `missing or rejected French needs an audio transcode only on direct play`() {
        val missing = rejectedFrench.copy(audio = rejectedFrench.audio.take(1))
        for (tracks in listOf(rejectedFrench, missing)) {
            val load = TrackSwitching.onLoad(Transport.Direct, bilingual, tracks)
            assertEquals(7L, load.audioTranscodeRequired)
            assertTrue(load.overrides.isEmpty())
            assertEquals(5L, TrackSwitching.playingAudioId(bilingual, tracks))
            assertNull(TrackSwitching.onLoad(Transport.Transcode(null), bilingual, tracks).audioTranscodeRequired)
            assertNull(TrackSwitching.onLoad(Transport.Fixed, bilingual, tracks).audioTranscodeRequired)
            val direct = TrackMenu.of(bilingual, tracks, Transport.Direct)
            assertEquals(TrackRequest.Audio(5), direct.audio.single { it.selected }.request)
            val hls = TrackMenu.of(bilingual, tracks, Transport.Transcode(null))
            assertEquals(TrackRequest.Audio(7), hls.audio.single { it.selected }.request)
        }
        val ambiguous = missing.copy(audio = missing.audio.map { it.copy(language = null) })
        assertTrue(TrackMenu.of(bilingual, ambiguous, Transport.Direct).audio.none { it.selected })
    }

    @Test
    fun `direct play reports a selected embedded subtitle only when the player has no decodable track for it`() {
        val noPgs = directTracks.copy(subtitles = directTracks.subtitles.mapIndexed { i, it -> if (i == 1) it.copy(supported = false) else it })
        val pgs = movie(subtitle = embeddedPgs.id).firstPart
        assertEquals(embeddedPgs.id, TrackSwitching.undecodableSubtitle(Transport.Direct, pgs, noPgs))
        val unlisted = directTracks.copy(subtitles = listOf(directTracks.subtitles[0], directTracks.subtitles[2]))
        assertEquals(embeddedPgs.id, TrackSwitching.undecodableSubtitle(Transport.Direct, pgs, unlisted))
        assertNull(TrackSwitching.undecodableSubtitle(Transport.Direct, pgs, directTracks))
        assertNull(TrackSwitching.undecodableSubtitle(Transport.Transcode(null), pgs, noPgs))
        assertNull(TrackSwitching.undecodableSubtitle(Transport.Direct, movie().firstPart, noPgs))
        // Files are the planner's call: it burns those the player cannot side-load.
        assertNull(TrackSwitching.undecodableSubtitle(Transport.Direct, movie(subtitle = externalSup.id, media = partWithSup).firstPart, directTracks))
    }

    @Test
    fun `the sheet lists plex streams when the item has them and decodable player tracks otherwise`() {
        val menu = TrackMenu.of(movie(subtitle = embeddedText.id).firstPart, PlayerTracks.None)
        assertEquals(listOf(TrackRequest.Audio(english.id), TrackRequest.Audio(commentary.id)), menu.audio.map { it.request })
        assertEquals(listOf(true, false), menu.audio.map { it.selected })
        assertEquals(listOf(21L, 22L, 23L).map(TrackRequest::Subtitle), menu.subtitles.map { it.request })
        assertEquals(listOf(true, false, false), menu.subtitles.map { it.selected })
        val bare = TrackMenu.of(null, directTracks.copy(audio = directTracks.audio + option(TrackType.Audio, 9, supported = false)))
        assertEquals(2, bare.audio.size)
        assertTrue(bare.audio.all { it.request is TrackRequest.Player })
        assertTrue(bare.subtitlesOff)
    }
}

class CueLayoutTest {
    private val portrait = CueLayout.videoFrame(1080f, 2340f, 16f / 9)

    private fun assertRect(expected: CueRect, actual: CueRect) {
        assertEquals(expected.left, actual.left, 0.01f)
        assertEquals(expected.top, actual.top, 0.01f)
        assertEquals(expected.width, actual.width, 0.01f)
        assertEquals(expected.height, actual.height, 0.01f)
    }

    @Test
    fun `the video frame is the aspect-fitted box the surface draws into`() {
        assertRect(CueRect(0f, (2340f - 607.5f) / 2, 1080f, 607.5f), portrait)
        assertRect(CueRect(420f, 0f, 1440f, 1080f), CueLayout.videoFrame(2280f, 1080f, 4f / 3))
        assertRect(CueRect(0f, 0f, 100f, 50f), CueLayout.videoFrame(100f, 50f, null))
    }

    @Test
    fun `an image cue scales with the video frame where the cue places it`() {
        val pgs = CueGeometry(position = 0.25f, positionAnchor = CueAnchor.Start, line = 0.8f, lineAnchor = CueAnchor.Start, width = 0.5f, height = 0.1f)
        val rect = CueLayout.place(pgs, bitmapWidth = 960, bitmapHeight = 108, frame = portrait, bottomInset = 0f)
        assertEquals(270f, rect.left, 0.01f)
        assertEquals(portrait.top + 486f, rect.top, 0.01f)
        assertEquals(540f, rect.width, 0.01f)
        assertEquals(60.75f, rect.height, 0.01f)
    }

    @Test
    fun `an image cue without geometry sits bottom-center, capped inside the frame`() {
        val rect = CueLayout.place(CueGeometry(), bitmapWidth = 1920, bitmapHeight = 200, frame = portrait, bottomInset = 24f)
        assertEquals(1080f, rect.width, 0.01f)
        assertEquals(112.5f, rect.height, 0.01f)
        assertEquals(0f, rect.left, 0.01f)
        assertEquals(portrait.top + portrait.height - 112.5f - 24f, rect.top, 0.01f)
        val tall = CueLayout.place(CueGeometry(), bitmapWidth = 400, bitmapHeight = 400, frame = portrait, bottomInset = 0f)
        assertEquals(portrait.height / 3, tall.height, 0.01f)
        assertEquals((1080f - tall.width) / 2, tall.left, 0.01f)
    }

    @Test
    fun `an oversized or misplaced cue is shrunk and clamped into the frame`() {
        val rect = CueLayout.place(CueGeometry(position = 0.9f, positionAnchor = CueAnchor.Start, line = 0.95f, width = 2f), 400, 100, portrait, 0f)
        assertEquals(1080f, rect.width, 0.01f)
        assertEquals(0f, rect.left, 0.01f)
        assertTrue(rect.top + rect.height <= portrait.top + portrait.height + 0.01f)
    }
}

class StreamFailureTest {
    @Test
    fun `a decoder failure names the renderer that failed`() {
        val codes = listOf(
            PlaybackException.ERROR_CODE_DECODER_INIT_FAILED,
            PlaybackException.ERROR_CODE_DECODER_QUERY_FAILED,
            PlaybackException.ERROR_CODE_DECODING_FAILED,
            PlaybackException.ERROR_CODE_DECODING_FORMAT_EXCEEDS_CAPABILITIES,
            PlaybackException.ERROR_CODE_DECODING_FORMAT_UNSUPPORTED,
        )
        for (code in codes) {
            assertEquals(PlaybackFault.VideoDecoder, StreamFailure.fault(code, C.TRACK_TYPE_VIDEO))
            assertEquals(PlaybackFault.AudioDecoder, StreamFailure.fault(code, C.TRACK_TYPE_AUDIO))
            assertEquals(PlaybackFault.Other, StreamFailure.fault(code, C.TRACK_TYPE_TEXT))
        }
    }

    @Test
    fun `an unreadable file is told apart from a lost connection`() {
        assertEquals(PlaybackFault.File, StreamFailure.fault(PlaybackException.ERROR_CODE_PARSING_CONTAINER_MALFORMED, null))
        assertEquals(PlaybackFault.File, StreamFailure.fault(PlaybackException.ERROR_CODE_PARSING_CONTAINER_UNSUPPORTED, null))
        assertEquals(PlaybackFault.File, StreamFailure.fault(PlaybackException.ERROR_CODE_IO_READ_POSITION_OUT_OF_RANGE, null))
        assertEquals(PlaybackFault.Connection, StreamFailure.fault(PlaybackException.ERROR_CODE_IO_NETWORK_CONNECTION_FAILED, null))
        assertEquals(PlaybackFault.Connection, StreamFailure.fault(PlaybackException.ERROR_CODE_IO_BAD_HTTP_STATUS, null))
        assertEquals(PlaybackFault.Other, StreamFailure.fault(PlaybackException.ERROR_CODE_UNSPECIFIED, null))
    }
}

private class FakeEngine : PlaybackEngine {
    data class Load(val entry: QueueEntry, val startMs: Long, val autoPlay: Boolean)

    override val status = MutableStateFlow<PlaybackStatus>(PlaybackStatus.Idle)
    override val tracks = MutableStateFlow(PlayerTracks.None)
    override val failures = MutableSharedFlow<StreamFailure>(extraBufferCapacity = 1)
    val loads = mutableListOf<Load>()
    var rejectLoad = false
    var onLoad: () -> Unit = {}
    val actions = mutableListOf<PlayerTrackAction>()

    override fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean) {
        check(!rejectLoad) { "Player unavailable" }
        onLoad()
        loads += Load(queue[startIndex], startMs, autoPlay)
        tracks.value = PlayerTracks.None
    }

    override fun selectTrack(option: TrackOption) {
        actions += PlayerTrackAction.Select(option)
    }

    override fun disableSubtitles() {
        actions += PlayerTrackAction.DisableSubtitles
    }

    override fun play() = Unit
    override fun pause() = Unit
    override fun seekTo(positionMs: Long) = Unit
    override fun setRate(rate: Double) = Unit
    override fun skipNext() = Unit
    override fun skipPrevious() = Unit
    override fun stop() = Unit

    @Composable
    override fun VideoSurface(modifier: Modifier) = Unit
}

@OptIn(ExperimentalCoroutinesApi::class)
class TrackSwitcherTest {
    private val identity = ClientIdentity("client")
    private val nowPlaying = NowPlaying("1", "Heat", null, null, MediaTrack.Video, live = false)

    private class Rig(val server: VerifiedServer, val engine: FakeEngine, val sessions: TranscodeSessions, val switcher: TrackSwitcher)

    /**
     * Plays [item] at [quality] from 10:00 (paused unless [playing]) with session `s-1`, then runs
     * [body]; later plans get `s-2`, `s-3`... Transcode stops finish before the rig is torn down.
     */
    private suspend fun TestScope.rig(
        pms: MockWebServer,
        item: MediaItem,
        quality: PlaybackQuality,
        burn: Boolean = false,
        playing: Boolean = true,
        planDispatcher: CoroutineDispatcher = StandardTestDispatcher(testScheduler),
        onNotice: (String) -> Unit = { error("Unexpected playback notice: $it") },
        online: () -> Boolean = { true },
        decoders: DecoderSupport = DecoderSupport { _, _, _ -> true },
        body: suspend Rig.() -> Unit,
    ) {
        val test = this
        val server = VerifiedServer("Den", "a", pms.url("/").toString().trimEnd('/'), "token-a", local = true, relay = false)
        val library = LibraryClient(PlexHttp(OkHttpClient(), identity))
        coroutineScope {
            val sessions = TranscodeSessions(library, this)
            val ids = generateSequence(1) { it + 1 }.map { "s-$it" }.iterator()
            val engine = FakeEngine()
            val switcher = TrackSwitcher(
                identity, library, sessions, engine, decoders, test.backgroundScope, onNotice,
                isOnline = online,
                newSession = { ids.next() }, clock = { 0L }, planDispatcher = planDispatcher,
            )
            val intent = when (val planned = PlaybackPlanner.plan(identity, server, item, decoders, 0, Viewport(1f, 1f), quality, burn, newSession = { ids.next() })) {
                is PlexResult.Ok -> planned.value
                is PlexResult.Err -> throw AssertionError("expected a plan, got ${planned.error}")
            }
            val entry = QueueEntry(intent, nowPlaying)
            sessions.replace(server, listOf(entry), 0)
            engine.status.value = PlaybackStatus.Active(nowPlaying, 600_000, 6_000_000, paused = !playing, buffering = false, rate = 1f, hasNext = false, sampledAtMs = 0)
            switcher.track(VideoPlayback(server, item, entry, quality))
            Rig(server, engine, sessions, switcher).body()
        }
    }

    private fun MockWebServer.ok(count: Int) = repeat(count) { enqueue(MockResponse.Builder().code(200).build()) }

    private fun MockWebServer.next(): RecordedRequest = checkNotNull(takeRequest(5, TimeUnit.SECONDS)) { "expected another request to the server" }

    private val FakeEngine.Load.hls: PlaybackIntent.Hls get() = entry.intent as? PlaybackIntent.Hls ?: throw AssertionError("expected HLS, got ${entry.intent}")

    private fun FakeEngine.Load.assertAudioTranscode() {
        val query = hls.url.toHttpUrl()
        assertEquals("0", query.queryParameter("directPlay"))
        assertEquals("1", query.queryParameter("directStream"))
        assertEquals(listOf("0"), query.queryParameterValues("directStreamAudio"))
        assertNull(query.queryParameter("maxVideoBitrate"))
        assertEquals(600_000L, startMs)
    }

    @Test
    fun `an AAC-only device keeps transcoding EAC3 through quality changes and subtitle burn until AAC is selected`() = runTest {
        val aacOnly = object : DecoderSupport {
            override fun supportsAudio(codec: String) = codec == "aac"
            override fun canDirectPlay(track: MediaTrack, container: String, media: MediaInfo) = media.audioCodec == "aac"
        }
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(8)
            rig(pms, movie(), PlaybackQuality.Original, decoders = aacOnly) {
                assertEquals(Transport.Transcode(null), switcher.video.value?.transport)
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                val capped = engine.loads.single().hls.url.toHttpUrl()
                assertEquals("0", capped.queryParameter("directPlay"))
                assertEquals(listOf("0"), capped.queryParameterValues("directStreamAudio"))
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                engine.loads.last().assertAudioTranscode()

                assertNull(switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true))
                val burned = engine.loads.last().hls.url.toHttpUrl()
                assertEquals("burn", burned.queryParameter("subtitles"))
                assertEquals(listOf("0"), burned.queryParameterValues("directStreamAudio"))

                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = true))
                assertEquals(listOf("1"), engine.loads.last().hls.url.toHttpUrl().queryParameterValues("directStreamAudio"))
                assertNull(switcher.select(TrackRequest.SubtitlesOff, online = true))
                assertTrue(engine.loads.last().entry.intent is PlaybackIntent.Direct)
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertEquals(listOf("1"), engine.loads.last().hls.url.toHttpUrl().queryParameterValues("directStreamAudio"))
            }
        }
    }

    @Test
    fun `Media3 rejecting default French falls back once and remembers only that stream at Original`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            rig(pms, movie(audio = null, media = bilingual), PlaybackQuality.Original) {
                assertEquals(Transport.Direct, switcher.video.value?.transport)
                engine.tracks.value = rejectedFrench
                runCurrent()
                engine.loads.single().assertAudioTranscode()
                assertEquals(7L, switcher.video.value?.selection?.audioStreamId)
                assertTrue(engine.actions.isEmpty())
                engine.tracks.value = rejectedFrench
                runCurrent()
                assertEquals(1, engine.loads.size)
                assertNull(switcher.changeQuality(PlaybackQuality.P720, true))
                assertNull(switcher.changeQuality(PlaybackQuality.Original, true))
                engine.loads[2].assertAudioTranscode()
                assertNull(switcher.select(TrackRequest.Audio(5), true))
                assertTrue(engine.loads[3].entry.intent is PlaybackIntent.Direct)
                assertEquals(5L, switcher.video.value?.selection?.audioStreamId)
            }
            assertEquals(listOf("5" to "0"), pms.writes())
        }
    }

    @Test
    fun `missing French reconciles a local pick with Plex before planning an audio transcode`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(1)
            val pending = CompletableDeferred<Runnable>()
            val planner = Executor { pending.complete(it) }.asCoroutineDispatcher()
            rig(pms, movie(audio = 5, media = bilingual), PlaybackQuality.Original, planDispatcher = planner) {
                // The local choice changes before the on-load job sees the final Media3 groups.
                engine.tracks.value = directTracks
                assertNull(switcher.select(TrackRequest.Audio(7), false))
                engine.tracks.value = rejectedFrench.copy(audio = rejectedFrench.audio.take(1))
                val plan = pending.await()
                assertEquals(listOf("7" to "0"), pms.writes())
                assertTrue(engine.loads.isEmpty())
                plan.run()
                runCurrent()
                engine.loads.single().assertAudioTranscode()
                assertEquals(7L, switcher.video.value?.selection?.audioStreamId)
                engine.tracks.value = rejectedFrench
                runCurrent()
                assertEquals(1, engine.loads.size)
                assertEquals(1, pms.requestCount)
            }
        }
    }

    @Test
    fun `offline audio fallback reports the failure and keeps English selected without contacting Plex`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val notices = mutableListOf<String>()
            rig(pms, movie(audio = null, media = bilingual), PlaybackQuality.Original, online = { false }, onNotice = { notices.add(it) }) {
                engine.tracks.value = rejectedFrench
                runCurrent()
                assertTrue(notices.single().contains("audio"))
                assertTrue(notices.single().contains("once you are connected"))
                assertTrue(engine.loads.isEmpty())
                assertEquals(5L, switcher.video.value?.selection?.audioStreamId)
                assertEquals(0, pms.requestCount)
            }
        }
    }

    @Test
    fun `a failed French sync shows the playing English track and allows an explicit retry`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(503, 200)
            val notice = CompletableDeferred<String>()
            rig(pms, movie(audio = 5, media = bilingual), PlaybackQuality.Original, onNotice = { notice.complete(it) }) {
                engine.tracks.value = directTracks
                assertNull(switcher.select(TrackRequest.Audio(7), false))
                engine.tracks.value = rejectedFrench
                val message = notice.await()
                assertTrue(message.contains("audio"))
                assertTrue(message.contains("retry"))
                assertTrue(message.contains("answers, but only with an error"))
                val current = checkNotNull(switcher.video.value)
                assertEquals(Transport.Direct, current.transport)
                assertEquals(5L, current.selection.audioStreamId)
                val menu = TrackMenu.of(current.item.firstPart, engine.tracks.value, current.transport)
                assertEquals(TrackRequest.Audio(5), menu.audio.single { it.selected }.request)
                assertTrue(engine.loads.isEmpty())
                assertNull(switcher.select(TrackRequest.Audio(7), true))
                engine.loads.single().assertAudioTranscode()
                assertEquals(7L, switcher.video.value?.selection?.audioStreamId)
            }
            assertEquals(listOf("7" to "0", "7" to "0"), pms.writes())
        }
    }

    @Test
    fun `selecting unsupported French saves it before HLS and English resumes direct play`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            rig(pms, movie(audio = 5, media = bilingual), PlaybackQuality.Original) {
                engine.tracks.value = rejectedFrench
                runCurrent()
                assertEquals(TrackSwitching.NEEDS_SERVER, switcher.select(TrackRequest.Audio(7), false))
                assertEquals(5L, switcher.video.value?.selection?.audioStreamId)
                engine.onLoad = { assertEquals("7", pms.next().url.queryParameter("audioStreamID")) }
                assertNull(switcher.select(TrackRequest.Audio(7), true))
                engine.loads.single().assertAudioTranscode()
                engine.onLoad = {}
                assertNull(switcher.select(TrackRequest.Audio(5), true))
                assertTrue(engine.loads.last().entry.intent is PlaybackIntent.Direct)
            }
            assertEquals("5", pms.next().url.queryParameter("audioStreamID"))
            assertEquals("s-1", pms.next().url.queryParameter("session"))
        }
    }

    /** The loaded stream stops with [fault], as the service reports it. */
    private fun Rig.fail(scope: TestScope, fault: PlaybackFault) {
        scope.runCurrent()
        val url = when (val intent = switcher.video.value?.entry?.intent) {
            is PlaybackIntent.Direct -> intent.url
            is PlaybackIntent.Hls -> intent.url
            else -> throw AssertionError("expected a video, got $intent")
        }
        assertTrue(engine.failures.tryEmit(StreamFailure(url, fault)))
        scope.runCurrent()
    }

    @Test
    fun `a video this device fails to decode is converted once at the same place, still paused`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            rig(pms, movie(), PlaybackQuality.Original, playing = false) {
                val item = switcher.video.value?.item
                fail(this@runTest, PlaybackFault.VideoDecoder)
                val load = engine.loads.single()
                assertEquals("0", load.hls.url.toHttpUrl().queryParameter("directStream"))
                assertEquals("1", load.hls.url.toHttpUrl().queryParameter("directStreamAudio"))
                assertEquals(600_000L, load.startMs)
                assertFalse(load.autoPlay)
                assertEquals(item, switcher.video.value?.item)

                fail(this@runTest, PlaybackFault.VideoDecoder)
                assertEquals(1, engine.loads.size)

                // Later plans of this item never go back to the file that failed.
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                assertEquals("0", engine.loads.last().hls.url.toHttpUrl().queryParameter("directStream"))
            }
            assertTrue(pms.writes().isEmpty())
        }
    }

    @Test
    fun `a video the server only copied is converted when this device fails to decode it`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            val hevc = movie().let { it.copy(media = listOf(it.media.single().copy(videoCodec = "hevc"))) }
            rig(pms, hevc, PlaybackQuality.Original, decoders = { _, _, _ -> false }) {
                assertEquals(true, (switcher.video.value?.entry?.intent as? PlaybackIntent.Hls)?.copiesVideo)
                repeat(2) { fail(this@runTest, PlaybackFault.VideoDecoder) }
                val query = engine.loads.single().hls.url.toHttpUrl()
                assertEquals("0", query.queryParameter("directStream"))
                assertNull(query.queryParameter("X-Plex-Client-Profile-Extra"))
                assertEquals(600_000L, engine.loads.single().startMs)
            }
        }
    }

    @Test
    fun `an unreadable file keeps its picture, and a failed audio track converts only that track`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(6)
            rig(pms, movie(), PlaybackQuality.Original) {
                fail(this@runTest, PlaybackFault.File)
                val query = engine.loads.single().hls.url.toHttpUrl()
                assertEquals("1", query.queryParameter("directStream"))
                assertNull(query.queryParameter("directStreamAudio"))
                assertTrue(engine.loads.single().autoPlay)
            }
            rig(pms, movie(), PlaybackQuality.Original) {
                fail(this@runTest, PlaybackFault.AudioDecoder)
                engine.loads.single().assertAudioTranscode()
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = true))
                assertTrue(engine.loads.last().entry.intent is PlaybackIntent.Direct)

                // The player still lists the failed track as playable, but it must not switch to it in place.
                engine.tracks.value = directTracks
                assertNull(switcher.select(TrackRequest.Audio(english.id), online = true))
                assertEquals(3, engine.loads.size)
                engine.loads.last().assertAudioTranscode()
            }
        }
    }

    @Test
    fun `a dropped connection, another stream's failure, a download and an offline device keep the player's error`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            var online = true
            rig(pms, movie(), PlaybackQuality.Original, online = { online }) {
                fail(this@runTest, PlaybackFault.Connection)
                engine.failures.tryEmit(StreamFailure("https://pms.example/other.mkv", PlaybackFault.VideoDecoder))
                runCurrent()
                online = false
                fail(this@runTest, PlaybackFault.VideoDecoder)
                assertTrue(engine.loads.isEmpty())

                // An attempt that never started is not used up.
                online = true
                val streamed = checkNotNull(switcher.video.value)
                fail(this@runTest, PlaybackFault.VideoDecoder)
                assertEquals(1, engine.loads.size)

                switcher.track(streamed.copy(server = null, entry = streamed.entry.copy(nowPlaying = nowPlaying.copy(local = true))))
                fail(this@runTest, PlaybackFault.VideoDecoder)
                assertEquals(1, engine.loads.size)
            }
            assertEquals(0, pms.writes().size)
        }
    }

    @Test
    fun `a failed file whose replacement cannot load can be tried again`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.rejectLoad = true
                fail(this@runTest, PlaybackFault.File)
                assertEquals(Transport.Direct, switcher.video.value?.transport)
                engine.rejectLoad = false
                fail(this@runTest, PlaybackFault.File)
                assertEquals(Transport.Transcode(null), switcher.video.value?.transport)
            }
        }
    }

    @Test
    fun `turning burned subtitles off saves stream 0, stops the session and returns to direct play`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            // An image subtitle this device could not render, burned in at Original quality.
            rig(pms, movie(subtitle = embeddedPgs.id), PlaybackQuality.Original, burn = true) {
                assertEquals(Transport.Transcode(embeddedPgs.id), switcher.video.value?.transport)
                assertNull(switcher.select(TrackRequest.SubtitlesOff, online = true))
                val load = engine.loads.single()
                assertTrue(load.entry.intent is PlaybackIntent.Direct)
                assertEquals(600_000L, load.startMs)
                assertTrue(load.autoPlay)
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
            }
            val put = pms.next()
            assertEquals("PUT", put.method)
            assertEquals("/library/parts/77", put.url.encodedPath)
            assertEquals("0", put.url.queryParameter("subtitleStreamID"))
            assertEquals("token-a", put.headers["X-Plex-Token"])
            val stop = pms.next()
            assertEquals("/video/:/transcode/universal/stop", stop.url.encodedPath)
            assertEquals("s-1", stop.url.queryParameter("session"))
            assertEquals(2, pms.requestCount)
        }
    }

    @Test
    fun `turning burned subtitles off on a capped transcode re-plans without burning`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720) {
                assertNull(switcher.select(TrackRequest.SubtitlesOff, online = true))
                val hls = engine.loads.single().hls
                assertEquals("none", hls.url.toHttpUrl().queryParameter("subtitles"))
                assertEquals("s-2", hls.transcodeSession)
                assertNull(hls.burnedSubtitleStreamId)
                assertEquals(Transport.Transcode(null), switcher.video.value?.transport)
            }
            assertEquals("0", pms.next().url.queryParameter("subtitleStreamID"))
            assertEquals("s-1", pms.next().url.queryParameter("session"))
        }
    }

    @Test
    fun `switching audio or an embedded subtitle while transcoding saves it, then re-plans with a fresh session`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            rig(pms, movie(), PlaybackQuality.P720, playing = false) {
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = true))
                assertEquals("s-2", engine.loads[0].hls.transcodeSession)
                assertEquals("none", engine.loads[0].hls.url.toHttpUrl().queryParameter("subtitles"))
                assertFalse(engine.loads[0].autoPlay)
                assertNull(switcher.select(TrackRequest.Subtitle(embeddedText.id), online = true))
                val burned = engine.loads[1].hls
                assertEquals("s-3", burned.transcodeSession)
                assertEquals("burn", burned.url.toHttpUrl().queryParameter("subtitles"))
                assertEquals("100", burned.url.toHttpUrl().queryParameter("subtitleSize"))
                assertEquals(embeddedText.id, burned.burnedSubtitleStreamId)
                assertEquals(StreamSelection(commentary.id, embeddedText.id), switcher.video.value?.selection)
            }
            // Saves are ordered; each replaced session's stop may race the next save.
            val requests = List(4) { pms.next() }
            val (puts, stops) = requests.partition { it.method == "PUT" }
            assertEquals(listOf("12" to "0", "12" to "21"), puts.map { it.url.queryParameter("audioStreamID") to it.url.queryParameter("subtitleStreamID") })
            assertEquals(setOf("s-1", "s-2"), stops.map { it.url.queryParameter("session") }.toSet())
        }
    }

    @Test
    fun `a decodable track on direct play is saved and switches in the player without a reload`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(1)
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                engine.actions.clear()
                assertNull(switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true))
                assertEquals(listOf(PlayerTrackAction.Select(directTracks.subtitles[1])), engine.actions)
                assertTrue(engine.loads.isEmpty())
                assertEquals(embeddedPgs.id, switcher.video.value?.selection?.subtitleStreamId)
            }
            assertEquals("22", pms.next().url.queryParameter("subtitleStreamID"))
            assertEquals(1, pms.requestCount)
        }
    }

    @Test
    fun `changing quality keeps the chosen tracks, burned on a transcode and re-selected on direct play`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(1)
            rig(pms, movie(audio = commentary.id, subtitle = embeddedText.id), PlaybackQuality.Original) {
                assertNull(switcher.changeQuality(PlaybackQuality.P480, online = true))
                val capped = engine.loads[0].hls
                assertEquals("burn", capped.url.toHttpUrl().queryParameter("subtitles"))
                assertEquals(embeddedText.id, capped.burnedSubtitleStreamId)
                assertEquals("s-1", capped.transcodeSession)
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                assertTrue(engine.loads[1].entry.intent is PlaybackIntent.Direct)
                assertEquals(StreamSelection(commentary.id, embeddedText.id), switcher.video.value?.selection)
                engine.tracks.value = directTracks
                runCurrent()
                assertEquals(listOf(PlayerTrackAction.Select(directTracks.audio[1]), PlayerTrackAction.Select(directTracks.subtitles[0])), engine.actions)
            }
            // Quality changes save nothing; they only stop the session they replace.
            assertEquals("s-1", pms.next().url.queryParameter("session"))
            assertEquals(1, pms.requestCount)
        }
    }

    @Test
    fun `a failed save keeps the current stream and says so`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().code(500).build())
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720) {
                val message = switcher.select(TrackRequest.SubtitlesOff, online = true)
                assertTrue(message.orEmpty().contains("answers, but only with an error"))
                assertTrue(message.orEmpty().contains("track was not switched"))
                assertTrue(engine.loads.isEmpty())
                assertEquals(embeddedText.id, switcher.video.value?.selection?.subtitleStreamId)
            }
            assertEquals(1, pms.requestCount)
        }
    }

    private fun MockWebServer.respond(vararg codes: Int) {
        codes.forEach { enqueue(MockResponse.Builder().code(it).build()) }
    }

    private fun MockWebServer.writes() = List(requestCount) { next() }.filter { it.method == "PUT" }.map {
        it.url.queryParameter("audioStreamID") to it.url.queryParameter("subtitleStreamID")
    }

    @Test
    fun `selected audio beats the default in the picker, player and Plex saves`() =
        checkAudioSelection(selected = 7, default = 5, expectedIndex = 1)

    @Test
    fun `the second audio default is used in the picker, player and Plex saves`() =
        checkAudioSelection(default = 7, expectedIndex = 1)

    @Test
    fun `unflagged audio uses the first stream in the picker, player and Plex saves`() =
        checkAudioSelection(expectedIndex = 0)

    private fun checkAudioSelection(selected: Long? = null, default: Long? = null, expectedIndex: Int) = runTest {
        val audio = listOf(english.copy(id = 5), commentary.copy(id = 7)).map { it.copy(default = it.id == default) }
        val media = part.copy(streams = audio + embeddedText.copy(default = true))
        val item = movie(audio = selected, media = media)
        val expected = audio[expectedIndex].id
        val other = audio.single { it.id != expected }.id
        // Start Media3 on the other track so restoring even the first stream requires an override.
        val tracks = directTracks.copy(audio = directTracks.audio.mapIndexed { i, option -> option.copy(selected = i != expectedIndex) })
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            rig(pms, item, PlaybackQuality.Original) {
                assertEquals(StreamSelection(expected, null), switcher.video.value?.selection)
                val menu = TrackMenu.of(item.firstPart, tracks)
                assertEquals(audio.indices.map { it == expectedIndex }, menu.audio.map { it.selected })
                assertEquals(TrackRequest.Audio(expected), menu.audio[expectedIndex].request)
                assertTrue(menu.subtitlesOff)

                engine.tracks.value = tracks
                runCurrent()
                assertEquals(listOf(PlayerTrackAction.Select(tracks.audio[expectedIndex]), PlayerTrackAction.DisableSubtitles), engine.actions)

                // Lose the requested track during its PUT. Recovery must restore the original audio.
                val pick = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Audio(other), true) }
                engine.tracks.value = PlayerTracks.None
                assertTrue(pick.await().orEmpty().contains("still reading the audio tracks"))
                assertEquals(StreamSelection(expected, null), switcher.video.value?.selection)
                engine.tracks.value = tracks
                assertNull(switcher.select(TrackRequest.Subtitle(embeddedText.id), true))
            }
            assertEquals(listOf("$other" to "0", "$expected" to "0", "$expected" to "${embeddedText.id}"), pms.writes())
        }
    }

    /** PMS commits commentary, loses the response and stays unreachable until reconnected. */
    private class DroppedAudioSave : Dispatcher() {
        @Volatile var connected = true
        @Volatile var audio = english.id
            private set

        override fun dispatch(request: RecordedRequest): MockResponse {
            if (request.method == "PUT" && connected) {
                audio = checkNotNull(request.url.queryParameter("audioStreamID")).toLong()
                if (audio == commentary.id) connected = false
            }
            return if (connected) MockResponse.Builder().code(200).build()
            else MockResponse.Builder().onResponseStart(SocketEffect.CloseSocket()).build()
        }
    }

    @Test
    fun `returning to English offline after a lost save response reasserts English before 720p only once`() = runTest {
        MockWebServer().use { pms ->
            val plex = DroppedAudioSave()
            pms.dispatcher = plex
            pms.start()
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                switcher.select(TrackRequest.Audio(commentary.id), online = true)
                assertEquals(commentary.id, plex.audio)
                assertEquals(commentary.id, switcher.video.value?.selection?.audioStreamId)
                assertNull(switcher.select(TrackRequest.Audio(english.id), online = false))
                assertEquals(PlayerTrackAction.Select(directTracks.audio[0]), engine.actions.last())
                assertEquals(1, pms.requestCount)

                plex.connected = true
                engine.onLoad = { assertEquals(english.id, plex.audio) }
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertEquals("1280x720", engine.loads.single().hls.url.toHttpUrl().queryParameter("videoResolution"))
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                assertNull(switcher.changeQuality(PlaybackQuality.P480, online = true))
                assertEquals(PlaybackQuality.P480, switcher.video.value?.quality)
                assertEquals(english.id, plex.audio)
            }
            assertEquals(listOf("12" to "0", "11" to "0"), pms.writes())
        }
    }

    @Test
    fun `a lost audio save response keeps 720p until Plex accepts English before loading 480p`() = runTest {
        MockWebServer().use { pms ->
            val plex = DroppedAudioSave()
            pms.dispatcher = plex
            pms.start()
            rig(pms, movie(), PlaybackQuality.P720) {
                val original = checkNotNull(switcher.video.value)
                assertTrue(switcher.select(TrackRequest.Audio(commentary.id), online = true).orEmpty().contains("track was not switched"))
                assertEquals(commentary.id, plex.audio)
                assertEquals(original, switcher.video.value)
                assertEquals(1, pms.requestCount)

                assertTrue(switcher.changeQuality(PlaybackQuality.P480, online = true).orEmpty().contains("Quality is unchanged"))
                assertEquals(2, pms.requestCount)
                assertEquals(commentary.id, plex.audio)
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())

                plex.connected = true
                engine.onLoad = { assertEquals(english.id, plex.audio) }
                assertNull(switcher.changeQuality(PlaybackQuality.P480, online = true))
                assertEquals("720x480", engine.loads.single().hls.url.toHttpUrl().queryParameter("videoResolution"))
                assertEquals(PlaybackQuality.P480, switcher.video.value?.quality)
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                assertEquals(english.id, plex.audio)
            }
            assertEquals(listOf("12" to "0", "11" to "0", "11" to "0"), pms.writes())
        }
    }

    @Test
    fun `a connection lost during a native audio save is retried before loading 720p`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.enqueue(MockResponse.Builder().onResponseStart(SocketEffect.CloseSocket()).build())
            pms.ok(1)
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                engine.actions.clear()
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                val notice = switcher.select(TrackRequest.Audio(commentary.id), online = true)
                assertTrue(notice.orEmpty().contains("once you are connected"))
                assertEquals(listOf(PlayerTrackAction.Select(directTracks.audio[1])), engine.actions)
                assertEquals(StreamSelection(commentary.id, null), switcher.video.value?.selection)
                assertEquals(listOf("12" to "0"), pms.writes())

                // Keep the PUT response queued on the test dispatcher until we inspect the request.
                val quality = async(start = CoroutineStart.UNDISPATCHED) { switcher.changeQuality(PlaybackQuality.P720, true) }
                val retry = pms.next()
                assertEquals("PUT", retry.method)
                assertEquals("/library/parts/77", retry.url.encodedPath)
                assertEquals("12", retry.url.queryParameter("audioStreamID"))
                assertEquals("0", retry.url.queryParameter("subtitleStreamID"))
                assertTrue(engine.loads.isEmpty())
                assertNull(quality.await())
                assertEquals("1280x720", engine.loads.single().hls.url.toHttpUrl().queryParameter("videoResolution"))
                assertEquals(PlaybackQuality.P720, switcher.video.value?.quality)
                assertEquals(StreamSelection(commentary.id, null), switcher.video.value?.selection)
            }
            assertEquals(2, pms.requestCount)
        }
    }

    @Test
    fun `offline native audio stays on direct play until Plex accepts the change`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(503, 200)
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = false))
                assertEquals(PlayerTrackAction.Select(directTracks.audio[1]), engine.actions.last())
                val local = checkNotNull(switcher.video.value)
                assertEquals(Transport.Direct, local.transport)
                assertEquals(StreamSelection(commentary.id, null), local.selection)
                assertEquals(TrackSwitching.NEEDS_SERVER, switcher.changeQuality(PlaybackQuality.P720, false))
                assertEquals(0, pms.requestCount)
                assertTrue(switcher.changeQuality(PlaybackQuality.P720, true).orEmpty().contains("answers, but only with an error"))
                assertEquals(local, switcher.video.value)
                assertTrue(engine.loads.isEmpty())
                assertNull(switcher.changeQuality(PlaybackQuality.P720, true))
                assertEquals(PlaybackQuality.P720, switcher.video.value?.quality)
                assertEquals(local.selection, switcher.video.value?.selection)
                assertEquals(1, engine.loads.size)
            }
            assertEquals(listOf("12" to "0", "12" to "0"), pms.writes())
        }
    }

    @Test
    fun `720p needs no save for unchanged direct play with or without audio metadata`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            for (item in listOf(movie(), movie(media = part.copy(streams = emptyList())))) {
                rig(pms, item, PlaybackQuality.Original) {
                    assertEquals(Transport.Direct, switcher.video.value?.transport)
                    assertNull(switcher.changeQuality(PlaybackQuality.P720, true))
                    assertEquals("1280x720", engine.loads.single().hls.url.toHttpUrl().queryParameter("videoResolution"))
                    assertEquals(StreamSelection.of(item.firstPart), switcher.video.value?.selection)
                }
            }
            assertEquals(0, pms.requestCount)
        }
    }

    @Test
    fun `a superseded save lands, a queued pick is skipped and a failed newer save restores both playing tracks`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(200, 500, 200)
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720) {
                // Enter the PUT before the test scheduler can deliver its response.
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.SubtitlesOff, true) }
                val skipped = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Subtitle(embeddedPgs.id), true) }
                val failure = switcher.select(TrackRequest.Audio(commentary.id), true)
                assertNull(first.await())
                assertNull(skipped.await())
                assertTrue(failure.orEmpty().contains("answers, but only with an error"))
                assertEquals(StreamSelection(english.id, embeddedText.id), switcher.video.value?.selection)
                assertTrue(engine.loads.isEmpty())
            }
            assertEquals(listOf("11" to "0", "12" to "21", "11" to "21"), pms.writes())
        }
    }

    @Test
    fun `a save superseded during async planning is restored when the next save fails`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(200, 500, 200)
            val pending = CompletableDeferred<Runnable>()
            val planner = Executor { pending.complete(it) }.asCoroutineDispatcher()
            rig(pms, movie(), PlaybackQuality.P720, planDispatcher = planner) {
                val first = async { switcher.select(TrackRequest.Subtitle(embeddedPgs.id), true) }
                val plan = pending.await()
                val newer = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Audio(commentary.id), true) }
                assertEquals(1, pms.requestCount)
                plan.run()
                assertNull(first.await())
                assertTrue(newer.await().orEmpty().contains("answers, but only with an error"))
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                assertTrue(engine.loads.isEmpty())
            }
            assertEquals(listOf("11" to "22", "12" to "0", "11" to "0"), pms.writes())
        }
    }

    @Test
    fun `a failed direct play plan restores the burned track without replacing its session`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            val item = movie(subtitle = embeddedPgs.id, media = part.copy(key = "invalid"))
            rig(pms, item, PlaybackQuality.Original, burn = true) {
                val original = switcher.video.value
                val failure = switcher.select(TrackRequest.SubtitlesOff, true)
                assertTrue(failure.orEmpty().contains("does not work"))
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())
            }
            assertEquals(listOf("11" to "0", "11" to "22"), pms.writes())
        }
    }

    @Test
    fun `a rejected reload restores the playing pair and leaves the next quality change in sync`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            rig(pms, movie(), PlaybackQuality.P720) {
                val original = switcher.video.value
                engine.rejectLoad = true
                val failure = switcher.select(TrackRequest.Audio(commentary.id), true)
                assertTrue(failure.orEmpty().contains("player is unavailable"))
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())
                engine.rejectLoad = false
                assertNull(switcher.changeQuality(PlaybackQuality.Original, true))
                assertEquals(1, engine.loads.size)
            }
            assertEquals(listOf("12" to "0", "11" to "0"), pms.writes())
            assertEquals(3, pms.requestCount)
        }
    }

    @Test
    fun `quality supersedes a pending transcode pick and restores the committed tracks before planning`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            val pending = CompletableDeferred<Runnable>()
            val planner = Executor { pending.complete(it) }.asCoroutineDispatcher()
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720, planDispatcher = planner) {
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.SubtitlesOff, true) }
                val quality = async(start = CoroutineStart.UNDISPATCHED) { switcher.changeQuality(PlaybackQuality.P480, true) }
                val plan = pending.await()
                assertNull(first.await())
                assertEquals(listOf("11" to "0", "11" to "21"), pms.writes())
                assertTrue(engine.loads.isEmpty())
                plan.run()
                assertNull(quality.await())
                assertEquals(embeddedText.id, engine.loads.single().hls.burnedSubtitleStreamId)
                assertEquals(PlaybackQuality.P480, switcher.video.value?.quality)
            }
        }
    }

    @Test
    fun `the server hears of tracks from the settings only before it makes the stream`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(200)
            rig(pms, movie(audio = english.id), PlaybackQuality.Original) {
                val video = checkNotNull(switcher.video.value)
                val onServer = video.selection
                switcher.track(video.copy(item = video.item.withSelection(StreamSelection(commentary.id, null))), onServer)
                runCurrent()
                assertEquals("a video that plays as it is changes nothing on the server", 0, pms.requestCount)

                engine.onLoad = { assertEquals("saved before the server's stream loads", 1, pms.requestCount) }
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertEquals(StreamSelection(commentary.id, null), switcher.video.value?.selection)
            }
            assertEquals(listOf("12" to "0"), pms.writes())
        }
    }

    @Test
    fun `a stale write equal to the playing pair needs no restore and includes the default audio`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(200, 500, 200)
            val media = part.copy(streams = part.streams.map { if (it == commentary) it.copy(default = true) else it })
            rig(pms, movie(audio = 0, media = media), PlaybackQuality.P720) {
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.SubtitlesOff, true) }
                val failure = switcher.select(TrackRequest.Audio(english.id), true)
                assertNull(first.await())
                assertTrue(failure.orEmpty().contains("answers, but only with an error"))
                assertEquals(StreamSelection(commentary.id, null), switcher.video.value?.selection)
                assertTrue(engine.loads.isEmpty())
            }
            assertEquals(listOf("12" to "0", "11" to "0"), pms.writes())
        }
    }

    @Test
    fun `a native audio track disappearing during its save restores the playing pair`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                engine.actions.clear()
                val pick = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Audio(commentary.id), true) }
                engine.tracks.value = PlayerTracks.None
                assertTrue(pick.await().orEmpty().contains("still reading the audio tracks"))
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                assertTrue(engine.actions.isEmpty())
            }
            assertEquals(listOf("12" to "0", "11" to "0"), pms.writes())
        }
    }

    @Test
    fun `a rejected native save leaves the player and selection untouched`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(500)
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                engine.actions.clear()
                val failure = switcher.select(TrackRequest.Audio(commentary.id), true)
                assertTrue(failure.orEmpty().contains("answers, but only with an error"))
                assertEquals(StreamSelection(english.id, null), switcher.video.value?.selection)
                assertTrue(engine.actions.isEmpty())
            }
            assertEquals(listOf("12" to "0"), pms.writes())
        }
    }

    @Test
    fun `failed restore and quality reconciliation preserve playback until retry and a synced barrier writes nothing`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(200, 500, 502, 503, 200, 200, 200)
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720) {
                val original = switcher.video.value
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.SubtitlesOff, true) }
                val failedPick = switcher.select(TrackRequest.Audio(commentary.id), true).orEmpty()
                assertNull(first.await())
                assertEquals("the pick and its restore both failed: $failedPick", 2, failedPick.split("answers, but only with an error").size - 1)
                val failedQuality = switcher.changeQuality(PlaybackQuality.P480, true).orEmpty()
                assertTrue(failedQuality.contains("answers, but only with an error"))
                assertTrue(failedQuality.contains("try again", ignoreCase = true))
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())
                assertEquals(4, pms.requestCount)
                assertNull(switcher.changeQuality(PlaybackQuality.P480, true))
                assertEquals(PlaybackQuality.P480, switcher.video.value?.quality)
                assertEquals(embeddedText.id, engine.loads.single().hls.burnedSubtitleStreamId)
                assertNull(switcher.changeQuality(PlaybackQuality.Original, true))
                assertEquals(2, engine.loads.size)
            }
            assertEquals(listOf("11" to "0", "12" to "21", "11" to "21", "11" to "21", "11" to "21"), pms.writes())
        }
    }

    @Test
    fun `a late save and queued quality change cannot leak across playback sessions even with the same rating key`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            rig(pms, movie(), PlaybackQuality.Original) {
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Subtitle(embeddedPgs.id), true) }
                val stale = async(start = CoroutineStart.UNDISPATCHED) { switcher.changeQuality(PlaybackQuality.P480, true) }
                val next = movie(audio = commentary.id, media = part.copy(id = 88))
                switcher.track(checkNotNull(switcher.video.value).copy(item = next))
                assertNull(first.await())
                assertNull(stale.await())
                assertTrue(engine.loads.isEmpty())
                assertNull(switcher.changeQuality(PlaybackQuality.P720, true))
                assertEquals(StreamSelection(commentary.id, null), switcher.video.value?.selection)
                assertEquals(1, engine.loads.size)
            }
            assertEquals(listOf("11" to "22"), pms.writes())
        }
    }

    @Test
    fun `only the newest of overlapping picks re-plans`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(4)
            rig(pms, movie(), PlaybackQuality.P720) {
                val first = async(start = CoroutineStart.UNDISPATCHED) { switcher.select(TrackRequest.Audio(commentary.id), online = true) }
                assertNull(switcher.select(TrackRequest.Audio(english.id), online = true))
                assertNull(first.await())
                assertEquals(1, engine.loads.size)
                assertEquals("s-2", engine.loads.single().hls.transcodeSession)
                assertEquals(english.id, switcher.video.value?.selection?.audioStreamId)
            }
            assertEquals(3, pms.requestCount)
        }
    }

    @Test
    fun `without the server a re-plan is refused and nothing changes`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            rig(pms, movie(subtitle = embeddedText.id), PlaybackQuality.P720) {
                assertEquals(TrackSwitching.NEEDS_SERVER, switcher.select(TrackRequest.SubtitlesOff, online = false))
                assertEquals(TrackSwitching.NEEDS_SERVER, switcher.changeQuality(PlaybackQuality.Original, online = false))
                assertTrue(engine.loads.isEmpty())
            }
            assertEquals(0, pms.requestCount)
        }
    }

    @Test
    fun `a channel still tuning gives way to a movie, and a second tap does not tune again`() = runTest {
        val requests = PlaybackRequests(backgroundScope)
        val played = mutableListOf<String>()
        val tuner = CompletableDeferred<Unit>()
        var tunes = 0
        fun tune(number: String) = requests.open(Opening.Channel(EpgAiring(number, number, "News", 0, 1, onAir = true, partKey = null))) {
            tunes++
            tuner.await()
            played += number
        }
        tune("4")
        runCurrent()
        assertTrue(requests.opening.value is Opening.Channel)
        tune("4")
        tune("5")
        runCurrent()
        assertEquals("one tuner", 1, tunes)

        requests.open(Opening.Title("1")) { played += "Heat" }
        tuner.complete(Unit)
        runCurrent()
        assertEquals(listOf("Heat"), played)
        assertNull(requests.opening.value)
    }

    @Test
    fun `a title shows as opening until it plays, so a slow server does not look like nothing is playing`() = runTest {
        val requests = PlaybackRequests(backgroundScope)
        val metadata = CompletableDeferred<Unit>()
        requests.open(Opening.Title("1")) { metadata.await() }
        // The same title pressed twice: the first press ending must not end the second.
        requests.open(Opening.Title("1")) { metadata.await() }
        runCurrent()
        assertEquals(Opening.Title("1"), requests.opening.value)
        metadata.complete(Unit)
        runCurrent()
        assertNull(requests.opening.value)
    }

    @Test
    fun `returning to Original cancels a pending 720p request while its PUT drains`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val release = CountDownLatch(1)
            pms.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    release.await(5, TimeUnit.SECONDS)
                    return MockResponse.Builder().code(200).build()
                }
            }
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = false))
                val original = checkNotNull(switcher.video.value)
                coroutineScope {
                    val requests = PlaybackRequests(this)
                    fun pick(quality: PlaybackQuality) {
                        requests.changeQuality(original.quality, quality) {
                            assertNull(switcher.changeQuality(quality, online = true))
                        }
                    }
                    try {
                        pick(PlaybackQuality.P720)
                        runCurrent()
                        assertEquals("12", pms.next().url.queryParameter("audioStreamID"))
                        requests.changeQuality(original.quality, PlaybackQuality.P720) { error("Duplicate request") }
                        runCurrent()
                        pick(PlaybackQuality.Original)
                    } finally {
                        release.countDown()
                    }
                }
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())
                assertEquals(1, pms.requestCount)
            }
        }
    }

    @Test
    fun `a quality change waits for an in-flight direct play save, and only the newest one re-plans`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            val release = CountDownLatch(1)
            pms.dispatcher = object : Dispatcher() {
                override fun dispatch(request: RecordedRequest): MockResponse {
                    if (request.method == "PUT") release.await(5, TimeUnit.SECONDS)
                    return MockResponse.Builder().code(200).build()
                }
            }
            rig(pms, movie(), PlaybackQuality.Original) {
                engine.tracks.value = directTracks
                runCurrent()
                val pick = async { switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true) }
                runCurrent()
                // The in-place pick is waiting for its save to land.
                assertEquals("22", pms.next().url.queryParameter("subtitleStreamID"))
                val lower = async { switcher.changeQuality(PlaybackQuality.P720, online = true) }
                val lowest = async { switcher.changeQuality(PlaybackQuality.P480, online = true) }
                runCurrent()
                assertTrue("no transcode may start before the selection it reads is saved", engine.loads.isEmpty())
                release.countDown()
                assertNull(pick.await())
                assertNull(lower.await())
                assertNull(lowest.await())
                // The transcoder burns the subtitle that was just saved, at the newest quality only.
                val hls = engine.loads.single().hls
                assertEquals("720x480", hls.url.toHttpUrl().queryParameter("videoResolution"))
                assertEquals(embeddedPgs.id, hls.burnedSubtitleStreamId)
                assertEquals(PlaybackQuality.P480, switcher.video.value?.quality)
            }
            assertEquals(1, pms.requestCount)
        }
    }

    @Test
    fun `returning from 720p to Original keeps burning a subtitle the player could not render`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            rig(pms, movie(), PlaybackQuality.Original) {
                val noPgs = directTracks.copy(subtitles = directTracks.subtitles.mapIndexed { i, it -> if (i == 1) it.copy(supported = false) else it })
                engine.tracks.value = noPgs
                runCurrent()
                assertNull(switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true))
                assertEquals(Transport.Transcode(embeddedPgs.id), switcher.video.value?.transport)
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertEquals(embeddedPgs.id, engine.loads[1].hls.burnedSubtitleStreamId)
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                val original = engine.loads[2].hls
                assertEquals("burn", original.url.toHttpUrl().queryParameter("subtitles"))
                assertEquals(embeddedPgs.id, original.burnedSubtitleStreamId)
                assertNull(original.url.toHttpUrl().queryParameter("maxVideoBitrate"))
                assertEquals(Transport.Transcode(embeddedPgs.id), switcher.video.value?.transport)
            }
            val requests = List(3) { pms.next() }
            assertEquals("22", requests.single { it.method == "PUT" }.url.queryParameter("subtitleStreamID"))
            assertEquals(setOf("s-1", "s-2"), requests.filter { it.method != "PUT" }.map { it.url.queryParameter("session") }.toSet())
        }
    }

    @Test
    fun `an image subtitle file picked at 720p is burned, not dropped, when quality returns to Original`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(3)
            rig(pms, movie(media = partWithSup), PlaybackQuality.P720) {
                assertNull(switcher.select(TrackRequest.Subtitle(externalSup.id), online = true))
                assertEquals(externalSup.id, engine.loads[0].hls.burnedSubtitleStreamId)
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                val original = engine.loads[1].hls
                val query = original.url.toHttpUrl()
                assertEquals("burn", query.queryParameter("subtitles"))
                assertEquals("100", query.queryParameter("subtitleSize"))
                assertEquals("0", query.queryParameter("directPlay"))
                assertEquals("0", query.queryParameter("directStream"))
                assertNull(query.queryParameter("maxVideoBitrate"))
                assertEquals("s-3", original.transcodeSession)
                assertEquals(externalSup.id, original.burnedSubtitleStreamId)
                assertEquals(Transport.Transcode(externalSup.id), switcher.video.value?.transport)
                assertEquals(PlaybackQuality.Original, switcher.video.value?.quality)
            }
            val requests = List(3) { pms.next() }
            assertEquals("24", requests.single { it.method == "PUT" }.url.queryParameter("subtitleStreamID"))
            assertEquals(setOf("s-1", "s-2"), requests.filter { it.method != "PUT" }.map { it.url.queryParameter("session") }.toSet())
        }
    }

    @Test
    fun `a missing subtitle on load syncs the offline audio choice before planning a burn`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(1)
            val pending = CompletableDeferred<Runnable>()
            val planner = Executor { pending.complete(it) }.asCoroutineDispatcher()
            rig(pms, movie(subtitle = embeddedPgs.id), PlaybackQuality.Original, planDispatcher = planner) {
                // Select audio before the on-load job inspects the first published track groups.
                engine.tracks.value = directTracks.copy(subtitles = emptyList())
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = false))
                val plan = pending.await()
                assertEquals(listOf("12" to "22"), pms.writes())
                assertTrue(engine.loads.isEmpty())
                plan.run()
                runCurrent()
                assertEquals(embeddedPgs.id, engine.loads.single().hls.burnedSubtitleStreamId)
                assertEquals(StreamSelection(commentary.id, embeddedPgs.id), switcher.video.value?.selection)
                engine.tracks.value = directTracks
                runCurrent()
                assertEquals(1, engine.loads.size)
                assertEquals(1, pms.requestCount)
            }
        }
    }

    @Test
    fun `a failed on-load subtitle sync keeps direct play and offers a retry`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.respond(503, 200)
            val notice = CompletableDeferred<String>()
            rig(pms, movie(subtitle = embeddedPgs.id), PlaybackQuality.Original, onNotice = { notice.complete(it) }) {
                engine.tracks.value = directTracks.copy(subtitles = emptyList())
                assertNull(switcher.select(TrackRequest.Audio(commentary.id), online = false))
                val original = checkNotNull(switcher.video.value)
                val message = notice.await()
                assertTrue(message.contains("Subtitles"))
                assertTrue(message.contains("retry"))
                assertTrue(message.contains("answers, but only with an error"))
                assertEquals(original, switcher.video.value)
                assertTrue(engine.loads.isEmpty())

                assertNull(switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true))
                assertEquals(embeddedPgs.id, engine.loads.single().hls.burnedSubtitleStreamId)
            }
            assertEquals(listOf("12" to "22", "12" to "22"), pms.writes())
        }
    }

    @Test
    fun `an embedded subtitle picked at 720p falls back once to burning when direct play cannot decode it`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(5)
            rig(pms, movie(), PlaybackQuality.P720) {
                assertNull(switcher.select(TrackRequest.Subtitle(embeddedPgs.id), online = true))
                assertEquals(embeddedPgs.id, engine.loads[0].hls.burnedSubtitleStreamId)
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                assertTrue(engine.loads[1].entry.intent is PlaybackIntent.Direct)
                // The player lists the PGS track but cannot decode it.
                val noPgs = directTracks.copy(subtitles = directTracks.subtitles.mapIndexed { i, it -> if (i == 1) it.copy(supported = false) else it })
                engine.tracks.value = noPgs
                runCurrent()
                val burned = engine.loads[2]
                val query = burned.hls.url.toHttpUrl()
                assertEquals("burn", query.queryParameter("subtitles"))
                assertEquals("0", query.queryParameter("directPlay"))
                assertNull(query.queryParameter("maxVideoBitrate"))
                assertEquals(embeddedPgs.id, burned.hls.burnedSubtitleStreamId)
                assertEquals("s-3", burned.hls.transcodeSession)
                assertEquals(600_000L, burned.startMs)
                assertEquals(Transport.Transcode(embeddedPgs.id), switcher.video.value?.transport)
                // No player overrides were applied to the abandoned direct stream.
                assertTrue(engine.actions.isEmpty())
                // The burned stream's tracks never trigger another fallback.
                engine.tracks.value = noPgs
                runCurrent()
                assertEquals(3, engine.loads.size)
                // A later trip back to Original burns straight away instead of retrying direct play.
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                assertEquals(embeddedPgs.id, engine.loads[4].hls.burnedSubtitleStreamId)
                assertNull(engine.loads[4].hls.url.toHttpUrl().queryParameter("maxVideoBitrate"))
            }
            val requests = List(5) { pms.next() }
            assertEquals("22", requests.single { it.method == "PUT" }.url.queryParameter("subtitleStreamID"))
            assertEquals(setOf("s-1", "s-2", "s-3", "s-4"), requests.filter { it.method != "PUT" }.map { it.url.queryParameter("session") }.toSet())
        }
    }

    @Test
    fun `a subtitle burned at Original stays burned after a round trip through 720p`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            pms.ok(2)
            rig(pms, movie(subtitle = embeddedPgs.id), PlaybackQuality.Original, burn = true) {
                assertNull(switcher.changeQuality(PlaybackQuality.P720, online = true))
                assertNull(switcher.changeQuality(PlaybackQuality.Original, online = true))
                assertEquals(embeddedPgs.id, engine.loads[1].hls.burnedSubtitleStreamId)
                assertNull(engine.loads[1].hls.url.toHttpUrl().queryParameter("videoResolution"))
            }
            assertEquals(setOf("s-1", "s-2"), List(2) { pms.next().url.queryParameter("session") }.toSet())
        }
    }
}

class PlayerSkipTest {
    private val nowPlaying = NowPlaying("1", "Heat", null, null, MediaTrack.Video, live = false)
    private val status = PlaybackStatus.Active(nowPlaying, 600_000, 6_000_000, paused = false, buffering = false, rate = 1f, hasNext = false, sampledAtMs = 1_000)

    @Test
    fun `skips start from the projected playhead and clamp to the timeline`() {
        assertEquals(615_000L, status.skipTarget(Skip.Forward, nowMs = 6_000))
        assertEquals(595_000L, status.skipTarget(Skip.Back, nowMs = 6_000))
        assertEquals(590_000L, status.copy(paused = true).skipTarget(Skip.Back, nowMs = 6_000))
        assertEquals(0L, status.copy(positionMs = 3_000).skipTarget(Skip.Back, nowMs = 1_000))
        assertEquals(6_000_000L, status.copy(positionMs = 5_995_000).skipTarget(Skip.Forward, nowMs = 1_000))
    }

    @Test
    fun `streams of unknown length cannot skip`() {
        assertNull(status.copy(durationMs = null).skipTarget(Skip.Forward, nowMs = 1_000))
    }

    @Test
    fun `a channel goes back to what the server has, and forward as near to live as it played`() {
        val live = status.copy(nowPlaying = nowPlaying.copy(live = true), positionMs = 60_000, durationMs = null, behindLiveMs = 2_000, nearestLiveMs = 2_000)
        assertEquals(50_000L, live.skipTarget(Skip.Back, nowMs = 1_000))
        assertNull(live.skipTarget(Skip.Forward, nowMs = 1_000))
        assertEquals(0L, live.copy(positionMs = 7_000).skipTarget(Skip.Back, nowMs = 1_000))
        assertNull(live.copy(positionMs = 1_000).skipTarget(Skip.Back, nowMs = 1_000))
        assertEquals(70_000L, live.copy(behindLiveMs = 30_000).skipTarget(Skip.Forward, nowMs = 1_000))
        assertEquals(66_000L, live.copy(behindLiveMs = 8_000).skipTarget(Skip.Forward, nowMs = 1_000))
        // The broadcast goes on while it is paused.
        assertEquals(65_000L, live.copy(paused = true).skipTarget(Skip.Forward, nowMs = 6_000))
    }
}
