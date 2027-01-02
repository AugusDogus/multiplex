package gg.multiplex.android

import android.content.ComponentName
import android.os.Looper
import androidx.compose.ui.semantics.LiveRegionMode
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsMatcher
import androidx.compose.ui.test.assert
import androidx.compose.ui.test.assertHasClickAction
import androidx.compose.ui.test.filterToOne
import androidx.compose.ui.test.getBoundsInRoot
import androidx.compose.ui.test.hasContentDescription
import androidx.compose.ui.test.hasScrollToNodeAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onFirst
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToNode
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipeUp
import androidx.compose.ui.unit.DpRect
import androidx.compose.ui.unit.dp
import androidx.lifecycle.viewModelScope
import com.sun.net.httpserver.HttpServer
import gg.multiplex.android.playback.PlaybackService
import gg.multiplex.android.ui.MultiplexApp
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.core.account.HomeUser
import gg.multiplex.core.account.SidebarPins
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.reach.LastVisit
import gg.multiplex.core.reach.Reconnect
import java.net.InetAddress
import java.net.InetSocketAddress
import java.time.Duration
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import kotlinx.coroutines.cancel
import org.junit.After
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Before
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.RuntimeEnvironment
import org.robolectric.Shadows.shadowOf
import org.robolectric.annotation.Config

private const val WAIT_MS = 10_000L
private const val BEN = """{"id":2,"uuid":"ben","username":"ben","title":"Ben"}"""

/** The app opens on the last Home while its server keeps it waiting. What is said of that lies over the page, which does not move. */
@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], application = LonelyApplication::class)
class SlowServerTest {
    @get:Rule
    val compose = createComposeRule()

    /** Everything waits for this. */
    private val answers = CountDownLatch(1)

    /** How many rooms are open. */
    @Volatile private var rooms = 0

    /** Ben's own question about Live TV, as opposed to what Anna was told. */
    private val bensTuner = CountDownLatch(1)
    private val threads = Executors.newCachedThreadPool()
    private val rows = (1..9).joinToString(",") { row ->
        val films = (1..3).joinToString(",") { """{"ratingKey":"$row$it","key":"/library/metadata/$row$it","type":"movie","title":"Film $row-$it"}""" }
        """{"hubIdentifier":"row.$row","type":"movie","title":"Row $row","Metadata":[$films]}"""
    }
    private val sections = """{"MediaContainer":{"Directory":[{"key":"1","type":"movie","title":"Movies"}]}}"""
    private val hubs = """{"MediaContainer":{"Hub":[$rows]}}"""
    private val network = HttpServer.create(InetSocketAddress(InetAddress.getLoopbackAddress(), 0), 0).apply {
        executor = threads
        createContext("/") { exchange ->
            answers.await()
            val path = exchange.requestURI.path
            val isBen = exchange.requestHeaders.getFirst("X-Plex-Token").orEmpty().startsWith("ben")
            if (isBen && path == "/livetv/dvrs") bensTuner.countDown()
            val body = when (path) {
                "/api/v2/user" -> if (isBen) BEN else """{"id":1,"uuid":"anna","username":"anna","title":"Anna"}"""
                "/api/v2/home/users/ben/switch" -> BEN.replace("{", """{"authToken":"ben-token",""")
                // Ben may not use the tuner.
                "/livetv/dvrs" -> """{"MediaContainer":{"Dvr":[{"key":"1","lineup":"l","epgIdentifier":"epg"}]}}""".takeUnless { isBen }
                "/livetv/epg/channels" -> """{"MediaContainer":{"Channel":[{"key":"c1","title":"One"}]}}"""
                "/api/v2/resources" -> """[{"name":"Den","product":"Plex Media Server","provides":"server","clientIdentifier":"den","owned":true,"accessToken":"${if (isBen) "ben" else "anna"}-den","connections":[{"protocol":"http","address":"127.0.0.1","port":${address.port},"uri":"$origin","local":true,"relay":false}]}]"""
                "/identity" -> """{"MediaContainer":{"machineIdentifier":"den"}}"""
                "/library/sections" -> sections
                "/hubs" -> hubs
                "/rooms" -> (1..rooms).joinToString(",", """{"rooms":[""", "]}") { """{"id":"r$it","title":"Evening $it"}""" }
                else -> null
            }
            val bytes = (body ?: "{}").toByteArray()
            exchange.responseHeaders.add("Content-Type", "application/json")
            exchange.sendResponseHeaders(if (body == null) 404 else 200, bytes.size.toLong())
            exchange.responseBody.use { it.write(bytes) }
        }
        start()
    }
    private val origin: String get() = "http://127.0.0.1:${network.address.port}"
    private var model: AppViewModel? = null

    @Before
    fun setUp() {
        FakeAndroidKeyStore.install()
        LonelyApplication.origin = origin
    }

    @After
    fun tearDown() {
        answers.countDown()
        model?.viewModelScope?.cancel()
        network.stop(0)
        threads.shutdownNow()
    }

    private val app get() = RuntimeEnvironment.getApplication() as LonelyApplication

    private fun open() {
        shadowOf(app).declareComponentUnbindable(ComponentName(app, PlaybackService::class.java))
        app.graph.credentials.saveIdentity("anna-token", "anna")
        val den = VerifiedServer("Den", "den", origin, "", local = true, relay = false, owned = true)
        app.graph.credentials.saveOpened(den, "Anna")
        app.graph.lastVisits.save(LastVisit(PlexUser(1, "anna", "anna", "Anna"), den, listOf(den), SidebarPins.Empty), token = "anna-token")
        app.graph.answers.keep("anna", "den", "/library/sections", sections, secret = "anna-token")
        app.graph.answers.keep("anna", "den", "/hubs?count=12", hubs, secret = "anna-token")
        val started = AppViewModel(app).also { model = it }
        compose.setContent { MultiplexTheme { MultiplexApp(started) } }
        await { isShown("Row 1") }
    }

    private fun await(condition: () -> Boolean) = compose.waitUntil(WAIT_MS) {
        // What the network brought is still to be taken in.
        compose.waitForIdle()
        condition()
    }

    private fun isShown(text: String) = compose.onAllNodesWithText(text).fetchSemanticsNodes().isNotEmpty()

    /** Lets the server be late for so long that the app says so. */
    private fun waitInVain() {
        assertTrue("not said yet", !isShown(TITLE))
        compose.mainClock.advanceTimeBy(Reconnect.PATIENCE_MS + 1_000)
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(Reconnect.PATIENCE_MS + 1_000))
        await { isShown(TITLE) }
    }

    private fun boundsOf(text: String): DpRect = compose.onAllNodesWithText(text).onFirst().getBoundsInRoot()
    private fun page() = listOf("Row 1", "Film 1-1", "Row 2").associateWith(::boundsOf)

    private fun theNoticeMovesNothing(floor: () -> DpRect?) {
        open()
        val before = page()
        waitInVain()
        assertEquals("as it comes", before, page())
        val title = compose.onNodeWithText(TITLE)
        title.assert(SemanticsMatcher.expectValue(SemanticsProperties.LiveRegion, LiveRegionMode.Polite))
        compose.onNodeWithText("Choose Server").assertHasClickAction()
        val buttons = compose.onNodeWithText("Try Again").getBoundsInRoot()
        floor()?.let { assertTrue("above what is at the bottom: $buttons, $it", buttons.bottom <= it.top) }

        // The last row can be scrolled clear of it.
        val list = compose.onAllNodes(hasScrollToNodeAction()).onFirst()
        list.performScrollToNode(hasText("Row 9"))
        repeat(3) { list.performTouchInput { swipeUp() } }
        compose.waitForIdle()
        val last = boundsOf("Film 9-1")
        val top = title.getBoundsInRoot().top
        assertTrue("clear of the notice: $last, $top", last.bottom <= top)

        answers.countDown()
        await { !isShown(TITLE) }
        assertEquals("as it goes, even from the very end", last, boundsOf("Film 9-1"))
    }

    @Test
    fun `a profile that may not watch Live TV gets none from the one before it`() {
        open()
        answers.countDown()
        val model = checkNotNull(model)
        fun home() = (model.phase.value as? Phase.Ready)?.home
        await { home()?.liveTv != null }
        assertTrue(model.hasLiveTv.value)
        model.switchProfile(HomeUser(2, "ben", "Ben"), null)
        await { home()?.session?.user?.uuid == "ben" }
        await { bensTuner.count == 0L }
        compose.waitForIdle()
        assertNull(home()?.liveTv)
        assertFalse(model.hasLiveTv.value)
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `on a phone the notice of a slow server lies over the page, above the bar`() = theNoticeMovesNothing {
        compose.onAllNodesWithText("Library").filterToOne(hasText("Library")).getBoundsInRoot()
    }

    @Test
    @Config(qualifiers = "w1280dp-h800dp")
    fun `on a tablet it does too`() = theNoticeMovesNothing { null }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `it does not push Search down, and can be made small`() {
        open()
        compose.onNodeWithContentDescription("Search").performClick()
        await { compose.onAllNodes(hasContentDescription("Back")).fetchSemanticsNodes().isNotEmpty() }
        val field = compose.onNodeWithContentDescription("Back").getBoundsInRoot()
        waitInVain()
        assertEquals(field, compose.onNodeWithContentDescription("Back").getBoundsInRoot())
        val open = compose.onNodeWithText(TITLE).getBoundsInRoot()
        assertTrue("below the field: $open", open.top > field.bottom + 100.dp)
        compose.onNodeWithContentDescription("Show less").performClick()
        compose.waitForIdle()
        assertTrue(!isShown("Choose Server"))
        assertTrue("it shrinks toward the bottom", compose.onNodeWithText(TITLE).getBoundsInRoot().top > open.top)
    }

    private fun roomsWait(count: Int) = compose.onAllNodesWithContentDescription("Watch Together, $count").fetchSemanticsNodes().isNotEmpty()

    /** Lets Home look for rooms once more. */
    private fun lookAgain() {
        compose.mainClock.advanceTimeBy(ROOMS_MS)
        shadowOf(Looper.getMainLooper()).idleFor(Duration.ofMillis(ROOMS_MS))
    }

    private fun aRoomMovesNothing() {
        open()
        val before = page()
        rooms = 2
        answers.countDown()
        await { roomsWait(2) }
        assertEquals("as the rooms come", before, page())
        assertFalse("the row waits", isShown("Watch Together"))
        val button = compose.onNodeWithContentDescription("Watch Together, 2")
        button.assertHasClickAction().assert(SemanticsMatcher.expectValue(SemanticsProperties.LiveRegion, LiveRegionMode.Polite)).assert(SemanticsMatcher.expectValue(SemanticsProperties.Role, Role.Button))
        button.performClick()
        compose.waitForIdle()
        assertTrue("the row is where the first one was", boundsOf("Watch Together").top == before.getValue("Row 1").top)
        assertFalse(roomsWait(2))
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `on a phone rooms that come late wait in a button, which brings their row in at the top`() = aRoomMovesNothing()

    @Test
    @Config(qualifiers = "w1280dp-h800dp")
    fun `and on a tablet`() = aRoomMovesNothing()

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `the button leads back up from further down, and goes with the last room`() {
        open()
        answers.countDown()
        compose.onAllNodes(hasScrollToNodeAction()).onFirst().performScrollToNode(hasText("Row 9"))
        rooms = 1
        lookAgain()
        await { roomsWait(1) }
        rooms = 0
        lookAgain()
        await { !roomsWait(1) }
        rooms = 1
        lookAgain()
        await { roomsWait(1) }
        compose.onNodeWithContentDescription("Watch Together, 1").performClick()
        compose.waitForIdle()
        assertTrue(boundsOf("Watch Together").top < boundsOf("Row 1").top)
        assertFalse(roomsWait(1))
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `without a press the row is there on the next visit`() {
        open()
        rooms = 1
        answers.countDown()
        await { roomsWait(1) }
        compose.onAllNodesWithText("Downloads").onFirst().performClick()
        await { !isShown("Row 1") }
        compose.onAllNodesWithText("Home").onFirst().performClick()
        await { isShown("Watch Together") }
        assertTrue(boundsOf("Watch Together").top < boundsOf("Row 1").top)
        assertFalse(roomsWait(1))
    }

    private companion object {
        /** A little longer than Home waits between two looks for rooms. */
        const val ROOMS_MS = 10_500L
        const val TITLE = "Waiting for Den"
    }
}
