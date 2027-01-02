package gg.multiplex.android.ui.primitives

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.lazy.LazyListState
import androidx.compose.foundation.lazy.grid.LazyGridState
import androidx.compose.foundation.lazy.grid.rememberLazyGridState
import androidx.compose.foundation.lazy.layout.LazyLayoutCacheWindow
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshots.Snapshot
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LifecycleEventEffect

/** Where a row goes that came after others were seen: [Below] them, [InFront] of them where none of it is on screen, or [NotYet] anywhere. */
internal enum class Late { Below, InFront, NotYet }

/**
 * [fresh] in an order that moves nothing a viewer has seen: the rows [shown] up to the one at [seen] keep
 * their places, with what is new in them, and all others follow in the order they came. A row that is no
 * longer sent goes at once, unless it [stays] until the next visit. [late] says where a new one goes.
 */
internal fun <T : Any> settled(shown: List<T>, fresh: List<T>, seen: Int, key: (T) -> Any, stays: (T) -> Boolean = { true }, late: (T) -> Late = { Late.Below }): List<T> {
    val now = fresh.associateBy(key)
    val above = shown.take(seen + 1).mapNotNull { row ->
        // What is the same stays the very same, so nothing of it is drawn again.
        val newer = now[key(row)]
        if (newer == row) row else newer ?: row.takeIf(stays)
    }
    val placed = above.mapTo(mutableSetOf(), key)
    val new = fresh.filter { key(it) !in placed }
    return if (above.isEmpty()) new else new.filter { late(it) == Late.InFront } + above + new.filter { late(it) == Late.Below }
}

private class Shown<T>(var rows: List<T>)

/** [fresh] as the rows of the list with [state]. They take the order they came in when the page is opened, the app is back in front, or the viewer [asked] for it once more. */
@Composable
internal fun <T : Any> rememberSettled(fresh: List<T>, state: LazyListState, key: (T) -> Any, asked: Int = 0, stays: (T) -> Boolean = { true }, late: (T) -> Late = { Late.Below }): List<T> {
    var visits by remember { mutableIntStateOf(0) }
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { visits++ }
    val shown = remember(state, visits, asked) { Shown(fresh) }
    return remember(shown, fresh) {
        val seen = Snapshot.withoutReadObservation { state.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: -1 }
        settled(shown.rows, fresh, seen, key, stays, late).also { shown.rows = it }
    }
}

/**
 * One more screen of a list is made ready past its edge, pictures and all, and half of one stays behind
 * it. That happens between frames, so what is visible comes first.
 */
@OptIn(ExperimentalFoundationApi::class)
private val Ahead = LazyLayoutCacheWindow(1f, 0.5f, true)

@OptIn(ExperimentalFoundationApi::class)
@Composable
internal fun rememberListAhead(): LazyListState = rememberLazyListState(Ahead)

@OptIn(ExperimentalFoundationApi::class)
@Composable
internal fun rememberGridAhead(): LazyGridState = rememberLazyGridState(Ahead)
