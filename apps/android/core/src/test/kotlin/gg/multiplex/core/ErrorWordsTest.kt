package gg.multiplex.core

import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.errorOrNull
import gg.multiplex.core.net.resolveUrl
import kotlinx.coroutines.test.runTest
import kotlinx.serialization.builtins.serializer
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrl
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException

/** What a failed request says to a viewer, and what it keeps for whoever asks for the details. */
class ErrorWordsTest {
    private val server = "https://192-168-1-2.abc.plex.direct:32400/library/metadata/9?X-Plex-Token=secret".toHttpUrl()
    private val plexTv = "https://plex.tv/api/v2/user".toHttpUrl()

    private suspend fun failure(url: HttpUrl, status: Int?, body: String = ""): PlexError {
        val client = OkHttpClient.Builder().addInterceptor { chain ->
            if (status == null) throw IOException("Failed to connect to /192.168.1.2:32400")
            Response.Builder().request(chain.request()).protocol(Protocol.HTTP_1_1).code(status).message("").body(body.toResponseBody()).build()
        }.build()
        val error = PlexHttp(client, ClientIdentity("device")).json("Load /library/metadata/9", url, Int.serializer()).errorOrNull()
        return checkNotNull(error)
    }

    @Test
    fun `a failed request says what to do in plain words, and keeps the rest as details`() = runTest {
        for (url in listOf(server, plexTv)) for (status in listOf(null, 200, 401, 403, 404, 429, 500, 503)) {
            val error = failure(url, status, body = """{"authToken":"secret"}""")
            for (raw in listOf("/", "HTTP", "$status", "192", "plex.direct", "Exception", "{", "JSON", "Load", "secret")) {
                assertFalse("$status says \"$raw\": ${error.message}", error.message.contains(raw))
            }
            val who = if (url == plexTv) listOf("Plex ", "Cannot reach plex.tv. ") else listOf("Your Plex server ", "Cannot reach your Plex server. ")
            assertTrue(error.message, who.any(error.message::startsWith))
            val details = error.details.orEmpty()
            assertTrue(details, details.contains("Load /library/metadata/9"))
            if (status != null && status != 200) assertTrue(details, details.contains("HTTP $status"))
            assertFalse("the token stays out of the details", details.contains("secret"))
        }
    }

    @Test
    fun `a room that is gone reads as ended, not as something missing from the server`() = runTest {
        val room = "https://together.plex.tv/rooms/abc".toHttpUrl()
        for (status in listOf(403, 404)) {
            assertEquals("This Watch Together room has ended, or you are not invited to it. Ask the host for a new link.", failure(room, status).message)
        }
        assertTrue(failure(room, 500).message.startsWith("Cannot reach plex.tv. It answers only with an error."))
    }

    @Test
    fun `an address that is not on the server is named only in the details`() {
        val error = checkNotNull(resolveUrl("Load poster", "https://pms.example", "//evil.example/x").errorOrNull())
        assertFalse(error.message, error.message.contains("evil"))
        assertTrue(error.details.orEmpty().contains("//evil.example/x"))
    }
}
