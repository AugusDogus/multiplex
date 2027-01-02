package gg.multiplex.android.ui.screens

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.lazy.grid.GridCells
import androidx.compose.foundation.lazy.grid.GridItemSpan
import androidx.compose.foundation.lazy.grid.LazyGridScope
import androidx.compose.foundation.lazy.grid.LazyVerticalGrid
import androidx.compose.foundation.lazy.grid.items
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.PagedItems
import gg.multiplex.android.ui.AwayPage
import gg.multiplex.android.ui.LocalNavigator
import gg.multiplex.android.ui.LocalServer
import gg.multiplex.android.ui.Page
import gg.multiplex.android.ui.TitleFollows
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.TileSkeleton
import gg.multiplex.android.ui.primitives.posterWidth
import gg.multiplex.android.ui.primitives.tilesPastEdge
import gg.multiplex.android.ui.theme.Multiplex
import kotlinx.coroutines.flow.distinctUntilChanged

/** The least a grid shows across. */
private const val MIN_COLUMNS = 3

/** Columns in portrait: three on phones, and as many posters as fit on a tablet held upright. */
@Composable
private fun portraitColumns(): Int = maxOf(MIN_COLUMNS, (Multiplex.viewport.width / (posterWidth() + Multiplex.spacing.gutter)).toInt())

/** How many tiles from the end the next page starts loading. */
private const val LOAD_AHEAD = 20

/** As many tiles as [PosterGrid] needs to run past the bottom of the window. */
@Composable
internal fun gridSkeletonTiles(): Int {
    val spacing = Multiplex.spacing
    val width = gridTileWidth()
    val columns = if (Multiplex.viewport.isExpanded) ((Multiplex.viewport.width - spacing.gutter * 2) / (width + spacing.half)).toInt() + 1 else portraitColumns()
    return tilesPastEdge(columns, width)
}

/** The width of one tile in [PosterGrid]. */
@Composable
internal fun gridTileWidth(): Dp {
    val spacing = Multiplex.spacing
    val columns = portraitColumns()
    return if (Multiplex.viewport.isExpanded) posterWidth() else (Multiplex.viewport.width - spacing.gutter * 2 - spacing.half * (columns - 1)) / columns
}

/** A vertical grid of cards: three across on phones, as many as fit on larger screens. With only a skeleton in it, it [isWaiting] and stays where it is. [first] is the key of its first title, for a grid that can get newer ones in front. */
@Composable
internal fun PosterGrid(onNearEnd: (() -> Unit)? = null, isWaiting: Boolean = false, first: Any? = null, content: LazyGridScope.() -> Unit) {
    val spacing = Multiplex.spacing
    val state = rememberLazyGridState()
    TitleFollows(state)
    StayAtStart(state, first)
    if (onNearEnd != null) {
        LaunchedEffect(state, onNearEnd) {
            // The count is part of it, so a page too short to scroll asks for the next one.
            snapshotFlow { (state.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0) to state.layoutInfo.totalItemsCount }
                .distinctUntilChanged()
                .collect { (last, count) -> if (last >= count - LOAD_AHEAD) onNearEnd() }
        }
    }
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

internal fun LazyGridScope.fullRow(key: String, content: @Composable () -> Unit) = item(key = key, span = { GridItemSpan(maxLineSpan) }) { content() }

/** [paged] as a grid that loads as it scrolls, under an optional [header] row. */
@Composable
internal fun PagedGrid(paged: PagedItems, viewModel: AppViewModel, empty: String, header: (@Composable () -> Unit)? = null) {
    val state by paged.state.collectAsStateWithLifecycle()
    val nav = LocalNavigator.current
    val server = LocalServer.current
    val width = gridTileWidth()
    val more = remember(paged) { { paged.more() } }
    val waits = isSaid(state.error, lacks = !state.done)
    val tiles = gridSkeletonTiles()
    val isLoading = state.loading || (waits && !state.done)
    val grid = @Composable { PosterGrid(onNearEnd = more, isWaiting = isLoading && state.items.isEmpty(), first = state.items.firstOrNull()?.ratingKey.takeIf { header == null }) {
        if (header != null) fullRow("header") { header() }
        items(state.items, key = { it.ratingKey }) { item ->
            ItemTile(item, viewModel, width = width, onClick = { nav.open(server, item, state.items) })
        }
        if (isLoading) items(state.total?.let { minOf(tiles, it - state.next) } ?: tiles) { TileSkeleton(width) }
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
