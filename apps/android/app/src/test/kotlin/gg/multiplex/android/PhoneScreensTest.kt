package gg.multiplex.android

import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.input.nestedscroll.NestedScrollSource
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.text.TextLayoutResult
import androidx.compose.ui.text.rememberTextMeasurer
import androidx.compose.ui.test.assertCountEquals
import androidx.compose.ui.test.assertIsEnabled
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.assertIsNotSelected
import androidx.compose.ui.test.assertIsSelected
import androidx.compose.ui.test.click
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.hasAnyDescendant
import androidx.compose.ui.test.hasClickAction
import androidx.compose.ui.test.hasProgressBarRangeInfo
import androidx.compose.ui.test.hasScrollToIndexAction
import androidx.compose.ui.test.hasText
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onAllNodesWithContentDescription
import androidx.compose.ui.test.onAllNodesWithText
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performScrollToIndex
import androidx.compose.ui.test.performSemanticsAction
import androidx.compose.ui.test.performTouchInput
import androidx.compose.ui.test.swipe
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.width
import gg.multiplex.android.playback.NowPlaying
import gg.multiplex.android.playback.PlaybackStatus
import gg.multiplex.android.ui.PageReach
import gg.multiplex.android.ui.PageReachScope
import gg.multiplex.android.ui.TitleScroll
import gg.multiplex.android.ui.UpNextCard
import gg.multiplex.android.ui.primitives.FAST_SCROLL
import gg.multiplex.android.ui.primitives.LocalGrip
import gg.multiplex.android.ui.primitives.LocalReturns
import gg.multiplex.android.ui.primitives.MultiplexShelf
import gg.multiplex.android.ui.primitives.PullToRefresh
import gg.multiplex.android.ui.primitives.ShelvesSkeleton
import gg.multiplex.android.ui.primitives.pastEdge
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.screens.AccountDrawer
import gg.multiplex.android.ui.screens.BrowseTile
import gg.multiplex.android.ui.screens.Drawer
import gg.multiplex.android.ui.screens.DrawerFrame
import gg.multiplex.android.ui.screens.FileInfo
import gg.multiplex.android.ui.screens.Guide
import gg.multiplex.android.ui.screens.LibraryTabs
import gg.multiplex.android.ui.screens.Message
import gg.multiplex.android.ui.screens.NoDownloads
import gg.multiplex.android.ui.screens.PersonRow
import gg.multiplex.android.ui.screens.PlayButton
import gg.multiplex.android.ui.screens.PosterGrid
import gg.multiplex.android.ui.screens.RecentSearches
import gg.multiplex.android.ui.screens.RoomPanel
import gg.multiplex.android.ui.screens.SignInScreen
import gg.multiplex.android.ui.screens.SignOutQuestion
import gg.multiplex.android.ui.screens.SongControls
import gg.multiplex.android.ui.screens.SongPlayer
import gg.multiplex.android.ui.screens.hubShelves
import gg.multiplex.android.ui.screens.keyed
import gg.multiplex.android.ui.screens.rememberGuide
import gg.multiplex.android.ui.theme.MultiplexTheme
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.auth.Subscription
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.Dvr
import gg.multiplex.core.media.FileBrief
import gg.multiplex.core.media.Hub
import gg.multiplex.core.media.InfoRow
import gg.multiplex.core.media.LibraryCategory
import gg.multiplex.core.media.MediaItem
import gg.multiplex.core.media.PersonHit
import gg.multiplex.core.media.TrackLine
import gg.multiplex.core.net.PlexError
import gg.multiplex.core.playback.MediaTrack
import gg.multiplex.core.playback.PlaybackSetting
import gg.multiplex.core.reach.ReachWhy
import gg.multiplex.core.reach.Reaching
import gg.multiplex.core.reach.Unreached
import gg.multiplex.core.syncplay.LinkState
import gg.multiplex.core.syncplay.RoomSnapshot
import gg.multiplex.core.syncplay.Seat as SyncplaySeat
import gg.multiplex.core.syncplay.SyncplayMachine
import gg.multiplex.core.together.Room
import gg.multiplex.core.together.RoomUser
import kotlinx.coroutines.CompletableDeferred
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/** Real phone composables, laid out with what servers really send. */
@RunWith(RobolectricTestRunner::class)
class PhoneScreensTest {
    @get:Rule
    val compose = createComposeRule()

    private fun movie(key: String, title: String) = MediaItem(ratingKey = key, key = "/library/metadata/$key", type = "movie", title = title)

    @Test
    fun `a shelf shows an item its server listed twice once`() {
        val heat = movie("1", "Heat")
        compose.setContent { MultiplexTheme { MultiplexShelf("Recently Added", listOf(heat, movie("2", "Ronin"), heat), key = { it.ratingKey }) { Text(it.title) } } }
        compose.onAllNodesWithText("Heat").assertCountEquals(1)
        compose.onNodeWithText("Ronin").assertExists()
    }

    @Test
    fun `a guide left open is loaded again once its first hour has passed`() {
        val server = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "t", local = true, relay = false, owned = true)
        var now by mutableLongStateOf(0L)
        var shown: Guide = Guide.Loading
        var loads = 0
        compose.setContent {
            shown = rememberGuide(server, now) {
                loads++
                LiveTv(listOf(Dvr("dvr-1", lineup = "lineup") to emptyList()), emptyList(), windowStartMs = now, windowEndMs = now + 4 * HOUR_MS)
            }
        }
        compose.waitForIdle()
        now = LiveTv.MAX_AGE_MS - 1
        compose.waitForIdle()
        assertEquals("still current", 1, loads)
        // Plex corrects its listings as it goes, so an open guide is read again every few minutes.
        now = LiveTv.MAX_AGE_MS
        compose.waitForIdle()
        assertEquals(2, loads)
        now = 5 * HOUR_MS
        compose.waitForIdle()
        assertEquals(3, loads)
        assertEquals("programs can be tuned again", 5 * HOUR_MS, (shown as? Guide.Ready)?.tv?.windowStartMs)
    }

    @Test
    fun `a page whose server is gone keeps its skeleton, and one that failed otherwise says why`() {
        var reach by mutableStateOf(PageReach(Reaching("Den", "Augie", Unreached(ReachWhy.Server))))
        var error by mutableStateOf<PlexError>(PlexError.Network("List", "u", "refused", "Cannot reach Den."))
        compose.setContent { MultiplexTheme { PageReachScope(reach) { Message(error, onRetry = {}) { ShelvesSkeleton("Loading libraries") } } } }
        compose.onNodeWithContentDescription("Not here yet").assertExists()
        compose.onNodeWithText("Cannot reach Den.").assertDoesNotExist()
        assertTrue("the notice says that something is missing", reach.lacks.count > 0)
        error = PlexError.Http("List", "u", 403, "Not allowed.")
        compose.onNodeWithText("Not allowed.").assertExists()
        assertEquals(0, reach.lacks.count)
        error = PlexError.Network("List", "u", "refused", "Cannot reach Cabin.")
        reach = PageReach()
        compose.onNodeWithText("Cannot reach Cabin.").assertExists()
    }

    @Test
    fun `a guide that found nothing is asked for again once a server is back`() {
        val server = VerifiedServer("Den", "machine-den", "https://den.plex.direct:32400", "t", local = true, relay = false, owned = true)
        var returns by mutableIntStateOf(0)
        var shown: Guide = Guide.Loading
        var tv: LiveTv? = null
        compose.setContent { CompositionLocalProvider(LocalReturns provides returns) { shown = rememberGuide(server, 0) { tv } } }
        compose.waitForIdle()
        assertEquals(Guide.None, shown)
        tv = LiveTv(listOf(Dvr("dvr-1", lineup = "lineup") to emptyList()), emptyList(), windowStartMs = 0, windowEndMs = 4 * HOUR_MS)
        returns++
        compose.waitForIdle()
        assertTrue("$shown", shown is Guide.Ready)
    }

    @Test
    fun `the song player shows where the song is, and goes back, on and to any place in it`() {
        val now = NowPlaying("1", "Spit", "Llamigos", null, MediaTrack.Audio, live = false)
        val song = PlaybackStatus.Active(now, positionMs = 65_000, durationMs = 400_000, paused = false, buffering = false, rate = 1f, hasNext = false, sampledAtMs = 0)
        val pressed = mutableListOf<String>()
        compose.setContent {
            MultiplexTheme { SongPlayer(song, SongControls({ pressed += "pause" }, { pressed += "previous" }, { pressed += "next" }, { pressed += "seek ${it / 1_000}" }, {})) }
        }
        compose.onNodeWithText("1:05").assertExists()
        compose.onNodeWithText("6:40").assertExists()
        compose.onNodeWithContentDescription("Previous track").performClick()
        compose.onNodeWithContentDescription("Pause").performClick()
        compose.onNodeWithContentDescription("Next track").assertIsNotEnabled()
        compose.onNodeWithContentDescription("Position").performSemanticsAction(SemanticsActions.SetProgress) { it(0.5f) }
        assertEquals(listOf("previous", "pause", "seek 200"), pressed)
    }

    @Test
    fun `Up Next says when it starts, only if it starts by itself, and can be dismissed`() {
        val next = MediaItem("3", "/library/metadata/3", "episode", "Freedom Day", grandparentTitle = "Silo", parentIndex = 1, index = 2)
        val pressed = mutableListOf<String>()
        var seconds by mutableStateOf<Int?>(12)
        compose.setContent { MultiplexTheme { UpNextCard(next, seconds, { pressed += "dismiss" }, { pressed += "play" }) } }
        compose.onNodeWithText("Playing in 12s").assertExists()
        compose.onNodeWithText("Dismiss").performClick()
        compose.onNodeWithText("Play Now").performClick()
        assertEquals(listOf("dismiss", "play"), pressed)
        seconds = null
        compose.onAllNodesWithText("Playing in", substring = true).assertCountEquals(0)
    }

    @Test
    fun `Up Next shows that the room is on its way to the next episode, and cannot be pressed twice`() {
        val next = MediaItem("3", "/library/metadata/3", "episode", "Freedom Day", parentIndex = 1, index = 2)
        compose.setContent { MultiplexTheme { UpNextCard(next, seconds = null, onDismiss = {}, onPlay = {}, isOpening = true) } }
        compose.onNodeWithContentDescription("Opening the next episode").assertExists()
        compose.onAllNodesWithText("Play Now").assertCountEquals(0)
        compose.onAllNodesWithText("Dismiss").assertCountEquals(0)
    }

    @Test
    fun `the player's room panel says who is here, and has Invite and Leave`() {
        val you = PlexUser(37, "u37", "augie", "Augie")
        val room = Room("r1", "Heat", users = listOf(RoomUser(37, "Augie"), RoomUser(81, "Sam"), RoomUser(82, "Robin")))
        val machine = SyncplayMachine("augie", 0, paused = false, positionMs = 0, lastUpdateMs = 0)
        val snapshot = RoomSnapshot(machine, mapOf("augie" to SyncplaySeat("augie", true), "sam" to SyncplaySeat("sam", false)), LinkState.Open)
        val pressed = mutableListOf<String>()
        var hosting by mutableStateOf(true)
        assertEquals("nobody is known to be in a room that is gone", emptyList<Seat>(), Seat.here(room, snapshot.copy(link = LinkState.Closed), you, emptyList()))
        compose.setContent {
            MultiplexTheme { RoomPanel(Seat.here(room, snapshot, you, emptyList()), { pressed += "invite" }.takeIf { hosting }, onReconnect = null, { pressed += "leave" }, {}) }
        }
        compose.onNodeWithText("2 viewers").assertExists()
        compose.onNodeWithText("Augie (You)").assertExists()
        compose.onNodeWithText("Buffering").assertExists()
        compose.onAllNodesWithText("Robin").assertCountEquals(0)
        compose.onAllNodesWithText("Reconnect").assertCountEquals(0)
        compose.onNodeWithText("Invite Friends").performClick()
        compose.onNodeWithText("Leave Room").performClick()
        assertEquals(listOf("invite", "leave"), pressed)
        hosting = false
        compose.onAllNodesWithText("Invite Friends").assertCountEquals(0)
    }

    @Test
    fun `signing in, the card keeps its words and its height, and only the button waits`() {
        var step by mutableStateOf<SignInStep>(SignInStep.Idle)
        val pressed = mutableListOf<String>()
        compose.setContent { MultiplexTheme { SignInScreen(step, { pressed += "start" }, { pressed += "back" }, { pressed += "cancel" }) } }
        fun button() = compose.onNode(hasClickAction() and hasAnyDescendant(hasText("Sign in with Plex")), useUnmergedTree = true).getUnclippedBoundsInRoot()
        fun terms() = compose.onNodeWithText("Multiplex is not affiliated with or endorsed by Plex.").getUnclippedBoundsInRoot()
        val before = button() to terms()
        compose.onNodeWithText("Sign in with Plex").performClick()
        for (waits in listOf(SignInStep.Requesting, SignInStep.Browser("page"))) {
            step = waits
            compose.onNodeWithText("Sign in with your Plex account to continue").assertExists()
            compose.onNodeWithContentDescription("Waiting for Plex sign-in", useUnmergedTree = true).assertExists()
            assertEquals("$waits", before, button() to terms())
        }
        step = SignInStep.Browser("page", isOpen = false)
        compose.onAllNodesWithContentDescription("Waiting for Plex sign-in", useUnmergedTree = true).assertCountEquals(0)
        compose.onNodeWithText("Sign in with Plex").performClick()
        assertEquals("nobody came back, as nobody left", listOf("start", "start"), pressed)
    }

    @Test
    fun `a person found by search says which libraries they are in, and opens`() {
        val den = VerifiedServer("Den", "den", "https://den", "t", local = true, relay = false)
        var opened = 0
        compose.setContent { MultiplexTheme { PersonRow(PersonHit(den, "Ana Reyes", "/all?actor=5", null, listOf("Movies", "TV Shows"))) { opened++ } } }
        compose.onNodeWithText("Movies · TV Shows").assertExists()
        compose.onNodeWithText("Den").assertExists()
        compose.onNodeWithText("Ana Reyes").performClick()
        assertEquals(1, opened)
    }

    @Test
    fun `Play can be pressed before it is known what it starts, and then plays by itself`() {
        var target by mutableStateOf<PlayState>(PlayState.Loading)
        val played = mutableListOf<String>()
        compose.setContent { MultiplexTheme { PlayButton(target, Modifier) { played += it.title } } }
        compose.onNodeWithText("Play").assertIsEnabled()
        compose.onAllNodes(hasProgressBarRangeInfo(ProgressBarRangeInfo.Indeterminate)).assertCountEquals(0)
        val width = compose.onNodeWithText("Play").getUnclippedBoundsInRoot().width
        compose.onNodeWithText("Play").performClick()
        compose.onAllNodes(hasProgressBarRangeInfo(ProgressBarRangeInfo.Indeterminate)).assertCountEquals(1)
        assertEquals("the same size with its spinner", width, compose.onNodeWithText("Play").getUnclippedBoundsInRoot().width)
        assertEquals(emptyList<String>(), played)
        target = PlayState.Ready(movie("1", "Heat"))
        compose.waitForIdle()
        assertEquals(listOf("Heat"), played)
        target = PlayState.Ready(movie("1", "Heat").copy(year = 1995))
        compose.waitForIdle()
        assertEquals("once", listOf("Heat"), played)
        compose.onNodeWithText("Play").performClick()
        assertEquals(2, played.size)
    }

    @Test
    fun `two hubs with one identifier are both shown`() {
        val hubs = listOf("Top Rated", "More Top Rated").map { Hub("movie.toprated", it, items = listOf(movie("1", "Heat"))) }
        compose.setContent { MultiplexTheme { LazyColumn { hubShelves(keyed(hubs)) { Text(it.title) } } } }
        hubs.forEach { compose.onNodeWithText(it.title).assertExists() }
    }

    private val films = (1..30).map { movie("$it", "Film $it") }
    private val newest = movie("99", "Newest")

    private fun leftOf(title: String) = compose.onNodeWithText(title).getUnclippedBoundsInRoot().left.value
    private fun topOf(title: String) = compose.onNodeWithText(title).getUnclippedBoundsInRoot().top.value

    @Test
    fun `a shelf at its start shows what comes in front, and a scrolled one stays where it is`() {
        var shown by mutableStateOf(films)
        compose.setContent { MultiplexTheme { MultiplexShelf("Recently Added", shown, key = { it.ratingKey }) { Text(it.title, Modifier.width(150.dp)) } } }
        val start = leftOf("Film 1")
        shown = listOf(newest) + films
        compose.waitForIdle()
        assertEquals("the newest stands at the edge", start, leftOf("Newest"), 1f)

        compose.onNode(hasScrollToIndexAction()).performScrollToIndex(6)
        compose.waitForIdle()
        val place = leftOf("Film 7")
        shown = listOf(movie("100", "Newer still")) + shown
        compose.waitForIdle()
        assertEquals("what was looked at stays", place, leftOf("Film 7"), 1f)
    }

    @Test
    fun `a grid at its top shows what comes in front, and a scrolled one stays where it is`() {
        var shown by mutableStateOf(films)
        compose.setContent { MultiplexTheme { PosterGrid(first = shown.first().ratingKey) { items(shown, key = { it.ratingKey }) { Text(it.title, Modifier.height(200.dp)) } } } }
        val start = topOf("Film 1")
        shown = (1..3).map { movie("9$it", "Newest $it") } + films
        compose.waitForIdle()
        assertEquals("the newest are on top", start, topOf("Newest 1"), 1f)

        compose.onNode(hasScrollToIndexAction()).performScrollToIndex(15)
        compose.waitForIdle()
        val place = topOf("Film 13")
        shown = (4..6).map { movie("9$it", "Newest $it") } + shown
        compose.waitForIdle()
        assertEquals("what was looked at stays", place, topOf("Film 13"), 1f)
    }

    /** A grid as wide as a phone, with a button at the right edge of every third tile. */
    private fun longGrid(pressed: MutableList<Int>, held: MutableList<Int>) = compose.setContent {
        MultiplexTheme {
            PosterGrid(bubble = { "M" }) {
                items(3_000) { slot ->
                    val grip = LocalGrip.current
                    Box(Modifier.fillMaxWidth().height(200.dp).combinedClickable(onLongClick = { if (!grip.isHeld) held += slot }) { pressed += slot }) { Text("Film $slot") }
                }
            }
        }
    }

    private fun firstShown(): Int = (0 until 3_000).first { compose.onAllNodesWithText("Film $it").fetchSemanticsNodes().isNotEmpty() }

    @Test
    fun `the handle of a long grid takes it anywhere, and leaves a tap to the tile under it`() {
        val pressed = mutableListOf<Int>()
        val held = mutableListOf<Int>()
        longGrid(pressed, held)
        val root = compose.onRoot()
        // At rest there is no handle to take hold of: this only scrolls.
        root.performTouchInput { swipe(Offset(right - 20f, top + 200f), Offset(right - 20f, top + 100f), 200) }
        compose.waitForIdle()
        val scrolled = firstShown()
        assertTrue("$scrolled", scrolled < 12)
        // It is there while the list has just moved. A tap on it is a tap on the tile.
        root.performTouchInput { click(Offset(right - 20f, top + 40f)) }
        compose.waitForIdle()
        assertEquals(1, pressed.size)
        root.performTouchInput { swipe(Offset(right - 20f, top + 200f), Offset(right - 20f, top + 150f), 200) }
        root.performTouchInput {
            down(Offset(right - 20f, top + 40f))
            advanceEventTime(300)
            repeat(20) { moveBy(Offset(0f, height / 40f)) }
        }
        compose.onNodeWithText("M", useUnmergedTree = true).assertExists()
        root.performTouchInput { up() }
        compose.waitForIdle()
        assertTrue("${firstShown()}", firstShown() in 1_000..2_000)
        assertEquals("nothing under the finger was pressed", 1 to 0, pressed.size to held.size)
        compose.onNodeWithText("M", useUnmergedTree = true).assertDoesNotExist()
    }

    @Test
    fun `TalkBack steps through a long grid, and a short one has no handle`() {
        var count by mutableIntStateOf(3_000)
        compose.setContent { MultiplexTheme { PosterGrid { items(count) { Text("Film $it", Modifier.height(200.dp)) } } } }
        compose.onNodeWithContentDescription(FAST_SCROLL).performSemanticsAction(SemanticsActions.SetProgress) { it(0.5f) }
        compose.waitForIdle()
        assertTrue("${firstShown()}", firstShown() in 1_400..1_600)
        count = 6
        compose.waitForIdle()
        compose.onNodeWithContentDescription(FAST_SCROLL).assertDoesNotExist()
    }

    @Test
    fun `Get Info says how many tracks a file has, and lists them only when asked`() {
        val subtitles = listOf(TrackLine("English", listOf("SRT", "SDH")), TrackLine("Italiano", listOf("SRT")), TrackLine("Polski", listOf("SRT", "Forced")))
        compose.setContent { MultiplexTheme { FileInfo(FileBrief(null, "/films/heat.mkv", listOf(InfoRow("Size", "22 GB")), listOf(TrackLine("English", listOf("EAC3", "5.1"))), subtitles)) } }
        compose.onNodeWithText("22 GB").assertExists()
        compose.onNodeWithText("3 languages").assertExists()
        compose.onNodeWithText("Polski").assertDoesNotExist()
        compose.onNodeWithText("3 languages").performClick()
        compose.onNodeWithText("Polski").assertExists()
        compose.onNodeWithText("SRT · Forced").assertExists()
        compose.onNodeWithText("3 languages").performClick()
        compose.onNodeWithText("Polski").assertDoesNotExist()
    }

    @Test
    fun `pulling a list down reads it again while its tiles stay`() {
        var asked = 0
        val answer = CompletableDeferred<Unit>()
        compose.setContent {
            MultiplexTheme {
                PullToRefresh(0.dp, onRefresh = { asked++; answer.await() }) {
                    LazyColumn(Modifier.fillMaxSize()) { items(films.size) { Text(films[it].title, Modifier.fillMaxWidth().height(80.dp)) } }
                }
            }
        }
        compose.onRoot().performTouchInput { swipe(Offset(centerX, 20f), Offset(centerX, bottom - 20f), 400) }
        compose.waitForIdle()
        assertEquals(1, asked)
        compose.onNodeWithText("Film 1").assertExists()
        compose.onNodeWithContentDescription("Refreshing").assertExists()
        answer.complete(Unit)
        compose.mainClock.advanceTimeBy(1_000)
        compose.waitForIdle()
        compose.onNodeWithContentDescription("Refreshing").assertDoesNotExist()
    }

    private val robin = PlexUser(1, "u1", "robin", "Robin", email = "robin@example.invalid", subscription = Subscription(active = true), subscriptionDescription = "Lifetime Plex Pass")

    @Test
    fun `the account drawer has a row for profiles and servers only when there are more of them`() {
        val opened = mutableListOf<Drawer>()
        var profiles by mutableIntStateOf(1)
        var server by mutableStateOf<String?>(null)
        compose.setContent { MultiplexTheme { AccountDrawer(robin, profiles, server) { opened += it } } }
        compose.onNodeWithText("Lifetime Plex Pass").assertExists()
        compose.onNodeWithText("robin@example.invalid").assertDoesNotExist()
        compose.onNodeWithText("Switch Profile").assertDoesNotExist()
        compose.onNodeWithText("Server").assertDoesNotExist()
        profiles = 3
        server = "Den"
        compose.onNodeWithText("3 profiles").performClick()
        compose.onNodeWithText("Den").performClick()
        compose.onNodeWithText("Settings").performClick()
        compose.onNodeWithText("Sign Out").performClick()
        assertEquals(listOf(Drawer.Profiles, Drawer.Servers, Drawer.Settings, Drawer.SignOut), opened)
    }

    @Test
    fun `everything the drawer opens leads back to the drawer`() {
        val all = listOf(Drawer.Profiles, Drawer.Servers, Drawer.Settings, Drawer.Playback, Drawer.Choices(PlaybackSetting.entries.first()), Drawer.About, Drawer.SignOut)
        all.forEach { opened -> assertEquals("$opened", Drawer.Account, generateSequence<Drawer>(opened) { it.up }.last()) }
    }

    @Test
    @Config(qualifiers = "w411dp-h891dp")
    fun `signing out asks first, and says only what becomes of downloads`() = signingOut("phone")

    @Test
    @Config(qualifiers = "w800dp-h1280dp")
    fun `on a tablet the question before signing out names the tablet`() = signingOut("tablet")

    private fun signingOut(device: String) {
        val pressed = mutableListOf<String>()
        var downloads by mutableIntStateOf(2)
        compose.setContent { MultiplexTheme { SignOutQuestion(downloads, { pressed += "back" }, { pressed += "out" }) } }
        fun words() = compose.onAllNodes(hasText("", substring = true), useUnmergedTree = true).fetchSemanticsNodes().flatMap { it.config[SemanticsProperties.Text] }.map { it.text }
        assertEquals(listOf("Sign Out?", "Your 2 downloads stay on this $device, hidden until you sign back in.", "Cancel", "Sign Out"), words())
        downloads = 1
        compose.onNodeWithText("Your download stays on this $device, hidden until you sign back in.").assertExists()
        downloads = 0
        compose.waitForIdle()
        assertEquals(listOf("Sign Out?", "Cancel", "Sign Out"), words())
        compose.onNodeWithText("Cancel").performClick()
        assertEquals("nothing happens before it is confirmed", listOf("back"), pressed)
        compose.onNodeWithText("Sign Out").performClick()
        assertEquals(listOf("back", "out"), pressed)
    }

    private fun heightOf(tag: String) = compose.onNodeWithTag(tag).getUnclippedBoundsInRoot().run { bottom - top }.value

    @Test
    @Config(qualifiers = "w448dp-h997dp")
    fun `the drawer grows for a page that needs more, and never shrinks`() {
        var page by mutableIntStateOf(300)
        compose.setContent { MultiplexTheme { DrawerFrame(Modifier.testTag("drawer")) { Box(Modifier.fillMaxWidth().height(page.dp)) } } }
        val heights = listOf(300, 120, 400, 300, 2_000, 120).map { page = it; compose.waitForIdle(); heightOf("drawer") }
        listOf(300f, 300f, 400f, 400f, 997f / 2, 997f / 2).zip(heights).forEach { (wanted, height) -> assertEquals("$heights", wanted, height, 1f) }
    }

    @Test
    @Config(qualifiers = "w448dp-h997dp")
    fun `the drawer grows smoothly`() {
        var page by mutableIntStateOf(200)
        compose.setContent { MultiplexTheme { DrawerFrame(Modifier.testTag("drawer")) { Box(Modifier.fillMaxWidth().height(page.dp)) } } }
        assertEquals("it opens at its height", 200f, heightOf("drawer"), 1f)
        compose.mainClock.autoAdvance = false
        page = 450
        val seen = List(20) { compose.mainClock.advanceTimeByFrame(); heightOf("drawer") }
        assertEquals("$seen", seen.sorted(), seen)
        assertTrue("$seen", seen.count { it > 205f && it < 445f } >= 3)
        assertEquals(450f, seen.last(), 1f)
    }

    @Test
    @Config(qualifiers = "w800dp-h1280dp")
    fun `the drawer opens with nothing but the gap under Sign Out, on a tablet too`() {
        compose.setContent { MultiplexTheme { DrawerFrame(Modifier.testTag("drawer")) { AccountDrawer(robin, profiles = 3, server = "Den") {} } } }
        val drawer = compose.onNodeWithTag("drawer").getUnclippedBoundsInRoot()
        val last = compose.onNode(hasClickAction() and hasText("Sign Out")).getUnclippedBoundsInRoot()
        assertEquals("the gap at the side", (last.left - drawer.left).value, (drawer.bottom - last.bottom).value, 1f)
    }

    @Test
    @Config(qualifiers = "w360dp-h740dp")
    fun `a poster is as wide in a shelf as in a grid, and the shelf shows the edge of a fourth on a small phone`() = posters()

    @Test
    @Config(qualifiers = "w448dp-h997dp")
    fun `a poster is as wide in a shelf as in a grid, and the shelf shows the edge of a fourth on a large phone`() = posters()

    private fun posters() {
        compose.setContent {
            MultiplexTheme {
                Column {
                    Box(Modifier.height(300.dp)) { PosterGrid { items(films, key = { "grid ${it.ratingKey}" }) { Text("Grid ${it.ratingKey}", Modifier.fillMaxWidth()) } } }
                    MultiplexShelf("Shelf", films, key = { it.ratingKey }) { Text("Shelf ${it.ratingKey}", Modifier.width(posterWidth())) }
                }
            }
        }
        for (film in 1..3) assertEquals("film $film", leftOf("Grid $film"), leftOf("Shelf $film"), 1f)
        val screen = compose.onRoot().getUnclippedBoundsInRoot().right.value
        assertEquals("the fourth begins a little before the edge", screen - 10f, leftOf("Shelf 4"), 4f)
    }

    @Test
    fun `a place's name goes up with the page, and is back as soon as the page is scrolled up`() {
        val title = TitleScroll().apply { height = 100 }
        var page = 0
        title.page = { page }
        fun scroll(by: Int) {
            page += by
            title.onPostScroll(Offset(0f, -by.toFloat()), Offset.Zero, NestedScrollSource.UserInput)
        }
        scroll(40)
        assertEquals(-40f, title.shift())
        scroll(900)
        assertEquals(-100f, title.shift())
        scroll(-30)
        assertEquals("far down the page", -70f, title.shift())
        scroll(-100)
        assertEquals(0f, title.shift())
        scroll(500)
        page = 0
        assertEquals("a page at its top leaves no gap", 0f, title.shift())
    }

    @Test
    fun `a library tab takes the finger at full height, and its ground touches neither its neighbour nor the line`() {
        compose.setContent { MultiplexTheme { LibraryTabs(LibraryTab.Library) {} } }
        val tabs = listOf("Recommended", "Library", "Collections").map { compose.onNodeWithText(it).getUnclippedBoundsInRoot() }
        tabs.forEach { assertTrue("$it", (it.bottom - it.top).value >= 48f) }
        val words = listOf("Recommended", "Library", "Collections").map { compose.onNodeWithText(it, useUnmergedTree = true).getUnclippedBoundsInRoot() }
        // The ground reaches past the words by less than half of what is between them.
        assertTrue(words.zipWithNext().all { (one, next) -> (next.left - one.right).value >= 15f })
    }

    @Test
    @Config(qualifiers = "w1280dp-h800dp")
    @GraphicsMode(GraphicsMode.Mode.NATIVE)
    fun `a category's name never breaks inside a word, on a wide tablet too`() {
        val names = listOf("Comedy", "Documentary", "Science Fiction")
        var fullSize = 0f
        compose.setContent { MultiplexTheme { Column {
            fullSize = with(LocalDensity.current) { rememberTextMeasurer().measure("Documentary", MaterialTheme.typography.titleMedium).size.width.toDp().value }
            names.forEach { BrowseTile(LibraryCategory(it, it), Modifier.width(160.dp).height(103.dp)) {} }
        } } }
        val laid = names.map { name ->
            mutableListOf<TextLayoutResult>().also { into -> compose.onNodeWithText(name, useUnmergedTree = true).performSemanticsAction(SemanticsActions.GetTextLayoutResult) { it(into) } }.single()
        }
        val lines = laid.zip(names) { text, name -> List(text.lineCount) { name.substring(text.getLineStart(it), text.getLineEnd(it)).trim() } }
        assertEquals(listOf(listOf("Comedy"), listOf("Documentary"), listOf("Science", "Fiction")), lines)
        assertTrue("it does not fit at its full size", fullSize > 160f - 2 * 8)
    }

    @Test
    fun `without a download the page says how to get one`() {
        compose.setContent { MultiplexTheme { NoDownloads() } }
        compose.onNodeWithText("No Downloads").assertExists()
        compose.onNodeWithText("choose Download", substring = true).assertExists()
    }

    @Test
    fun `a recent search is made again or removed, and all of them can go`() {
        val pressed = mutableListOf<String>()
        compose.setContent { MultiplexTheme { RecentSearches(listOf("top gun", "silo"), { pressed += it }, { pressed += "-$it" }, { pressed += "clear" }) } }
        compose.onNodeWithText("silo").performClick()
        compose.onNodeWithContentDescription("Remove top gun").performClick()
        compose.onNodeWithText("Clear").performClick()
        assertEquals(listOf("silo", "-top gun", "clear"), pressed)
    }

    @Test
    fun `one library tab is open, and pressing another opens that`() {
        var open by mutableStateOf(LibraryTab.Library)
        compose.setContent { MultiplexTheme { LibraryTabs(open) { open = it } } }
        compose.onNodeWithText("Library").assertIsSelected()
        compose.onNodeWithText("Collections").performClick()
        compose.onNodeWithText("Collections").assertIsSelected()
        compose.onNodeWithText("Library").assertIsNotSelected()
    }

    @Test
    fun `a skeleton runs past the bottom of any window, and has four rows at least`() {
        assertEquals(4, pastEdge(400.dp, 300.dp))
        assertEquals(6, pastEdge(900.dp, 200.dp))
        assertEquals(11, pastEdge(2000.dp, 200.dp))
    }

    private companion object {
        const val HOUR_MS = 3_600_000L
    }
}
