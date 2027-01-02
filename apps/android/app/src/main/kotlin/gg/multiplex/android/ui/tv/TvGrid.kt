package gg.multiplex.android.ui.tv

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.lifecycle.compose.collectAsStateWithLifecycle
import gg.multiplex.android.AppViewModel
import gg.multiplex.android.PagedItems
import gg.multiplex.android.ui.isSaid
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.theme.Multiplex
import gg.multiplex.core.discovery.VerifiedServer
import gg.multiplex.core.media.MediaFormat
import gg.multiplex.core.media.MediaItem
import gg.multiplex.tokens.MultiplexTokens

/** One line of a grid: its focus key and its cards. */
internal data class TvLine(val key: String, val cards: List<TvCardModel>)

/** Cards laid out [columns] across. Wide cards take more room, so there are fewer of them. */
internal data class TvGridModel(val lines: List<TvLine>, val columns: Int) {
    val rows: List<FocusRow> get() = lines.mapIndexed { index, line -> FocusRow(line.key, line.cards.map { it.key }, start = index == 0, line = true) }

    /** The position in the listing of the card at [spot]. */
    fun position(spot: FocusSpot?): Int? {
        val line = lines.indexOfFirst { it.key == spot?.row }.takeIf { it >= 0 } ?: return null
        return line * columns + lines[line].cards.indexOfFirst { it.key == spot?.item }.coerceAtLeast(0)
    }

    fun at(spot: FocusSpot): TvCardModel? = lines.firstOrNull { it.key == spot.row }?.cards?.firstOrNull { it.key == spot.item }

    companion object {
        fun of(cards: List<TvCardModel>, prefix: String = "line"): TvGridModel {
            val columns = columnsFor(cards.firstOrNull()?.shape ?: CardShape.Poster)
            return TvGridModel(cards.distinctBy { it.key }.chunked(columns).mapIndexed { index, line -> TvLine("$prefix$index", line) }, columns)
        }

        fun columnsFor(shape: CardShape): Int = when (shape) {
            CardShape.Poster, CardShape.Square, CardShape.Person -> MultiplexTokens.Primitive.FrameGridColumns
            CardShape.Photo -> MultiplexTokens.Primitive.FrameGridColumns - 2
            CardShape.Still -> MultiplexTokens.Primitive.FrameGridColumns / 2
        }
    }
}

/** Puts the picture of the focused card behind the page, and that of the first one before focus has been in [grid]. */
@Composable
internal fun OnStage(grid: TvGridModel, focus: TvFocus) = OnStage((lastFocused(focus, grid::at) ?: grid.lines.firstOrNull()?.cards?.first())?.stage, namesFrom = Tv.px(0))

/** The width of one card when [columns] of them fill the page beside [reserved] on the right. */
@Composable
internal fun gridCardWidth(columns: Int, reserved: Dp): Dp = (Multiplex.viewport.width - Tv.inset - reserved - Tv.gap * (columns - 1)) / columns

internal fun LazyListScope.gridLines(grid: TvGridModel, reserved: @Composable () -> Dp, onOpen: (TvCardModel) -> Unit, onOptions: (TvCardModel) -> Unit) {
    grid.lines.forEach { line ->
        item(key = line.key) {
            val width = gridCardWidth(grid.columns, reserved())
            Row(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.gap)) {
                line.cards.forEach { card -> TvModelCard(FocusSpot(line.key, card.key), card, captioned = true, onOpen = { onOpen(card) }, onOptions = { onOptions(card) }, width = width) }
            }
        }
    }
}

/** A line of card shapes where the next page will be. */
@Composable
internal fun GridSkeletonLine(columns: Int, shape: CardShape, reserved: Dp) {
    val width = gridCardWidth(columns, reserved)
    Row(Modifier.padding(start = Tv.inset), Arrangement.spacedBy(Tv.gap)) { repeat(columns) { Skeleton(Modifier.size(width, width / shape.aspect.ratio)) } }
}

/** How many lines from the end the next page starts loading. */
private const val LOAD_AHEAD_LINES = 4

/** Asks for the next page as focus nears the end of what is loaded. */
@Composable
internal fun LoadAhead(paged: PagedItems, grid: TvGridModel, focus: TvFocus) {
    val line = grid.lines.indexOfFirst { it.key == focus.current?.row }
    LaunchedEffect(paged, line, grid.lines.size) { if (line >= grid.lines.size - LOAD_AHEAD_LINES) paged.more() }
}

/** How far a grid's focused line rests below the top of the grid: room for it to lift. */
internal val gridRest: Dp @Composable get() = Tv.gap - Tv.quarter

internal fun cardsOf(server: VerifiedServer, items: List<MediaItem>): List<TvCardModel.Title> = items.map { TvCardModel.Title(server, it, siblings = items) }

@Composable
internal fun PageTitle(title: String, detail: String? = null) {
    Box(Modifier.padding(start = Tv.inset, top = Tv.safeY * 2)) {
        Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap), verticalAlignment = Alignment.Bottom) {
            Text(title, Modifier.semantics { heading() }, style = MaterialTheme.typography.headlineLarge, color = Multiplex.palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis)
            if (detail != null) Text(detail, style = MaterialTheme.typography.bodyMedium, color = Multiplex.palette.textSecondary, maxLines = 1)
        }
    }
}

/** Where a titled grid starts. */
internal val gridTop: Dp @Composable get() = Tv.safeY * 2 + Tv.action + Tv.quarter

/** Everything behind a shelf's title, or everything someone is in. */
@Composable
internal fun TvGridPage(page: TvPage.Grid, viewModel: AppViewModel, nav: TvNavigator, active: Boolean) {
    val paged = remember(page.key) { viewModel.catalog.grid(page.server, page.path) }
    val state by paged.state.collectAsStateWithLifecycle()
    val grid = remember(state.items) { TvGridModel.of(cardsOf(page.server, state.items)) }
    val focus = nav.focus(page)
    LoadAhead(paged, grid, focus)
    val waits = isSaid(state.error, lacks = !state.done)
    val rows = when {
        grid.lines.isNotEmpty() -> grid.rows
        state.loading || waits -> waitingRows(waits)
        else -> MessageRows
    }
    OnStage(grid, focus)
    TvFocusScope(focus, rows, active, Modifier.fillMaxSize(), onEdge = menuEdge(nav)) {
        PageTitle(page.title, state.total?.takeIf { it > 0 }?.let(MediaFormat::itemCount))
        Box(Modifier.fillMaxSize().padding(top = gridTop)) {
            when {
                grid.lines.isNotEmpty() -> TvGridColumn(grid.lines.map { it.key }) {
                    gridLines(grid, { Tv.safeX }, onOpen = { nav.openCard(it, viewModel) }, onOptions = nav::openOptions)
                    if (state.loading || (waits && !state.done)) item(key = "loading") { GridSkeletonLine(grid.columns, grid.lines.first().cards.first().shape, Tv.safeX) }
                }
                state.loading || waits -> TvWaiting(waits) { GridSkeleton("Loading ${page.title}", Tv.safeX) }
                else -> state.error?.let { TvMessage(it.message, paged::retry) } ?: TvMessage("Nothing here any more.", null)
            }
        }
    }
}
