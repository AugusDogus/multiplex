package gg.multiplex.core

import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import kotlinx.coroutines.async
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.test.runTest
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.IOException
import java.util.concurrent.CopyOnWriteArrayList

/** Signing in on Plex's own page: its address, and finding out when the PIN is linked. */
class StrongPinTest {
    private val pin = Pin(7, "abc/123", expiresAt = "2030-01-01T00:00:00Z")
    private val sent = CopyOnWriteArrayList<String>()
    private var closed = false

    /** What Plex answers, in turn; the last one again after that. A null is a lost connection. */
    private var answers: List<Pair<Int, String>?> = emptyList()

    private val network = Interceptor { chain ->
        val request = chain.request()
        sent += "${request.method} ${request.url}"
        val (status, body) = answers[minOf(sent.size, answers.size) - 1] ?: throw IOException("connection lost")
        Response.Builder().request(request).protocol(Protocol.HTTP_1_1).code(status).message("M").body(body.toResponseBody("application/json".toMediaType())).build()
    }

    private fun auth(endpoints: Endpoints = Endpoints.Live, now: Long = 0L): PlexAuth {
        val context = PlexContext(endpoints, ClientIdentity("client 1"))
        return PlexAuth(context, PlexHttp(OkHttpClient.Builder().addInterceptor(network).build(), context.identity), clock = { now })
    }

    private fun wait(auth: PlexAuth = auth()) = runBlocking { auth.waitForStrongToken(pin, intervalMs = 1, checkNow = Channel(), isBack = { closed }) { true } }

    @Test
    fun `the page's address carries the app and the code, and never an address to return to`() {
        assertEquals(
            "https://app.plex.tv/auth#?clientID=client+1&code=abc%2F123&context%5Bdevice%5D%5Bproduct%5D=Multiplex",
            auth().signInPage(pin),
        )
        assertNull("the emulator has no such page", auth(Endpoints.Emulator("http://127.0.0.1:32401")).signInPage(pin))
    }

    @Test
    fun `a strong PIN is made where the page looks it up, and a television's code is not strong`() = runTest {
        answers = listOf(201 to """{"id":7,"code":"long"}""")
        auth().createStrongPin()
        auth().createPin()
        assertEquals(listOf("POST https://clients.plex.tv/api/v2/pins?strong=true", "POST https://plex.tv/api/v2/pins?strong=false"), sent.toList())
    }

    @Test
    fun `polling sends the code, and one failed check does not end the sign-in`() {
        answers = listOf(PENDING, null, 503 to "", 429 to "", LINKED)
        assertEquals(PlexResult.ok("token"), wait())
        assertEquals(List(5) { "GET https://clients.plex.tv/api/v2/pins/7?code=abc%2F123" }, sent.toList())
    }

    @Test
    fun `a PIN that Plex forgot, or that ran out while offline, has expired`() {
        answers = listOf(PENDING, 404 to "")
        assertTrue(wait()?.errorOrNull() is PlexError.PinExpired)
        answers = listOf(null)
        val late = wait(auth(now = Long.MAX_VALUE))?.errorOrNull()
        assertTrue("was $late", late is PlexError.PinExpired)
        assertEquals("The Plex sign-in ran out before it was finished. Nothing was saved. Try signing in again.", late?.message)
    }

    @Test
    fun `a closed page is given up only once Plex says that nobody signed in`() {
        closed = true
        answers = listOf(null, PENDING)
        assertNull(wait())
        assertEquals(2, sent.size)
        answers = listOf(LINKED)
        assertEquals(PlexResult.ok("token"), wait())
    }

    @Test
    fun `a refusal ends the sign-in`() {
        answers = listOf(403 to "")
        assertTrue(wait()?.errorOrNull() is PlexError.Http)
        assertEquals(1, sent.size)
    }

    @Test
    fun `being told to check asks Plex at once`() = runBlocking {
        answers = listOf(PENDING, LINKED)
        val checks = Channel<Unit>(Channel.CONFLATED)
        val token = async { auth().waitForStrongToken(pin, intervalMs = Long.MAX_VALUE, checkNow = checks, isBack = { false }) { true } }
        while (sent.isEmpty()) delay(1)
        checks.send(Unit)
        assertEquals(PlexResult.ok("token"), token.await())
    }

    private companion object {
        val PENDING = 200 to """{"id":7,"code":"abc/123","authToken":null,"expiresAt":"2030-01-01T00:00:00Z"}"""
        val LINKED = 200 to """{"id":7,"code":"abc/123","authToken":"token","expiresAt":"2030-01-01T00:00:00Z"}"""
    }
}
