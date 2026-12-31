package gg.multiplex.android

import android.os.Bundle
import android.os.Looper
import android.os.SystemClock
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
import org.robolectric.shadows.ShadowLooper

/** The app's own player on a server that goes away. Nothing can be decoded here, so it never has anything left to play. */
@RunWith(RobolectricTestRunner::class)
class PatientPlaybackTest {
    private val asked = CopyOnWriteArrayList<String>()

    @Volatile private var pieces = 503

    @Volatile private var playlist = 200

    /** The beginning of every MP4 piece, for video that is sent as it is. Null for pieces that need none. */
    @Volatile private var beginning: Int? = null

    /** When each stream was asked for, on the player's clock. */
    private val opened = CopyOnWriteArrayList<Long>()

    private fun server() = MockWebServer().apply {
        dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val url = request.requestUrl ?: return MockResponse().setResponseCode(400)
                val what = url.pathSegments.last()
                asked += listOfNotNull(what, url.queryParameter("offset")).joinToString(" ")
                if (what == "start.m3u8") opened += SystemClock.elapsedRealtime()
                val map = if (beginning == null) "" else "#EXT-X-MAP:URI=\"init.mp4\"\n"
                return when {
                    what.endsWith(".ts") -> MockResponse().setResponseCode(pieces)
                    what == "init.mp4" -> MockResponse().setResponseCode(beginning ?: 404)
                    what == "decision" -> MockResponse().setResponseCode(playlist)
                    else -> MockResponse().setResponseCode(playlist).setBody("#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-TARGETDURATION:2\n#EXT-X-PLAYLIST-TYPE:VOD\n$map" + (0 until 60).joinToString("") { "#EXTINF:2.0,\n$it.ts\n" } + "#EXT-X-ENDLIST\n")
                }
            }
        }
    }

    private fun playing(paused: Boolean = false, body: (Player) -> Unit) = server().use {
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

    /**
     * Lets [ms] pass on the player's clock, or less once [until] holds. The clock stands still while a
     * request is under way: that takes real time, and on a busy machine would count as seconds here.
     */
    private fun pass(ms: Long, until: () -> Boolean = { false }) {
        var left = ms
        settle()
        while (left > 0 && !until()) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(STEP_MS))
            left -= STEP_MS
            settle()
        }
    }

    /** Waits until all that is due has been done, and the player's loads are answered or wait for their next try. */
    private fun settle() {
        val deadline = System.nanoTime() + REAL_LIMIT_NS
        var quiet = 0
        while (quiet < QUIET_LOOKS) {
            check(System.nanoTime() < deadline) { "still loading: ${loads().filterNot(::rests)}" }
            // Loads report to the player's thread, which starts the next ones and tells the main one.
            ShadowLooper.getAllLoopers().filter { it.thread.isAlive && it.thread.name.startsWith(PLAYER) }.forEach { shadowOf(it).idle() }
            shadowOf(Looper.getMainLooper()).idle()
            // One that was given work a moment ago can still look as if it had none.
            quiet = if (loads().all(::rests)) quiet + 1 else 0
            Thread.sleep(1)
        }
    }

    private fun loads(): List<Thread> = Thread.getAllStackTraces().keys.filter { it.isAlive && it.name.startsWith("${PLAYER}Loader") }

    /** Whether a load's thread waits to be given something to do. */
    private fun rests(thread: Thread): Boolean = thread.stackTrace.let { frames -> frames.isEmpty() || frames.any { it.className == "java.util.concurrent.ThreadPoolExecutor" && it.methodName == "getTask" } }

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

    /** Lets a server that answers everything with 503, as one that starts does, be waited for. */
    private fun starting() {
        pass(60_000) { PlaybackCueBridge.waitsFor.value != null }
        assertEquals(ServerLoss.Failing, PlaybackCueBridge.waitsFor.value)
        asked.clear()
        opened.clear()
    }

    /** Lets [ms] pass in which the player has to go on waiting, without an error and saying so. */
    private fun waits(player: Player, ms: Long, until: () -> Boolean = { false }) {
        var silentMs = 0L
        pass(ms) {
            assertNull("after ${opened.size} openings", player.playerError)
            silentMs = if (PlaybackCueBridge.waitsFor.value == null) silentMs + STEP_MS else 0
            assertTrue("says nothing after ${opened.size} openings", silentMs <= STEP_MS)
            until()
        }
    }

    @Test
    fun `a server that has just started gets some time until it can make a stream again`() {
        for (refusal in listOf(404, 400, 500)) {
            PlaybackCueBridge.clear()
            restarted(refusal)
        }
    }

    private fun afterRestart(body: (Player) -> Unit) {
        beginning = 503
        playlist = 503
        playing(paused = true) { player ->
            starting()
            body(player)
        }
    }

    private fun restarted(refusal: Int) = afterRestart { player ->
        // It answers, but has no pieces of a new stream yet. Their beginning is the first thing it cannot send.
        beginning = refusal
        playlist = 200
        waits(player, 20_000) { opened.size == 3 }
        assertEquals("$refusal", 3, opened.size)
        // Three quick tries of the piece, which take 3 s. Then the stream is opened at once, and the next time 3 s later.
        assertTrue("$refusal: $opened", opened[1] - opened[0] >= 3_000 && opened[2] - opened[1] >= 6_000)
        assertEquals("decided on each time, at the same place", List(3) { listOf("decision 40", "start.m3u8 40") }.flatten(), asked.filter { "40" in it && !it.endsWith(".ts") })
        assertFalse("the viewer had paused it", player.playWhenReady)
        asked.clear()
        beginning = 200
        waits(player, 20_000) { "init.mp4" in asked }
        assertTrue("$asked", "init.mp4" in asked)
    }

    @Test
    fun `a server that never makes the stream again is not asked forever`() = afterRestart { player ->
        beginning = 404
        playlist = 200
        pass(90_000) { player.playerError != null }
        assertNotNull(player.playerError)
        assertNull("the error says it now", PlaybackCueBridge.waitsFor.value)
        // The one that was waited for, and four more.
        assertEquals(5, opened.size)
    }

    @Test
    fun `a stream dropped without the server going away is opened once more, and no more`() {
        beginning = 404
        playing(paused = true) { player ->
            pass(60_000) { player.playerError != null }
            assertNotNull(player.playerError)
            assertEquals(2, opened.size)
        }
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

        /** What Media3 calls its threads. */
        const val PLAYER = "ExoPlayer:"
        const val QUIET_LOOKS = 2
        const val REAL_LIMIT_NS = 60_000_000_000L
    }
}
