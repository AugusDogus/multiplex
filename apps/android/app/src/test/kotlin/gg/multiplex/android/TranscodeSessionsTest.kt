package gg.multiplex.android

import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.QueueEntry
import gg.multiplex.android.playback.TranscodeSessions
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.LibraryClient
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackIntent
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.test.runTest
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Test

class TranscodeSessionsTest {
    private fun entry(id: String) = QueueEntry(
        PlaybackIntent.Hls(MediaTrack.Video, "https://example.org/start.m3u8", false, 0, transcodeSession = id),
        NowPlaying("42", "Film", null, null, MediaTrack.Video, false),
    )

    @Test
    fun `replacement and stop release each transcode once with its original server credentials`() = runTest {
        MockWebServer().use { pms ->
            pms.start()
            repeat(2) { pms.enqueue(MockResponse.Builder().code(200).build()) }
            val server = VerifiedServer("Den", "a", pms.url("/").toString().trimEnd('/'), "token-a", local = true, relay = false)
            val library = LibraryClient(PlexHttp(OkHttpClient(), ClientIdentity("client")))
            coroutineScope {
                val sessions = TranscodeSessions(library, this)
                sessions.replace(server, listOf(entry("first")), 0)
                sessions.transition("first")
                sessions.replace(server.copy(machineIdentifier = "b", accessToken = "token-b"), listOf(entry("second")), 0)
                sessions.transition("second")
                sessions.stop()
                sessions.stop()
            }
            assertEquals(2, pms.requestCount)
            val requests = List(2) { pms.takeRequest() }
            assertEquals(
                mapOf("first" to "token-a", "second" to "token-b"),
                requests.associate { it.url.queryParameter("session") to it.headers["X-Plex-Token"] },
            )
        }
    }
}
