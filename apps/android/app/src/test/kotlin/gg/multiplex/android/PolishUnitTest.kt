package gg.multiplex.android

import gg.multiplex.android.playback.PlayerTracks
import gg.multiplex.android.playback.TrackLabels
import gg.multiplex.android.playback.TrackOption
import gg.multiplex.android.playback.TrackType
import gg.multiplex.android.ui.primitives.Notice
import gg.multiplex.core.media.Stream
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class PolishUnitTest {
    private fun option(index: Int, type: TrackType, label: String, codec: String? = null, channels: Int? = null, forced: Boolean = false, hearingImpaired: Boolean = false) =
        TrackOption(type, groupIndex = index, trackIndex = 0, label = label, language = null, selected = false, codec = codec, channels = channels, forced = forced, hearingImpaired = hearingImpaired)

    // Notices

    @Test
    fun `a long notice stays up longer and moves its action under the text`() {
        val short = Notice("Invites sent.") {}
        val long = Notice("Skip Intro, subtitles and track names are unavailable for this title.") {}
        assertFalse(short.isLong)
        assertTrue(long.isLong)
        assertTrue(long.durationMs > short.durationMs)
    }

    // Track disambiguation

    @Test
    fun `channel layouts read as viewers know them`() {
        assertEquals("Mono", TrackLabels.channelLayout(1))
        assertEquals("Stereo", TrackLabels.channelLayout(2))
        assertEquals("5.1", TrackLabels.channelLayout(6))
        assertEquals("7.1", TrackLabels.channelLayout(8))
        assertEquals("4ch", TrackLabels.channelLayout(4))
        assertNull(TrackLabels.channelLayout(0))
        assertNull(TrackLabels.channelLayout(null))
    }

    @Test
    fun `untitled plex audio streams are told apart by codec then channels before numbering`() {
        val streams = listOf(
            Stream(id = 1, streamType = 2, language = "English", codec = "eac3", channels = 6),
            Stream(id = 2, streamType = 2, language = "English", codec = "eac3", channels = 2),
            Stream(id = 3, streamType = 2, language = "English", codec = "aac", channels = 2),
        )
        assertEquals(listOf("English · EAC3 · 5.1", "English · EAC3 · Stereo", "English · AAC"), TrackLabels.audio(streams))
    }

    @Test
    fun `player audio tracks with one codec are told apart by channels`() {
        val audio = listOf(option(0, TrackType.Audio, "English", "eac3", channels = 6), option(1, TrackType.Audio, "English", "eac3", channels = 2))
        assertEquals(listOf("English · EAC3 · 5.1", "English · EAC3 · Stereo"), TrackLabels.withPlex(PlayerTracks(audio, emptyList()), null).audio.map { it.label })
    }

    @Test
    fun `plex subtitle flags and titles name same-language tracks instead of numbers`() {
        val flagged = listOf(
            Stream(id = 1, streamType = 3, language = "English", displayTitle = "English"),
            Stream(id = 2, streamType = 3, language = "English", displayTitle = "English", hearingImpaired = true),
            Stream(id = 3, streamType = 3, language = "English", displayTitle = "English", forced = true),
        )
        assertEquals(listOf("English", "English SDH", "English Forced"), TrackLabels.subtitles(flagged))
        val titled = listOf(
            Stream(id = 4, streamType = 3, language = "English", displayTitle = "English", title = "Signs & Songs"),
            Stream(id = 5, streamType = 3, language = "English", displayTitle = "English", title = "Full"),
        )
        assertEquals(listOf("English · Signs & Songs", "English · Full"), TrackLabels.subtitles(titled))
    }

    @Test
    fun `player subtitle flags name same-language tracks when plex lists none`() {
        val subtitles = listOf(
            option(0, TrackType.Subtitle, "English"),
            option(1, TrackType.Subtitle, "English", hearingImpaired = true),
            option(2, TrackType.Subtitle, "English", forced = true),
        )
        assertEquals(listOf("English", "English SDH", "English Forced"), TrackLabels.withPlex(PlayerTracks(emptyList(), subtitles), null).subtitles.map { it.label })
    }
}
