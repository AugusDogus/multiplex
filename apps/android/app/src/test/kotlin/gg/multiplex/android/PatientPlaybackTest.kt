package gg.multiplex.android

import android.os.Bundle
import android.os.Looper
import androidx.core.net.toUri
import androidx.media3.common.MediaItem
import androidx.media3.common.MimeTypes
import androidx.media3.common.Player
import androidx.media3.session.MediaSession
import gg.multiplex.android.playback.PlaybackCueBridge
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.core.playback.StreamRecovery
import gg.multiplex.core.reach.ServerLoss
import java.time.Duration
import java.util.concurrent.CopyOnWriteArrayList
import okhttp3.mockwebserver.Dispatcher
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okhttp3.mockwebserver.RecordedRequest
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.Shadows.shadowOf

/** The app's own player on a server that goes away. Nothing can be decoded here, so it never has anything left to play. */
@RunWith(RobolectricTestRunner::class)
class PatientPlaybackTest {
    private val asked = CopyOnWriteArrayList<String>()

    @Volatile private var pieces = 503

    @Volatile private var playlist = 200

    private val pms = MockWebServer().apply {
        dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val url = request.requestUrl ?: return MockResponse().setResponseCode(400)
                val what = url.pathSegments.last()
                asked += listOfNotNull(what, url.queryParameter("offset")).joinToString(" ")
                return when {
                    what.endsWith(".ts") -> MockResponse().setResponseCode(pieces)
                    what == "decision" -> MockResponse().setResponseCode(playlist)
                    else -> MockResponse().setResponseCode(playlist).setBody("#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:2\n#EXT-X-PLAYLIST-TYPE:VOD\n" + (0 until 60).joinToString("") { "#EXTINF:2.0,\n$it.ts\n" } + "#EXT-X-ENDLIST\n")
                }
            }
        }
    }

    private fun playing(paused: Boolean = false, body: (Player) -> Unit) = pms.use {
        it.start()
        val service = Robolectric.buildService(PlaybackService::class.java).create()
        val controller = MediaSession.ControllerInfo.createTestOnlyControllerInfo("test", 0, 0, 0, 0, true, Bundle.EMPTY, true)
        try {
            val player = checkNotNull(service.get().onGetSession(controller)).player
            val film = MediaItem.Builder().setMediaId("s1").setMimeType(MimeTypes.APPLICATION_M3U8)
                .setUri(it.url("/video/:/transcode/universal/start.m3u8?session=s1&path=/library/metadata/1&offset=0").toString().toUri()).build()
            player.setMediaItems(listOf(film), 0, 40_000)
            player.prepare()
            player.playWhenReady = !paused
            body(player)
        } finally {
            service.destroy()
        }
    }

    /** Lets [ms] pass on the player's clock, or less once [until] holds. */
    private fun pass(ms: Long, until: () -> Boolean = { false }) {
        var left = ms
        while (left > 0 && !until()) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(STEP_MS))
            left -= STEP_MS
            Thread.sleep(2)
        }
    }

    @Test
    fun `a server that starts is asked again and again, and a film it has forgotten opens anew at its place`() = playing(paused = true) { player ->
        pass(60_000) { PlaybackCueBridge.waitsFor.value != null }
        assertEquals(ServerLoss.Failing, PlaybackCueBridge.waitsFor.value)
        val before = asked.count { it.endsWith(".ts") }
        pass(60_000)
        assertNull(player.playerError)
        val tries = asked.count { it.endsWith(".ts") } - before
        assertTrue("$tries tries in a minute", tries in 10..25)

        asked.clear()
        // Back again, without the pieces it made before.
        pieces = 404
        pass(30_000) { asked.any { it == "start.m3u8 40" } }
        assertEquals(listOf("decision 40", "start.m3u8 40"), asked.filterNot { it.endsWith(".ts") }.take(2))
        assertNull(player.playerError)
        assertFalse("the viewer had paused it", player.playWhenReady)
    }

    @Test
    fun `a film that opens while the server is gone waits as well`() {
        playlist = 503
        playing { player ->
            pass(120_000) { PlaybackCueBridge.waitsFor.value != null }
            assertEquals(ServerLoss.Failing, PlaybackCueBridge.waitsFor.value)
            playlist = 200
            pass(30_000) { asked.any { it.endsWith(".ts") } }
            assertTrue(asked.any { it.endsWith(".ts") })
            assertTrue(player.playWhenReady)
        }
    }

    @Test
    fun `after ten minutes the player stops, and says why`() = playing { player ->
        pass(StreamRecovery.PATIENCE_MS - 30_000)
        assertNull(player.playerError)
        pass(120_000) { player.playerError != null }
        assertNotNull(player.playerError)
        assertNull(PlaybackCueBridge.waitsFor.value)
    }

    private companion object {
        const val STEP_MS = 200L
    }
}
