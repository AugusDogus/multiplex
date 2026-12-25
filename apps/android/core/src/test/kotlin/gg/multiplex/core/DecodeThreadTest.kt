package gg.multiplex.core

import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import kotlinx.coroutines.asCoroutineDispatcher
import kotlinx.coroutines.runBlocking
import kotlinx.serialization.KSerializer
import kotlinx.serialization.builtins.serializer
import kotlinx.serialization.encoding.Decoder
import mockwebserver3.MockResponse
import mockwebserver3.MockWebServer
import okhttp3.OkHttpClient
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotEquals
import org.junit.Test
import java.util.concurrent.Executors

/** Screens call Plex from the main thread, so decoding there would drop frames. */
class DecodeThreadTest {
    private class ThreadRecorder(private val strings: KSerializer<String> = String.serializer()) : KSerializer<String> by strings {
        var thread: Thread? = null

        override fun deserialize(decoder: Decoder): String {
            thread = Thread.currentThread()
            return strings.deserialize(decoder)
        }
    }

    @Test
    fun `responses are decoded off the calling thread and handed back on it`() {
        val recorder = ThreadRecorder()
        MockWebServer().use { server ->
            server.start()
            server.enqueue(MockResponse.Builder().body("\"decoded\"").build())
            Executors.newSingleThreadExecutor().asCoroutineDispatcher().use { main ->
                runBlocking(main) {
                    val caller = Thread.currentThread()
                    val result = PlexHttp(OkHttpClient(), ClientIdentity("c")).json("Load", server.url("/"), recorder)
                    assertEquals(PlexResult.ok("decoded"), result)
                    assertNotEquals(caller, recorder.thread)
                    assertEquals(caller, Thread.currentThread())
                }
            }
        }
    }
}
