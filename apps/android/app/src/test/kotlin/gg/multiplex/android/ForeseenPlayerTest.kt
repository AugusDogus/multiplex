package gg.multiplex.android

import android.net.Uri
import androidx.media3.common.ForwardingPlayer
import androidx.media3.common.MediaItem
import androidx.media3.common.Player
import androidx.media3.exoplayer.ExoPlayer
import gg.multiplex.android.playback.ForeseenPlayer
import gg.multiplex.android.playback.Openings
import gg.multiplex.android.playback.QueuedPlaces
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment

/** Which jumps open the stream anew. The player is at 5:00 of 10:00, and has loaded up to 5:40. */
@RunWith(RobolectricTestRunner::class)
class ForeseenPlayerTest {
    private val exo = ExoPlayer.Builder(RuntimeEnvironment.getApplication()).build()
    private val openings = Openings(QueuedPlaces())
    private val did = mutableListOf<String>()
    private var items = listOf(item("video"))
    private var state = Player.STATE_READY

    private fun item(kind: String, path: String = "/library/metadata/1") =
        MediaItem.fromUri("https://pms.example/$kind/:/transcode/universal/start.m3u8?session=s1&path=${Uri.encode(path)}")

    private val inner = object : ForwardingPlayer(exo) {
        override fun getMediaItemCount() = items.size
        override fun getCurrentMediaItem() = items.firstOrNull()
        override fun getCurrentMediaItemIndex() = 0
        override fun getPlaybackState() = state
        override fun getCurrentPosition() = 300_000L
        override fun getBufferedPosition() = 340_000L
        override fun getDuration() = 600_000L
        override fun getSeekBackIncrement() = 10_000L
        override fun getSeekForwardIncrement() = 10_000L
        override fun seekTo(mediaItemIndex: Int, positionMs: Long) {
            did += "seeks $positionMs"
        }

        override fun setMediaItems(mediaItems: List<MediaItem>, startIndex: Int, startPositionMs: Long) {
            val address = mediaItems.single().localConfiguration?.uri ?: return
            did += "opens ${openings.of(address).getQueryParameter("offset")}"
        }
    }
    private val player = ForeseenPlayer(inner, openings)

    private fun after(act: Player.() -> Unit): String {
        did.clear()
        player.act()
        return did.single()
    }

    @After
    fun release() = exo.release()

    @Test
    fun `a video goes on in a stream opened there when it jumps to a place that is not loaded`() {
        assertEquals("opens 480", after { seekTo(480_000) })
        assertEquals("opens 60", after { seekTo(0, 60_000) })
        assertEquals("opens 290", after { seekBack() })
    }

    @Test
    fun `a jump to what is loaded, comes next or is the very end keeps the stream`() {
        assertEquals("seeks 330000", after { seekTo(330_000) })
        assertEquals("seeks 345000", after { seekTo(345_000) })
        assertEquals("seeks 310000", after { seekForward() })
        assertEquals("seeks 600000", after { seekTo(600_000) })
    }

    @Test
    fun `files, channels, queues and a player that has stopped only seek`() {
        for (other in listOf(MediaItem.fromUri("https://pms.example/library/parts/1/film.mkv"), item("video", "/livetv/sessions/9"), item("music"))) {
            items = listOf(other)
            assertEquals("seeks 60000", after { seekTo(60_000) })
        }
        items = listOf(item("video"), item("video"))
        assertEquals("seeks 60000", after { seekTo(60_000) })
        items = listOf(item("video"))
        state = Player.STATE_IDLE
        assertEquals("seeks 60000", after { seekTo(60_000) })
    }
}
