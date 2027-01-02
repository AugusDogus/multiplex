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

/**
 * [fresh] in an order that moves nothing a viewer has seen: the rows [shown] up to the one at [seen] keep
 * their places, with what is new in them, and all others follow in the order they came. A row that is no
 * longer sent goes at once, unless it [stays] until the next visit.
 */
internal fun <T : Any> settled(shown: List<T>, fresh: List<T>, seen: Int, key: (T) -> Any, stays: (T) -> Boolean = { true }): List<T> {
    val now = fresh.associateBy(key)
    val above = shown.take(seen + 1).mapNotNull { row ->
        // What is the same stays the very same, so nothing of it is drawn again.
        val newer = now[key(row)]
        if (newer == row) row else newer ?: row.takeIf(stays)
    }
    val placed = above.mapTo(mutableSetOf(), key)
    return above + fresh.filter { key(it) !in placed }
}

private class Shown<T>(var rows: List<T>)

/** [fresh] as the rows of the list with [state]. They take the order they came in when the page is opened, or the app is back in front. */
@Composable
internal fun <T : Any> rememberSettled(fresh: List<T>, state: LazyListState, key: (T) -> Any, stays: (T) -> Boolean = { true }): List<T> {
    var visits by remember { mutableIntStateOf(0) }
    LifecycleEventEffect(Lifecycle.Event.ON_RESUME) { visits++ }
    val shown = remember(state, visits) { Shown(fresh) }
    return remember(shown, fresh) {
        val seen = Snapshot.withoutReadObservation { state.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: -1 }
        settled(shown.rows, fresh, seen, key, stays).also { shown.rows = it }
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
