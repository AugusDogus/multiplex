package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.items
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.KeyboardArrowRight
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.semantics.heading
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import gg.multiplex.android.ui.theme.Multiplex

/**
 * Keeps a list that stands at its very start there when something new comes in front of the item with
 * the key [first]. A list holds on to the item at its edge, which would hide what came. One that was
 * scrolled stays. The list may have moved along already, so the item that was first counts as well.
 */
@Composable
internal fun StayAtStart(state: LazyListState, first: Any?) = StayAtStart(first, { state.requestScrollToItem(0) }) { before ->
    state.firstVisibleItemIndex == 0 && state.firstVisibleItemScrollOffset == 0 || state.layoutInfo.visibleItemsInfo.any { it.key == before && it.offset == 0 }
}

@Composable
internal fun StayAtStart(state: LazyGridState, first: Any?) = StayAtStart(first, { state.requestScrollToItem(0) }) { before ->
    state.firstVisibleItemIndex == 0 && state.firstVisibleItemScrollOffset == 0 || state.layoutInfo.visibleItemsInfo.any { it.key == before && it.offset.y == 0 }
}

/** Goes to the start once the grid shows another [list] of titles, rather than to wherever its first title is in that one. */
@Composable
internal fun StartWith(list: Any?, state: LazyGridState) {
    var before by remember { mutableStateOf(list) }
    DisposableEffect(list) {
        if (before !== list) state.requestScrollToItem(0)
        before = list
        onDispose {}
    }
}

@Composable
private fun StayAtStart(first: Any?, toStart: () -> Unit, wasAtStart: (before: Any?) -> Boolean) {
    var before by remember { mutableStateOf(first) }
    DisposableEffect(first) {
        if (wasAtStart(before)) toStart()
        before = first
        onDispose {}
    }
}

/** Titled horizontal row of tiles; the gutter matches the tier's poster gap token. A server can list an item twice, and Compose stops the app over a repeated [key]. */
@Composable
fun <T> MultiplexShelf(
    title: String,
    items: List<T>,
    key: (T) -> Any,
    modifier: Modifier = Modifier,
    onHeaderClick: (() -> Unit)? = null,
    tile: @Composable (T) -> Unit,
) {
    if (items.isEmpty()) return
    val spacing = Multiplex.spacing
    Column(modifier) {
        Column(
            modifier = Modifier
                .then(if (onHeaderClick != null) Modifier.clickable(onClick = onHeaderClick) else Modifier)
                .padding(horizontal = spacing.gutter, vertical = spacing.quarter),
            verticalArrangement = Arrangement.spacedBy(spacing.quarter / 2),
        ) {
            Row(
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(spacing.quarter),
            ) {
                Text(
                    title,
                    style = MaterialTheme.typography.titleLarge,
                    color = Multiplex.palette.textPrimary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                    modifier = Modifier.weight(1f, fill = false).semantics { heading() },
                )
                if (onHeaderClick != null) {
                    Icon(
                        Icons.AutoMirrored.Filled.KeyboardArrowRight,
                        contentDescription = "Open $title",
                        tint = Multiplex.palette.textSecondary,
                        modifier = Modifier.size(spacing.gutter),
                    )
                }
            }
        }
        val row = rememberListAhead()
        StayAtStart(row, key(items.first()))
        LazyRow(
            state = row,
            contentPadding = PaddingValues(horizontal = spacing.gutter, vertical = spacing.quarter),
            horizontalArrangement = Arrangement.spacedBy(spacing.half),
        ) {
            items(items.distinctBy(key), key = key) { tile(it) }
        }
    }
}
