package gg.multiplex.android

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.screens.PlaybackSpeeds
import gg.multiplex.android.ui.screens.aspectForType
import gg.multiplex.android.ui.screens.connectionLabel
import gg.multiplex.android.ui.screens.episodeNumber
import gg.multiplex.android.ui.screens.speedLabel
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.theme.glassAvailable
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.Part
import gg.multiplex.core.media.Stream
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.tokens.MultiplexTier
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

private class RecordingEngine : PlaybackEngine {
    val calls = mutableListOf<String>()
    override val status: StateFlow<PlaybackStatus> = MutableStateFlow(PlaybackStatus.Idle)
    override fun load(queue: List<QueueEntry>, startIndex: Int, startMs: Long, autoPlay: Boolean) { calls += "load" }
    override fun play() { calls += "play" }
    override fun pause() { calls += "pause" }
    override fun seekTo(positionMs: Long) { calls += "seek:$positionMs" }
    override fun setRate(rate: Double) { calls += "rate:$rate" }
    override fun skipNext() = Unit
    override fun skipPrevious() = Unit
    override fun stop() = Unit

    @Composable
    override fun VideoSurface(modifier: Modifier) = Unit
}

class AppUnitTest {
    private val machine = SyncplayMachine("me", commandId = 5, paused = false, positionMs = 60_000, lastUpdateMs = 0)

    @Test
    fun `hard seek from a peer seeks, resumes and resets rate`() {
        val engine = RecordingEngine()
        engine.apply(machine.step(SyncplayEvent.RemoteState(0, "peer", 6, false, 90_000)))
        assertEquals(listOf("seek:90000", "play", "rate:1.0"), engine.calls)
    }

    @Test
    fun `soft nudge only adjusts rate proportionally to drift`() {
        val engine = RecordingEngine()
        engine.apply(machine.step(SyncplayEvent.RemoteState(0, "peer", 6, false, 60_200)))
        assertEquals(1.015, engine.calls.single().removePrefix("rate:").toDouble(), 1e-9)
    }

    @Test
    @OptIn(ExperimentalCoroutinesApi::class)
    fun `leaving a room during a nudge returns the player to normal speed`() = runTest {
        val engine = RecordingEngine()
        val nudge = NudgeHold(backgroundScope, engine)
        nudge.release()
        assertEquals("no nudge, nothing to undo", emptyList<String>(), engine.calls)

        val step = machine.step(SyncplayEvent.RemoteState(0, "peer", 6, false, 60_200))
        engine.apply(step)
        nudge.follow(step.action)
        runCurrent()
        nudge.release()
        assertEquals("the nudge, then its end", 2, engine.calls.size)
        assertEquals("rate:1.0", engine.calls.last())
    }

    @Test
    fun `a pause from a peer at zero drift still pauses the player`() {
        val engine = RecordingEngine()
        engine.apply(machine.step(SyncplayEvent.RemoteState(0, "peer", 6, true, 60_000)))
        assertEquals(listOf("seek:60000", "pause", "rate:1.0"), engine.calls)
    }

    @Test
    fun `credentials are scoped per environment`() {
        assertEquals("plexToken:live", CredentialStore.tokenKey(Endpoints.Live))
        assertEquals("plexToken:emulator:http://10.0.2.2:32401", CredentialStore.tokenKey(Endpoints.Emulator("http://10.0.2.2:32401/")))
    }

    @Test
    fun `only a refused token asks for a new sign-in, so an outage at Plex still offers Retry and downloads`() {
        fun http(status: Int) = PlexError.Http("Load Plex account", "https://plex.tv/api/v2/user", status, "HTTP $status")
        assertEquals(Retry.SignIn, Retry.afterSignIn(http(401)))
        listOf(429, 500, 503).forEach { assertEquals("HTTP $it", Retry.Connect, Retry.afterSignIn(http(it))) }
        assertEquals(Retry.Connect, Retry.afterSignIn(PlexError.Network("Load Plex account", "https://plex.tv/api/v2/user", "unreachable")))
    }

    @OptIn(ExperimentalCoroutinesApi::class)
    @Test
    fun `an answer for the last profile never lands in the next one, which loads its own`() = runTest {
        val loads = AccountLoads(backgroundScope)
        val shown = mutableListOf<String>()
        val slow = CompletableDeferred<String>()
        loads.launch { shown += slow.await() }
        runCurrent()
        loads.cancel()
        loads.launch { shown += "the next profile's friends" }
        slow.complete("the last profile's friends")
        runCurrent()
        assertEquals(listOf("the next profile's friends"), shown)
    }

    @Test
    fun `rejected stale commands leave the player untouched`() {
        val engine = RecordingEngine()
        engine.apply(machine.step(SyncplayEvent.RemoteState(0, "peer", 4, true, 0)))
        assertTrue(engine.calls.isEmpty())
    }

    @Test
    fun `glass is gated by tier blur capability`() {
        assertTrue(glassAvailable(MultiplexTier.Tier1))
        assertFalse(glassAvailable(MultiplexTier.Tier3))
    }

    @Test
    fun `clocks format hours and short durations`() {
        assertEquals("1:01:05", formatClock(3_665_000))
        assertEquals("0:09", formatClock(9_000))
    }

    @Test
    fun `sampled positions project forward while playing so heartbeats see no sampling lag`() {
        val status = PlaybackStatus.Active(
            nowPlaying = NowPlaying("1", "Film", null, null, MediaTrack.Video, live = false),
            positionMs = 10_000,
            durationMs = null,
            paused = false,
            buffering = false,
            rate = 1f,
            hasNext = false,
            sampledAtMs = 1_000,
        )
        assertEquals(10_250L, status.positionAt(1_250))
        assertEquals(10_000L, status.copy(paused = true).positionAt(1_250))
        assertEquals(10_000L, status.copy(buffering = true).positionAt(1_250))
        assertEquals("stopped by an error", 10_000L, status.copy(error = "Playback stopped").positionAt(1_250))
    }

    private fun option(type: TrackType, index: Int, label: String, selected: Boolean = false) =
        TrackOption(type, groupIndex = index, trackIndex = 0, label = label, language = null, selected = selected)

    @Test
    fun `plex stream titles relabel player tracks only when the streams line up`() {
        val part = Part(
            key = "/library/parts/1/file.mkv",
            streams = listOf(
                Stream(id = 1, streamType = 2, displayTitle = "English (EAC3 5.1)"),
                Stream(id = 2, streamType = 2, displayTitle = "Japanese (AAC Stereo)"),
                Stream(id = 3, streamType = 3, displayTitle = "English (SRT)"),
            ),
        )
        val tracks = PlayerTracks(
            audio = listOf(option(TrackType.Audio, 0, "English", selected = true), option(TrackType.Audio, 1, "Japanese")),
            subtitles = listOf(option(TrackType.Subtitle, 2, "en"), option(TrackType.Subtitle, 3, "fr")),
        )
        val labeled = TrackLabels.withPlex(tracks, part)
        assertEquals(listOf("English (EAC3 5.1)", "Japanese (AAC Stereo)"), labeled.audio.map { it.label })
        assertEquals(listOf("en", "fr"), labeled.subtitles.map { it.label })
        assertTrue(labeled.audio.first().selected)
        assertTrue(labeled.subtitlesOff)
        assertEquals(tracks, TrackLabels.withPlex(tracks, null))
    }

    @Test
    fun `server, speed and episode labels`() {
        val server = VerifiedServer("Haus", "m", "https://a.plex.direct", "t", local = true, relay = false, owned = true)
        assertEquals("Owned · Local", connectionLabel(server))
        assertEquals("Shared · Relay", connectionLabel(server.copy(owned = false, relay = true)))
        assertEquals("Shared · Remote", connectionLabel(server.copy(owned = false, local = false)))
        assertEquals(listOf("0.5x", "0.75x", "Normal", "1.25x", "1.5x", "1.75x", "2x"), PlaybackSpeeds.map(::speedLabel))
        val episode = MediaItem(ratingKey = "1", key = "/library/metadata/1", type = "episode", title = "Pilot", index = 3, parentIndex = 1)
        assertEquals("S1 · E3", episodeNumber(episode))
        assertEquals(null, episodeNumber(episode.copy(type = "movie")))
        assertEquals(MultiplexTokens.Primitive.TileStill, aspectForType("episode"))
        assertEquals(MultiplexTokens.Primitive.TileAlbum, aspectForType("track"))
        assertEquals(MultiplexTokens.Primitive.TilePoster, aspectForType("show"))
    }
}
