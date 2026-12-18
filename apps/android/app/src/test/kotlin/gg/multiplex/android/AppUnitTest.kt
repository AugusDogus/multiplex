package gg.multiplex.android

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackBackend
import gg.multiplex.android.playback.PlaybackEngine
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.ui.primitives.ReactionKind
import gg.multiplex.android.ui.primitives.formatClock
import gg.multiplex.android.ui.theme.glassAvailable
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.syncplay.SyncplayEvent
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.tokens.MultiplexTier
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

private class RecordingEngine : PlaybackEngine {
    val calls = mutableListOf<String>()
    override val backend = PlaybackBackend.ExoPlayer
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
    fun `reactions render glyphs and clocks format hours`() {
        assertEquals(ReactionKind.Popcorn.glyph, ReactionKind.glyph("popcorn"))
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
    }
}
