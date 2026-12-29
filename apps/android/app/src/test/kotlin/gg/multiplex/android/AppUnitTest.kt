package gg.multiplex.android

import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackProblem
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.playback.PlayerTracks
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
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.tokens.MultiplexTier
import gg.multiplex.tokens.MultiplexTokens
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class AppUnitTest {
    @Test
    fun `credentials are scoped per environment`() {
        assertEquals("plexToken:live", CredentialStore.tokenKey(Endpoints.Live))
        assertEquals("plexToken:emulator:http://10.0.2.2:32401", CredentialStore.tokenKey(Endpoints.Emulator("http://10.0.2.2:32401/")))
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
    fun `a stopped video says what is true alone and in a room`() {
        assertEquals(
            "Playback stopped because the server no longer answers. Your place is kept.",
            PlaybackProblem.LostConnection.message(),
        )
        assertEquals(
            "Playback stopped because the server no longer answers. Trying again goes on from where the room is.",
            PlaybackProblem.LostConnection.message(inRoom = true),
        )
        assertEquals("This device cannot play this file. Your place is kept.", PlaybackProblem.CannotPlay.message())
        assertTrue("a way out is named only while it is there", "lower quality" in PlaybackProblem.CannotPlay.message(canLowerQuality = true))
        PlaybackProblem.entries.forEach { assertFalse(it.message(inRoom = true).contains("kept")) }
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
        assertEquals("stopped by an error", 10_000L, status.copy(error = PlaybackProblem.LostConnection).positionAt(1_250))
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
