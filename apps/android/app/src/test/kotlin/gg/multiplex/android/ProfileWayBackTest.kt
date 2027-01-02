package gg.multiplex.android

import android.content.ComponentName
import android.os.Looper
import androidx.activity.OnBackPressedDispatcher
import androidx.activity.compose.LocalOnBackPressedDispatcherOwner
import androidx.compose.runtime.Composable
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onLast
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performKeyInput
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.pressKey
import androidx.lifecycle.viewModelScope
import com.sun.net.httpserver.HttpServer
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.ui.MultiplexApp
import gg.multiplex.android.ui.screens.SIGN_OUT
import gg.multiplex.android.ui.screens.SWITCH_PROFILE
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.android.ui.tv.TvApp
import gg.multiplex.android.ui.tv.TvTheme
import gg.multiplex.core.net.Endpoints
import gg.multiplex.core.reach.NextTry
import gg.multiplex.core.reach.Reconnect
import java.net.InetAddress
import java.net.InetSocketAddress
import java.time.Duration
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger
import kotlinx.coroutines.cancel
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

/** The app on a plex.tv of its own, which lists no server for anybody. */
class LonelyApplication : MultiplexApplication() {
    override val graph: AppGraph by lazy { AppGraph(this, Endpoints.Emulator(origin)) }

    companion object {
        @Volatile var origin = ""
    }
}

/** A profile without a server is not a dead end: its card leads back to the other profiles. */
@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = LonelyApplication::class)
class ProfileWayBackTest {
    @get:Rule
    val compose = createComposeRule()

    @Volatile private var people = listOf(GUEST, SAM)
    @Volatile private var isAway = false
    private val tries = AtomicInteger()

    /** Holds the list of profiles back until it is counted down. */
    private var listed = CountDownLatch(0)
    private val threads = Executors.newCachedThreadPool()
    private val plexTv = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0).apply {
        executor = threads
        createContext("/") { exchange ->
            val path = exchange.requestURI.path
            val isSam = exchange.requestHeaders.getFirst("X-Plex-Token") == "sam-token"
            val (status, body) = when {
                isAway -> 503 to "{}"
                path == "/api/v2/user" -> 200 to if (isSam) SAM else GUEST
                path == "/api/v2/resources" -> (200 to "[]").also { tries.incrementAndGet() }
                path == "/api/v2/home/users" -> listed.await().let { 200 to """{"users":$people}""" }
                path == "/api/v2/home/users/sam/switch" -> if (exchange.requestURI.query == "pin=1234") 201 to SAM.replace("{", """{"authToken":"sam-token",""") else 403 to "{}"
                else -> 404 to "{}"
            }
            exchange.responseHeaders.add("Content-Type", "application/json")
            exchange.sendResponseHeaders(status, body.toByteArray().size.toLong())
            exchange.responseBody.use { it.write(body.toByteArray()) }
        }
        start()
    }
    private var model: AppViewModel? = null
    private lateinit var back: OnBackPressedDispatcher

    @Before
    fun setUp() {
        FakeAndroidKeyStore.install()
        LonelyApplication.origin = "http://127.0.0.1:${plexTv.address.port}"
    }

    @After
    fun tearDown() {
        listed.countDown()
        model?.viewModelScope?.cancel()
        plexTv.stop(0)
        threads.shutdownNow()
    }

    private val app get() = RuntimeEnvironment.getApplication() as LonelyApplication

    private fun start(screen: @Composable (AppViewModel) -> Unit): AppViewModel {
        shadowOf(app).declareComponentUnbindable(ComponentName(app, PlaybackService::class.java))
        app.graph.credentials.saveIdentity("guest-token", "guest")
        val started = AppViewModel(app).also { model = it }
        compose.setContent {
            back = checkNotNull(LocalOnBackPressedDispatcherOwner.current).onBackPressedDispatcher
            screen(started)
        }
        return started
    }

    private fun onPhone() = start { MultiplexTheme { MultiplexApp(it) } }
    private fun onTv() = start { TvTheme { TvApp(it) } }

    private fun await(condition: () -> Boolean) = compose.waitUntil(WAIT_MS) {
        // What the network brought is still to be taken in.
        compose.waitForIdle()
        condition()
    }
    private fun isShown(text: String) = compose.onAllNodesWithText(text).fetchSemanticsNodes().isNotEmpty()
    private fun awaitText(text: String) = await { isShown(text) }
    private fun awaitProfiles(model: AppViewModel) = await { model.profiles.value is Remote.Loaded }
    private fun state(model: AppViewModel) = (model.phase.value as? Phase.Reaching)?.state ?: throw AssertionError("was ${model.phase.value}")

    /** Waits out the longest time to a next try. */
    private fun sitOutTheWait() {
        compose.mainClock.advanceTimeBy(Reconnect.delayMs(tries = 10) + 1_000)
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(Reconnect.delayMs(tries = 10) + 1_000))
        compose.waitForIdle()
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `the phone's card leads to the other profiles, keeps a wrong PIN there, and switches`() {
        val model = onPhone()
        awaitText(SWITCH_PROFILE)
        assertEquals("there is no server to choose", false, isShown("Choose Server"))
        compose.onNodeWithText(SWITCH_PROFILE).performClick()
        awaitText("Sam")
        compose.onNodeWithContentDescription("Current profile", useUnmergedTree = true).assertExists()
        await { state(model).next is NextTry.Waiting }
        val before = tries.get()
        sitOutTheWait()
        assertEquals("nothing is tried while the viewer chooses", before, tries.get())

        compose.onNodeWithText("Sam").performClick()
        compose.onNode(hasSetTextAction()).performTextInput("1111")
        compose.onNodeWithText("Switch").performClick()
        awaitText("Plex did not accept that PIN for Sam. You are still signed in as Guest. Check the PIN, then try again.")
        assertEquals("guest-token", app.graph.credentials.token)
        assertEquals(before, tries.get())

        model.switchProfile(model.people().first { it.uuid == "sam" }, "1234")
        await { app.graph.credentials.token == "sam-token" }
        await { (model.phase.value as? Phase.Reaching)?.let { it.offlineProfile == "sam" && it.state.hasCard } == true }
        compose.waitForIdle()
        assertEquals("the list has closed", false, isShown("Guest"))
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `signing out on the phone's card asks first`() {
        val model = onPhone()
        awaitText("No server to connect to")
        compose.onNodeWithText(SIGN_OUT).performClick()
        awaitText(SIGN_OUT_QUESTION)
        assertEquals("guest-token", app.graph.credentials.token)
        compose.onNodeWithText("Cancel").performClick()
        await { !isShown(SIGN_OUT_QUESTION) }
        assertEquals("guest-token", app.graph.credentials.token)

        compose.onNodeWithText(SIGN_OUT).performClick()
        awaitText(SIGN_OUT_QUESTION)
        compose.onAllNodesWithText(SIGN_OUT).onLast().performClick()
        await { model.phase.value is Phase.SignIn }
        assertEquals(null, app.graph.credentials.token)
    }

    @Test
    fun `one profile, or a plex tv that is away, has no button`() {
        people = listOf(GUEST)
        val model = onPhone()
        awaitProfiles(model)
        awaitText("No server to connect to")
        assertEquals(false, isShown(SWITCH_PROFILE))

        people = listOf(GUEST, SAM)
        model.loadProfiles()
        awaitText(SWITCH_PROFILE)
        isAway = true
        model.tryAgain()
        awaitText("Cannot reach plex.tv")
        assertEquals(false, isShown(SWITCH_PROFILE))
        assertEquals("plex.tv has not said that there is none", true, isShown("Choose Server"))
    }

    @Test
    @Config(qualifiers = "w960dp-h540dp-land-television-xhdpi")
    fun `on television the button comes without moving focus, and Back from the list returns to it`() {
        listed = CountDownLatch(1)
        val model = onTv()
        awaitText("Sign Out")
        press(Key.DirectionDown)
        compose.onNode(hasText("Sign Out")).assertIsFocused()
        listed.countDown()
        awaitText(SWITCH_PROFILE)
        compose.waitForIdle()
        compose.onNode(hasText("Sign Out")).assertIsFocused()
        assertEquals(false, isShown("Choose Server"))

        press(Key.DirectionLeft)
        press(Key.Enter)
        awaitText("Sam")
        await { state(model).next is NextTry.Waiting }
        val before = tries.get()
        sitOutTheWait()
        assertEquals("nothing is tried while the viewer chooses", before, tries.get())
        compose.runOnUiThread { back.onBackPressed() }
        await { !isShown("Sam") }
        compose.onNode(hasText(SWITCH_PROFILE)).assertIsFocused()
        await { tries.get() > before }
    }

    private fun press(key: Key) {
        compose.onNode(isFocused()).performKeyInput { pressKey(key) }
        compose.waitForIdle()
    }

    private fun AppViewModel.people() = (profiles.value as? Remote.Loaded)?.value.orEmpty()

    private companion object {
        const val SIGN_OUT_QUESTION = "$SIGN_OUT?"
        const val WAIT_MS = 10_000L
        const val GUEST = """{"id":1,"uuid":"guest","username":"guest","title":"Guest","guest":true}"""
        const val SAM = """{"id":2,"uuid":"sam","username":"sam","title":"Sam","admin":true,"protected":true}"""
    }
}
