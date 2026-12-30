package gg.multiplex.android

import android.os.Bundle
import android.os.Looper
import androidx.core.net.toUri
import androidx.core.os.bundleOf
import androidx.media3.common.ForwardingPlayer
import androidx.media3.common.MediaItem
import androidx.media3.common.MediaMetadata
import androidx.media3.common.MimeTypes
import androidx.media3.common.Player
import androidx.media3.exoplayer.ExoPlayer
import androidx.media3.session.MediaSession
import gg.multiplex.android.playback.ForeseenPlayer
import gg.multiplex.android.playback.Openings
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.playback.QueuedPlaces
import java.time.Duration
import java.util.concurrent.CopyOnWriteArrayList
import okhttp3.mockwebserver.Dispatcher
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import okhttp3.mockwebserver.RecordedRequest
import org.junit.Assert.assertEquals
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.Robolectric
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf

/** Where the app's own player has the server begin with each stream it opens. */
@RunWith(RobolectricTestRunner::class)
class OpeningsTest {
    /** What was asked for, as `decision s1 107`. */
    private val asked = CopyOnWriteArrayList<String>()

    /** Lets every stream be decided on, and answers its playlist with [status]. */
    private fun server(status: () -> Int) = MockWebServer().apply {
        dispatcher = object : Dispatcher() {
            override fun dispatch(request: RecordedRequest): MockResponse {
                val url = request.requestUrl ?: return MockResponse().setResponseCode(400)
                val what = url.pathSegments.last().substringBefore('.')
                asked += "$what ${url.queryParameter("session")} ${url.queryParameter("offset")}"
                return MockResponse().setResponseCode(if (what == "decision") 200 else status())
            }
        }
        start()
    }

    private fun MockWebServer.stream(session: String, placeMs: Long = 0, path: String = "/library/metadata/1", kind: String = "video") = MediaItem.Builder()
        .setMediaId(session)
        .setUri(url("/$kind/:/transcode/universal/start.m3u8?session=$session&path=$path&directStream=1&offset=0").toString().toUri())
        .setMimeType(MimeTypes.APPLICATION_M3U8)
        .setMediaMetadata(MediaMetadata.Builder().setExtras(bundleOf(PlaybackService.PLACE to placeMs)).build())
        .build()

    private fun player(body: (Player) -> Unit) {
        val service = Robolectric.buildService(PlaybackService::class.java).create()
        val controller = MediaSession.ControllerInfo.createTestOnlyControllerInfo("test", 0, 0, 0, 0, true, Bundle.EMPTY, true)
        try {
            body(checkNotNull(service.get().onGetSession(controller)).player)
        } finally {
            service.destroy()
        }
    }

    /** Every address asked for until the player has given up, each once. It tries several times, by a clock that has to be moved on here. */
    private fun Player.failsAfter(): List<String> {
        val deadline = System.currentTimeMillis() + 20_000
        while (playerError == null && System.currentTimeMillis() < deadline) {
            shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(200))
            Thread.sleep(5)
        }
        return asked.distinct().also { asked.clear() }
    }

    @Test
    fun `a stream is prepared from the place it goes on from, and so it is when it opens again`() {
        // 404 is how the server says that it dropped a stream. The player opens it once more by itself.
        server { 404 }.use { pms ->
            player { player ->
                player.setMediaItems(listOf(pms.stream("s1")), 0, 107_800)
                player.prepare()
                assertEquals(listOf("decision s1 107", "start s1 107"), player.failsAfter())

                player.seekTo(300_000)
                player.prepare()
                assertEquals("after an error and a jump", listOf("decision s1 300", "start s1 300"), player.failsAfter())

                player.setMediaItems(listOf(pms.stream("s2")), 0, 301_500)
                player.prepare()
                assertEquals("another quality or track", listOf("decision s2 301", "start s2 301"), player.failsAfter())
            }
        }
    }

    @Test
    fun `a channel is not prepared from anywhere, and music is`() {
        server { 503 }.use { pms ->
            player { player ->
                player.setMediaItems(listOf(pms.stream("live", path = "/livetv/sessions/9")), 0, 50_000)
                player.prepare()
                assertEquals(listOf("decision live 0", "start live 0"), player.failsAfter())

                player.setMediaItems(listOf(pms.stream("song", kind = "music")), 0, 1_500_000)
                player.prepare()
                assertEquals(listOf("decision song 1500", "start song 1500"), player.failsAfter())
            }
        }
    }

    @Test
    fun `the place in a new queue is known before the player has it, which can load it at once`() {
        val openings = Openings(QueuedPlaces())
        val exo = ExoPlayer.Builder(RuntimeEnvironment.getApplication()).build()
        MockWebServer().use { pms ->
            val queue = listOf(pms.stream("s1"), pms.stream("s2", placeMs = 60_000))
            val opened = mutableListOf<String?>()
            val player = object : ForwardingPlayer(exo) {
                override fun setMediaItems(mediaItems: List<MediaItem>, startIndex: Int, startPositionMs: Long) {
                    mediaItems.mapNotNullTo(opened) { it.localConfiguration?.uri?.let(openings::of)?.getQueryParameter("offset") }
                }
            }
            ForeseenPlayer(player, openings).setMediaItems(queue, 0, 215_000)
            assertEquals(listOf("215", "60"), opened)
        }
        exo.release()
    }
}
