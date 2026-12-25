package gg.multiplex.core

import gg.multiplex.core.playback.Conversion
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackFault
import gg.multiplex.core.playback.PlaybackIntent
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class ConversionTest {
    private val direct = PlaybackIntent.Direct(MediaTrack.Video, "https://pms.example/file.mkv", "mkv")
    private val transcode = PlaybackIntent.Hls(MediaTrack.Video, "https://pms.example/start.m3u8", live = false, startMs = 0, transcodeSession = "s-1")

    @Test
    fun `a file that fails to play converts only what failed`() {
        assertEquals(Conversion.Video, Conversion.after(PlaybackFault.VideoDecoder, direct, tried = null))
        assertEquals(Conversion.Audio, Conversion.after(PlaybackFault.AudioDecoder, direct, tried = null))
        assertEquals(Conversion.Container, Conversion.after(PlaybackFault.File, direct, tried = null))
    }

    @Test
    fun `a lost connection or an unknown failure is not converted`() {
        assertNull(Conversion.after(PlaybackFault.Connection, direct, tried = null))
        assertNull(Conversion.after(PlaybackFault.Other, direct, tried = null))
    }

    @Test
    fun `a video the server only copied is converted when it fails to decode, whatever was tried before`() {
        val copied = transcode.copy(copiesVideo = true)
        for (tried in listOf(null, Conversion.Container, Conversion.Audio)) {
            assertEquals(Conversion.Video, Conversion.after(PlaybackFault.VideoDecoder, copied, tried))
            for (fault in PlaybackFault.entries - PlaybackFault.VideoDecoder) assertNull(Conversion.after(fault, copied, tried))
        }
    }

    @Test
    fun `a converted stream or an item already converted once shows its error`() {
        for (fault in PlaybackFault.entries) {
            assertNull(Conversion.after(fault, transcode, tried = null))
            for (tried in Conversion.entries) assertNull(Conversion.after(fault, direct, tried))
        }
    }
}
