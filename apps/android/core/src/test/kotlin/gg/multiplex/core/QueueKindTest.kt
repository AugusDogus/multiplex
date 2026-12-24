package gg.multiplex.core

import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.QueueKind
import org.junit.Assert.assertEquals
import org.junit.Test

class QueueKindTest {
    private val types = listOf("movie", "show", "season", "episode", "clip", "artist", "album", "track", "photo", "channel", "collection")

    @Test
    fun `music and video queue only behind their own kind`() {
        assertEquals(listOf("album", "track"), types.filter(QueueKind.of(MediaTrack.Audio)::accepts))
        assertEquals(listOf("movie", "show", "season", "episode", "clip"), types.filter(QueueKind.of(MediaTrack.Video)::accepts))
    }
}
