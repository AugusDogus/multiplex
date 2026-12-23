package gg.multiplex.android.tv

import gg.multiplex.android.ui.tv.Direction
import gg.multiplex.android.ui.tv.FocusMemory
import gg.multiplex.android.ui.tv.FocusRow
import gg.multiplex.android.ui.tv.FocusSpot
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class FocusMemoryTest {
    private val tabs = FocusRow("tabs", listOf("recommended", "library"))
    private val movies = FocusRow("movies", listOf("a", "b", "c", "d"), start = true)
    private val shows = FocusRow("shows", listOf("x", "y"))

    private fun memory(vararg rows: FocusRow) = FocusMemory().apply { update(rows.toList()) }

    /** Presses [direction] and lands where it leads, as the UI does. */
    private fun FocusMemory.press(direction: Direction): FocusSpot? {
        touch()
        val from = target()
        val to = next(direction) ?: return null
        from?.let(::focused)
        if (rows.first { it.key == to.row }.column != rows.first { it.key == from?.row }.column) leave()
        focused(to)
        return to
    }

    @Test
    fun `a page starts on its starting row, not on the tabs above it`() {
        assertEquals(FocusSpot("movies", "a"), memory(tabs, movies, shows).target())
        assertEquals(FocusSpot("tabs", "recommended"), memory(tabs, shows).target())
        assertNull(memory().target())
    }

    @Test
    fun `each shelf remembers its item`() {
        val focus = memory(movies, shows)
        repeat(2) { focus.press(Direction.Right) }
        assertEquals(FocusSpot("shows", "x"), focus.press(Direction.Down))
        focus.press(Direction.Right)
        assertEquals(FocusSpot("movies", "c"), focus.press(Direction.Up))
        assertEquals(FocusSpot("shows", "y"), focus.press(Direction.Down))
    }

    @Test
    fun `the edges of a page lead nowhere, so focus stays`() {
        val focus = memory(movies, shows)
        assertNull(focus.press(Direction.Up))
        assertNull(focus.press(Direction.Left))
        repeat(3) { focus.press(Direction.Right) }
        assertNull(focus.press(Direction.Right))
        assertEquals(FocusSpot("movies", "d"), focus.target())
    }

    @Test
    fun `a removed item hands focus to what took its place, and the last one to its neighbor`() {
        val focus = memory(movies, shows)
        focus.press(Direction.Right)
        focus.update(listOf(movies.copy(items = listOf("a", "c", "d")), shows))
        assertEquals(FocusSpot("movies", "c"), focus.target())
        repeat(2) { focus.press(Direction.Right) }
        focus.update(listOf(movies.copy(items = listOf("a", "c")), shows))
        assertEquals(FocusSpot("movies", "c"), focus.target())
    }

    @Test
    fun `a removed row hands focus to the row in its place`() {
        val focus = memory(movies, shows, tabs)
        focus.press(Direction.Down)
        focus.update(listOf(movies, tabs))
        assertEquals("tabs", focus.target()?.row)
        focus.update(listOf(movies))
        assertEquals("movies", focus.target()?.row)
    }

    @Test
    fun `an emptied row cannot hold focus`() {
        val focus = memory(movies, shows)
        focus.press(Direction.Down)
        focus.update(listOf(movies, shows.copy(items = emptyList())))
        assertEquals("movies", focus.target()?.row)
    }

    @Test
    fun `a shelf arriving above moves nobody who has moved, and leads the page for anyone who has not`() {
        val rooms = FocusRow("rooms", listOf("r"), start = true)
        val moved = memory(movies, shows)
        moved.press(Direction.Down)
        moved.update(listOf(rooms, movies, shows))
        assertEquals(FocusSpot("shows", "x"), moved.target())
        val fresh = memory(movies, shows)
        fresh.focused(FocusSpot("movies", "a"))
        fresh.update(listOf(rooms, movies, shows))
        assertEquals(FocusSpot("rooms", "r"), fresh.target())
    }

    @Test
    fun `a skeleton gives way to what it stood for`() {
        val focus = memory(FocusRow("skeleton", listOf("0"), start = true))
        focus.focused(FocusSpot("skeleton", "0"))
        focus.touch()
        focus.update(listOf(tabs, movies))
        assertEquals("tabs", focus.target()?.row)
        val untouched = memory(FocusRow("skeleton", listOf("0"), start = true))
        untouched.update(listOf(tabs, movies))
        assertEquals("movies", untouched.target()?.row)
    }

    @Test
    fun `a grid keeps its column up and down, and a short last line takes its end`() {
        val grid = (0..2).map { line -> FocusRow("line$line", if (line == 2) listOf("2-0", "2-1") else (0..3).map { "$line-$it" }, line = true, start = line == 0) }
        val chips = FocusRow("chips", listOf("filter", "sort"))
        val focus = memory(chips, *grid.toTypedArray())
        repeat(3) { focus.press(Direction.Right) }
        assertEquals(FocusSpot("line1", "1-3"), focus.press(Direction.Down))
        assertEquals(FocusSpot("line2", "2-1"), focus.press(Direction.Down))
        assertEquals(FocusSpot("line1", "1-1"), focus.press(Direction.Up))
        focus.press(Direction.Up)
        assertEquals(FocusSpot("chips", "filter"), focus.press(Direction.Up))
        assertEquals(FocusSpot("line0", "0-1"), focus.press(Direction.Down))
    }

    @Test
    fun `columns are side by side, and each is reentered on the row it was left on`() {
        val entry = FocusRow("entry", listOf("field"), start = true)
        val results = listOf(FocusRow("m", listOf("1", "2"), column = 1), FocusRow("s", listOf("3"), column = 1))
        val focus = memory(entry, *results.toTypedArray())
        assertNull("results are beside the entry, not below it", focus.press(Direction.Down))
        assertEquals(FocusSpot("m", "1"), focus.press(Direction.Right))
        assertEquals(FocusSpot("s", "3"), focus.press(Direction.Down))
        assertEquals(FocusSpot("entry", "field"), focus.press(Direction.Left))
        assertEquals(FocusSpot("s", "3"), focus.press(Direction.Right))
    }

    @Test
    fun `Back scrolls to the top before anything else`() {
        val focus = memory(tabs, movies, shows)
        assertTrue(focus.atTop)
        focus.press(Direction.Down)
        assertFalse(focus.atTop)
        assertEquals(FocusSpot("movies", "a"), focus.top())
        focus.press(Direction.Up)
        focus.press(Direction.Up)
        assertTrue("the tabs are above the start, so there is nothing to scroll", focus.atTop)
    }

    @Test
    fun `a row can be told where to resume, as when a category opens the Library tab`() {
        val focus = memory(tabs, movies)
        focus.remember(FocusSpot("tabs", "library"))
        assertEquals(FocusSpot("tabs", "library"), focus.press(Direction.Up))
    }

    @Test
    fun `a suggested start stands until the viewer has been on the row`() {
        val focus = memory(tabs, movies, shows)
        focus.focused(FocusSpot("movies", "a"))
        focus.prefer(FocusSpot("movies", "c"))
        assertEquals("nobody has moved, so the page starts there", FocusSpot("movies", "c"), focus.target())
        focus.press(Direction.Right)
        focus.prefer(FocusSpot("movies", "a"))
        assertEquals(FocusSpot("movies", "d"), focus.target())
        focus.prefer(FocusSpot("shows", "y"))
        assertEquals("a row not visited yet still takes it", FocusSpot("shows", "y"), focus.press(Direction.Down))
    }

    @Test
    fun `a page that fills with something else starts over`() {
        val focus = memory(tabs, FocusRow("category", listOf("drama", "comedy"), start = true))
        focus.press(Direction.Right)
        focus.restart()
        focus.update(listOf(tabs, FocusRow("chips", listOf("filter")), FocusRow("line0", listOf("1", "2"), start = true, line = true)))
        assertEquals(FocusSpot("line0", "1"), focus.target())
    }
}
