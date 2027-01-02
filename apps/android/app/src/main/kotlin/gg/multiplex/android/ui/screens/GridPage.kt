package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridScope
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.PagedItems
import gg.multiplex.android.Slots
import gg.multiplex.android.ui.AwayPage
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.FastScroll
import gg.multiplex.android.ui.primitives.ListStop
import gg.multiplex.android.ui.primitives.LongGrid
import gg.multiplex.android.ui.primitives.StartWith
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.primitives.portraitColumns
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.rememberGridAhead
import gg.multiplex.android.ui.primitives.tilesPastEdge
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.media.LetterIndex
import gg.multiplex.core.media.LibrarySort
import gg.multiplex.core.media.MediaItem
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.flow.distinctUntilChanged


/** As many tiles as [PosterGrid] needs to run past the bottom of the window. */
@Composable
internal fun gridSkeletonTiles(): Int {
    val spacing = Multiplex.spacing
    val width = gridTileWidth()
    val columns = if (Multiplex.viewport.isExpanded) ((Multiplex.viewport.width - spacing.gutter * 2) / (width + spacing.half)).toInt() + 1 else portraitColumns()
    return tilesPastEdge(columns, width)
}

/** The width of one tile in [PosterGrid], which is that of a poster anywhere else. */
@Composable
internal fun gridTileWidth(): Dp = posterWidth()

/** A grid of what is not here yet. */
@Composable
internal fun PosterSkeletons() {
    val width = gridTileWidth()
    val tiles = gridSkeletonTiles()
    PosterGrid(isWaiting = true) { items(tiles) { TileSkeleton(width) } }
}

/** A vertical grid of cards: three across on phones, as many as fit on larger screens. With only a skeleton in it, it [isWaiting] and stays where it is. [first] is the key of its first title, for a grid that can get newer ones in front. [bubble] and [stops] are for its handle. */
@Composable
internal fun PosterGrid(
    isWaiting: Boolean = false,
    first: Any? = null,
    state: LazyGridState = rememberGridAhead(),
    list: LongGrid = remember(state) { LongGrid(state, headers = 0) },
    stops: List<ListStop> = emptyList(),
    bubble: () -> String? = { null },
    content: LazyGridScope.() -> Unit,
) {
    val spacing = Multiplex.spacing
    TitleFollows(state)
    StayAtStart(state, first)
    FastScroll(list, screenPadding(horizontal = 0.dp), stops = stops, bubble = bubble) {
        LazyVerticalGrid(
            state = state,
            columns = if (Multiplex.viewport.isExpanded) GridCells.Adaptive(posterWidth()) else GridCells.Fixed(portraitColumns()),
            contentPadding = screenPadding(),
            horizontalArrangement = Arrangement.spacedBy(spacing.half),
            verticalArrangement = Arrangement.spacedBy(spacing.gutter),
            modifier = Modifier.fillMaxSize(),
            userScrollEnabled = !isWaiting,
            content = content,
        )
    }
}

internal fun LazyGridScope.fullRow(key: String, content: @Composable () -> Unit) = item(key = key, span = { GridItemSpan(maxLineSpan) }) { content() }

/** What the order of a listing says of [item], for the handle: the year or the month it is sorted by; null when that is not known. */
internal fun sortMark(item: MediaItem, sort: LibrarySort): String? {
    fun month(seconds: Long?) = seconds?.takeIf { it > 0 }?.let { SimpleDateFormat("MMM yyyy", Locale.getDefault()).format(Date(it * 1_000)) }
    return when (sort.attribute) {
        "year" -> item.year?.toString()
        "originallyAvailableAt" -> item.originallyAvailableAt?.substringBefore('-')?.takeIf { it.length == YEAR_DIGITS } ?: item.year?.toString()
        "addedAt" -> month(item.addedAt)
        "lastViewedAt" -> month(item.lastViewedAt)
        else -> null
    }
}

private const val YEAR_DIGITS = 4

/**
 * [paged] as a grid that loads what it shows, under an optional [header] row. It is as long as the
 * whole listing from the start, so that its handle can go anywhere at once. In title order, [letters]
 * say where each one starts; otherwise the handle names what [sort] goes by.
 */
@Composable
internal fun PagedGrid(paged: PagedItems, viewModel: AppViewModel, empty: String, sort: LibrarySort? = null, letters: LetterIndex? = null, header: (@Composable () -> Unit)? = null) {
    val state by paged.state.collectAsStateWithLifecycle()
    val ahead by paged.ahead.collectAsStateWithLifecycle()
    val slots = remember(state, ahead) { Slots(state, ahead) }
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val width = gridTileWidth()
    val waits = isSaid(state.error, lacks = !state.done)
    val tiles = gridSkeletonTiles()
    val isLoading = state.loading || (waits && !state.done)
    val scroll = rememberGridAhead()
    StartWith(paged, scroll)
    val headers = if (header == null) 0 else 1
    val list = remember(scroll, headers) { LongGrid(scroll, headers) }
    val currentSlots by rememberUpdatedState(slots)
    // What has come is part of it, so that a page too short to scroll asks for the next one.
    LaunchedEffect(paged, scroll, headers, state.next, state.error) {
        snapshotFlow { scroll.layoutInfo.visibleItemsInfo.run { (firstOrNull()?.index ?: 0)..(lastOrNull()?.index ?: 0) } }
            .distinctUntilChanged()
            .collectLatest { seen ->
                fun place(index: Int) = currentSlots.placeOf((index - headers).coerceAtLeast(0))
                paged.show(place(seen.first)..place(seen.last))
            }
    }
    val starts = remember(letters, sort, state.total) {
        val total = state.total ?: 0
        (if (sort?.descending == true) letters?.reversed(total) else letters)?.takeIf { it.starts.size > 1 }
    }
    val letter by remember(starts, list) { derivedStateOf { starts?.at(currentSlots.placeOf(list.firstTile))?.letter } }
    val stops = remember(starts, letter, list) {
        starts?.starts.orEmpty().map { (name, start) -> ListStop(name, name == letter) { list.goToTile(currentSlots.slotOf(start)) } }
    }
    val grid = @Composable { PosterGrid(
        isWaiting = isLoading && state.items.isEmpty(),
        first = state.items.firstOrNull()?.ratingKey.takeIf { header == null },
        state = scroll,
        list = list,
        stops = stops,
        bubble = { letter ?: sort?.let { currentSlots[list.firstTile]?.let { item -> sortMark(item, it) } } },
    ) {
        if (header != null) fullRow("header") { header() }
        items(slots.size, key = slots::key) { slot ->
            val item = slots[slot]
            if (item == null) TileSkeleton(width) else ItemTile(item, viewModel, width = width, onClick = { nav.open(server, item, slots.around(slot)) })
        }
        if (isLoading && state.items.isEmpty()) items(state.total?.let { minOf(tiles, it) } ?: tiles) { TileSkeleton(width) }
        state.error?.takeUnless { waits }?.let { error -> fullRow("error") { InlineMessage(error, onRetry = paged::retry) } }
        if (state.done && state.items.isEmpty()) fullRow("empty") { InlineMessage(empty) }
    } }
    if (waits && state.items.isEmpty()) AwayPage(grid) else grid()
}

/** Everything behind a hub's title. */
@Composable
internal fun GridPage(page: Page.Grid, viewModel: AppViewModel) {
    val paged = remember(page.key) { viewModel.catalog.grid(page.server, page.path) }
    PagedGrid(paged, viewModel, empty = "Nothing here any more.")
}
