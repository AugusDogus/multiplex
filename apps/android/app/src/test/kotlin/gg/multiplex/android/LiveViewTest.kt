package gg.multiplex.android

import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.LiveView
import gg.multiplex.core.media.Channel
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.EpgAiring
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.playback.MediaTrack
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class LiveViewTest {
    private val channel = Channel("c1", "Sitcoms", vcn = "2")
    private val program = MediaItem(ratingKey = "e", key = "/e", type = "episode", title = "Pilot", grandparentTitle = "Show", parentIndex = 3, index = 4)
    private val guide = listOf(
        EpgAiring("e", "c1", "Pilot", 0, 20 * MINUTE, onAir = true, partKey = null, program = program),
        EpgAiring("f", "c1", "Film", 20 * MINUTE, 45 * MINUTE, onAir = false, partKey = null),
    )

    @Test
    fun `a channel shows its program and how long the guide says is left`() {
        val view = LiveView.of(channel, guide, 5 * MINUTE, 5 * MINUTE)
        assertEquals("Show", view.title)
        assertEquals("2 Sitcoms · S3 · E4 · Pilot", view.detail)
        assertEquals(0.25f, view.fraction)
        assertEquals("-15:00", view.left)
        assertEquals("LIVE", view.label)
        assertEquals("Film", LiveView.of(channel, guide, 20 * MINUTE, 20 * MINUTE).title)
    }

    @Test
    fun `without a guide it is just the channel, and claims no time left`() {
        val view = LiveView.of(channel, emptyList(), 0, 0)
        assertEquals("2 Sitcoms", view.title)
        assertNull(view.fraction)
        assertNull(view.left)
    }

    @Test
    fun `a paused channel stays with the program it was paused in`() {
        val status = PlaybackStatus.Active(NowPlaying("c1", "Sitcoms", null, null, MediaTrack.Video, live = true), 0, null, paused = true, buffering = false, rate = 1f, hasNext = false, sampledAtMs = 1_000)
        val moment = status.broadcastAt(23 * MINUTE, 1_000 + 4 * MINUTE)
        assertEquals(19 * MINUTE, moment)
        val view = LiveView.of(channel, guide, moment, 23 * MINUTE)
        assertEquals("Show", view.title)
        assertEquals("-1:00", view.left)
        assertEquals("4:00 behind live", view.label)
        assertEquals("0:24 behind live", LiveView.of(channel, guide, 5 * MINUTE, 5 * MINUTE + 24_000, newest = false).label)
        assertEquals("LIVE", LiveView.of(channel, guide, 5 * MINUTE, 5 * MINUTE + 24_000).label)
        assertEquals(20 * MINUTE, status.copy(paused = false, behindLiveMs = 3 * MINUTE).broadcastAt(23 * MINUTE, 9_999_999))
    }

    @Test
    fun `every DVR's channels are listed, and each is tuned on its own`() {
        val (first, second) = Dvr("1", null, "l") to Dvr("2", null, "l")
        val tv = LiveTv(listOf(first to listOf(Channel("5", "Five")), second to listOf(Channel("5", "Other Five"), Channel("6", "Six"))), emptyList(), 0, 1)
        assertEquals(listOf("Five", "Six"), tv.channels.map { it.title })
        assertEquals(listOf("1", "2"), tv.channels.map { tv.dvr(it).key })
    }

    private companion object {
        const val MINUTE = 60_000L
    }
}
