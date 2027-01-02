package gg.multiplex.android.ui.tv

import androidx.compose.foundation.gestures.LocalBringIntoViewSpec
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.wrapContentHeight
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.drawWithContent
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.BlendMode
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.CompositingStrategy
import androidx.compose.ui.graphics.drawscope.clipRect
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import gg.multiplex.android.ui.primitives.Skeleton
import gg.multiplex.android.ui.primitives.SkeletonLine
import gg.multiplex.android.ui.primitives.StayAtStart
import gg.multiplex.android.ui.primitives.rememberListAhead
import gg.multiplex.android.ui.primitives.rowsPastEdge
import gg.multiplex.android.ui.theme.Multiplex

/** A row of cards as data, so a page is laid out, focused and tested from the same list. */
internal data class TvShelf(
    val key: String,
    val title: String,
    val cards: List<TvCardModel>,
    /** Whether cards carry their own captions; otherwise the title block speaks for the focused one. */
    val captioned: Boolean = false,
    /** Whether the server sent it, rather than the app making it of what there is now. */
    val fromServer: Boolean = false,
    /** Whether it goes in above the one with focus when it comes late, and a label leads up to it. */
    val inFront: Boolean = false,
) {
    val row: FocusRow get() = FocusRow(key, cards.map { it.key }, start = true)
}

/** [shelves] as focus sees them while it is [on] one of them. The page does not start on one that came in front of that, which would take focus along. */
internal fun focusRows(shelves: List<TvShelf>, on: String?): List<FocusRow> {
    val isPlaced = shelves.any { it.key == on }
    return shelves.map { if (it.inFront && isPlaced && it.key != on) it.row.copy(start = false) else it.row }
}

/** The height of a shelf's title and the gap under it: how far below its top a focused card rests. */
internal val shelfHeader: Dp @Composable get() = Tv.railItem + Tv.half

/**
 * A grid that scrolls: its first line already rests where every other line will, with room above to lift.
 */
@Composable
internal fun TvGridColumn(lines: List<String>, content: LazyListScope.() -> Unit) = TvColumn(lines, rest = gridRest, top = gridRest, content = content)

/**
 * The part of a page that scrolls. The focused row always rests at the same height, so moving
 * down brings the next shelf into the same place.
 */
@Composable
internal fun TvColumn(rows: List<String>, modifier: Modifier = Modifier, state: LazyListState = rememberListAhead(), rest: Dp = shelfHeader, gap: Dp = Tv.gap, top: Dp = Tv.px(0), content: LazyListScope.() -> Unit) {
    val pinned = with(LocalDensity.current) { rest.toPx() }
    RevealRows(rows, state)
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(pinned) { PinnedScroll(pinned) }) {
        LazyColumn(
            modifier.fillMaxSize(),
            state = state,
            // Room for the last row to rest where every other one does.
            contentPadding = PaddingValues(top = top, bottom = Multiplex.viewport.height),
            verticalArrangement = Arrangement.spacedBy(gap),
            content = content,
        )
    }
}

/** A list that scrolls only as far as it has to, so what fits on the screen stays where it is. */
@Composable
internal fun TvList(rows: List<String>, gap: Dp, content: LazyListScope.() -> Unit) {
    val state = rememberLazyListState()
    val edge = gridRest
    val margin = with(LocalDensity.current) { edge.toPx() }
    RevealRows(rows, state)
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(margin) { LeastScroll(margin) }) {
        LazyColumn(Modifier.fillMaxSize(), state, PaddingValues(top = edge, bottom = Tv.safeY + edge), verticalArrangement = Arrangement.spacedBy(gap), content = content)
    }
}

/**
 * What an album or a playlist holds, each [row] tall, in the lower part of a page that is [height]. It
 * scrolls by whole rows, no further than it has to, and ends on a page full of the last ones. What
 * follows fades out at the bottom.
 */
@Composable
internal fun TvTrackColumn(rows: List<String>, row: Dp, height: Dp, content: LazyListScope.() -> Unit) {
    val state = rememberLazyListState()
    val gap = Tv.gap
    val whole = ((height - Tv.safeY) / (row + gap)).toInt().coerceAtLeast(1)
    val below = height - (row + gap) * whole
    val (before, after) = with(LocalDensity.current) { gap.toPx() to below.toPx() }
    RevealRows(rows, state)
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(before, after) { LeastScroll(before, after) }) {
        LazyColumn(
            Modifier.fillMaxSize().graphicsLayer { compositingStrategy = CompositingStrategy.Offscreen }.drawWithContent {
                drawContent()
                val fade = Offset(0f, size.height - after)
                if (state.canScrollForward) drawRect(Brush.verticalGradient(listOf(Color.Black, Color.Transparent), fade.y, size.height), fade, Size(size.width, after), blendMode = BlendMode.DstIn)
            },
            state,
            PaddingValues(bottom = below),
            verticalArrangement = Arrangement.spacedBy(gap),
            content = content,
        )
    }
}

/** One row that scrolls sideways under a fixed focus: the focused card stays at the content edge. */
@Composable
internal fun <T> TvRow(row: String, items: List<T>, key: (T) -> String, modifier: Modifier = Modifier, inset: Dp = Tv.inset, gap: Dp = Tv.gap, card: @Composable (T) -> Unit) {
    val state = rememberListAhead()
    val keys = remember(items) { items.map(key) }
    val start = with(LocalDensity.current) { inset.toPx() }
    val edge = with(LocalDensity.current) { gap.toPx() }
    RevealItems(row, keys, state)
    // The row with focus rests on what is focused.
    if (LocalTvFocus.current.current?.row != row) StayAtStart(state, keys.firstOrNull())
    CompositionLocalProvider(LocalBringIntoViewSpec provides remember(start) { PinnedScroll(start) }) {
        LazyRow(
            modifier.fillMaxWidth().drawWithContent {
                // Cards that have gone past stop short of the rail. A lifted card still has room to grow.
                clipRect(left = start - edge, top = -size.height, right = size.width, bottom = size.height * 2) { this@drawWithContent.drawContent() }
            },
            state = state,
            contentPadding = PaddingValues(start = inset, end = Tv.safeX),
            horizontalArrangement = Arrangement.spacedBy(gap),
        ) { itemsIndexed(items, key = { index, _ -> keys[index] }) { _, item -> card(item) } }
    }
}

@Composable
internal fun ShelfTitle(title: String, modifier: Modifier = Modifier) {
    Box(modifier.height(Tv.railItem), contentAlignment = Alignment.CenterStart) {
        Text(title, style = MaterialTheme.typography.titleMedium, color = Multiplex.palette.textPrimary, maxLines = 1, overflow = TextOverflow.Ellipsis, modifier = Modifier.semantics { heading() })
    }
}

@Composable
internal fun TvShelfRow(shelf: TvShelf, onOpen: (TvCardModel) -> Unit, onOptions: (TvCardModel) -> Unit, modifier: Modifier = Modifier, inset: Dp = Tv.inset) {
    Column(modifier, verticalArrangement = Arrangement.spacedBy(Tv.half)) {
        ShelfTitle(shelf.title, Modifier.padding(start = inset))
        TvRow(shelf.key, shelf.cards, key = { it.key }, inset = inset) { card ->
            TvModelCard(FocusSpot(shelf.key, card.key), card, shelf.captioned, onOpen = { onOpen(card) }, onOptions = { onOptions(card) })
        }
    }
}

internal fun LazyListScope.shelves(shelves: List<TvShelf>, onOpen: (TvCardModel) -> Unit, onOptions: (TvCardModel) -> Unit) {
    shelves.forEach { shelf -> item(key = shelf.key) { TvShelfRow(shelf, onOpen, onOptions) } }
}

internal const val SKELETON = "skeleton"

/** The rows of a page whose shelves are still on their way: one placeholder that holds focus. */
internal val SkeletonRows = listOf(FocusRow(SKELETON, listOf("0"), start = true))

/** Shelves of card shapes in the place of what is loading, down past the bottom of the screen. The first card holds focus. */
@Composable
internal fun TvShelvesSkeleton(label: String, modifier: Modifier = Modifier, lead: CardShape = CardShape.Poster) {
    TvSkeletonRows(lead.width / lead.aspect.ratio + shelfHeader, modifier.padding(start = Tv.inset)) { line ->
        val shape = if (line == 0) lead else CardShape.Poster
        Column(verticalArrangement = Arrangement.spacedBy(Tv.half)) {
            Box(Modifier.height(Tv.railItem), contentAlignment = Alignment.CenterStart) { SkeletonLine(MaterialTheme.typography.titleMedium, Modifier.width(Tv.poster)) }
            Row(horizontalArrangement = Arrangement.spacedBy(Tv.gap)) {
                repeat(SKELETON_CARDS) { index -> if (line == 0 && index == 0) TvSkeletonCard(FocusSpot(SKELETON, "0"), shape, label) else TvSkeletonShape(shape) }
            }
        }
    }
}

/** Rows, each [row] tall, that the bottom of the screen cuts off. */
@Composable
internal fun TvSkeletonRows(row: Dp, modifier: Modifier = Modifier, gap: Dp = Tv.gap, content: @Composable (Int) -> Unit) =
    Column(modifier.wrapContentHeight(Alignment.Top, unbounded = true), Arrangement.spacedBy(gap)) { repeat(rowsPastEdge(row + gap)) { content(it) } }

private const val SKELETON_CARDS = 7

@Composable
internal fun TvSkeletonShape(shape: CardShape) {
    val width = shape.width
    Skeleton(Modifier.size(width, width / shape.aspect.ratio))
}
