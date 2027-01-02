package gg.multiplex.android

import gg.multiplex.core.auth.Pin
import gg.multiplex.core.auth.PlexAuth
import gg.multiplex.core.net.ClientIdentity
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.net.PlexContext
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.net.PlexHttp
import gg.multiplex.core.net.PlexResult
import gg.multiplex.core.net.errorOrNull
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import okhttp3.Interceptor
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.OkHttpClient
import okhttp3.Protocol
import okhttp3.Response
import okhttp3.ResponseBody.Companion.toResponseBody
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.time.Instant
import java.util.concurrent.atomic.AtomicInteger

/** Signing in on Plex's own page, from the button to the token, against a plex.tv that links PINs when told. */
class BrowserSignInTest {
    private val created = AtomicInteger()
    private val checked = AtomicInteger()

    @Volatile
    private var linked = false

    @Volatile
    private var forgotten = false

    @Volatile
    private var now = 0L

    private var clockReads = 0
    private var saved: Pin? = null
    private val steps = mutableListOf<SignInStep>()
    private val opened = mutableListOf<String>()
    private val ends = mutableListOf<PlexResult<String>>()

    private val plex = Interceptor { chain ->
        val request = chain.request()
        val id = if (request.method == "POST") created.incrementAndGet() else request.url.pathSegments.last().toInt().also { checked.incrementAndGet() }
        val token = if (linked && request.method == "GET") "\"token-$id\"" else "null"
        val body = """{"id":$id,"code":"code-$id","authToken":$token,"expiresAt":"${Instant.ofEpochMilli(LIFE_MS)}"}"""
        Response.Builder().request(request).protocol(Protocol.HTTP_1_1).code(if (forgotten && request.method == "GET") 404 else 200).message("M")
            .body(body.toResponseBody("application/json".toMediaType())).build()
    }

    /** Runs [test] with a sign-in that polls every [pollMs]; by default only when it is told to check. */
    private fun signIn(pollMs: Long = Long.MAX_VALUE, test: suspend CoroutineScope.(BrowserSignIn) -> Unit) = runBlocking {
        val context = PlexContext(Endpoints.Live, ClientIdentity("c"))
        val auth = PlexAuth(context, PlexHttp(OkHttpClient.Builder().addInterceptor(plex).build(), context.identity), clock = { now })
        val app = CoroutineScope(coroutineContext + Job())
        test(BrowserSignIn(auth, ::saved, app, steps::add, opened::add, ends::add, pollMs) { now.also { clockReads++ } })
        app.cancel()
    }

    private suspend fun until(what: String, reached: () -> Boolean) = withTimeout(WAIT_MS) {
        while (!reached()) delay(1)
        assertTrue(what, reached())
    }

    private suspend fun BrowserSignIn.prepared() {
        prepare()
        // It notes when the PIN arrived, and then when to replace it.
        until("a PIN is ready") { clockReads == 2 }
    }

    private fun page(id: Int) = "https://app.plex.tv/auth#?clientID=c&code=code-$id&context%5Bdevice%5D%5Bproduct%5D=Multiplex"

    @Test
    fun `the button opens the page at once with the PIN made before`() = signIn { signIn ->
        signIn.prepared()
        assertTrue("nothing shows for it", steps.isEmpty())
        signIn.start()
        assertEquals(listOf(page(1)), opened)
        assertEquals(listOf<SignInStep>(SignInStep.Browser(page(1))), steps)
        assertEquals("code-1", saved?.code)
    }

    @Test
    fun `without a PIN the button says it is busy, then opens the page`() = signIn { signIn ->
        signIn.start()
        assertEquals(listOf<SignInStep>(SignInStep.Requesting), steps)
        until("the page opened") { opened == listOf(page(1)) }
    }

    @Test
    fun `a PIN that grew old unseen is replaced without a word`() = signIn { signIn ->
        signIn.prepared()
        now = BrowserSignIn.FRESH_MS
        signIn.start()
        until("the page opened") { opened == listOf(page(2)) }
        assertTrue(ends.isEmpty())
    }

    @Test
    fun `polling signs in when nothing comes back from the page`() = signIn(pollMs = 5) { signIn ->
        signIn.start()
        until("still waiting") { checked.get() > 2 }
        linked = true
        until("signed in") { ends == listOf(PlexResult.ok("token-1")) }
        until("the PIN is dropped") { saved == null }
    }

    @Test
    fun `coming back checks at once, and an unfinished sign-in goes on waiting`() = signIn { signIn ->
        signIn.start()
        until("the first check") { checked.get() == 1 }
        signIn.checkNow()
        until("checked again") { checked.get() == 2 }
        delay(SETTLE_MS)
        assertEquals("the button is back", SignInStep.Browser(page(1), isOpen = false), steps.last())
        assertTrue(ends.isEmpty())
        signIn.start()
        assertEquals(SignInStep.Browser(page(1)), steps.last())
        assertEquals("it opens the same page", listOf(page(1), page(1)), opened)
        assertEquals(1, created.get())
        linked = true
        signIn.checkNow()
        until("signed in") { ends == listOf(PlexResult.ok("token-1")) }
    }

    @Test
    fun `polling alone never gives the button back while the page is open`() = signIn(pollMs = 5) { signIn ->
        signIn.start()
        until("polled for a while") { checked.get() > 5 }
        assertEquals(SignInStep.Browser(page(1)), steps.last())
    }

    @Test
    fun `an app that was stopped and is opened again unfinished has its button back`() {
        saved = Pin(9, "code-9", expiresAt = Instant.ofEpochMilli(LIFE_MS).toString())
        signIn { signIn ->
            assertTrue(signIn.resume())
            until("Plex was asked") { steps.last() == SignInStep.Browser(page(9), isOpen = false) }
        }
    }

    @Test
    fun `closing the page unfinished shows the button again, for the same page`() = signIn { signIn ->
        signIn.start()
        until("the first check") { checked.get() == 1 }
        signIn.pageClosed()
        until("given up") { steps.last() == SignInStep.Idle && saved == null }
        assertTrue(ends.isEmpty())
        signIn.start()
        assertEquals(SignInStep.Browser(page(1)), steps.last())
        assertEquals("no other PIN was needed", listOf(page(1), page(1)), opened)
        assertEquals(1, created.get())
    }

    @Test
    fun `closing the page after signing in signs in`() = signIn { signIn ->
        signIn.start()
        until("the first check") { checked.get() == 1 }
        linked = true
        signIn.pageClosed()
        until("signed in") { ends == listOf(PlexResult.ok("token-1")) }
        assertFalse(SignInStep.Idle in steps)
    }

    @Test
    fun `being back does nothing without a sign-in under way`() = signIn { signIn ->
        signIn.prepared()
        linked = true
        signIn.checkNow()
        signIn.pageClosed()
        delay(SETTLE_MS)
        assertEquals(0, checked.get())
        assertTrue(steps.isEmpty() && ends.isEmpty() && opened.isEmpty())

        signIn.start()
        signIn.stop()
        val before = checked.get()
        signIn.checkNow()
        delay(SETTLE_MS)
        assertTrue("a cancelled sign-in stays cancelled", checked.get() <= before + 1 && ends.isEmpty())
        assertNull(saved)
    }

    @Test
    fun `a sign-in goes on after the app was stopped, without opening the page again`() {
        saved = Pin(9, "code-9", expiresAt = Instant.ofEpochMilli(LIFE_MS).toString())
        linked = true
        signIn { signIn ->
            assertTrue(signIn.resume())
            assertEquals(listOf<SignInStep>(SignInStep.Browser(page(9))), steps)
            until("signed in") { ends == listOf(PlexResult.ok("token-9")) }
            until("the PIN is dropped") { saved == null }
            assertTrue(opened.isEmpty())
        }
    }

    @Test
    fun `a PIN that expired while the app was stopped is dropped`() {
        saved = Pin(9, "code-9", expiresAt = Instant.ofEpochMilli(LIFE_MS).toString())
        now = LIFE_MS
        signIn { signIn ->
            assertFalse(signIn.resume())
            assertNull(saved)
            assertTrue(steps.isEmpty() && ends.isEmpty())
        }
    }

    @Test
    fun `a PIN that expires while the page is open says so`() = signIn(pollMs = 5) { signIn ->
        signIn.start()
        until("waiting") { checked.get() > 0 }
        forgotten = true
        until("ended") { ends.isNotEmpty() }
        assertTrue(ends.single().errorOrNull() is PlexError.PinExpired)
        until("the PIN is dropped") { saved == null }
    }

    private companion object {
        const val LIFE_MS = 30 * 60_000L
        const val WAIT_MS = 10_000L
        const val SETTLE_MS = 100L
    }
}
