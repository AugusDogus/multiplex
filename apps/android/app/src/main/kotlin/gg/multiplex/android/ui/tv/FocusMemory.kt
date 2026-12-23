package gg.multiplex.android.ui.tv

/** One place focus can be: a row of the page, and an item in it. */
data class FocusSpot(val row: String, val item: String)

enum class Direction { Up, Down, Left, Right }

/**
 * One row of a page as focus sees it. Rows of the same [column] are above and below each other;
 * columns are side by side, as with search entry and its results.
 */
data class FocusRow(
    val key: String,
    val items: List<String>,
    /** Where focus starts on a page nobody has moved around in yet. */
    val start: Boolean = false,
    /** A line of a grid: moving up or down keeps the position across instead of the line's own last item. */
    val line: Boolean = false,
    val column: Int = 0,
)

/**
 * Where focus is on one page, and where it belongs next. It is plain data, so moving, loading,
 * refreshing and coming back are all decided here and the UI only carries the answer out.
 *
 * Every row remembers its item. When a row or item goes away, focus belongs to what took its place,
 * so it is never lost.
 */
class FocusMemory {
    private data class Place(val item: String, val index: Int)

    var rows: List<FocusRow> = emptyList()
        private set
    private val remembered = mutableMapOf<String, Place>()
    private var currentRow: String? = null
    private var currentRowIndex = 0

    /** Whether the viewer has moved on this page. Until then focus follows the page's start as it loads. */
    var touched = false
        private set

    /** Takes the page's rows as they are now. Rows with nothing in them cannot hold focus. */
    fun update(next: List<FocusRow>) {
        rows = next.filter { it.items.isNotEmpty() }
        // The current row may have moved, as when a shelf appears above it.
        rows.indexOfFirst { it.key == currentRow }.takeIf { it >= 0 }?.let { currentRowIndex = it }
    }

    /** Focus landed on [spot]. */
    fun focused(spot: FocusSpot) {
        val index = rows.indexOfFirst { it.key == spot.row }
        val item = rows.getOrNull(index)?.items?.indexOf(spot.item) ?: return
        if (item < 0) return
        currentRow = spot.row
        currentRowIndex = index
        remembered[spot.row] = Place(spot.item, item)
        visited += spot.row
    }

    fun touch() {
        touched = true
    }

    /** The page is about to show something else entirely, so it starts over from its start. */
    fun restart() {
        touched = false
        visited.clear()
    }

    /** Makes [spot] where its row, and the page if it has no focus yet, resumes. */
    fun remember(spot: FocusSpot) {
        val index = rows.firstOrNull { it.key == spot.row }?.items?.indexOf(spot.item) ?: 0
        remembered[spot.row] = Place(spot.item, index.coerceAtLeast(0))
    }

    /** Suggests [spot] as where its row starts, which stands only until the viewer has been on that row. */
    fun prefer(spot: FocusSpot) {
        if (!touched || spot.row !in visited) remember(spot)
    }

    private val visited = mutableSetOf<String>()

    /** The item [row] resumes on: the one it was left on, else what is now in its place, else its first. */
    fun resume(row: String): FocusSpot? {
        val items = rows.firstOrNull { it.key == row }?.items ?: return null
        val place = remembered[row] ?: return FocusSpot(row, items.first())
        return FocusSpot(row, if (place.item in items) place.item else items[place.index.coerceIn(items.indices)])
    }

    /** Where focus belongs right now; null only when the page has nothing to focus. */
    fun target(): FocusSpot? {
        if (rows.isEmpty()) return null
        val start = rows.firstOrNull { it.start } ?: rows.first()
        if (!touched || currentRow == null) return resume(start.key)
        val row = rows.firstOrNull { it.key == currentRow } ?: rows[currentRowIndex.coerceIn(rows.indices)]
        return resume(row.key)
    }

    /** Where a press of [direction] goes from here; null at the edge of the page. */
    fun next(direction: Direction): FocusSpot? {
        val from = target() ?: return null
        val row = rows.firstOrNull { it.key == from.row } ?: return null
        val index = row.items.indexOf(from.item)
        return when (direction) {
            Direction.Left -> row.items.getOrNull(index - 1)?.let { FocusSpot(row.key, it) } ?: beside(row, -1)
            Direction.Right -> row.items.getOrNull(index + 1)?.let { FocusSpot(row.key, it) } ?: beside(row, 1)
            Direction.Up, Direction.Down -> {
                val column = rows.filter { it.column == row.column }
                val step = if (direction == Direction.Up) -1 else 1
                val to = column.getOrNull(column.indexOf(row) + step) ?: return null
                if (row.line && to.line) FocusSpot(to.key, to.items[index.coerceAtMost(to.items.lastIndex)]) else resume(to.key)
            }
        }
    }

    /** The column [step] over, on the row it was left on. */
    private fun beside(from: FocusRow, step: Int): FocusSpot? {
        val columns = rows.map { it.column }.distinct().sorted()
        val column = columns.getOrNull(columns.indexOf(from.column) + step) ?: return null
        val rows = rows.filter { it.column == column }
        val row = lastRow[column]?.let { key -> rows.firstOrNull { it.key == key } } ?: rows.firstOrNull { it.start } ?: rows.first()
        return resume(row.key)
    }

    /** The row each column was left on. */
    private val lastRow = mutableMapOf<Int, String>()

    /** Focus is leaving [column] for another; it comes back to the row it is on. */
    fun leave() {
        val row = rows.firstOrNull { it.key == currentRow } ?: return
        lastRow[row.column] = row.key
    }

    /** Makes [row] the one [column] is entered on, as the letter strip is on the letter the grid is at. */
    fun lead(row: String, column: Int) {
        lastRow[column] = row
    }

    /** Whether focus is on the first row of its column, where Back stops scrolling to the top. */
    val atTop: Boolean
        get() {
            val row = rows.firstOrNull { it.key == target()?.row } ?: return true
            val column = rows.filter { it.column == row.column }
            return column.indexOf(row) <= column.indexOfFirst { it.start }.coerceAtLeast(0)
        }

    /** The top of the page: its starting row, on its first item. */
    fun top(): FocusSpot? = (rows.firstOrNull { it.start } ?: rows.firstOrNull())?.let { FocusSpot(it.key, it.items.first()) }
}
