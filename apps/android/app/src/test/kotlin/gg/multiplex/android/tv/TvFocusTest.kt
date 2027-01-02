package gg.multiplex.android.tv

import androidx.compose.foundation.focusable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveableStateHolder
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.SemanticsNodeInteraction
import androidx.compose.ui.test.assertIsFocused
import androidx.compose.ui.test.getUnclippedBoundsInRoot
import androidx.compose.ui.test.isFocused
import androidx.compose.ui.test.junit4.v2.createComposeRule
import androidx.compose.ui.test.onNodeWithTag
import androidx.compose.ui.test.performKeyInput
import androidx.compose.ui.test.pressKey
import androidx.compose.ui.unit.dp
import gg.multiplex.android.ui.tv.CardShape
import gg.multiplex.android.ui.tv.Direction
import gg.multiplex.android.ui.tv.FocusRow
import gg.multiplex.android.ui.tv.FocusSpot
import gg.multiplex.android.ui.tv.MenuItem
import gg.multiplex.android.ui.tv.PanelEntry
import gg.multiplex.android.ui.tv.ShelfTitle
import gg.multiplex.android.ui.tv.Tv
import gg.multiplex.android.ui.tv.TvCardModel
import gg.multiplex.android.ui.tv.TvColumn
import gg.multiplex.android.ui.tv.TvFocus
import gg.multiplex.android.ui.tv.TvFocusScope
import gg.multiplex.android.ui.tv.TvList
import gg.multiplex.android.ui.tv.TvMenu
import gg.multiplex.android.ui.tv.TvPage
import gg.multiplex.android.ui.tv.TvPanelList
import gg.multiplex.android.ui.tv.TvRow
import gg.multiplex.android.ui.tv.TvShelf
import gg.multiplex.android.ui.tv.TvTheme
import gg.multiplex.android.ui.tv.focusRows
import gg.multiplex.android.ui.tv.focusSpot
import gg.multiplex.core.auth.PlexUser
import gg.multiplex.core.discovery.VerifiedServer
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Rule
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config

/**
 * Real Compose focus, laid out on a 1080p television and driven with remote keys. After every
 * press exactly one element has focus, and it is the one the page's rows say.
 */
@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(qualifiers = "w960dp-h540dp-land-television-xhdpi")
class TvFocusTest {
    @get:Rule
    val compose = createComposeRule()

    private fun shelf(key: String, count: Int) = key to (0 until count).map { "$key$it" }

    @Composable
    private fun Page(focus: TvFocus, shelves: List<Pair<String, List<String>>>, active: Boolean = true, rows: List<FocusRow> = shelves.map { FocusRow(it.first, it.second, start = true) }, onEdge: (Direction) -> Unit = {}) {
        TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge) {
            TvColumn(shelves.map { it.first }) {
                shelves.forEach { (row, items) ->
                    item(key = row) {
                        Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
                            ShelfTitle(row)
                            TvRow(row, items, key = { it }) { Box(Modifier.size(120.dp, 180.dp).focusSpot(row, it).testTag(it).focusable()) }
                        }
                    }
                }
            }
        }
    }

    private fun press(vararg directions: Direction) = directions.forEach { direction ->
        compose.onNode(isFocused()).performKeyInput { pressKey(KEYS.getValue(direction)) }
        compose.waitForIdle()
        assertOneFocus()
    }

    private fun assertOneFocus() = assertEquals("exactly one element has focus", 1, compose.onAllNodes(isFocused()).fetchSemanticsNodes().size)

    private fun node(tag: String): SemanticsNodeInteraction = compose.onNodeWithTag(tag)

    @Test
    fun `the page starts focused and each shelf remembers its item`() {
        compose.setContent { TvTheme { Page(TvFocus(), listOf(shelf("a", 12), shelf("b", 12), shelf("c", 3))) } }
        node("a0").assertIsFocused()
        press(Direction.Right, Direction.Right)
        node("a2").assertIsFocused()
        press(Direction.Down)
        node("b0").assertIsFocused()
        press(Direction.Right, Direction.Up)
        node("a2").assertIsFocused()
        press(Direction.Down)
        node("b1").assertIsFocused()
    }

    @Test
    fun `the focused row rests at the same height all the way down`() {
        compose.setContent { TvTheme { Page(TvFocus(), (0 until 8).map { shelf("row$it-", 6) }) } }
        val rest = node("row0-0").getUnclippedBoundsInRoot().top
        (1 until 8).forEach { row ->
            press(Direction.Down)
            node("row$row-0").assertIsFocused()
            assertEquals("row $row", rest.value, node("row$row-0").getUnclippedBoundsInRoot().top.value, 1f)
        }
    }

    @Test
    fun `the focused card rests at the content edge however far along the shelf`() {
        compose.setContent { TvTheme { Page(TvFocus(), listOf(shelf("a", 40))) } }
        val rest = node("a0").getUnclippedBoundsInRoot().left
        repeat(20) { press(Direction.Right) }
        assertEquals(rest.value, node("a20").getUnclippedBoundsInRoot().left.value, 1f)
        repeat(20) { press(Direction.Left) }
        node("a0").assertIsFocused()
    }

    @Test
    fun `a refresh that removes the focused item gives focus to its neighbor`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("a", 5), shelf("b", 5)))
        compose.setContent { TvTheme { Page(focus, shelves) } }
        press(Direction.Down, Direction.Right, Direction.Right)
        shelves = listOf(shelf("a", 5), "b" to listOf("b0", "b1", "b3", "b4"))
        compose.waitForIdle()
        assertOneFocus()
        node("b3").assertIsFocused()
        shelves = listOf(shelf("a", 5))
        compose.waitForIdle()
        assertOneFocus()
        node("a0").assertIsFocused()
    }

    @Test
    fun `what comes in front of a shelf shows at its start, and never moves focus`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("a", 12), shelf("b", 12)))
        compose.setContent { TvTheme { Page(focus, shelves) } }
        press(Direction.Down, Direction.Up)
        node("a0").assertIsFocused()
        val start = node("a0").getUnclippedBoundsInRoot().left.value
        shelves = shelves.map { (row, items) -> row to listOf("$row-new") + items }
        compose.waitForIdle()
        assertOneFocus()
        node("a0").assertIsFocused()
        assertEquals("the focused card rests where it did", start, node("a0").getUnclippedBoundsInRoot().left.value, 1f)
        assertEquals("the other shelf shows what is new", start, node("b-new").getUnclippedBoundsInRoot().left.value, 1f)
    }

    @Test
    fun `content that replaces a skeleton takes its focus`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("skeleton", 1)))
        compose.setContent { TvTheme { Page(focus, shelves) } }
        node("skeleton0").assertIsFocused()
        shelves = listOf(shelf("a", 5), shelf("b", 5))
        compose.waitForIdle()
        assertOneFocus()
        node("a0").assertIsFocused()
    }

    @Test
    fun `a shelf that arrives above leaves a moved viewer where they are`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("a", 5), shelf("b", 5)))
        compose.setContent { TvTheme { Page(focus, shelves) } }
        press(Direction.Down, Direction.Right)
        shelves = listOf(shelf("rooms", 2)) + shelves
        compose.waitForIdle()
        assertOneFocus()
        node("b1").assertIsFocused()
        press(Direction.Up, Direction.Up)
        node("rooms0").assertIsFocused()
    }

    @Test
    fun `rooms that come in front take no focus and move nothing, even before the first press`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("a", 5), shelf("b", 5)))
        fun cards() = shelves.map { (key, items) -> TvShelf(key, key, items.map { TvCardModel.More(VerifiedServer("Den", "den", "http://den", "t", local = true, relay = false), it, it, CardShape.Still) }, inFront = key == "rooms") }
        compose.setContent { TvTheme { Page(focus, shelves, rows = focusRows(cards(), focus.current?.row).zip(shelves) { row, (_, items) -> row.copy(items = items) }) } }
        node("a0").assertIsFocused()
        val rest = node("a0").getUnclippedBoundsInRoot()
        shelves = listOf(shelf("rooms", 2)) + shelves
        compose.waitForIdle()
        assertOneFocus()
        node("a0").assertIsFocused()
        assertEquals(rest, node("a0").getUnclippedBoundsInRoot())
        press(Direction.Up)
        node("rooms0").assertIsFocused()
        assertTrue("a page that opens with them starts there", focusRows(cards(), on = null).first().start)
    }

    @Test
    fun `coming back to a page lands on the exact item, far down and far along`() {
        val first = TvFocus()
        val second = TvFocus()
        var page by mutableStateOf("first")
        compose.setContent {
            TvTheme {
                val saved = rememberSaveableStateHolder()
                key(page) { saved.SaveableStateProvider(page) { Page(if (page == "first") first else second, (0 until 6).map { shelf("$page$it-", 20) }) } }
            }
        }
        repeat(4) { press(Direction.Down) }
        repeat(9) { press(Direction.Right) }
        node("first4-9").assertIsFocused()
        page = "second"
        compose.waitForIdle()
        assertOneFocus()
        node("second0-0").assertIsFocused()
        page = "first"
        compose.waitForIdle()
        assertOneFocus()
        node("first4-9").assertIsFocused()
        press(Direction.Left)
        node("first4-8").assertIsFocused()
    }

    @Test
    fun `a panel holds focus while it is open and the page gets its item back after`() {
        val pageFocus = TvFocus()
        var open by mutableStateOf(false)
        compose.setContent {
            TvTheme {
                Page(pageFocus, listOf(shelf("a", 5), shelf("b", 5)), active = !open)
                if (open) Page(TvFocus(), listOf(shelf("panel", 2)))
            }
        }
        press(Direction.Down, Direction.Right)
        open = true
        compose.waitForIdle()
        assertOneFocus()
        node("panel0").assertIsFocused()
        press(Direction.Up, Direction.Left, Direction.Down)
        node("panel0").assertIsFocused()
        open = false
        compose.waitForIdle()
        assertOneFocus()
        node("b1").assertIsFocused()
    }

    @Test
    fun `the account panel takes focus from the open menu it covers, and gives it back`() {
        val menu = TvFocus()
        val panel = TvFocus()
        var open by mutableStateOf(false)
        val items = listOf(MenuItem(TvPage.Search, "Search"), MenuItem(TvPage.Home, "Home"))
        compose.setContent {
            TvTheme {
                TvMenu(items, TvPage.Home, PlexUser(1, "u", "augie", "Augie"), null, open = true, active = !open, menu, {}, { open = true }, {}, {})
                if (open) TvPanelList(panel, active = true, "Augie", listOf(PanelEntry("switch", "Switch") {}, PanelEntry("out", "Sign Out") {}))
            }
        }
        press(Direction.Down)
        compose.runOnIdle { open = true }
        compose.waitForIdle()
        assertOneFocus()
        assertEquals("switch", panel.landed?.item)
        press(Direction.Down)
        assertEquals("out", panel.landed?.item)
        val before = menu.current
        compose.runOnIdle { open = false }
        compose.waitForIdle()
        assertOneFocus()
        assertEquals(before, menu.landed)
    }

    @Test
    fun `the left edge is reported once per press, not while the key is held`() {
        val edges = mutableListOf<Direction>()
        compose.setContent { TvTheme { Page(TvFocus(), listOf(shelf("a", 3)), onEdge = edges::add) } }
        press(Direction.Right)
        press(Direction.Left)
        assertTrue(edges.isEmpty())
        press(Direction.Left)
        assertEquals(listOf(Direction.Left), edges)
        node("a0").assertIsFocused()
    }

    @Test
    fun `a short list stays where it is as focus goes down it, and a long one scrolls just enough`() {
        val focus = TvFocus()
        var count by mutableStateOf(3)
        compose.setContent {
            TvTheme {
                val rows = (0 until count).map { "copy$it" }
                TvFocusScope(focus, rows.map { FocusRow(it, listOf(it)) }, active = true, Modifier.fillMaxSize()) {
                    TvList(rows, gap = 8.dp) { rows.forEach { row -> item(key = row) { Box(Modifier.size(400.dp, 60.dp).focusSpot(row, row).testTag(row).focusable()) } } }
                }
            }
        }
        val first = node("copy0").getUnclippedBoundsInRoot().top
        press(Direction.Down, Direction.Down)
        node("copy2").assertIsFocused()
        assertEquals(first.value, node("copy0").getUnclippedBoundsInRoot().top.value, 1f)
        count = 30
        compose.waitForIdle()
        repeat(27) { press(Direction.Down) }
        node("copy29").assertIsFocused()
        assertTrue("${node("copy29").getUnclippedBoundsInRoot()}", node("copy29").getUnclippedBoundsInRoot().bottom <= 540.dp)
        repeat(29) { press(Direction.Up) }
        assertEquals(first.value, node("copy0").getUnclippedBoundsInRoot().top.value, 1f)
    }

    @Test
    fun `focus sent ahead lands once the page has the item`() {
        val focus = TvFocus()
        var shelves by mutableStateOf(listOf(shelf("a", 5)))
        compose.setContent { TvTheme { Page(focus, shelves) } }
        compose.runOnIdle { focus.head(FocusSpot("b", "b3")) }
        node("a0").assertIsFocused()
        shelves = listOf(shelf("a", 5), shelf("b", 9))
        compose.waitForIdle()
        assertOneFocus()
        node("b3").assertIsFocused()
    }

    private companion object {
        val KEYS = mapOf(Direction.Up to Key.DirectionUp, Direction.Down to Key.DirectionDown, Direction.Left to Key.DirectionLeft, Direction.Right to Key.DirectionRight)
    }

    @Test
    fun `focus that is granted but not reported yet leaves the thread free to report it`() {
        val spot = FocusSpot("row", "item")
        val requester = FocusRequester()
        val focus = TvFocus()
        var settled by mutableStateOf(false)
        compose.setContent {
            // Has focus as soon as it is asked, and says nothing about it.
            Box(Modifier.size(10.dp).focusRequester(requester).focusable())
            LaunchedEffect(Unit) {
                focus.update(listOf(FocusRow("row", listOf("item"), start = true)))
                focus.attach(spot, requester)
                launch {
                    delay(500)
                    focus.landed(spot)
                }
                focus.settle()
                settled = true
            }
        }
        compose.waitUntil { settled }
        assertEquals(spot, focus.landed)
    }
}
